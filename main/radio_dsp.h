/**
 * @file radio_dsp.h
 * @brief "1940s broadcast receiver" signal chain
 *
 * Portable C (no ESP-IDF dependencies) so it can also be compiled on a PC
 * by tools/preview to audition the sound before flashing.
 *
 * Chain per sample:
 *   program -> AGC (station limiter) -> detuning (muffled, distorted)
 *           -> x signal strength (warm-up, fading, tuning)
 *           + static bed (hiss + crackle, rises when signal is weak)
 *           + heterodyne whistle while slightly off a station
 *           -> tube saturation -> band-pass + cabinet resonance
 *           + mains hum -> warm-up envelope -> volume -> int16
 */

#ifndef RADIO_DSP_H
#define RADIO_DSP_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    float b0, b1, b2, a1, a2;
    float z1, z2;
} radio_biquad_t;

typedef struct {
    // Tone
    float highpass_hz;      // Low cut (small speaker / coupling caps)
    float lowpass_hz;       // High cut (AM bandwidth)
    float resonance_hz;     // Cabinet/speaker mid bump
    float resonance_db;
    float drive;            // Tube saturation drive (1.0 = subtle)
    float output_gain;      // Makeup gain before the final limiter

    // Leveling
    bool  agc_enabled;
    float agc_target;       // Target peak level (0..1)
    float agc_max_gain;     // Linear
    float agc_min_gain;     // Linear

    // Noise bed
    float hiss_level;       // RMS of hiss when signal is perfect
    float static_level;     // Extra hiss RMS when there is no signal
    float crackle_rate;     // Crackles per second
    float crackle_level;    // Peak amplitude of a typical crackle
    float hum_hz;           // 50 or 60
    float hum_level;        // 0 disables

    // Propagation
    float fade_depth;       // 0 = steady signal, 0.3 = noticeable dips
    float fade_min_s;       // Min seconds between fade changes
    float fade_max_s;

    // Power-on
    float warmup_heat_s;    // Tubes heating (hum/static come up)
    float warmup_lock_s;    // Station fades in once program audio arrives

    // Tuning
    float whistle_level;    // Heterodyne whistle peak, just off a station
    float whistle_max_hz;   // Whistle pitch at the edge of a station
} radio_dsp_config_t;

typedef struct {
    radio_dsp_config_t cfg;
    float sr;
    uint32_t rng;

    radio_biquad_t hp, lp1, lp2, peak;
    float lp_current_hz;    // Cutoff currently loaded (swept during warm-up)

    float agc_env, agc_gain;
    float agc_att, agc_rel, gain_down, gain_up;     // Smoothing coefficients

    float fade_cur, fade_target, fade_coef;
    uint32_t fade_countdown;

    float crackle_env, crackle_decay, crackle_amp;
    uint32_t crackle_burst;     // Samples remaining with raised crackle rate

    float hum_c, hum_s;         // Hum oscillator (rotating phasor)
    float hum_rot_c, hum_rot_s;

    float heat;                 // 0..1, tubes warming
    float lock;                 // 0..1, station locked in
    float heat_step, lock_step;
    bool  program_present;

    float volume_target, volume, vol_coef;

    // Tuning: 0 = dead on a station, 1 = edge of its range, >1 = none
    float detune_target, detune, detune_coef;
    float muffle_z;                     // Program low-pass while detuned
    float whistle_c, whistle_s;         // Whistle oscillator (rotating phasor)
} radio_dsp_t;

/** Fill a config with the defaults from config.h */
void radio_dsp_default_config(radio_dsp_config_t *cfg);

/** Initialise; starts cold (warm-up runs on its own as samples are processed) */
void radio_dsp_init(radio_dsp_t *dsp, const radio_dsp_config_t *cfg, float sample_rate, uint32_t seed);

/** Change sample rate (recomputes filters, keeps state like warm-up/volume) */
void radio_dsp_set_sample_rate(radio_dsp_t *dsp, float sample_rate);

/** Volume 0..1 as knob position; an audio taper is applied internally */
void radio_dsp_set_volume(radio_dsp_t *dsp, float knob);

/**
 * How far off a station the dial is: 0 = dead on, 1 = the edge of the
 * station's range (barely audible), 1.5+ = between stations
 */
void radio_dsp_set_detune(radio_dsp_t *dsp, float detune);

/**
 * Process mono audio.
 * @param in  Program samples, or NULL for "no station" (static bed only)
 * @param out Output samples (may equal in)
 */
void radio_dsp_process(radio_dsp_t *dsp, const int16_t *in, int16_t *out, int n);

#endif // RADIO_DSP_H
