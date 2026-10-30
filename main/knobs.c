/**
 * @file knobs.c
 * @brief Volume and tuning potentiometers on ADC1
 */

#include "knobs.h"
#include "config.h"
#include "audio_player.h"
#include "tuner.h"
#include <math.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"

static const char *TAG = "KNOBS";

#define KNOB_POLL_MS        30
#define KNOB_OVERSAMPLE     8
#define KNOB_HYSTERESIS     0.004f      // Ignore ADC jitter smaller than this

typedef struct {
    const char *name;
    int gpio;
    adc_channel_t channel;
    int raw_min, raw_max;
    bool invert;
    int last_raw;
    float smoothed, applied;
} knob_t;

static adc_oneshot_unit_handle_t adc_handle = NULL;

static knob_t volume = {
    .name = "Volume", .gpio = VOLUME_KNOB_GPIO,
    .raw_min = VOLUME_KNOB_RAW_MIN, .raw_max = VOLUME_KNOB_RAW_MAX, .invert = VOLUME_KNOB_INVERT,
};
static knob_t tuning = {
    .name = "Tuning", .gpio = TUNING_KNOB_GPIO,
    .raw_min = TUNING_KNOB_RAW_MIN, .raw_max = TUNING_KNOB_RAW_MAX, .invert = TUNING_KNOB_INVERT,
};

static float read_position(knob_t *k) {
    int sum = 0;
    for (int i = 0; i < KNOB_OVERSAMPLE; i++) {
        int raw = 0;
        if (adc_oneshot_read(adc_handle, k->channel, &raw) == ESP_OK) {
            sum += raw;
        }
    }
    k->last_raw = sum / KNOB_OVERSAMPLE;
    float pos = (float)(k->last_raw - k->raw_min) / (float)(k->raw_max - k->raw_min);
    if (pos < 0.0f) pos = 0.0f;
    if (pos > 1.0f) pos = 1.0f;
    if (k->invert) {
        pos = 1.0f - pos;
    }
    // Make sure the ends of travel reach fully off / fully on
    if (pos < 0.01f) pos = 0.0f;
    if (pos > 0.98f) pos = 1.0f;
    return pos;
}

// Smooth the reading; returns true when the knob has moved
static bool update(knob_t *k) {
    k->smoothed += 0.4f * (read_position(k) - k->smoothed);
    if (fabsf(k->smoothed - k->applied) > KNOB_HYSTERESIS ||
        (k->smoothed == 0.0f && k->applied != 0.0f)) {
        k->applied = k->smoothed;
        return true;
    }
    return false;
}

static void knob_task(void *arg) {
    int logged_volume = -100;
    for (;;) {
        if (VOLUME_KNOB_ENABLED && update(&volume)) {
            audio_player_set_volume(volume.applied);
            int pct = (int)(volume.applied * 100);
            if (abs(pct - logged_volume) >= 5) {
                logged_volume = pct;
                ESP_LOGI(TAG, "Volume %d%% (raw %d)", pct, volume.last_raw);
            }
        }
        if (TUNING_KNOB_ENABLED && update(&tuning)) {
            tuner_set_position(tuning.applied);
        }
        tuner_tick(KNOB_POLL_MS);
        vTaskDelay(pdMS_TO_TICKS(KNOB_POLL_MS));
    }
}

static esp_err_t add_knob(knob_t *k) {
    adc_unit_t unit;
    esp_err_t ret = adc_oneshot_io_to_channel(k->gpio, &unit, &k->channel);
    if (ret != ESP_OK || unit != ADC_UNIT_1) {
        ESP_LOGE(TAG, "%s knob: GPIO%d is not an ADC1 pin", k->name, k->gpio);
        return ESP_ERR_INVALID_ARG;
    }
    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,       // Full 0-3.3V pot range
        .bitwidth = ADC_BITWIDTH_12,
    };
    ret = adc_oneshot_config_channel(adc_handle, k->channel, &chan_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "%s knob: ADC channel config failed: %s", k->name, esp_err_to_name(ret));
        return ret;
    }
    k->smoothed = k->applied = read_position(k);
    ESP_LOGI(TAG, "%s knob on GPIO%d at %d%% (raw %d)", k->name, k->gpio,
             (int)(k->applied * 100), k->last_raw);
    return ESP_OK;
}

esp_err_t knobs_init(void) {
    // WiFi uses ADC2, so the knobs must be on ADC1 (GPIO1-10)
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = ADC_UNIT_1 };
    esp_err_t ret = adc_oneshot_new_unit(&unit_cfg, &adc_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ADC init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    if (VOLUME_KNOB_ENABLED && add_knob(&volume) == ESP_OK) {
        audio_player_set_volume(volume.applied);
    }
    if (TUNING_KNOB_ENABLED && add_knob(&tuning) == ESP_OK) {
        tuner_set_position(tuning.applied);
    }

    if (xTaskCreatePinnedToCore(knob_task, "knobs", 3072, NULL, 3, NULL, 0) != pdPASS) {
        return ESP_FAIL;
    }
    return ESP_OK;
}
