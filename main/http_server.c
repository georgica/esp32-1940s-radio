/**
 * @file http_server.c
 * @brief Web page and API: what's on the air, uploads, home WiFi, firmware updates
 */

#include "http_server.h"
#include "config.h"
#include "ota_update.h"
#include "audio_player.h"
#include "sd_card.h"
#include "wifi.h"
#include "tuner.h"
#include "station.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include "esp_vfs_fat.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define UPLOAD_CHUNK    8192
#define MAX_NAME_LEN    120         // Bytes, after decoding
#define OTA_SECTOR_SIZE 4096        // One flash erase per write

static const char *TAG = "HTTP_SERVER";
static httpd_handle_t server = NULL;
static radio_playlists_t *g_playlists = NULL;

// The page itself: main/web/index.html, embedded at build time
extern const char index_html_start[] asm("_binary_index_html_start");

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Append s to a JSON string being built in buf, escaping as needed
static void json_str(char *buf, size_t len, const char *s) {
    size_t n = strlen(buf);
    for (; *s && n + 7 < len; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            buf[n++] = '\\';
            buf[n++] = c;
        } else if (c < 0x20) {
            n += snprintf(buf + n, len - n, "\\u%04x", c);
        } else {
            buf[n++] = c;
        }
    }
    buf[n] = '\0';
}

static void json_cat(char *buf, size_t len, const char *s) {
    strlcat(buf, s, len);
}

// Decode %XX and '+' in place (form fields and query values)
static void url_decode(char *s) {
    char *out = s;
    for (; *s; s++) {
        if (*s == '+') {
            *out++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *out++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *out++ = *s;
        }
    }
    *out = '\0';
}

static esp_err_t send_json(httpd_req_t *req, const char *json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, message);
    return ESP_OK;      // Keep the connection; the page shows the message
}

// Requests that change something (uploads, WiFi, firmware) must come from
// the radio's own page or tools, not from some other website open in a
// browser on the same network:
//  - an X-Radio header: another site can't add custom headers to a request
//    without a CORS preflight, which this server never answers
//  - a Host that's the radio itself (an IP address, *.local or the hostname),
//    which stops DNS rebinding (another site's name pointed at the radio)
static bool host_is_radio(const char *host) {
    char h[64];
    strlcpy(h, host, sizeof(h));
    char *colon = strchr(h, ':');
    if (colon) {
        *colon = '\0';     // Drop the port
    }
    bool ip = h[0] != '\0';
    for (const char *c = h; *c; c++) {
        ip = ip && (isdigit((unsigned char)*c) || *c == '.');
    }
    size_t len = strlen(h);
    return ip || strcasecmp(h, WIFI_HOSTNAME) == 0 ||
           (len > 6 && strcasecmp(h + len - 6, ".local") == 0);
}

static esp_err_t refuse_foreign(httpd_req_t *req) {
    char host[64] = "";
    bool ok = httpd_req_get_hdr_value_len(req, "X-Radio") > 0 &&
              httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK &&
              host_is_radio(host);
    if (ok) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "Refused %s from outside the radio's page (Host: %s)", req->uri, host);
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_sendstr(req, "Refused: changes must come from the radio's own page");
    return ESP_FAIL;    // Close without reading the body
}

// Read a small form-encoded body (ssid=...&password=...)
static int read_body(httpd_req_t *req, char *buf, size_t len) {
    if (req->content_len >= len) {
        return -1;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return -1;
        }
        got += r;
    }
    buf[got] = '\0';
    return (int)got;
}

static bool form_field(const char *body, const char *key, char *out, size_t len) {
    if (httpd_query_key_value(body, key, out, len) != ESP_OK) {
        out[0] = '\0';
        return false;
    }
    url_decode(out);
    return true;
}

// ---------------------------------------------------------------------------
// Folders
// ---------------------------------------------------------------------------

typedef struct {
    const char *name;       // As on the SD card and in the page
    const char *path;
    playlist_t *(*playlist)(void);
} folder_t;

static playlist_t *music(void)       { return g_playlists ? g_playlists->music : NULL; }
static playlist_t *commercials(void) { return g_playlists ? g_playlists->commercials : NULL; }
static playlist_t *skits(void)       { return g_playlists ? g_playlists->skits : NULL; }
static playlist_t *news(void)        { return g_playlists ? g_playlists->news : NULL; }
static playlist_t *christmas(void)   { return g_playlists ? g_playlists->christmas : NULL; }
static playlist_t *halloween(void)   { return g_playlists ? g_playlists->halloween : NULL; }

static const folder_t folders[] = {
    { "Music",       MUSIC_FOLDER,       music },
    { "Commercials", COMMERCIALS_FOLDER, commercials },
    { "Skits",       SKITS_FOLDER,       skits },
    { "News",        NEWS_FOLDER,        news },
    { "Christmas",   CHRISTMAS_FOLDER,   christmas },
    { "Halloween",   HALLOWEEN_FOLDER,   halloween },
};
#define FOLDER_COUNT (sizeof(folders) / sizeof(folders[0]))

static const folder_t *find_folder(const char *name) {
    for (size_t i = 0; i < FOLDER_COUNT; i++) {
        if (strcmp(folders[i].name, name) == 0) {
            return &folders[i];
        }
    }
    return NULL;
}

static int playlist_count(playlist_t *p) {
    return p ? p->count : 0;
}

// A plain file name ending in .mp3: no folders, nothing FAT can't store
static bool valid_mp3_name(const char *name) {
    size_t len = strlen(name);
    if (len < 5 || len > MAX_NAME_LEN || name[0] == '.' || name[0] == ' ') {
        return false;
    }
    for (const char *c = name; *c; c++) {
        if ((unsigned char)*c < 0x20 || strchr("/\\:*?\"<>|", *c)) {
            return false;
        }
    }
    return strcasecmp(name + len - 4, ".mp3") == 0;
}

// ---------------------------------------------------------------------------
// Mode
// ---------------------------------------------------------------------------

static const char *const mode_names[MODE_COUNT] = {
    [MODE_NORMAL]    = "normal",
    [MODE_CHRISTMAS] = "christmas",
    [MODE_HALLOWEEN] = "halloween",
};

// POST /mode  (form: mode=normal|christmas|halloween)
static esp_err_t mode_handler(httpd_req_t *req) {
    if (refuse_foreign(req) != ESP_OK) {
        return ESP_FAIL;
    }
    char body[64], name[16];
    if (read_body(req, body, sizeof(body)) >= 0 && form_field(body, "mode", name, sizeof(name))) {
        for (int i = 0; i < MODE_COUNT; i++) {
            if (strcmp(name, mode_names[i]) == 0) {
                if (station_set_mode((station_mode_t)i) != ESP_OK) {
                    return send_error(req, "500 Internal Server Error",
                                      "Changed, but the radio couldn't save it for next time");
                }
                return httpd_resp_sendstr(req, "Changed");
            }
        }
    }
    return send_error(req, "400 Bad Request", "The mode is normal, christmas or halloween");
}

// ---------------------------------------------------------------------------
// Page and status
// ---------------------------------------------------------------------------

static esp_err_t index_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, index_html_start);
}

// GET /status - what's on the air, the knob, the SD card
static esp_err_t status_handler(httpd_req_t *req) {
    char path[MAX_FILENAME_LEN];
    audio_player_get_current(path, sizeof(path));

    // "/sdcard/Music/Song.mp3" -> folder "Music", title "Song"
    char folder[16] = "";
    char title[MAX_FILENAME_LEN] = "";
    const char *rel = strncmp(path, SD_MOUNT_POINT "/", strlen(SD_MOUNT_POINT) + 1) == 0
                      ? path + strlen(SD_MOUNT_POINT) + 1 : "";
    const char *slash = strchr(rel, '/');
    if (slash) {
        strlcpy(folder, rel, MIN(sizeof(folder), (size_t)(slash - rel + 1)));
        strlcpy(title, slash + 1, sizeof(title));
        char *dot = strrchr(title, '.');
        if (dot) {
            *dot = '\0';
        }
    }

    char json[860] = "{\"title\":\"";
    json_str(json, sizeof(json), title);
    json_cat(json, sizeof(json), "\",\"folder\":\"");
    json_str(json, sizeof(json), folder);
    size_t n = strlen(json);
    snprintf(json + n, sizeof(json) - n,
             "\",\"volume\":%d,\"tuning\":%.3f,\"on_station\":%s,\"audio_gaps_ms\":%lu,\"read_dry_ms\":%lu,\"buffer_ms\":%lu,\"free_internal\":%u,\"sd\":%s,\"mode\":\"%s\",\"counts\":{\"Music\":%d,\"Commercials\":%d,\"Skits\":%d,\"News\":%d,\"Christmas\":%d,\"Halloween\":%d}}",
             (int)(audio_player_get_volume() * 100.0f + 0.5f),
             tuner_get_position(), tuner_on_station() ? "true" : "false",
             (unsigned long)audio_player_get_gap_ms(),
             (unsigned long)audio_player_get_dry_ms(),
             (unsigned long)audio_player_buffer_ms(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             sd_card_is_mounted() ? "true" : "false", mode_names[station_get_mode()],
             playlist_count(music()), playlist_count(commercials()),
             playlist_count(skits()), playlist_count(news()),
             playlist_count(christmas()), playlist_count(halloween()));
    return send_json(req, json);
}

// GET /info - firmware version (used by ota.sh)
static esp_err_t info_handler(httpd_req_t *req) {
    char partition_info[128];
    ota_get_partition_info(partition_info, sizeof(partition_info));

    char json[512];
    snprintf(json, sizeof(json),
             "{\"version\":\"%s\",\"state\":\"%s\",\"partition\":\"%s\",\"last_restart\":\"%s\",\"last_hang\":\"",
             ota_get_version(), ota_get_state(), partition_info, ota_get_last_restart());
    json_str(json, sizeof(json), ota_get_hang_note());
    json_cat(json, sizeof(json), "\"}");
    return send_json(req, json);
}

// ---------------------------------------------------------------------------
// Uploads
// ---------------------------------------------------------------------------

// POST /upload?folder=Music&name=Song.mp3 with the raw file as the body
// (the page sends it that way; so does
//  curl --data-binary @Song.mp3 "http://40sradio.local/upload?folder=Music&name=Song.mp3")
static esp_err_t upload_handler(httpd_req_t *req) {
    if (refuse_foreign(req) != ESP_OK) {
        return ESP_FAIL;
    }
    char query[400], folder_name[24], name[MAX_NAME_LEN * 3 + 1];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        !form_field(query, "folder", folder_name, sizeof(folder_name)) ||
        !form_field(query, "name", name, sizeof(name))) {
        return send_error(req, "400 Bad Request", "Missing folder or file name");
    }

    const folder_t *folder = find_folder(folder_name);
    if (!folder) {
        return send_error(req, "400 Bad Request", "Unknown folder");
    }
    if (!valid_mp3_name(name)) {
        return send_error(req, "400 Bad Request",
                          "Only .mp3 files with plain names (up to 120 characters, no / \\ : * ? \" < > |) can be added");
    }
    if (req->content_len == 0) {
        return send_error(req, "400 Bad Request", "The file is empty");
    }
    if (!sd_card_is_mounted()) {
        return send_error(req, "503 Service Unavailable", "No SD card - check that it's inserted");
    }

    uint64_t total = 0, free_bytes = 0;
    if (esp_vfs_fat_info(SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK &&
        req->content_len + 64 * 1024 > free_bytes) {
        return send_error(req, "507 Insufficient Storage", "The SD card is full");
    }

    // valid_mp3_name() keeps this well inside the buffer
    char path[MAX_FILENAME_LEN], tmp_path[MAX_FILENAME_LEN];
    if (snprintf(path, sizeof(path), "%s/%.*s", folder->path, MAX_NAME_LEN, name) >= (int)sizeof(path)) {
        return send_error(req, "400 Bad Request", "File name too long");
    }
    snprintf(tmp_path, sizeof(tmp_path), "%s/upload.tmp", folder->path);

    char on_air[MAX_FILENAME_LEN];
    audio_player_get_current(on_air, sizeof(on_air));
    if (strcasecmp(on_air, path) == 0) {
        return send_error(req, "409 Conflict", "That recording is on the air right now - try again when it ends");
    }

    mkdir(folder->path, 0775);
    FILE *f = fopen(tmp_path, "wb");
    char *buf = malloc(UPLOAD_CHUNK);
    if (!f || !buf) {
        if (f) {
            fclose(f);
            remove(tmp_path);
        }
        free(buf);
        return send_error(req, "500 Internal Server Error", "Couldn't write to the SD card");
    }

    ESP_LOGI(TAG, "Receiving %s (%u KB)", path, (unsigned)(req->content_len / 1024));
    size_t remaining = req->content_len;
    int timeouts = 0;
    const char *error = NULL;
    while (remaining > 0) {
        int r = httpd_req_recv(req, buf, MIN(remaining, UPLOAD_CHUNK));
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (r <= 0) {
            error = "The upload was interrupted";
            break;
        }
        timeouts = 0;
        if (fwrite(buf, 1, r, f) != (size_t)r) {
            error = "Writing to the SD card failed";
            break;
        }
        remaining -= r;
    }
    free(buf);
    if (fclose(f) != 0 && !error) {
        error = "Writing to the SD card failed";
    }

    if (!error) {
        remove(path);           // Replace a file of the same name
        if (rename(tmp_path, path) != 0) {
            error = "Couldn't save the file on the SD card";
        }
    }
    if (error) {
        remove(tmp_path);
        ESP_LOGW(TAG, "Upload of %s failed: %s", path, error);
        return send_error(req, "500 Internal Server Error", error);
    }

    playlist_t *playlist = folder->playlist();
    if (playlist && playlist_add(playlist, path) == ESP_ERR_NO_MEM) {
        return send_error(req, "507 Insufficient Storage",
                          "Saved, but the folder already has the most recordings the radio can play");
    }
    ESP_LOGI(TAG, "Upload complete: %s", path);
    return httpd_resp_sendstr(req, "Added");
}

// ---------------------------------------------------------------------------
// Home WiFi
// ---------------------------------------------------------------------------

static const char *home_state_name(wifi_home_state_t state) {
    switch (state) {
    case WIFI_HOME_CONNECTING:      return "connecting";
    case WIFI_HOME_CONNECTED:       return "connected";
    case WIFI_HOME_WRONG_PASSWORD:  return "wrong_password";
    case WIFI_HOME_NOT_FOUND:       return "not_found";
    case WIFI_HOME_FAILED:          return "failed";
    default:                        return "none";
    }
}

// GET /wifi
static esp_err_t wifi_status_handler(httpd_req_t *req) {
    wifi_home_status_t st;
    wifi_get_home_status(&st);
    char hotspot_ip[16];
    wifi_get_ap_ip(hotspot_ip, sizeof(hotspot_ip));

    char json[320];
    snprintf(json, sizeof(json), "{\"state\":\"%s\",\"ssid\":\"", home_state_name(st.state));
    json_str(json, sizeof(json), st.ssid);
    size_t n = strlen(json);
    snprintf(json + n, sizeof(json) - n,
             "\",\"ip\":\"%s\",\"rssi\":%d,\"hostname\":\"%s.local\",\"hotspot\":\"%s\",\"hotspot_ip\":\"%s\"}",
             st.ip, st.rssi, WIFI_HOSTNAME, WIFI_SSID, hotspot_ip);
    return send_json(req, json);
}

// GET /wifi/scan
static esp_err_t wifi_scan_handler(httpd_req_t *req) {
    wifi_network_t nets[16];
    int count = wifi_scan(nets, 16);
    if (count < 0) {
        return send_error(req, "503 Service Unavailable", "Couldn't look for networks - try again");
    }

    char *json = malloc(2048);
    if (!json) {
        return send_error(req, "500 Internal Server Error", "Out of memory");
    }
    strcpy(json, "[");
    for (int i = 0; i < count; i++) {
        json_cat(json, 2048, i ? ",{\"ssid\":\"" : "{\"ssid\":\"");
        json_str(json, 2048, nets[i].ssid);
        size_t n = strlen(json);
        snprintf(json + n, 2048 - n, "\",\"rssi\":%d,\"secure\":%s}",
                 nets[i].rssi, nets[i].secure ? "true" : "false");
    }
    json_cat(json, 2048, "]");
    esp_err_t ret = send_json(req, json);
    free(json);
    return ret;
}

// POST /wifi/join  (form: ssid, password)
static esp_err_t wifi_join_handler(httpd_req_t *req) {
    if (refuse_foreign(req) != ESP_OK) {
        return ESP_FAIL;
    }
    // Sized for the encoded form, where a symbol takes three characters (%XX)
    char body[400], ssid[32 * 3 + 1], password[63 * 3 + 1];
    if (read_body(req, body, sizeof(body)) < 0 || !form_field(body, "ssid", ssid, sizeof(ssid))) {
        return send_error(req, "400 Bad Request", "Choose a network");
    }
    // Missing means an open network; unreadable must not be taken for one
    esp_err_t pw_err = httpd_query_key_value(body, "password", password, sizeof(password));
    if (pw_err != ESP_OK && pw_err != ESP_ERR_NOT_FOUND) {
        return send_error(req, "400 Bad Request", "WiFi passwords are 8 to 63 characters");
    }
    form_field(body, "password", password, sizeof(password));
    if (!ssid[0] || strlen(ssid) > 32) {
        return send_error(req, "400 Bad Request", "Choose a network");
    }
    size_t plen = strlen(password);
    if (plen > 63 || (plen > 0 && plen < 8)) {
        return send_error(req, "400 Bad Request", "WiFi passwords are 8 to 63 characters");
    }

    // Reply first: joining moves the hotspot to the home network's channel,
    // which can drop a phone that's on the hotspot for a moment
    httpd_resp_sendstr(req, "Joining");
    vTaskDelay(pdMS_TO_TICKS(300));
    wifi_join_home(ssid, password);
    return ESP_OK;
}

// POST /wifi/forget
static esp_err_t wifi_forget_handler(httpd_req_t *req) {
    if (refuse_foreign(req) != ESP_OK) {
        return ESP_FAIL;
    }
    wifi_forget_home();
    return httpd_resp_sendstr(req, "Forgotten");
}

// Handler for POST /ota (firmware update)
// The body is the raw .bin (Content-Type: application/octet-stream), e.g.
//   curl --data-binary @build/40s_radio.bin http://40sradio.local/ota
// For tuning, ?test=1 writes and verifies the image in the spare slot without
// installing it, and ?test=2 only receives it (no flash writes); both reply
// with how the audio held up.
static esp_err_t ota_handler(httpd_req_t *req) {
    if (refuse_foreign(req) != ESP_OK) {
        return ESP_FAIL;
    }
    size_t remaining = req->content_len;
    char query[32] = "", value[8] = "";
    httpd_req_get_url_query_str(req, query, sizeof(query));
    bool test = httpd_query_key_value(query, "test", value, sizeof(value)) == ESP_OK && value[0] != '0';
    bool receive_only = test && value[0] == '2';
    ESP_LOGI(TAG, "OTA %srequest received, size: %u bytes", test ? "test " : "", (unsigned)remaining);

    if (remaining == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty firmware upload");
        return ESP_FAIL;
    }

    esp_err_t ret = receive_only ? ESP_OK : ota_begin_update(remaining);
    if (ret != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            ret == ESP_ERR_INVALID_SIZE ? "Firmware too large" : "OTA begin failed");
        return ESP_FAIL;
    }

    // Writing flash stalls everything that runs from flash, the audio
    // included. Write one whole sector at a time, and before each one wait
    // until the audio output buffer is full again: each stall then plays out
    // of a full buffer instead of breaking up the music.
    char *buf = malloc(OTA_SECTOR_SIZE);
    if (!buf) {
        ota_abort_update();
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int64_t started = esp_timer_get_time();
    uint32_t gaps_before = audio_player_get_gap_ms();
    uint32_t max_write_ms = 0, waited_ms = 0, writing_ms = 0, min_level_ms = UINT32_MAX;

    size_t received = 0;
    size_t filled = 0;
    int timeouts = 0;
    while (remaining > 0) {
        int recv_len = httpd_req_recv(req, buf + filled, MIN(remaining, OTA_SECTOR_SIZE - filled));
        if (recv_len == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (recv_len <= 0) {
            free(buf);
            ota_abort_update();
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Connection lost");
            return ESP_FAIL;
        }
        timeouts = 0;
        filled += recv_len;
        remaining -= recv_len;
        if (filled < OTA_SECTOR_SIZE && remaining > 0) {
            continue;
        }

        uint32_t level = audio_player_buffer_ms();
        if (level < min_level_ms) {
            min_level_ms = level;
        }
        if (receive_only) {
            received += filled;
            filled = 0;
            continue;
        }
        for (int waited = 0; audio_player_buffer_ms() < OTA_AUDIO_READY_MS && waited < OTA_AUDIO_WAIT_MAX_MS; waited += 10) {
            vTaskDelay(pdMS_TO_TICKS(10));
            waited_ms += 10;
        }
        int64_t t = esp_timer_get_time();
        audio_player_hold_sd_reads(true);
        esp_err_t werr = ota_write_data((const uint8_t *)buf, filled);
        audio_player_hold_sd_reads(false);
        if (werr != ESP_OK) {
            free(buf);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                received == 0 ? "Not an ESP32 firmware image" : "OTA write failed");
            return ESP_FAIL;
        }
        uint32_t write_ms = (uint32_t)((esp_timer_get_time() - t) / 1000);
        writing_ms += write_ms;
        if (write_ms > max_write_ms) {
            max_write_ms = write_ms;
        }
        received += filled;
        filled = 0;
        if (received % (256 * 1024) == 0) {
            ESP_LOGI(TAG, "OTA progress: %u KB", (unsigned)(received / 1024));
        }
    }
    free(buf);

    esp_err_t end_err = ESP_OK;
    if (!receive_only) {
        audio_player_hold_sd_reads(true);
        end_err = ota_end_update(!test);
        audio_player_hold_sd_reads(false);
    }
    if (end_err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Firmware image is corrupt - not installed");
        return ESP_FAIL;
    }

    char report[200];
    snprintf(report, sizeof(report),
             "{\"seconds\":%.1f,\"audio_gaps_ms\":%lu,\"min_buffer_ms\":%lu,\"writing_ms\":%lu,\"max_write_ms\":%lu,\"waited_ms\":%lu,\"free_internal\":%u}",
             (esp_timer_get_time() - started) / 1e6,
             (unsigned long)(audio_player_get_gap_ms() - gaps_before),
             (unsigned long)min_level_ms,
             (unsigned long)writing_ms, (unsigned long)max_write_ms, (unsigned long)waited_ms,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "OTA audio report: %s", report);
    if (test) {
        return send_json(req, report);
    }

    ESP_LOGI(TAG, "OTA update successful! Rebooting...");
    httpd_resp_sendstr(req, "Firmware updated successfully! Rebooting...");

    vTaskDelay(pdMS_TO_TICKS(1000));    // Let the response reach the client
    esp_restart();
    return ESP_OK;
}

esp_err_t http_server_start(radio_playlists_t *playlists) {
    g_playlists = playlists;

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 12;
    config.stack_size = 8192;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    config.lru_purge_enable = true;
    config.core_id = 0;                 // Core 1 is for audio

    ESP_LOGI(TAG, "Starting HTTP server");
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server");
        return ESP_FAIL;
    }

    const httpd_uri_t routes[] = {
        { .uri = "/",            .method = HTTP_GET,  .handler = index_handler },
        { .uri = "/status",      .method = HTTP_GET,  .handler = status_handler },
        { .uri = "/info",        .method = HTTP_GET,  .handler = info_handler },
        { .uri = "/mode",        .method = HTTP_POST, .handler = mode_handler },
        { .uri = "/upload",      .method = HTTP_POST, .handler = upload_handler },
        { .uri = "/wifi",        .method = HTTP_GET,  .handler = wifi_status_handler },
        { .uri = "/wifi/scan",   .method = HTTP_GET,  .handler = wifi_scan_handler },
        { .uri = "/wifi/join",   .method = HTTP_POST, .handler = wifi_join_handler },
        { .uri = "/wifi/forget", .method = HTTP_POST, .handler = wifi_forget_handler },
        { .uri = "/ota",         .method = HTTP_POST, .handler = ota_handler },
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_register_uri_handler(server, &routes[i]);
    }

    ESP_LOGI(TAG, "HTTP server started");
    return ESP_OK;
}

esp_err_t http_server_stop(void) {
    if (server) {
        return httpd_stop(server);
    }
    return ESP_OK;
}

