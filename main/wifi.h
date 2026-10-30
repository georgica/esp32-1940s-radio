/**
 * @file wifi.h
 * @brief The radio's own hotspot, plus (optionally) the home WiFi network
 *
 * The hotspot is always on, so the radio can be reached even when the home
 * network is down or its password changed. Once a home network is saved,
 * the radio also joins it and answers at http://40sradio.local.
 */

#ifndef WIFI_H
#define WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    WIFI_HOME_NONE,             // No home network saved
    WIFI_HOME_CONNECTING,
    WIFI_HOME_CONNECTED,
    WIFI_HOME_WRONG_PASSWORD,
    WIFI_HOME_NOT_FOUND,        // Out of range, switched off, or 5 GHz only
    WIFI_HOME_FAILED,
} wifi_home_state_t;

typedef struct {
    wifi_home_state_t state;
    char ssid[33];
    char ip[16];                // Valid when connected
    int8_t rssi;                // Valid when connected
} wifi_home_status_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} wifi_network_t;

/**
 * @brief Start the hotspot, join the saved home network, announce 40sradio.local
 */
esp_err_t wifi_init(void);

/**
 * @brief Save a home network and join it (replaces any saved one)
 *
 * @param password "" for an open network
 */
esp_err_t wifi_join_home(const char *ssid, const char *password);

/**
 * @brief Forget the saved home network (the hotspot stays on)
 */
esp_err_t wifi_forget_home(void);

void wifi_get_home_status(wifi_home_status_t *status);

/**
 * @brief Look for networks nearby (takes 2-3 s)
 *
 * @return Number found (strongest first, one entry per name), or -1 on error
 */
int wifi_scan(wifi_network_t *out, int max);

/**
 * @brief IP address of the hotspot (192.168.4.1)
 */
void wifi_get_ap_ip(char *ip_str, size_t len);

#endif // WIFI_H
