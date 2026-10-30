/**
 * @file radio_dsp.c
 * @brief "1940s broadcast receiver" signal chain implementation
 *
 * Models a 1940s AM tube table radio:
 *   - AGC like a station's program limiter (evens out music vs commercials)
 *   - Narrow AM audio bandwidth and a small wooden cabinet resonance
 *   - Gentle asymmetric tube saturation (even harmonics = warmth)
 *   - Hiss and crackle that rise when the signal weakens (receiver AGC)
 *   - Power-supply hum (rectifier ripple, mostly at 2x mains)
 *   - Slow propagation fading
 *   - Power-on warm-up: hum, then static, then the station fades in
 *   - Tuning: off a station the program thins out and distorts, static
 *     rises, and a heterodyne whistle sweeps down to silence on the station
 */

#include "radio_dsp.h"
#include "config.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static inline uint32_t rng_next(radio_dsp_t *d) {
    uint32_t x = d->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    d->rng = x;
    return x;
}

// Uniform in [-1, 1)
static inline float rng_bipolar(radio_dsp_t *d) {
    return (float)(int32_t)rng_next(d) * (1.0f / 2147483648.0f);
}

// Uniform in [0, 1)
static inline float rng_unit(radio_dsp_t *d) {
    return (float)(rng_next(d) >> 8) * (1.0f / 16777216.0f);
}

// One-pole smoothing coefficient for a time constant in seconds
static float tc_coef(float seconds, float sr) {
    if (seconds <= 0.0f) {
        return 1.0f;
    }
    return 1.0f - expf(-1.0f / (seconds * sr));
}

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

typedef enum { BQ_LOWPASS, BQ_HIGHPASS, BQ_PEAK } biquad_type_t;

// RBJ cookbook biquad; keeps filter state so cutoff can be swept smoothly
static void biquad_design(radio_biquad_t *f, biquad_type_t type, float sr,
                          float hz, float q, float gain_db) {
    hz = clampf(hz, 10.0f, sr * 0.45f);
    float w0 = 2.0f * (float)M_PI * hz / sr;
    float cw = cosf(w0);
    float alpha = sinf(w0) / (2.0f * q);
    float b0, b1, b2, a0, a1, a2;

    switch (type) {
    case BQ_LOWPASS:
        b0 = (1.0f - cw) * 0.5f; b1 = 1.0f - cw; b2 = b0;
        a0 = 1.0f + alpha; a1 = -2.0f * cw; a2 = 1.0f - alpha;
        break;
    case BQ_HIGHPASS:
        b0 = (1.0f + cw) * 0.5f; b1 = -(1.0f + cw); b2 = b0;
        a0 = 1.0f + alpha; a1 = -2.0f * cw; a2 = 1.0f - alpha;
        break;
    default: {
        float A = powf(10.0f, gain_db / 40.0f);
        b0 = 1.0f + alpha * A; b1 = -2.0f * cw; b2 = 1.0f - alpha * A;
        a0 = 1.0f + alpha / A; a1 = -2.0f * cw; a2 = 1.0f - alpha / A;
        break;
    }
    }

    f->b0 = b0 / a0; f->b1 = b1 / a0; f->b2 = b2 / a0;
    f->a1 = a1 / a0; f->a2 = a2 / a0;
}

static inline float biquad_run(radio_biquad_t *f, float x) {
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

// Asymmetric soft clip: the x^2 term adds even harmonics like a single-ended
// tube stage; the DC it creates is removed by the following high-pass.
static inline float tube_saturate(float x, float drive) {
    float d = x * drive;
    d += 0.12f * d * d;
    d = clampf(d, -1.0f, 1.0f);
    return (d - d * d * d * (1.0f / 3.0f)) / drive;
}

// Smooth limiter (rational tanh approximation), transparent at normal levels
static inline float soft_limit(float x) {
    x = clampf(x, -3.0f, 3.0f);
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// ---------------------------------------------------------------------------
// Coefficients
// ---------------------------------------------------------------------------

static void design_lowpass(radio_dsp_t *d, float hz) {
    // 4th-order Butterworth as two biquads
    biquad_design(&d->lp1, BQ_LOWPASS, d->sr, hz, 0.5412f, 0.0f);
    biquad_design(&d->lp2, BQ_LOWPASS, d->sr, hz, 1.3066f, 0.0f);
    d->lp_current_hz = hz;
}

// Low-pass opens up as the tubes warm (dull and muffled when cold)
static float warm_lowpass_hz(const radio_dsp_t *d) {
    return d->cfg.lowpass_hz * (0.25f + 0.75f * d->heat);
}

void radio_dsp_set_sample_rate(radio_dsp_t *d, float sr) {
    d->sr = sr;
    const radio_dsp_config_t *c = &d->cfg;

    biquad_design(&d->hp, BQ_HIGHPASS, sr, c->highpass_hz, 0.7071f, 0.0f);
    biquad_design(&d->peak, BQ_PEAK, sr, c->resonance_hz, 1.0f, c->resonance_db);
    design_lowpass(d, warm_lowpass_hz(d));

    d->agc_att    = tc_coef(0.005f, sr);
    d->agc_rel    = tc_coef(0.400f, sr);
    d->gain_down  = tc_coef(0.050f, sr);
    d->gain_up    = tc_coef(3.000f, sr);
    d->fade_coef  = tc_coef(2.500f, sr);
    d->vol_coef   = tc_coef(0.030f, sr);
    d->detune_coef = tc_coef(0.040f, sr);
    d->heat_step  = c->warmup_heat_s > 0.0f ? 1.0f / (c->warmup_heat_s * sr) : 1.0f;
    d->lock_step  = c->warmup_lock_s > 0.0f ? 1.0f / (c->warmup_lock_s * sr) : 1.0f;

    float w = 2.0f * (float)M_PI * c->hum_hz / sr;
    d->hum_rot_c = cosf(w);
    d->hum_rot_s = sinf(w);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void radio_dsp_default_config(radio_dsp_config_t *c) {
    c->highpass_hz   = RADIO_HIGHPASS_HZ;
    c->lowpass_hz    = RADIO_LOWPASS_HZ;
    c->resonance_hz  = RADIO_RESONANCE_HZ;
    c->resonance_db  = RADIO_RESONANCE_DB;
    c->drive         = RADIO_TUBE_DRIVE;
    c->output_gain   = RADIO_OUTPUT_GAIN;

    c->agc_enabled   = RADIO_AGC_ENABLED;
    c->agc_target    = RADIO_AGC_TARGET;
    c->agc_max_gain  = RADIO_AGC_MAX_GAIN;
    c->agc_min_gain  = RADIO_AGC_MIN_GAIN;

    c->hiss_level    = RADIO_HISS_LEVEL;
    c->static_level  = RADIO_STATIC_LEVEL;
    c->crackle_rate  = RADIO_CRACKLE_RATE;
    c->crackle_level = RADIO_CRACKLE_LEVEL;
    c->hum_hz        = RADIO_HUM_HZ;
    c->hum_level     = RADIO_HUM_LEVEL;

    c->fade_depth    = RADIO_FADE_DEPTH;
    c->fade_min_s    = RADIO_FADE_MIN_S;
    c->fade_max_s    = RADIO_FADE_MAX_S;

    c->warmup_heat_s = RADIO_WARMUP_HEAT_S;
    c->warmup_lock_s = RADIO_WARMUP_LOCK_S;

    c->whistle_level  = RADIO_WHISTLE_LEVEL;
    c->whistle_max_hz = RADIO_WHISTLE_MAX_HZ;
}

void radio_dsp_init(radio_dsp_t *d, const radio_dsp_config_t *cfg, float sr, uint32_t seed) {
    memset(d, 0, sizeof(*d));
    d->cfg = *cfg;
    d->rng = seed ? seed : 0x1940u;

    d->agc_gain = 1.0f;
    d->fade_cur = 1.0f;
    d->fade_target = 1.0f;
    d->hum_c = 1.0f;
    d->hum_s = 0.0f;
    d->volume_target = 0.0f;
    d->volume = 0.0f;
    d->whistle_c = 1.0f;

    radio_dsp_set_sample_rate(d, sr);
}

void radio_dsp_set_volume(radio_dsp_t *d, float knob) {
    knob = clampf(knob, 0.0f, 1.0f);
    // Audio taper for a linear pot; bottom of travel is off
    d->volume_target = knob < 0.02f ? 0.0f : knob * knob;
}

void radio_dsp_set_detune(radio_dsp_t *d, float detune) {
    d->detune_target = clampf(detune, 0.0f, 3.0f);
}

void radio_dsp_process(radio_dsp_t *d, const int16_t *in, int16_t *out, int n) {
    const radio_dsp_config_t *c = &d->cfg;

    // Tuning, per block: the knob moves slowly next to the audio
    d->detune += (1.0f - powf(1.0f - d->detune_coef, (float)n)) * (d->detune_target - d->detune);
    float dt = d->detune;
    // Station strength falls off across its range; nothing past the edge
    float tuned = clampf(1.0f - dt * dt, 0.0f, 1.0f);
    // On the skirt of the IF filter the program loses its highs and distorts
    float muffle_hz = c->lowpass_hz * (1.0f - 0.8f * clampf(dt, 0.0f, 1.0f));
    float muffle_coef = 1.0f - expf(-2.0f * (float)M_PI * muffle_hz / d->sr);
    float detune_drive = 1.0f + 5.0f * clampf(dt, 0.0f, 1.0f);
    // Heterodyne whistle: the beat against the station's carrier, zero on
    // the station, rising in pitch as you move off, gone between stations
    float whistle_amp = c->whistle_level * clampf(dt * 4.0f, 0.0f, 1.0f) * clampf(1.6f - dt, 0.0f, 1.0f);
    float whistle_w = 2.0f * (float)M_PI * c->whistle_max_hz * clampf(dt, 0.0f, 1.5f) / d->sr;
    float whistle_rc = cosf(whistle_w), whistle_rs = sinf(whistle_w);

    if (in) {
        d->program_present = true;
    }

    // Sweep the low-pass while warming up (once per block is plenty)
    if (d->heat < 1.0f) {
        float hz = warm_lowpass_hz(d);
        if (fabsf(hz - d->lp_current_hz) > d->lp_current_hz * 0.01f) {
            design_lowpass(d, hz);
        }
    }

    const float crackle_p = c->crackle_rate / d->sr;

    for (int i = 0; i < n; i++) {
        // --- Power-on state --------------------------------------------------
        if (d->heat < 1.0f) {
            d->heat += d->heat_step;
            if (d->heat > 1.0f) d->heat = 1.0f;
        }
        // The station only "locks in" once there is program audio and the
        // set is warm. It never unlocks: silence between tracks is dead air
        // on a live carrier, not lost signal.
        if (d->program_present && d->heat > 0.7f && d->lock < 1.0f) {
            d->lock += d->lock_step;
            if (d->lock > 1.0f) d->lock = 1.0f;
        }
        float heat_gain = d->heat * d->heat;

        // --- Propagation fading ---------------------------------------------
        if (c->fade_depth > 0.0f) {
            if (d->fade_countdown == 0) {
                float u = rng_unit(d);
                d->fade_target = 1.0f - c->fade_depth * u * u;   // deep dips are rare
                float secs = c->fade_min_s + (c->fade_max_s - c->fade_min_s) * rng_unit(d);
                d->fade_countdown = (uint32_t)(secs * d->sr);
            } else {
                d->fade_countdown--;
            }
            d->fade_cur += d->fade_coef * (d->fade_target - d->fade_cur);
        }
        float signal = d->lock * d->fade_cur * tuned;
        float weak = 1.0f - signal;

        // --- Program + AGC ---------------------------------------------------
        float x = in ? (float)in[i] * (1.0f / 32768.0f) : 0.0f;
        if (c->agc_enabled) {
            float a = fabsf(x);
            d->agc_env += (a > d->agc_env ? d->agc_att : d->agc_rel) * (a - d->agc_env);
            // Gate: hold gain during silence so dead air isn't pumped up
            if (d->agc_env > 0.003f) {
                float want = clampf(c->agc_target / d->agc_env, c->agc_min_gain, c->agc_max_gain);
                d->agc_gain += (want < d->agc_gain ? d->gain_down : d->gain_up) * (want - d->agc_gain);
            }
            x *= d->agc_gain;
        }
        if (dt > 0.02f) {
            d->muffle_z += muffle_coef * (x - d->muffle_z);
            x = tube_saturate(d->muffle_z, detune_drive);
        } else {
            d->muffle_z = x;
        }
        x *= signal;

        // --- Noise bed (arrives with the RF, so it is filtered too) ----------
        float hiss = rng_bipolar(d) * 1.732f * (c->hiss_level + c->static_level * weak);

        float p = crackle_p * (0.5f + 2.0f * weak) * (d->crackle_burst ? 8.0f : 1.0f);
        if (d->crackle_burst) d->crackle_burst--;
        if (rng_unit(d) < p) {
            float u = rng_unit(d);
            d->crackle_amp = c->crackle_level * (0.2f + 1.8f * u * u * u) * (rng_next(d) & 1 ? 1.0f : -1.0f);
            d->crackle_env = 1.0f;
            float tau = 0.0003f + 0.002f * rng_unit(d);
            d->crackle_decay = expf(-1.0f / (tau * d->sr));
            if (rng_unit(d) < 0.2f) {
                d->crackle_burst = (uint32_t)(0.15f * d->sr);    // sputter
            }
        }
        float crackle = 0.0f;
        if (d->crackle_env > 0.001f) {
            crackle = d->crackle_amp * d->crackle_env * (0.5f + 0.5f * rng_bipolar(d));
            d->crackle_env *= d->crackle_decay;
        }

        float whistle = 0.0f;
        if (whistle_amp > 0.0001f) {
            float wc = d->whistle_c * whistle_rc - d->whistle_s * whistle_rs;
            float ws = d->whistle_c * whistle_rs + d->whistle_s * whistle_rc;
            float norm = 1.5f - 0.5f * (wc * wc + ws * ws);
            d->whistle_c = wc * norm;
            d->whistle_s = ws * norm;
            whistle = whistle_amp * d->whistle_s;
        }

        float y = x + (hiss + crackle + whistle) * heat_gain;

        // --- Receiver: tube stage, then speaker/cabinet ---------------------
        y = tube_saturate(y, c->drive);
        y = biquad_run(&d->hp, y);
        y = biquad_run(&d->peak, y);
        y = biquad_run(&d->lp1, y);
        y = biquad_run(&d->lp2, y);

        // --- Volume ----------------------------------------------------------
        d->volume += d->vol_coef * (d->volume_target - d->volume);
        y *= c->output_gain * d->volume * heat_gain;

        // --- Hum: power supply ripple, independent of the volume knob -------
        if (c->hum_level > 0.0f) {
            float hc = d->hum_c * d->hum_rot_c - d->hum_s * d->hum_rot_s;
            float hs = d->hum_c * d->hum_rot_s + d->hum_s * d->hum_rot_c;
            float norm = 1.5f - 0.5f * (hc * hc + hs * hs);   // keep the oscillator on the unit circle
            d->hum_c = hc * norm;
            d->hum_s = hs * norm;
            float c1 = d->hum_c;
            float c2 = 2.0f * c1 * c1 - 1.0f;                  // cos(2wt)
            float c3 = c1 * (4.0f * c1 * c1 - 3.0f);           // cos(3wt)
            // Rippled full-wave rectifier: mostly 2x mains with some fundamental
            y += c->hum_level * d->heat * (0.35f * c1 + c2 + 0.25f * c3);
        }

        y = soft_limit(y);
        int32_t s = (int32_t)(y * 32767.0f);
        out[i] = (int16_t)(s > 32767 ? 32767 : (s < -32768 ? -32768 : s));
    }
}
