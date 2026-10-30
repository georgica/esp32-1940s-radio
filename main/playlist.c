/**
 * @file playlist.c
 * @brief Random picks without near repeats, remembered across power cycles
 */

#include "playlist.h"
#include "audio_player.h"
#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "nvs.h"

static const char *TAG = "PLAYLIST";

#define HISTORY_NAMESPACE "history"

// Helper function to check if file ends with .mp3
static bool ends_with_mp3(const char *filename) {
    size_t len = strlen(filename);
    if (len < 4) return false;

    const char *ext = filename + len - 4;
    return (strcasecmp(ext, ".mp3") == 0);
}

// FNV-1a of the file name (not the folder), so the history survives the
// card being reorganised, rescanned or added to
static uint32_t name_hash(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    uint32_t h = 2166136261u;
    for (; *name; name++) {
        h = (h ^ (uint8_t)*name) * 16777619u;
    }
    return h;
}

// ---------------------------------------------------------------------------
// Play history (NVS)
// ---------------------------------------------------------------------------

static void load_history(playlist_t *playlist) {
    nvs_handle_t nvs;
    if (nvs_open(HISTORY_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    size_t size = sizeof(playlist->recent);
    if (nvs_get_blob(nvs, playlist->name, playlist->recent, &size) == ESP_OK) {
        playlist->recent_len = size / sizeof(uint32_t);
    }
    nvs_close(nvs);
    ESP_LOGI(TAG, "%s: remembering %d recent plays", playlist->name, playlist->recent_len);
}

static void save_history(playlist_t *playlist) {
    nvs_handle_t nvs;
    if (nvs_open(HISTORY_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    audio_player_hold_sd_reads(true);       // NVS lives in flash
    if (nvs_set_blob(nvs, playlist->name, playlist->recent,
                     playlist->recent_len * sizeof(uint32_t)) == ESP_OK) {
        nvs_commit(nvs);
    }
    audio_player_hold_sd_reads(false);
    nvs_close(nvs);
}

static void remember(playlist_t *playlist, uint32_t hash) {
    if (playlist->recent_len == PLAYLIST_HISTORY_MAX) {
        memmove(playlist->recent, playlist->recent + 1, (PLAYLIST_HISTORY_MAX - 1) * sizeof(uint32_t));
        playlist->recent_len--;
    }
    playlist->recent[playlist->recent_len++] = hash;
    save_history(playlist);
}

// Played within the last `window` picks?
static bool played_recently(const playlist_t *playlist, uint32_t hash, uint16_t window) {
    uint16_t start = playlist->recent_len > window ? playlist->recent_len - window : 0;
    for (uint16_t i = start; i < playlist->recent_len; i++) {
        if (playlist->recent[i] == hash) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

playlist_t* playlist_create(const char *name, uint16_t max_capacity) {
    playlist_t *playlist = heap_caps_calloc(1, sizeof(playlist_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!playlist) {
        ESP_LOGE(TAG, "Failed to allocate playlist");
        return NULL;
    }

    playlist->files = heap_caps_calloc(max_capacity, sizeof(char*), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    playlist->hashes = heap_caps_calloc(max_capacity, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    playlist->lock = xSemaphoreCreateMutex();

    if (!playlist->files || !playlist->hashes || !playlist->lock) {
        ESP_LOGE(TAG, "Failed to allocate playlist arrays");
        free(playlist->files);
        free(playlist->hashes);
        if (playlist->lock) {
            vSemaphoreDelete(playlist->lock);
        }
        free(playlist);
        return NULL;
    }

    playlist->name = name;
    playlist->capacity = max_capacity;
    load_history(playlist);

    return playlist;
}

void playlist_destroy(playlist_t *playlist) {
    if (!playlist) return;

    for (uint16_t i = 0; i < playlist->count; i++) {
        free(playlist->files[i]);
    }
    free(playlist->files);
    free(playlist->hashes);
    vSemaphoreDelete(playlist->lock);
    free(playlist);
}

static bool add_locked(playlist_t *playlist, const char *path) {
    // Hundreds of paths: keep them in PSRAM, internal RAM is needed for WiFi
    size_t len = strlen(path) + 1;
    char *copy = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy) {
        copy = malloc(len);
    }
    if (!copy) {
        return false;
    }
    memcpy(copy, path, len);
    playlist->files[playlist->count] = copy;
    playlist->hashes[playlist->count] = name_hash(path);
    playlist->count++;
    return true;
}

esp_err_t playlist_scan_folder(playlist_t *playlist, const char *folder_path) {
    if (!playlist || !folder_path) {
        return ESP_ERR_INVALID_ARG;
    }

    DIR *dir = opendir(folder_path);
    if (!dir) {
        ESP_LOGW(TAG, "Failed to open folder: %s", folder_path);
        return ESP_ERR_NOT_FOUND;
    }

    struct dirent *entry;
    uint16_t added = 0;
    char path[MAX_FILENAME_LEN];
    xSemaphoreTake(playlist->lock, portMAX_DELAY);

    while ((entry = readdir(dir)) != NULL && playlist->count < playlist->capacity) {
        if (entry->d_type == DT_REG && ends_with_mp3(entry->d_name) &&
            snprintf(path, sizeof(path), "%s/%s", folder_path, entry->d_name) < (int)sizeof(path) &&
            add_locked(playlist, path)) {
            added++;
        }
    }

    xSemaphoreGive(playlist->lock);
    closedir(dir);

    ESP_LOGI(TAG, "Found %d MP3 files in %s", added, folder_path);
    return ESP_OK;
}

esp_err_t playlist_add(playlist_t *playlist, const char *path) {
    if (!playlist || !path) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = ESP_OK;
    xSemaphoreTake(playlist->lock, portMAX_DELAY);
    bool listed = false;
    for (uint16_t i = 0; i < playlist->count && !listed; i++) {
        listed = strcmp(playlist->files[i], path) == 0;     // Replaced an existing file
    }
    if (!listed) {
        if (playlist->count >= playlist->capacity || !add_locked(playlist, path)) {
            ret = ESP_ERR_NO_MEM;
        } else {
            ESP_LOGI(TAG, "Added %s", path);
        }
    }
    xSemaphoreGive(playlist->lock);
    return ret;
}

void playlist_clear(playlist_t *playlist) {
    if (!playlist) return;
    xSemaphoreTake(playlist->lock, portMAX_DELAY);
    for (uint16_t i = 0; i < playlist->count; i++) {
        free(playlist->files[i]);
        playlist->files[i] = NULL;
    }
    playlist->count = 0;
    xSemaphoreGive(playlist->lock);
}

const char* playlist_get_next(playlist_t *playlist) {
    if (!playlist) {
        return NULL;
    }

    xSemaphoreTake(playlist->lock, portMAX_DELAY);
    if (playlist->count == 0) {
        xSemaphoreGive(playlist->lock);
        return NULL;
    }

    // Nothing from the last half of the folder comes back yet; pick evenly
    // among the rest (reservoir sampling: one pass, no extra memory)
    uint16_t window = playlist->count / 2;
    if (window > PLAYLIST_HISTORY_MAX) {
        window = PLAYLIST_HISTORY_MAX;
    }
    int pick = -1;
    uint32_t candidates = 0;
    for (uint16_t i = 0; i < playlist->count; i++) {
        if (!played_recently(playlist, playlist->hashes[i], window) &&
            esp_random() % ++candidates == 0) {
            pick = i;
        }
    }
    if (pick < 0) {
        // Every file shares a name with a recent play (duplicates); anything goes
        pick = esp_random() % playlist->count;
    }

    const char *path = playlist->files[pick];
    remember(playlist, playlist->hashes[pick]);
    xSemaphoreGive(playlist->lock);
    return path;
}
