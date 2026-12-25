/**
 * @file station.h
 * @brief What the station plays: normal, or a holiday's songs
 */

#ifndef STATION_H
#define STATION_H

#include "esp_err.h"
#include "scheduler.h"

/**
 * @brief Change the mode, and remember it across power cycles
 *
 * If that changes the songs, the station fades into static for a moment and
 * comes back part-way through a song from the new ones (blocks for about a
 * second while it does).
 */
esp_err_t station_set_mode(station_mode_t mode);

station_mode_t station_get_mode(void);

#endif // STATION_H
