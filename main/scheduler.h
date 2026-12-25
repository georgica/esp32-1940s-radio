/**
 * @file scheduler.h
 * @brief Radio scheduling logic (music, commercials, skits, news)
 */

#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdbool.h>
#include "playlist.h"

// Which songs the station plays; commercials, skits and news are the same
typedef enum {
    MODE_NORMAL,
    MODE_CHRISTMAS,
    MODE_HALLOWEEN,
    MODE_COUNT,
} station_mode_t;

typedef struct {
    playlist_t *songs[MODE_COUNT];  // songs[MODE_NORMAL] is the Music folder
    station_mode_t mode;
    playlist_t *commercials;
    playlist_t *skits;
    playlist_t *news;
    
    int song_count;
    int songs_since_commercial;
    int songs_since_skit;
    int songs_since_news;
    
    int next_commercial_after;
    int next_skit_after;
    int next_news_after;
    
    bool last_was_break;    // Only one break item between songs
} radio_scheduler_t;

/**
 * @brief Initialize radio scheduler
 * 
 * @param songs One song playlist per mode
 * @param mode Mode to start in
 * @return Scheduler instance
 */
radio_scheduler_t* scheduler_create(playlist_t *const songs[MODE_COUNT], station_mode_t mode,
                                   playlist_t *commercials, playlist_t *skits, playlist_t *news);

/**
 * @brief Change the mode
 *
 * A holiday with no songs yet plays the normal music.
 *
 * @return true if the songs come from a different playlist now
 */
bool scheduler_set_mode(radio_scheduler_t *scheduler, station_mode_t mode);

/**
 * @brief Is there anything to play in the current mode?
 */
bool scheduler_has_songs(const radio_scheduler_t *scheduler);

/**
 * @brief Get next track based on scheduling rules
 * 
 * @param scheduler Scheduler instance
 * @return Path to next track
 */
const char* scheduler_get_next_track(radio_scheduler_t *scheduler);

/**
 * @brief Get a random song to tune in to at boot
 * 
 * @param scheduler Scheduler instance
 * @return Path to a song, or NULL if there is no music
 */
const char* scheduler_get_boot_track(radio_scheduler_t *scheduler);

/**
 * @brief Something random to land on when the dial is turned to a station:
 *        mostly songs, sometimes a commercial, news or a skit
 *        (TUNE_LAND_* weights); the schedule carries on from there
 *
 * @return Path to the recording, or NULL if there is no music
 */
const char* scheduler_get_tune_in_track(radio_scheduler_t *scheduler);

#endif // SCHEDULER_H

