/**
 * @file http_server.h
 * @brief Web page and API: what's on the air, uploads, home WiFi, firmware updates
 */

#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include "esp_err.h"
#include "playlist.h"

// Uploaded files are added to these straight away
typedef struct {
    playlist_t *music;
    playlist_t *commercials;
    playlist_t *skits;
    playlist_t *news;
    playlist_t *christmas;
    playlist_t *halloween;
} radio_playlists_t;

/**
 * @brief Start HTTP server
 * 
 * @param playlists The radio's playlists (counts, and where uploads go)
 * @return ESP_OK on success
 */
esp_err_t http_server_start(radio_playlists_t *playlists);

/**
 * @brief Stop HTTP server
 * 
 * @return ESP_OK on success
 */
esp_err_t http_server_stop(void);

#endif // HTTP_SERVER_H

