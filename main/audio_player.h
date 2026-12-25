/**
 * @file audio_player.h
 * @brief Always-on radio audio engine: MP3 decoding -> radio_dsp -> I2S
 *
 * The engine owns I2S for the whole session. When nothing is playing it
 * keeps outputting the receiver's static bed, so boot, track gaps and a
 * missing SD card all sound like a real set rather than digital silence.
 */

#ifndef AUDIO_PLAYER_H
#define AUDIO_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/**
 * @brief Start the audio engine. The set begins warming up immediately.
 *
 * @return ESP_OK on success
 */
esp_err_t audio_player_init(void);

/**
 * @brief Queue an MP3 file to play (replaces the current one)
 *
 * @param filepath Path to MP3 file on SD card
 * @return ESP_OK on success
 */
esp_err_t audio_player_play(const char *filepath);

/**
 * @brief Queue an MP3 file starting part-way in (for "tuning in" mid-song)
 *
 * @param filepath Path to MP3 file on SD card
 * @param position Fraction of the file to skip, 0..1
 * @return ESP_OK on success
 */
esp_err_t audio_player_play_from(const char *filepath, float position);

/**
 * @brief Stop playback (the static bed keeps playing)
 *
 * @return ESP_OK on success
 */
esp_err_t audio_player_stop(void);

/**
 * @brief Set volume from knob position
 *
 * @param knob 0..1 (an audio taper is applied)
 */
void audio_player_set_volume(float knob);

/**
 * @brief How far the dial is off a station (see radio_dsp_set_detune)
 */
void audio_player_set_detune(float detune);

/**
 * @brief Current volume knob position, 0..1
 */
float audio_player_get_volume(void);

/**
 * @brief Path of the file on the air, or "" between items
 */
void audio_player_get_current(char *buf, size_t len);

/**
 * @brief Audio waiting in the output buffer, in ms
 */
uint32_t audio_player_buffer_ms(void);

/**
 * @brief Total silence that went out because the engine fell behind, in ms
 *        since boot (each increase is an audible gap)
 */
uint32_t audio_player_get_gap_ms(void);

/**
 * @brief Hold off SD card reads (true) or let them resume (false)
 *
 * Call around every flash write. An SD read overlapping a flash write can
 * jam (the radio then froze until the watchdog restarted it). The audio
 * keeps playing from the read-ahead meanwhile.
 */
void audio_player_hold_sd_reads(bool hold);

/**
 * @brief Static filled in mid-track because the SD card couldn't keep up, in
 *        ms since boot (heard as a brief fade into static)
 */
uint32_t audio_player_get_dry_ms(void);

/**
 * @brief CPU time decoding and shaping the program takes, as a percentage of
 *        the time it plays for (100 = can't keep up)
 */
uint32_t audio_player_get_load(void);

/**
 * @brief Files that failed to open in a row (reset by a good open or a stop)
 *
 * Every open fails once the SD card is pulled out.
 */
uint32_t audio_player_get_open_failures(void);

/**
 * @brief Callback when track finishes (called from the audio task)
 *
 * @param callback Function to call when track ends
 */
void audio_player_set_end_callback(void (*callback)(void));

#endif // AUDIO_PLAYER_H
