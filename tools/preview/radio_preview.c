/**
 * @file radio_preview.c
 * @brief Run an MP3 through the firmware's radio_dsp chain on a PC -> WAV
 *
 * Usage: radio_preview in.mp3 out.wav [--warmup SECONDS] [--volume 0..1]
 *                                     [--clean] [--no-noise] [--no-agc] [--tune-sweep]
 *
 * --warmup  seconds of "power on, still loading" before the program starts
 *           (default 3, like the SD card scan on the real radio)
 * --clean   bypass the DSP entirely, for A/B comparison
 * --tune-sweep  turn the tuning knob: start between stations, tune in slowly,
 *           hold, drift off, then tune back in
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"
#include "radio_dsp.h"

// Detune over time for --tune-sweep (0 = on the station, 2 = between stations)
static float sweep_detune(float t) {
    static const float pts[][2] = {
        { 0, 2.0f }, { 2, 2.0f }, { 7, 0.0f }, { 14, 0.0f }, { 17, 1.4f },
        { 19, 2.2f }, { 21, 2.2f }, { 22.5f, 0.3f }, { 23.5f, 0.0f },
    };
    int n = sizeof(pts) / sizeof(pts[0]);
    if (t >= pts[n - 1][0]) return pts[n - 1][1];
    for (int i = 1; i < n; i++) {
        if (t < pts[i][0]) {
            float f = (t - pts[i - 1][0]) / (pts[i][0] - pts[i - 1][0]);
            return pts[i - 1][1] + f * (pts[i][1] - pts[i - 1][1]);
        }
    }
    return 0.0f;
}

static void write_u32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void write_u16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

static void write_wav_header(FILE *f, int sr, uint32_t samples) {
    fwrite("RIFF", 1, 4, f); write_u32(f, 36 + samples * 2);
    fwrite("WAVEfmt ", 1, 8, f); write_u32(f, 16);
    write_u16(f, 1); write_u16(f, 1); write_u32(f, sr); write_u32(f, sr * 2);
    write_u16(f, 2); write_u16(f, 16);
    fwrite("data", 1, 4, f); write_u32(f, samples * 2);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s in.mp3 out.wav [--warmup S] [--volume V] [--clean] [--no-noise] [--no-agc]\n", argv[0]);
        return 1;
    }
    float warmup_s = 3.0f, volume = 0.85f;
    int clean = 0, tune_sweep = 0;
    radio_dsp_config_t cfg;
    radio_dsp_default_config(&cfg);

    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--warmup") && i + 1 < argc) warmup_s = atof(argv[++i]);
        else if (!strcmp(argv[i], "--volume") && i + 1 < argc) volume = atof(argv[++i]);
        else if (!strcmp(argv[i], "--clean")) clean = 1;
        else if (!strcmp(argv[i], "--no-agc")) cfg.agc_enabled = false;
        else if (!strcmp(argv[i], "--tune-sweep")) tune_sweep = 1;
        else if (!strcmp(argv[i], "--no-noise")) {
            cfg.hiss_level = cfg.static_level = cfg.crackle_rate = cfg.hum_level = 0.0f;
        }
    }

    FILE *fin = fopen(argv[1], "rb");
    if (!fin) { perror(argv[1]); return 1; }
    fseek(fin, 0, SEEK_END);
    long size = ftell(fin);
    fseek(fin, 0, SEEK_SET);
    uint8_t *mp3 = malloc(size);
    if (fread(mp3, 1, size, fin) != (size_t)size) { perror("read"); return 1; }
    fclose(fin);

    FILE *fout = fopen(argv[2], "wb");
    if (!fout) { perror(argv[2]); return 1; }
    write_wav_header(fout, 44100, 0);   // patched at the end

    mp3dec_t dec;
    mp3dec_init(&dec);
    radio_dsp_t dsp;
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    int16_t mono[MINIMP3_MAX_SAMPLES_PER_FRAME];
    long pos = 0;
    uint32_t total = 0;
    int sr = 0, peak = 0;

    while (pos < size) {
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&dec, mp3 + pos, size - pos, pcm, &info);
        if (info.frame_bytes == 0) break;
        pos += info.frame_bytes;
        if (samples == 0) continue;

        if (!sr) {
            // First frame: now we know the rate; play the warm-up into it
            sr = info.hz;
            radio_dsp_init(&dsp, &cfg, (float)sr, 12345);
            radio_dsp_set_volume(&dsp, volume);
            int warm = (int)(warmup_s * sr);
            int16_t blk[256];
            while (!clean && warm > 0) {
                int n = warm < 256 ? warm : 256;
                radio_dsp_process(&dsp, NULL, blk, n);
                fwrite(blk, 2, n, fout);
                total += n; warm -= n;
            }
        }

        for (int i = 0; i < samples; i++) {
            mono[i] = info.channels == 2 ? (int16_t)(((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2) : pcm[i];
        }
        if (tune_sweep) {
            radio_dsp_set_detune(&dsp, sweep_detune((float)total / sr - warmup_s));
        }
        if (!clean) radio_dsp_process(&dsp, mono, mono, samples);
        for (int i = 0; i < samples; i++) {
            if (abs(mono[i]) > peak) peak = abs(mono[i]);
        }
        fwrite(mono, 2, samples, fout);
        total += samples;
    }

    if (!sr) { fprintf(stderr, "no MP3 frames found\n"); return 1; }
    fseek(fout, 0, SEEK_SET);
    write_wav_header(fout, sr, total);
    fclose(fout);
    free(mp3);
    printf("%s: %.1f s at %d Hz, peak %d\n", argv[2], (float)total / sr, sr, peak);
    return 0;
}
