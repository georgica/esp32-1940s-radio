/**
 * @file sd_card.h
 * @brief SD Card interface for ESP-IDF
 */

#ifndef SD_CARD_H
#define SD_CARD_H

#include <stdbool.h>
#include "esp_err.h"

/**
 * @brief Initialize SD card with SPI interface
 * 
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t sd_card_init(void);

/**
 * @brief Deinitialize SD card
 * 
 * @return ESP_OK on success
 */
esp_err_t sd_card_deinit(void);

/**
 * @brief Check if SD card is mounted
 * 
 * @return true if mounted, false otherwise
 */
bool sd_card_is_mounted(void);

/**
 * @brief Keep the card mounted while files on it are written
 *
 * @return false if there's no card; otherwise call sd_card_release() after
 */
bool sd_card_acquire(void);
void sd_card_release(void);

/**
 * @brief Ask the mounted card itself whether it's still there
 *
 * Reads a sector, so it also notices a card that was pulled and put back
 * (it has lost its setup and needs mounting again).
 *
 * @return true if the card answers
 */
bool sd_card_responds(void);

/**
 * @brief Get SD card size in MB
 * 
 * @return Size in MB, or 0 on error
 */
uint64_t sd_card_get_size_mb(void);

#endif // SD_CARD_H

