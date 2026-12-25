/**
 * @file main.c
 * @brief 40s Radio - ESP-IDF Main Application
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "config.h"
#include "sd_card.h"
#include "wifi.h"
#include "http_server.h"
#include "audio_player.h"
#include "playlist.h"
#include "scheduler.h"
#include "ota_update.h"
#include "knobs.h"
#include "tuner.h"
#include "station.h"
#include "nvs.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"

static const char *TAG = "MAIN";

// Global playlists
static playlist_t *music_playlist = NULL;
static playlist_t *commercials_playlist = NULL;
static playlist_t *skits_playlist = NULL;
static playlist_t *news_playlist = NULL;
static playlist_t *christmas_playlist = NULL;
static playlist_t *halloween_playlist = NULL;

// Scheduler
static radio_scheduler_t *scheduler = NULL;

// Off while the SD card is missing, so the station stops trying to play
static volatile bool on_air = false;
// The scheduler is used from the audio engine (track ends) and the knob task
// (tuning in)
static SemaphoreHandle_t station_lock = NULL;

static volatile station_mode_t station_mode = MODE_NORMAL;
#define STATION_NAMESPACE   "station"   // NVS

#define SD_RETRY_MS         5000
#define HEALTH_CHECK_MS     5000
#define LOW_MEMORY_BYTES    8192    // Internal RAM; WiFi falls over below this
#define LOW_MEMORY_CHECKS   6       // In a row (30 s) before restarting
#define SD_LOST_FAILURES    3       // Files failing to open in a row = card gone

// Track playback callback
static void on_track_finished(void) {
    if (!on_air || !tuner_on_station()) {
        return;
    }
    ESP_LOGI(TAG, "Track finished - selecting next...");
    
    xSemaphoreTake(station_lock, portMAX_DELAY);
    const char *next_track = scheduler_get_next_track(scheduler);
    if (next_track) {
        audio_player_play(next_track);
    } else {
        ESP_LOGW(TAG, "No next track available");
    }
    xSemaphoreGive(station_lock);
}

// A random point in a recording, as if it had been on the air all along
static float tune_in_position(void) {
    return 0.1f + 0.5f * (float)(esp_random() % 1000) / 1000.0f;
}

// The dial reached a station: land part-way into something random
static void on_tune_in(void) {
    xSemaphoreTake(station_lock, portMAX_DELAY);
    const char *track = on_air && scheduler ? scheduler_get_tune_in_track(scheduler) : NULL;
    if (track) {
        audio_player_play_from(track, tune_in_position());
    }
    xSemaphoreGive(station_lock);
}

// The dial left the station: only static until the next one
static void on_tune_out(void) {
    audio_player_stop();
}

static void load_mode(void) {
    nvs_handle_t nvs;
    uint8_t saved;
    if (nvs_open(STATION_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    if (nvs_get_u8(nvs, "mode", &saved) == ESP_OK && saved < MODE_COUNT) {
        station_mode = (station_mode_t)saved;
    }
    nvs_close(nvs);
}

static esp_err_t save_mode(void) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(STATION_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    audio_player_hold_sd_reads(true);       // NVS lives in flash
    err = nvs_set_u8(nvs, "mode", (uint8_t)station_mode);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    audio_player_hold_sd_reads(false);
    nvs_close(nvs);
    return err;
}

station_mode_t station_get_mode(void) {
    return station_mode;
}

esp_err_t station_set_mode(station_mode_t mode) {
    if (mode >= MODE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (mode == station_mode) {
        return ESP_OK;
    }
    xSemaphoreTake(station_lock, portMAX_DELAY);
    station_mode = mode;
    bool new_songs = scheduler && scheduler_set_mode(scheduler, mode);
    xSemaphoreGive(station_lock);
    ESP_LOGI(TAG, "Station mode %d", (int)mode);
    esp_err_t err = save_mode();

    // Between stations the next one tuned in has the new songs anyway
    if (!new_songs || !on_air || !tuner_on_station()) {
        return err;
    }
    tuner_hold_static(true);
    vTaskDelay(pdMS_TO_TICKS(150));         // The song sinks into the static
    audio_player_stop();
    vTaskDelay(pdMS_TO_TICKS(MODE_CHANGE_STATIC_MS - 150));
    xSemaphoreTake(station_lock, portMAX_DELAY);
    const char *track = on_air && tuner_on_station() ? scheduler_get_boot_track(scheduler) : NULL;
    if (track) {
        audio_player_play_from(track, tune_in_position());
    }
    xSemaphoreGive(station_lock);
    tuner_hold_static(false);
    return err;
}

// Restart before running out of internal RAM takes WiFi down with it
static void health_check(TimerHandle_t timer) {
    static int low = 0;
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (free_internal >= LOW_MEMORY_BYTES) {
        low = 0;
        return;
    }
    ESP_LOGW(TAG, "Low internal memory: %u bytes", (unsigned)free_internal);
    if (++low >= LOW_MEMORY_CHECKS) {
        ESP_LOGE(TAG, "Internal memory stayed low - restarting");
        esp_restart();
    }
}

static void scan_playlists(void) {
    ESP_LOGI(TAG, "=== Building Playlists ===");
    playlist_clear(music_playlist);
    playlist_clear(commercials_playlist);
    playlist_clear(skits_playlist);
    playlist_clear(news_playlist);
    playlist_clear(christmas_playlist);
    playlist_clear(halloween_playlist);
    playlist_scan_folder(music_playlist, MUSIC_FOLDER);
    playlist_scan_folder(commercials_playlist, COMMERCIALS_FOLDER);
    playlist_scan_folder(skits_playlist, SKITS_FOLDER);
    playlist_scan_folder(news_playlist, NEWS_FOLDER);
    playlist_scan_folder(christmas_playlist, CHRISTMAS_FOLDER);
    playlist_scan_folder(halloween_playlist, HALLOWEEN_FOLDER);
    ESP_LOGI(TAG, "=== Playlists Ready ===\n");
}

// SD driver logs, silenced while retrying so the log stays readable
static void sd_logs(esp_log_level_t level) {
    static const char *tags[] = { "SD_CARD", "sdmmc_common", "sdmmc_sd", "sdmmc_init",
                                  "sdspi_host", "sdspi_transaction", "vfs_fat_sdmmc" };
    for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
        esp_log_level_set(tags[i], level);
    }
}

// Mount the SD card and find music, retrying until both work (a card
// inserted late, reseated, or filled from the web page all recover)
static void wait_for_music(void) {
    bool warned = false;
    for (;;) {
        if (!sd_card_is_mounted()) {
            if (sd_card_init() == ESP_OK) {
                sd_logs(ESP_LOG_INFO);
                ESP_LOGI(TAG, "[INIT] SD card ready: %llu MB", sd_card_get_size_mb());
                scan_playlists();
            } else if (!warned) {
                ESP_LOGE(TAG, "No SD card - check it's inserted and wired: SCK=%d, MOSI=%d, MISO=%d, CS=%d",
                         SD_CLK_PIN, SD_MOSI_PIN, SD_MISO_PIN, SD_CS_PIN);
                ESP_LOGE(TAG, "Retrying every %d s", SD_RETRY_MS / 1000);
                sd_logs(ESP_LOG_NONE);
            }
        }
        if (sd_card_is_mounted() && scheduler_has_songs(scheduler)) {
            return;
        }
        if (sd_card_is_mounted() && !sd_card_responds()) {
            // Pulled, perhaps to be filled on a computer: mount and scan it afresh
            ESP_LOGW(TAG, "SD card removed - waiting for it to come back");
            sd_card_deinit();
            warned = false;
            continue;
        }
        if (sd_card_is_mounted() && !warned) {
            ESP_LOGE(TAG, "No MP3 files in %s - add some from the web page", MUSIC_FOLDER);
        }
        warned = true;
        vTaskDelay(pdMS_TO_TICKS(SD_RETRY_MS));
    }
}

// Tune in part-way through a song, as if the station had been on the air all along
static void go_on_air(void) {
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "   TUNING IN TO THE RADIO STATION...");
    ESP_LOGI(TAG, "========================================\n");
    xSemaphoreTake(station_lock, portMAX_DELAY);
    on_air = true;
    // With the dial between stations there's only static until it's turned
    const char *track = tuner_on_station() ? scheduler_get_boot_track(scheduler) : NULL;
    if (track) {
        ESP_LOGI(TAG, "📻 Signal acquired - locking onto station: %s\n", track);
        audio_player_play_from(track, tune_in_position());
    }
    xSemaphoreGive(station_lock);
}

void app_main(void) {
    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "   40s RADIO - ESP-IDF");
    ESP_LOGI(TAG, "   ESP32-S3 + MAX98357A I2S Audio");
    ESP_LOGI(TAG, "========================================\n");
    
    // Initialize OTA system
    ota_init();
    
    // Initialize NVS (required for WiFi)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    load_mode();
    
    // Power on: the set warms up (hum, then static) while everything loads.
    // If loading fails the radio just keeps hissing, like a set with no station.
    ESP_LOGI(TAG, "📻 [INIT] Power on - tubes warming up...");
    station_lock = xSemaphoreCreateMutex();
    bool audio_ok = audio_player_init() == ESP_OK;
    if (audio_ok) {
        audio_player_set_end_callback(on_track_finished);
        tuner_init(on_tune_in, on_tune_out);
        if (knobs_init() != ESP_OK) {
            ESP_LOGW(TAG, "Knobs unavailable - default volume, always on the station");
        }
    } else {
        ESP_LOGE(TAG, "Audio engine initialization failed!");
    }
    
    music_playlist = playlist_create("music", MAX_PLAYLIST_SIZE);
    commercials_playlist = playlist_create("commercials", MAX_PLAYLIST_SIZE);
    skits_playlist = playlist_create("skits", MAX_PLAYLIST_SIZE);
    news_playlist = playlist_create("news", MAX_PLAYLIST_SIZE);
    christmas_playlist = playlist_create("christmas", MAX_PLAYLIST_SIZE);
    halloween_playlist = playlist_create("halloween", MAX_PLAYLIST_SIZE);
    
    if (!music_playlist || !commercials_playlist || !skits_playlist || !news_playlist ||
        !christmas_playlist || !halloween_playlist) {
        ESP_LOGE(TAG, "Failed to create playlists!");
        return;
    }
    
    // WiFi + web server come up first, so firmware updates stay possible
    // even if the SD card or audio fails once the radio is in its cabinet
    ESP_LOGI(TAG, "[WIFI] Starting WiFi...");
    if (wifi_init() != ESP_OK) {
        ESP_LOGE(TAG, "WiFi initialization failed!");
        return;
    }
    
    char ip[16];
    wifi_get_ap_ip(ip, sizeof(ip));
    ESP_LOGI(TAG, "[WIFI] Hotspot: %s (password %s), http://%s", WIFI_SSID, WIFI_PASSWORD, ip);
    ESP_LOGI(TAG, "[WIFI] On the home network: http://%s.local\n", WIFI_HOSTNAME);
    
    ESP_LOGI(TAG, "[HTTP] Starting web server...");
    static radio_playlists_t playlists;
    playlists.music = music_playlist;
    playlists.commercials = commercials_playlist;
    playlists.skits = skits_playlist;
    playlists.news = news_playlist;
    playlists.christmas = christmas_playlist;
    playlists.halloween = halloween_playlist;
    
    if (http_server_start(&playlists) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed!");
        return;
    }
    ESP_LOGI(TAG, "[HTTP] Web server started\n");
    
    TimerHandle_t health = xTimerCreate("health", pdMS_TO_TICKS(HEALTH_CHECK_MS), pdTRUE, NULL, health_check);
    if (health) {
        xTimerStart(health, 0);
    }
    
    // Updates are possible again, so a new firmware that gets this far and
    // keeps running is good. Crashing or rebooting before then rolls it back.
    ota_schedule_confirm(OTA_CONFIRM_DELAY_MS);
    
    if (!audio_ok) {
        return;
    }
    
    playlist_t *const songs[MODE_COUNT] = {
        [MODE_NORMAL]    = music_playlist,
        [MODE_CHRISTMAS] = christmas_playlist,
        [MODE_HALLOWEEN] = halloween_playlist,
    };
    xSemaphoreTake(station_lock, portMAX_DELAY);    // The page may change the mode already
    scheduler = scheduler_create(songs, station_mode, commercials_playlist,
                                 skits_playlist, news_playlist);
    xSemaphoreGive(station_lock);
    if (!scheduler) {
        ESP_LOGE(TAG, "Failed to create scheduler!");
        return;
    }
    
    // Play until the SD card goes missing, then wait for it and carry on.
    // Until then the set just hisses, like a radio with no station.
    for (;;) {
        wait_for_music();
        go_on_air();
        while (audio_player_get_open_failures() < SD_LOST_FAILURES && scheduler_has_songs(scheduler)) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (audio_player_get_open_failures() < SD_LOST_FAILURES) {
            // Only holiday songs on the card, and now in normal mode
            ESP_LOGW(TAG, "Nothing to play in this mode");
            on_air = false;
            audio_player_stop();
            continue;
        }
        ESP_LOGW(TAG, "SD card lost - waiting for it to come back");
        on_air = false;
        audio_player_stop();
        vTaskDelay(pdMS_TO_TICKS(1000));    // Let the engine close its file
        sd_card_deinit();
    }
}
