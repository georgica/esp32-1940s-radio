/**
 * @file config.h
 * @brief Configuration for 40s Radio
 */

#ifndef CONFIG_H
#define CONFIG_H

// WiFi: the radio's own hotspot (always on). A home network can be added
// from the web page; the radio is then also at http://40sradio.local
// Private overrides (e.g. your own WIFI_PASSWORD) go in main/config_local.h,
// which git ignores
#if __has_include("config_local.h")
#include "config_local.h"
#endif

#ifndef WIFI_SSID
#define WIFI_SSID           "40sRadio"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD       "radio1940"         // Change it: see config_local.h above
#endif
#define WIFI_CHANNEL        1
#define WIFI_MAX_CONN       4
#define WIFI_HOSTNAME       "40sradio"

// OTA: a new firmware must run this long (with WiFi up) before it's kept;
// rebooting or crashing sooner rolls back to the previous firmware
#define OTA_CONFIRM_DELAY_MS 30000
// Each 4 KB of firmware written freezes the CPU (audio included) for up to
// ~130 ms; the buffered audio plays on. Before each write, an update waits
// (up to OTA_AUDIO_WAIT_MAX_MS) until this much audio is buffered.
#define OTA_AUDIO_READY_MS    170
#define OTA_AUDIO_WAIT_MAX_MS 300

// I2S Configuration (MAX98357A)
#define I2S_NUM             I2S_NUM_0
#define I2S_BCLK_PIN        12
#define I2S_LRCK_PIN        11
#define I2S_DOUT_PIN        10
#define I2S_SAMPLE_RATE     44100
#define I2S_BITS_PER_SAMPLE 16

// SD Card Configuration (SPI)
#define SD_MISO_PIN         16
#define SD_MOSI_PIN         15
#define SD_CLK_PIN          13
#define SD_CS_PIN           5
#define SD_MOUNT_POINT      "/sdcard"

// Folder Paths
#define MUSIC_FOLDER        "/sdcard/Music"
#define COMMERCIALS_FOLDER  "/sdcard/Commercials"
#define SKITS_FOLDER        "/sdcard/Skits"
#define NEWS_FOLDER         "/sdcard/News"
#define CHRISTMAS_FOLDER    "/sdcard/Christmas"     // Songs for the holiday modes
#define HALLOWEEN_FOLDER    "/sdcard/Halloween"

// Playlist Configuration
#define MAX_PLAYLIST_SIZE   500
#define MAX_FILENAME_LEN    256

// Radio Scheduler Configuration
#define COMMERCIAL_MIN      4
#define COMMERCIAL_MAX      5
#define SKIT_MIN            10
#define SKIT_MAX            12
#define NEWS_MIN            9
#define NEWS_MAX            11

// Audio Buffer Configuration
#define AUDIO_BUFFER_SIZE   (128 * 1024) // MP3 read-ahead in PSRAM: 5+ s, rides out a busy SD card
#define AUDIO_READ_CHUNK    4096         // The reader tops it up this much at a time
#define I2S_DMA_BUF_COUNT   24           // ~280 ms: rides out SD reads and flash writes
#define I2S_DMA_BUF_LEN     512
#define TRACK_GAP_MS        600          // Dead air between items (static bed keeps playing)

// Volume Knob (10k linear pot: CCW=GND, wiper=GPIO1, CW=3.3V)
#define VOLUME_KNOB_ENABLED 1
#define VOLUME_KNOB_GPIO    1
#define VOLUME_KNOB_INVERT  1            // Set to 1 if clockwise turns it down
#define VOLUME_KNOB_RAW_MIN 0            // ADC reading at fully off (see "raw" in the log)
#define VOLUME_KNOB_RAW_MAX 4095         // ADC reading at fully on
#define DEFAULT_VOLUME_KNOB 0.75f        // Used when the knob is disabled (0..1)

// Tuning Knob (10k linear pot: one end GND, wiper=GPIO2, other end 3.3V)
// Turning it sweeps through static and whistles; settling on a station spot
// lands part-way into a random song, commercial, news bulletin or skit
#define TUNING_KNOB_ENABLED 1
#define TUNING_KNOB_GPIO    2
#define TUNING_KNOB_INVERT  0            // Set to 1 if clockwise tunes down the dial
#define TUNING_KNOB_RAW_MIN 0
#define TUNING_KNOB_RAW_MAX 4095
// Station spots along the knob's travel (0..1), and how far either side of
// each one the station can be heard
#define TUNING_STATIONS     { 0.07f, 0.20f, 0.33f, 0.47f, 0.61f, 0.75f, 0.89f }
#define TUNING_CAPTURE      0.035f
// Clear spot at the centre of each station: no whistle or muffling, so the
// knob's small reading drift doesn't make the whistle wander
#define TUNING_CLEAR        0.012f
// What tuning in lands on (weights, need not add up to 100)
#define TUNE_LAND_MUSIC       60
#define TUNE_LAND_COMMERCIAL  20
#define TUNE_LAND_NEWS        12
#define TUNE_LAND_SKIT        8
// Static while the station changes over to another mode's songs
#define MODE_CHANGE_STATIC_MS 900

// ---------------------------------------------------------------------------
// 1940s Radio Sound (see docs/sound.md; audition with tools/preview)
// ---------------------------------------------------------------------------

// Tone: AM broadcast band-limit + small wooden cabinet
#define RADIO_HIGHPASS_HZ   140.0f       // Small speaker has no deep bass
#define RADIO_LOWPASS_HZ    4500.0f      // AM receivers rolled off around 4-5 kHz
#define RADIO_RESONANCE_HZ  1000.0f      // Cabinet/speaker "honk"
#define RADIO_RESONANCE_DB  3.0f
#define RADIO_TUBE_DRIVE    1.6f         // Tube warmth; 1.0 subtle, 2.5 gritty
#define RADIO_OUTPUT_GAIN   2.4f

// Leveling (station limiter) - evens out music, commercials, news, skits
#define RADIO_AGC_ENABLED   1
#define RADIO_AGC_TARGET    0.35f
#define RADIO_AGC_MAX_GAIN  4.0f         // +12 dB for quiet recordings
#define RADIO_AGC_MIN_GAIN  0.5f         // -6 dB for hot recordings

// Noise bed
#define RADIO_HISS_LEVEL    0.0018f      // Constant background hiss
#define RADIO_STATIC_LEVEL  0.12f        // Static with no station (boot, signal dips)
#define RADIO_CRACKLE_RATE  0.5f         // Crackles per second on a good signal
#define RADIO_CRACKLE_LEVEL 0.12f
#define RADIO_HUM_HZ        60.0f        // 60 = US-built set, 50 = European set
#define RADIO_HUM_LEVEL     0.0015f      // 0 disables

// Propagation fading (slow signal dips)
#define RADIO_FADE_DEPTH    0.10f        // 0 = rock steady
#define RADIO_FADE_MIN_S    10.0f
#define RADIO_FADE_MAX_S    45.0f

// Power-on warm-up
#define RADIO_WARMUP_HEAT_S 4.0f         // Tubes heating: hum, then static rises
#define RADIO_WARMUP_LOCK_S 3.0f         // Station fades in over the static

// Tuning sounds
#define RADIO_WHISTLE_LEVEL  0.05f       // Heterodyne whistle just off a station; 0 disables
#define RADIO_WHISTLE_MAX_HZ 3000.0f     // Its pitch at the edge of a station

#endif // CONFIG_H

