/**
 * @file ota_update.h
 * @brief OTA firmware updates with automatic rollback
 *
 * A freshly installed firmware boots "on trial". If it doesn't stay up long
 * enough to call ota_schedule_confirm()'s timer (a crash, a hang, or a power
 * cut), the bootloader goes back to the previous firmware on the next boot.
 */

#ifndef OTA_UPDATE_H
#define OTA_UPDATE_H

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Log the running firmware and whether it is on trial
 */
esp_err_t ota_init(void);

/**
 * @brief Confirm this firmware as good after it has run for delay_ms
 *
 * Call once the essentials (WiFi + web server, so another update is
 * possible) are up. Does nothing if the firmware is already confirmed.
 */
void ota_schedule_confirm(uint32_t delay_ms);

/**
 * @brief Start writing a new firmware image of image_size bytes
 */
esp_err_t ota_begin_update(size_t image_size);

/**
 * @brief Write the next chunk of the image
 */
esp_err_t ota_write_data(const uint8_t *data, size_t len);

/**
 * @brief Verify the image and, if activate, make it boot next (on trial)
 */
esp_err_t ota_end_update(bool activate);

/**
 * @brief Abandon an update in progress
 */
void ota_abort_update(void);

/**
 * @brief Version string, e.g. "1.1.0 (3f2a9c1d)" - the hash identifies the exact build
 */
const char* ota_get_version(void);

/**
 * @brief Why the radio last started, e.g. "power on", "watchdog (hang)"
 */
const char* ota_get_last_restart(void);

/**
 * @brief Which tasks were stuck the last time the watchdog restarted the
 *        radio (kept until the next watchdog restart), or ""
 */
const char* ota_get_hang_note(void);

/**
 * @brief Where the radio last crashed (version, task, reason, addresses), or ""
 */
const char* ota_get_crash_note(void);

/**
 * @brief "valid" or "pending" (on trial, will roll back if it reboots)
 */
const char* ota_get_state(void);

void ota_get_partition_info(char *buf, size_t len);

#endif // OTA_UPDATE_H
