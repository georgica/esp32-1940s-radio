/**
 * @file wifi.c
 * @brief The radio's hotspot plus an optional home network (AP + STA)
 */

#include "wifi.h"
#include "config.h"
#include "audio_player.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs.h"
#include "mdns.h"

static const char *TAG = "WIFI";

#define NVS_NAMESPACE       "wifi"
#define RETRY_MIN_MS        5000
#define RETRY_MAX_MS        60000
// While someone is on the hotspot, retry rarely: each attempt hops channels
// and can briefly drop them
#define RETRY_BUSY_MS       300000
#define SCAN_MAX_RECORDS    24

static esp_netif_t *ap_netif = NULL;
static esp_netif_t *sta_netif = NULL;
static TimerHandle_t retry_timer = NULL;

static char home_ssid[33];
static char home_password[65];
static volatile wifi_home_state_t home_state = WIFI_HOME_NONE;
static char home_ip[16];
static int failures = 0;

// ---------------------------------------------------------------------------
// Saved home network
// ---------------------------------------------------------------------------

static void load_home(void) {
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    size_t len = sizeof(home_ssid);
    if (nvs_get_str(nvs, "ssid", home_ssid, &len) == ESP_OK) {
        len = sizeof(home_password);
        if (nvs_get_str(nvs, "password", home_password, &len) != ESP_OK) {
            home_password[0] = '\0';
        }
    } else {
        home_ssid[0] = '\0';
    }
    nvs_close(nvs);
}

static esp_err_t save_home(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    if (home_ssid[0]) {
        err = nvs_set_str(nvs, "ssid", home_ssid);
        if (err == ESP_OK) {
            err = nvs_set_str(nvs, "password", home_password);
        }
    } else {
        nvs_erase_all(nvs);
    }
    if (err == ESP_OK) {
        audio_player_hold_sd_reads(true);   // NVS lives in flash
        err = nvs_commit(nvs);
        audio_player_hold_sd_reads(false);
    }
    nvs_close(nvs);
    return err;
}

// ---------------------------------------------------------------------------
// Connecting and reconnecting
// ---------------------------------------------------------------------------

static void connect_home(void) {
    if (!home_ssid[0]) {
        return;
    }
    wifi_config_t cfg = {
        .sta = {
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
            .pmf_cfg = { .capable = true, .required = false },
        },
    };
    // A 32-character name fills the field: no room (or need) for a terminator
    memcpy(cfg.sta.ssid, home_ssid, strnlen(home_ssid, sizeof(cfg.sta.ssid)));
    strlcpy((char *)cfg.sta.password, home_password, sizeof(cfg.sta.password));
    esp_wifi_set_config(WIFI_IF_STA, &cfg);

    if (home_state != WIFI_HOME_WRONG_PASSWORD && home_state != WIFI_HOME_NOT_FOUND) {
        home_state = WIFI_HOME_CONNECTING;
    }
    ESP_LOGI(TAG, "Joining home network \"%s\"", home_ssid);
    if (esp_wifi_connect() != ESP_OK) {
        xTimerChangePeriod(retry_timer, pdMS_TO_TICKS(RETRY_MIN_MS), 0);
    }
}

static void schedule_retry(void) {
    uint32_t delay = RETRY_MIN_MS << (failures < 4 ? failures : 4);
    if (delay > RETRY_MAX_MS) {
        delay = RETRY_MAX_MS;
    }
    wifi_sta_list_t stations;
    if (failures >= 3 && esp_wifi_ap_get_sta_list(&stations) == ESP_OK && stations.num > 0) {
        delay = RETRY_BUSY_MS;
    }
    xTimerChangePeriod(retry_timer, pdMS_TO_TICKS(delay), 0);
}

static void retry_timer_cb(TimerHandle_t timer) {
    connect_home();
}

static void on_disconnected(const wifi_event_sta_disconnected_t *event) {
    home_ip[0] = '\0';
    if (event->reason == WIFI_REASON_ASSOC_LEAVE || !home_ssid[0]) {
        return;     // We hung up on purpose (new network, or forgotten)
    }

    switch (event->reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        home_state = WIFI_HOME_WRONG_PASSWORD;
        break;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        home_state = WIFI_HOME_NOT_FOUND;
        break;
    default:
        home_state = home_state == WIFI_HOME_CONNECTED ? WIFI_HOME_CONNECTING : WIFI_HOME_FAILED;
        break;
    }
    failures++;
    ESP_LOGW(TAG, "Home network \"%s\" dropped (reason %d) - retrying", home_ssid, event->reason);
    schedule_retry();
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_AP_STACONNECTED:
            ESP_LOGI(TAG, "Hotspot: device joined (AID=%d)", ((wifi_event_ap_staconnected_t *)data)->aid);
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            ESP_LOGI(TAG, "Hotspot: device left (AID=%d)", ((wifi_event_ap_stadisconnected_t *)data)->aid);
            break;
        case WIFI_EVENT_STA_START:
            connect_home();
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
            on_disconnected(data);
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        snprintf(home_ip, sizeof(home_ip), IPSTR, IP2STR(&event->ip_info.ip));
        home_state = WIFI_HOME_CONNECTED;
        failures = 0;
        ESP_LOGI(TAG, "Joined \"%s\": http://%s or http://%s.local", home_ssid, home_ip, WIFI_HOSTNAME);
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

esp_err_t wifi_init(void) {
    ESP_LOGI(TAG, "Starting WiFi (hotspot + home network)");

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ap_netif = esp_netif_create_default_wifi_ap();
    sta_netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(sta_netif, WIFI_HOSTNAME);

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));
    // The home network lives in our own NVS namespace
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL, NULL));

    retry_timer = xTimerCreate("wifi_retry", pdMS_TO_TICKS(RETRY_MIN_MS), pdFALSE, NULL, retry_timer_cb);
    if (!retry_timer) {
        return ESP_ERR_NO_MEM;
    }

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = WIFI_SSID,
            .ssid_len = strlen(WIFI_SSID),
            .channel = WIFI_CHANNEL,
            .password = WIFI_PASSWORD,
            .max_connection = WIFI_MAX_CONN,
            .authmode = WIFI_AUTH_WPA_WPA2_PSK,
            .pmf_cfg = { .required = false },
        },
    };
    if (strlen(WIFI_PASSWORD) == 0) {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    load_home();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());      // STA_START joins the home network
    // Power saving naps between beacons, which delays every reply by up to a
    // second and slows uploads to a crawl; the radio runs from the mains
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_LOGI(TAG, "Hotspot started: SSID=%s, Password=%s", WIFI_SSID, WIFI_PASSWORD);
    if (!home_ssid[0]) {
        ESP_LOGI(TAG, "No home network saved - set one up from the web page");
    }

    // http://40sradio.local on the home network (and on the hotspot)
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(WIFI_HOSTNAME);
        mdns_instance_name_set("40s Radio");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS failed - use the IP address instead of %s.local", WIFI_HOSTNAME);
    }

    return ESP_OK;
}

esp_err_t wifi_join_home(const char *ssid, const char *password) {
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || !password || strlen(password) > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t plen = strlen(password);
    if (plen > 0 && plen < 8) {
        return ESP_ERR_INVALID_ARG;     // WPA passwords are 8-63 characters
    }

    xTimerStop(retry_timer, 0);
    esp_wifi_disconnect();
    strlcpy(home_ssid, ssid, sizeof(home_ssid));
    strlcpy(home_password, password, sizeof(home_password));
    esp_err_t err = save_home();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Couldn't save home network: %s", esp_err_to_name(err));
    }

    failures = 0;
    home_state = WIFI_HOME_CONNECTING;
    connect_home();
    return err;
}

esp_err_t wifi_forget_home(void) {
    ESP_LOGI(TAG, "Forgetting home network \"%s\"", home_ssid);
    xTimerStop(retry_timer, 0);
    home_ssid[0] = '\0';
    home_password[0] = '\0';
    home_ip[0] = '\0';
    home_state = WIFI_HOME_NONE;
    esp_wifi_disconnect();
    return save_home();
}

void wifi_get_home_status(wifi_home_status_t *status) {
    memset(status, 0, sizeof(*status));
    status->state = home_ssid[0] ? home_state : WIFI_HOME_NONE;
    strlcpy(status->ssid, home_ssid, sizeof(status->ssid));
    if (status->state == WIFI_HOME_CONNECTED) {
        strlcpy(status->ip, home_ip, sizeof(status->ip));
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            status->rssi = ap.rssi;
        }
    }
}

int wifi_scan(wifi_network_t *out, int max) {
    wifi_scan_config_t cfg = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = { .min = 60, .max = 120 },
    };

    // Fails while a connection attempt is in progress; those are short
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 4; attempt++) {
        err = esp_wifi_scan_start(&cfg, true);
        if (err == ESP_OK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Scan failed: %s", esp_err_to_name(err));
        return -1;
    }

    uint16_t n = SCAN_MAX_RECORDS;
    wifi_ap_record_t *records = calloc(n, sizeof(wifi_ap_record_t));
    if (!records) {
        esp_wifi_clear_ap_list();
        return -1;
    }
    esp_wifi_scan_get_ap_records(&n, records);

    // Records come strongest first; keep the first of each name
    int count = 0;
    for (int i = 0; i < n && count < max; i++) {
        const char *ssid = (const char *)records[i].ssid;
        if (!ssid[0] || strcmp(ssid, WIFI_SSID) == 0) {
            continue;
        }
        bool seen = false;
        for (int j = 0; j < count && !seen; j++) {
            seen = strcmp(out[j].ssid, ssid) == 0;
        }
        if (seen) {
            continue;
        }
        strlcpy(out[count].ssid, ssid, sizeof(out[count].ssid));
        out[count].rssi = records[i].rssi;
        out[count].secure = records[i].authmode != WIFI_AUTH_OPEN;
        count++;
    }
    free(records);
    return count;
}

void wifi_get_ap_ip(char *ip_str, size_t len) {
    esp_netif_ip_info_t ip_info = {0};
    if (ap_netif) {
        esp_netif_get_ip_info(ap_netif, &ip_info);
    }
    snprintf(ip_str, len, IPSTR, IP2STR(&ip_info.ip));
}
