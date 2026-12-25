/**
 * @file tuner.c
 * @brief The tuning dial
 */

#include "tuner.h"
#include "config.h"
#include "audio_player.h"
#include <math.h>
#include "esp_log.h"

static const char *TAG = "TUNER";

#define TUNE_IN_DETUNE      1.0f    // Inside a station's range: tune in
#define STATIC_DETUNE       2.0f    // Far from everything: static, no whistle
#define TUNE_OUT_DETUNE     1.25f   // Outside it (with a margin, so it doesn't flicker)

// Mutable: at power-on the nearest spot moves to wherever the knob is
static float stations[] = TUNING_STATIONS;
#define STATION_COUNT (int)(sizeof(stations) / sizeof(stations[0]))

static void (*tune_in_cb)(void) = NULL;
static void (*tune_out_cb)(void) = NULL;
static volatile float position = 0.5f;
static volatile float detune = 0.0f;
static volatile bool on_station = true;     // And stays so if the knob is missing or broken
static bool changed = false;
static volatile bool static_held = false;

void tuner_init(void (*on_tune_in)(void), void (*on_tune_out)(void)) {
    tune_in_cb = on_tune_in;
    tune_out_cb = on_tune_out;
}

void tuner_set_position(float pos) {
    if (!TUNING_KNOB_ENABLED) {
        return;
    }
    // Distance to the nearest station, in units of its range
    float nearest = 10.0f;
    int nearest_i = 0;
    for (int i = 0; i < STATION_COUNT; i++) {
        float d = fabsf(pos - stations[i]);
        if (d < nearest) {
            nearest = d;
            nearest_i = i;
        }
    }
    // Power-on: the set comes on to the station it was left on, so whatever
    // the knob points at is a station (the nearest spot moves there)
    static bool first = true;
    if (first) {
        first = false;
        stations[nearest_i] = pos;
        nearest = 0.0f;
        ESP_LOGI(TAG, "Station %d set to %d%% of the dial, where the knob was left",
                 nearest_i + 1, (int)(pos * 100));
    }
    position = pos;
    detune = fmaxf(nearest - TUNING_CLEAR, 0.0f) / (TUNING_CAPTURE - TUNING_CLEAR);
    audio_player_set_detune(static_held ? STATIC_DETUNE : detune);
    changed = true;
}

void tuner_tick(void) {
    if (!TUNING_KNOB_ENABLED || !changed) {
        return;
    }
    changed = false;
    if (!on_station && detune < TUNE_IN_DETUNE) {
        on_station = true;
        ESP_LOGI(TAG, "Tuned in at %d%% of the dial", (int)(position * 100));
        if (tune_in_cb) {
            tune_in_cb();
        }
    } else if (on_station && detune > TUNE_OUT_DETUNE) {
        on_station = false;
        ESP_LOGI(TAG, "Between stations");
        if (tune_out_cb) {
            tune_out_cb();
        }
    }
}

void tuner_hold_static(bool hold) {
    static_held = hold;
    audio_player_set_detune(hold ? STATIC_DETUNE : detune);
}

bool tuner_on_station(void) {
    return on_station;
}

float tuner_get_position(void) {
    return TUNING_KNOB_ENABLED ? position : -1.0f;
}
