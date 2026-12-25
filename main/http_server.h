/**
 * @file http_server.h
 * @brief Web page and API: what's on the air, uploads, home WiFi, firmware updates
 */

#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include "esp_err.h"

/**
 * @brief Start HTTP server
 *
 * @return ESP_OK on success
 */
esp_err_t http_server_start(void);

#endif // HTTP_SERVER_H

