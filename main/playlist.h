/**
 * @file playlist.h
 * @brief One folder of recordings, picked at random without near repeats
 *
 * Each pick is random among the recordings that haven't played recently
 * ("recently" = the last half of the folder). The history is kept in NVS,
 * so turning the radio off and on doesn't bring the same songs back.
 */

#ifndef PLAYLIST_H
#define PLAYLIST_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define PLAYLIST_HISTORY_MAX    250     // Plays remembered per folder

typedef struct {
    char **files;           // Full paths
    uint32_t *hashes;       // Hash of each file name (what the history stores)
    uint16_t count;
    uint16_t capacity;
    const char *name;       // NVS key for the history
    uint32_t recent[PLAYLIST_HISTORY_MAX];  // Hashes of recent plays, oldest first
    uint16_t recent_len;
    SemaphoreHandle_t lock; // The web server adds files while the radio plays
} playlist_t;

/**
 * @brief Create a playlist and load its play history
 *
 * @param name Short unique name (used to save the history), e.g. "music"
 * @param max_capacity Maximum number of files
 * @return Pointer to playlist or NULL on error
 */
playlist_t* playlist_create(const char *name, uint16_t max_capacity);

/**
 * @brief Free playlist memory
 */
void playlist_destroy(playlist_t *playlist);

/**
 * @brief Scan folder and add MP3 files to playlist
 *
 * @param playlist Playlist to populate
 * @param folder_path Path to folder
 * @return ESP_OK on success
 */
esp_err_t playlist_scan_folder(playlist_t *playlist, const char *folder_path);

/**
 * @brief Add one file (e.g. just uploaded); does nothing if it's already listed
 *
 * @param playlist Playlist
 * @param path Full path to the file
 * @return ESP_OK on success, ESP_ERR_NO_MEM if the playlist is full
 */
esp_err_t playlist_add(playlist_t *playlist, const char *path);

/**
 * @brief Remove all files (before rescanning a reinserted SD card)
 *
 * The play history is kept.
 */
void playlist_clear(playlist_t *playlist);

/**
 * @brief Pick the next recording and remember it as played
 *
 * @return Path to the recording, or NULL if the playlist is empty
 */
const char* playlist_get_next(playlist_t *playlist);

#endif // PLAYLIST_H
