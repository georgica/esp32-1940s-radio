/**
 * @file station.h
 * @brief The station: its folders of recordings, and its mode (normal, or a
 *        holiday's songs)
 */

#ifndef STATION_H
#define STATION_H

#include "esp_err.h"
#include "playlist.h"
#include "scheduler.h"

typedef enum {
    FOLDER_MUSIC,
    FOLDER_COMMERCIALS,
    FOLDER_SKITS,
    FOLDER_NEWS,
    FOLDER_CHRISTMAS,
    FOLDER_HALLOWEEN,
    FOLDER_COUNT,
} folder_id_t;

typedef struct {
    const char *name;           // As on the SD card and on the web page
    const char *path;
    const char *history_key;    // Where its play history is saved
    playlist_t *playlist;       // Created at start-up, before the web server
} folder_t;

extern folder_t station_folders[FOLDER_COUNT];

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
