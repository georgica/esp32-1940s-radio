/**
 * @file sd_card.c
 * @brief SD card on SPI, mounted as FAT
 */

#include "sd_card.h"
#include "config.h"
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/spi_common.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "SD_CARD";

#define SD_MOUNT_ATTEMPTS   3
#define SD_POWER_UP_MS      200
#define SD_RETRY_MS         500
#define SD_FREQ_KHZ         10000   // Reliable over loose wiring, and plenty for MP3s
#define SD_TIMEOUT_MS       3000

static sdmmc_card_t *card = NULL;
static volatile bool is_mounted = false;
static bool spi_ready = false;
static SemaphoreHandle_t in_use = NULL;     // Held while files are written

static esp_err_t spi_start(void) {
    if (spi_ready) {
        return ESP_OK;
    }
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
        ESP_LOGE(TAG, "SPI bus failed: %s", esp_err_to_name(ret));
        return ret;
    }
    spi_ready = true;
    return ESP_OK;
}

esp_err_t sd_card_init(void) {
    if (!in_use) {
        in_use = xSemaphoreCreateMutex();
        if (!in_use) {
            return ESP_ERR_NO_MEM;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(SD_POWER_UP_MS));

    esp_err_t ret = spi_start();
    if (ret != ESP_OK) {
        return ret;
    }

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 10,
        .allocation_unit_size = 16 * 1024
    };
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = SD_FREQ_KHZ;
    host.command_timeout_ms = SD_TIMEOUT_MS;
    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = SD_CS_PIN;
    slot_config.host_id = SPI2_HOST;

    for (int attempt = 1; attempt <= SD_MOUNT_ATTEMPTS; attempt++) {
        // Cleans up after itself when it fails
        ret = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot_config, &mount_config, &card);
        if (ret == ESP_OK) {
            is_mounted = true;
            sdmmc_card_print_info(stdout, card);
            return ESP_OK;
        }
        card = NULL;
        ESP_LOGW(TAG, "Mount attempt %d of %d failed: %s", attempt, SD_MOUNT_ATTEMPTS,
                 ret == ESP_FAIL ? "no FAT32 filesystem" : esp_err_to_name(ret));
        if (attempt < SD_MOUNT_ATTEMPTS) {
            vTaskDelay(pdMS_TO_TICKS(SD_RETRY_MS));
        }
    }
    ESP_LOGE(TAG, "No usable card. Check the wiring (short leads help), that it's "
                  "formatted FAT32, or try another card");
    return ret;
}

esp_err_t sd_card_deinit(void) {
    if (!is_mounted) {
        return ESP_OK;
    }

    // Pulling the mount from under an open file would crash its writer
    is_mounted = false;
    xSemaphoreTake(in_use, portMAX_DELAY);
    esp_err_t ret = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Unmount failed: %s", esp_err_to_name(ret));
    }
    // Treat the card as gone either way, so the next init starts afresh
    card = NULL;
    spi_bus_free(SPI2_HOST);
    spi_ready = false;
    xSemaphoreGive(in_use);
    return ret;
}

bool sd_card_acquire(void) {
    if (!is_mounted) {
        return false;
    }
    xSemaphoreTake(in_use, portMAX_DELAY);
    if (!is_mounted) {
        xSemaphoreGive(in_use);
        return false;
    }
    return true;
}

void sd_card_release(void) {
    xSemaphoreGive(in_use);
}

bool sd_card_is_mounted(void) {
    return is_mounted;
}

bool sd_card_responds(void) {
    if (!is_mounted) {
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
    if (!is_mounted) {
        return 0;
    }
    return (uint64_t)card->csd.capacity * card->csd.sector_size / (1024 * 1024);
}
