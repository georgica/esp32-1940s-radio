/**
 * @file knobs.h
 * @brief The volume and tuning potentiometers (ADC)
 */

#ifndef KNOBS_H
#define KNOBS_H

#include "esp_err.h"

/**
 * @brief Start reading the pots: volume drives the audio player, tuning
 *        drives the tuner. Either can be disabled in config.h.
 *
 * @return ESP_OK on success
 */
esp_err_t knobs_init(void);

#endif // KNOBS_H
