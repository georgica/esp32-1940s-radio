/**
 * @file sd_card.c
 * @brief SD Card implementation for ESP-IDF
 */

#include "sd_card.h"
#include "config.h"
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/spi_common.h"
#include "driver/sdspi_host.h"
#include "driver/gpio.h"
#include "sdmmc_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "rom/ets_sys.h"

static const char *TAG = "SD_CARD";
static sdmmc_card_t *card = NULL;
static bool is_mounted = false;
static bool spi_initialized = false;

#define SD_INIT_RETRY_COUNT 3
#define SD_POWER_UP_DELAY_MS 200   // Shorter delay
#define SD_RETRY_DELAY_MS 500      // Shorter retry delay

esp_err_t sd_card_init(void) {
    ESP_LOGI(TAG, "Initializing SD card (with retry logic)");
    
    // Simple power-up delay (matching Arduino version)
    ESP_LOGI(TAG, "Waiting %d ms for SD card stabilization...", SD_POWER_UP_DELAY_MS);
    vTaskDelay(pdMS_TO_TICKS(SD_POWER_UP_DELAY_MS));
    
    // Initialize SPI bus (only once)
    if (!spi_initialized) {
        spi_bus_config_t bus_cfg = {
            .mosi_io_num = SD_MOSI_PIN,
            .miso_io_num = SD_MISO_PIN,
            .sclk_io_num = SD_CLK_PIN,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 4000,
        };
        
        esp_err_t ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "Failed to initialize SPI bus: %s", esp_err_to_name(ret));
            return ret;
        }
        spi_initialized = true;
        ESP_LOGI(TAG, "SPI bus initialized");
    }
    
    // Mount FAT filesystem with retry logic
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 10,
        .allocation_unit_size = 16 * 1024
    };
    
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = 10000;  // 10MHz - good balance between reliability and speed
    host.command_timeout_ms = 3000;  // Longer timeout for initialization
    
    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = SD_CS_PIN;
    slot_config.host_id = SPI2_HOST;
    
    esp_err_t ret = ESP_FAIL;
    
    // Try mounting with retries
    for (int attempt = 1; attempt <= SD_INIT_RETRY_COUNT; attempt++) {
        ESP_LOGI(TAG, "Mount attempt %d/%d (SPI @ %d kHz)...", attempt, SD_INIT_RETRY_COUNT, host.max_freq_khz);
        
        // If previous attempt failed, unmount first
        if (attempt > 1 && card != NULL) {
            ESP_LOGW(TAG, "Cleaning up previous mount attempt...");
            esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
            card = NULL;
            vTaskDelay(pdMS_TO_TICKS(500));  // Brief pause after cleanup
        }
        
        ret = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot_config, &mount_config, &card);
        
        if (ret == ESP_OK) {
            is_mounted = true;
            
            // Print card info
            sdmmc_card_print_info(stdout, card);
            ESP_LOGI(TAG, "✅ SD card mounted successfully at %s (attempt %d)", SD_MOUNT_POINT, attempt);
            
            return ESP_OK;
        }
        
        // Log the error
        if (ret == ESP_FAIL) {
            ESP_LOGW(TAG, "❌ Attempt %d: Failed to mount filesystem", attempt);
        } else if (ret == ESP_ERR_INVALID_CRC) {
            ESP_LOGW(TAG, "❌ Attempt %d: CRC error - SD card communication corrupted", attempt);
        } else {
            ESP_LOGW(TAG, "❌ Attempt %d: Failed to initialize SD card: %s (0x%x)", attempt, esp_err_to_name(ret), ret);
        }
        
        // If not the last attempt, wait before retrying
        if (attempt < SD_INIT_RETRY_COUNT) {
            ESP_LOGI(TAG, "Waiting %d ms before retry...", SD_RETRY_DELAY_MS);
            vTaskDelay(pdMS_TO_TICKS(SD_RETRY_DELAY_MS));
        }
    }
    
    // All attempts failed
    ESP_LOGE(TAG, "❌ Failed to mount SD card after %d attempts", SD_INIT_RETRY_COUNT);
    ESP_LOGE(TAG, "💡 SD card is not responding properly");
    ESP_LOGE(TAG, "💡 Possible solutions:");
    ESP_LOGE(TAG, "   1) Check wiring (especially MISO, MOSI, CLK, CS)");
    ESP_LOGE(TAG, "   2) Try different SD card");
    ESP_LOGE(TAG, "   3) Format SD card as FAT32");
    ESP_LOGE(TAG, "   4) Add external pull-up resistors (10kΩ) to MISO, MOSI, CLK");
    ESP_LOGE(TAG, "   5) Shorten wires / improve connections");
    ESP_LOGE(TAG, "   6) Power cycle the device");
    
    // Clean up
    if (card != NULL) {
        esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
        card = NULL;
    }
    
    return ret;
}

esp_err_t sd_card_deinit(void) {
    if (!is_mounted) {
        return ESP_OK;
    }
    
    ESP_LOGI(TAG, "Unmounting SD card");
    esp_err_t ret = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Unmount failed: %s", esp_err_to_name(ret));
    }
    
    // Treat the card as gone either way, so the next init starts afresh
    is_mounted = false;
    card = NULL;
    if (spi_initialized) {
        spi_bus_free(SPI2_HOST);
        spi_initialized = false;
    }
    
    return ret;
}

bool sd_card_is_mounted(void) {
    return is_mounted;
}

bool sd_card_responds(void) {
    if (!is_mounted || card == NULL) {
        return false;
    }
    // A real read: in SPI mode sdmmc_get_status() doesn't report a missing card
    void *sector = heap_caps_malloc(card->csd.sector_size, MALLOC_CAP_DMA);
    if (!sector) {
        return true;    // Can't tell; leave it mounted
    }
    esp_err_t ret = sdmmc_read_sectors(card, sector, 0, 1);
    free(sector);
    return ret == ESP_OK;
}

uint64_t sd_card_get_size_mb(void) {
    if (!is_mounted || card == NULL) {
        return 0;
    }
    
    uint64_t size_bytes = ((uint64_t)card->csd.capacity) * card->csd.sector_size;
    return size_bytes / (1024 * 1024);
}

