/**
 * @file scheduler.c
 * @brief Radio scheduling implementation
 */

#include "scheduler.h"
#include "config.h"
#include <stdlib.h>
#include "esp_log.h"
#include "esp_random.h"

static const char *TAG = "SCHEDULER";

static int random_between(int min, int max) {
    return min + (int)(esp_random() % (uint32_t)(max - min + 1));
}

// The mode's songs, or the normal music while a holiday has none
static playlist_t *current_songs(const radio_scheduler_t *sched) {
    playlist_t *songs = sched->songs[sched->mode];
    return songs && songs->count > 0 ? songs : sched->songs[MODE_NORMAL];
}

bool scheduler_has_songs(const radio_scheduler_t *sched) {
    playlist_t *songs = sched ? current_songs(sched) : NULL;
    return songs && songs->count > 0;
}

bool scheduler_set_mode(radio_scheduler_t *sched, station_mode_t mode) {
    playlist_t *before = current_songs(sched);
    sched->mode = mode;
    return current_songs(sched) != before;
}

radio_scheduler_t* scheduler_create(playlist_t *const songs[MODE_COUNT], station_mode_t mode,
                                   playlist_t *commercials, playlist_t *skits, playlist_t *news) {
    radio_scheduler_t *sched = calloc(1, sizeof(radio_scheduler_t));
    if (!sched) {
        return NULL;
    }

    for (int i = 0; i < MODE_COUNT; i++) {
        sched->songs[i] = songs[i];
    }
    sched->mode = mode;
    sched->commercials = commercials;
    sched->skits = skits;
    sched->news = news;

    sched->next_commercial_after = random_between(COMMERCIAL_MIN, COMMERCIAL_MAX);
    sched->next_skit_after = random_between(SKIT_MIN, SKIT_MAX);
    sched->next_news_after = random_between(NEWS_MIN, NEWS_MAX);

    ESP_LOGI(TAG, "Scheduler initialized");
    ESP_LOGI(TAG, "  Commercial every %d-%d songs, skit every %d-%d, news every %d-%d",
             COMMERCIAL_MIN, COMMERCIAL_MAX, SKIT_MIN, SKIT_MAX, NEWS_MIN, NEWS_MAX);

    return sched;
}

// Play a break if one is due; returns NULL if none is
static const char *due_break(int *since, int *after, int min, int max,
                             playlist_t *playlist, const char *label) {
    if (*since < *after || !playlist || playlist->count == 0) {
        return NULL;
    }
    const char *track = playlist_get_next(playlist);
    if (track) {
        *since = 0;
        *after = random_between(min, max);
        ESP_LOGI(TAG, "Playing %s (next in %d songs)", label, *after);
    }
    return track;
}

const char* scheduler_get_next_track(radio_scheduler_t *sched) {
    if (!sched) {
        return NULL;
    }

    // One break between songs at most; anything else due waits for the
    // next gap. News comes first, then commercials, then skits.
    if (!sched->last_was_break) {
        const char *track =
            due_break(&sched->songs_since_news, &sched->next_news_after,
                      NEWS_MIN, NEWS_MAX, sched->news, "NEWS");
        if (!track) {
            track = due_break(&sched->songs_since_commercial, &sched->next_commercial_after,
                              COMMERCIAL_MIN, COMMERCIAL_MAX, sched->commercials, "COMMERCIAL");
        }
        if (!track) {
            track = due_break(&sched->songs_since_skit, &sched->next_skit_after,
                              SKIT_MIN, SKIT_MAX, sched->skits, "SKIT");
        }
        if (track) {
            sched->last_was_break = true;
            return track;
        }
    }

    const char *track = playlist_get_next(current_songs(sched));
    if (track) {
        sched->last_was_break = false;
        sched->song_count++;
        sched->songs_since_commercial++;
        sched->songs_since_skit++;
        sched->songs_since_news++;
        ESP_LOGI(TAG, "Playing MUSIC (songs: %d, since commercial %d, skit %d, news %d)",
                 sched->song_count, sched->songs_since_commercial,
                 sched->songs_since_skit, sched->songs_since_news);
        return track;
    }

    ESP_LOGE(TAG, "No tracks available!");
    return NULL;
}

const char* scheduler_get_boot_track(radio_scheduler_t *sched) {
    if (!scheduler_has_songs(sched)) {
        return NULL;
    }

    // Always tune in to a song; commercials, skits and news come from the
    // schedule. Start part-way through the cycle so the first break isn't
    // always the same number of songs away.
    ESP_LOGI(TAG, "Boot: Tuning in to music...");
    sched->songs_since_commercial = esp_random() % sched->next_commercial_after;
    sched->songs_since_skit = esp_random() % sched->next_skit_after;
    sched->songs_since_news = esp_random() % sched->next_news_after;
    sched->last_was_break = false;
    return playlist_get_next(current_songs(sched));
}

const char* scheduler_get_tune_in_track(radio_scheduler_t *sched) {
    if (!scheduler_has_songs(sched)) {
        return NULL;
    }
    struct { playlist_t *playlist; int weight; int *since; const char *label; } kinds[] = {
        { sched->commercials, TUNE_LAND_COMMERCIAL, &sched->songs_since_commercial, "commercial" },
        { sched->news,        TUNE_LAND_NEWS,       &sched->songs_since_news,       "news" },
        { sched->skits,       TUNE_LAND_SKIT,       &sched->songs_since_skit,       "skit" },
    };
    int total = TUNE_LAND_MUSIC;
    for (int i = 0; i < 3; i++) {
        if (kinds[i].playlist && kinds[i].playlist->count > 0) {
            total += kinds[i].weight;
        }
    }
    int roll = (int)(esp_random() % (uint32_t)total) - TUNE_LAND_MUSIC;
    for (int i = 0; i < 3 && roll >= 0; i++) {
        if (!kinds[i].playlist || kinds[i].playlist->count == 0) {
            continue;
        }
        if (roll < kinds[i].weight) {
            const char *track = playlist_get_next(kinds[i].playlist);
            if (track) {
                ESP_LOGI(TAG, "Tuned in to a %s", kinds[i].label);
                *kinds[i].since = 0;
                sched->last_was_break = true;
                return track;
            }
        }
        roll -= kinds[i].weight;
    }
    ESP_LOGI(TAG, "Tuned in to music");
    sched->last_was_break = false;
    return playlist_get_next(current_songs(sched));
}
