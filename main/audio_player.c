/**
 * @file audio_player.c
 * @brief Always-on radio audio engine: MP3 decoding -> radio_dsp -> I2S
 */

#include "audio_player.h"
#include "config.h"
#include "radio_dsp.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "driver/i2s_std.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"

static const char *TAG = "AUDIO_PLAYER";

#define BED_BLOCK_SAMPLES   256     // Block size while only static is playing
#define ENGINE_STACK_SIZE   24576   // minimp3 keeps ~16 KB of scratch on the stack
#define READER_STACK_SIZE   6144
#define DECODE_BUFFER_SIZE  (16 * 1024) // What minimp3 decodes from, fed from the read-ahead

typedef enum {
    CMD_PLAY,
    CMD_STOP,
} cmd_type_t;

typedef struct {
    cmd_type_t type;
    float start_pos;
    char path[MAX_FILENAME_LEN];
} audio_cmd_t;

typedef struct {
    QueueHandle_t queue;
    i2s_chan_handle_t tx_handle;
    uint32_t sample_rate;

    radio_dsp_t dsp;
    mp3dec_t mp3d;

    // The reader task owns reading: a slow SD card (busy with an upload, say)
    // stalls it, not the audio. file and the read-ahead are guarded by
    // file_lock; the engine only takes what's already in memory.
    FILE *file;
    SemaphoreHandle_t file_lock;
    StreamBufferHandle_t read_ahead;    // MP3 bytes read but not yet decoded
    uint8_t *chunk_buf;                 // Reader's fread target (internal RAM)
    volatile bool file_eof;             // Reader reached the end of the file

    uint8_t *read_buf;      // Decode buffer (contiguous, for minimp3)
    size_t buf_len;         // Valid bytes in read_buf
    size_t buf_pos;         // Next byte to decode

    int16_t *pcm_buf;       // Decoder output, then mono program
    int16_t *output_buf;    // Interleaved stereo for I2S

    uint32_t gap_samples;   // Dead air remaining before the next item
    bool track_started;     // First frame decoded (the read-ahead is filling until then)
    uint64_t dry_samples;   // Static filled in mid-track because the read-ahead ran dry
    void (*end_callback)(void);

    char current[MAX_FILENAME_LEN];     // On the air, "" when nothing is
    uint32_t open_failures;             // In a row; a pulled SD card fails every open
    float volume;
} audio_engine_t;

static audio_engine_t engine = {0};
static TaskHandle_t engine_handle = NULL;

// Output buffer accounting, in frames: the engine counts what it queues, the
// I2S interrupt counts what the DMA plays. The difference is the buffer level.
#define FRAME_BYTES             (2 * sizeof(int16_t))
static volatile uint32_t frames_queued = 0;
static volatile uint32_t frames_played = 0;
static volatile uint32_t frames_starved = 0;    // Played as silence: audible gaps
static volatile uint32_t replay_buffers = 0;    // Left over from before a restart
static portMUX_TYPE current_lock = portMUX_INITIALIZER_UNLOCKED;

static void set_current(const char *path) {
    taskENTER_CRITICAL(&current_lock);
    strlcpy(engine.current, path, sizeof(engine.current));
    taskEXIT_CRITICAL(&current_lock);
}

// ---------------------------------------------------------------------------
// I2S
// ---------------------------------------------------------------------------

// Match I2S to the file so 22/32/48 kHz MP3s play at the right speed
static void set_sample_rate(uint32_t rate) {
    if (rate == engine.sample_rate) {
        return;
    }
    ESP_LOGI(TAG, "Sample rate %lu -> %lu Hz", (unsigned long)engine.sample_rate, (unsigned long)rate);

    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_channel_disable(engine.tx_handle);
    esp_err_t ret = i2s_channel_reconfig_std_clock(engine.tx_handle, &clk_cfg);
    // The driver keeps its buffers and plays them all once more, from the first:
    // the output restarts full, whatever they hold
    frames_played = frames_queued - I2S_DMA_BUF_COUNT * I2S_DMA_BUF_LEN;
    replay_buffers = I2S_DMA_BUF_COUNT;
    i2s_channel_enable(engine.tx_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S clock reconfig failed: %s", esp_err_to_name(ret));
        return;
    }

    engine.sample_rate = rate;
    radio_dsp_set_sample_rate(&engine.dsp, (float)rate);
}

// One DMA buffer has played. IRAM (with the GDMA interrupt IRAM-safe too):
// still runs while flash is busy, which is exactly when the engine can't keep
// up. The program always carries a little hiss, so a buffer of pure zeros
// (cleared after playing and never refilled) means the output ran dry.
static bool IRAM_ATTR on_sent(i2s_chan_handle_t handle, i2s_event_data_t *event, void *ctx) {
    const uint32_t *frame = event->dma_buf;
    uint32_t frames = event->size / FRAME_BYTES;
    if (replay_buffers) {
        replay_buffers--;
        frames_played += frames;
        return false;
    }
    for (uint32_t i = 0; i < frames; i++) {
        if (frame[i]) {
            frames_played += frames;
            return false;
        }
    }
    frames_starved += frames;
    return false;
}

// Duplicate mono to both channels (MAX98357A picks one) and write to I2S
static void write_mono(const int16_t *mono, int samples) {
    for (int i = 0; i < samples; i++) {
        // Never exact zero (1 LSB is inaudible): an all-zero buffer then
        // always means the output ran dry (see on_sent)
        int16_t v = mono[i] ? mono[i] : 1;
        engine.output_buf[i * 2] = v;
        engine.output_buf[i * 2 + 1] = v;
    }
    size_t bytes_written = 0;
    esp_err_t ret = i2s_channel_write(engine.tx_handle, engine.output_buf,
                                      samples * FRAME_BYTES, &bytes_written, portMAX_DELAY);
    frames_queued += bytes_written / FRAME_BYTES;
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S write failed: %s", esp_err_to_name(ret));
    }
}

// ---------------------------------------------------------------------------
// MP3 file streaming
// ---------------------------------------------------------------------------

static void close_track(void) {
    xSemaphoreTake(engine.file_lock, portMAX_DELAY);
    if (engine.file) {
        fclose(engine.file);
        engine.file = NULL;
    }
    xStreamBufferReset(engine.read_ahead);
    xSemaphoreGive(engine.file_lock);
    set_current("");
}

// Skip an ID3v2 tag (album art can be hundreds of KB) without decoding it
static void skip_id3v2(FILE *f) {
    uint8_t hdr[10];
    if (fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr) && memcmp(hdr, "ID3", 3) == 0) {
        long size = ((long)(hdr[6] & 0x7F) << 21) | ((long)(hdr[7] & 0x7F) << 14) |
                    ((long)(hdr[8] & 0x7F) << 7) | (long)(hdr[9] & 0x7F);
        if (hdr[5] & 0x10) {
            size += 10;     // Footer present
        }
        fseek(f, 10 + size, SEEK_SET);
    } else {
        fseek(f, 0, SEEK_SET);
    }
}

static void open_track(const audio_cmd_t *cmd) {
    close_track();

    xSemaphoreTake(engine.file_lock, portMAX_DELAY);
    engine.file = fopen(cmd->path, "rb");
    if (!engine.file) {
        xSemaphoreGive(engine.file_lock);
        ESP_LOGE(TAG, "Failed to open file: %s", cmd->path);
        engine.open_failures++;
        // Treat as finished so the station moves on
        engine.gap_samples = TRACK_GAP_MS * engine.sample_rate / 1000;
        if (engine.end_callback) {
            engine.end_callback();
        }
        return;
    }

    engine.open_failures = 0;
    set_current(cmd->path);
    skip_id3v2(engine.file);
    if (cmd->start_pos > 0.0f) {
        long audio_start = ftell(engine.file);
        fseek(engine.file, 0, SEEK_END);
        long audio_len = ftell(engine.file) - audio_start;
        // minimp3 resyncs to the next frame header on its own
        fseek(engine.file, audio_start + (long)(audio_len * cmd->start_pos), SEEK_SET);
    }

    engine.file_eof = false;
    xSemaphoreGive(engine.file_lock);

    mp3dec_init(&engine.mp3d);
    engine.buf_len = 0;
    engine.buf_pos = 0;
    engine.track_started = false;

    ESP_LOGI(TAG, "Playing: %s (from %d%%)", cmd->path, (int)(cmd->start_pos * 100));
}

// Reader task: keep the read-ahead topped up from the SD card
static void reader_task(void *arg) {
    for (;;) {
        bool busy = false;
        xSemaphoreTake(engine.file_lock, portMAX_DELAY);
        if (engine.file && !engine.file_eof &&
            xStreamBufferSpacesAvailable(engine.read_ahead) >= AUDIO_READ_CHUNK) {
            size_t got = fread(engine.chunk_buf, 1, AUDIO_READ_CHUNK, engine.file);
            if (got < AUDIO_READ_CHUNK) {
                engine.file_eof = true;
            }
            xStreamBufferSend(engine.read_ahead, engine.chunk_buf, got, 0);
            busy = true;
        }
        xSemaphoreGive(engine.file_lock);
        if (!busy) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

// Top up the decode buffer from the read-ahead (never waits on the card)
static void refill(void) {
    size_t remaining = engine.buf_len - engine.buf_pos;
    if (remaining >= DECODE_BUFFER_SIZE / 2) {
        return;
    }
    memmove(engine.read_buf, engine.read_buf + engine.buf_pos, remaining);
    engine.buf_len = remaining + xStreamBufferReceive(engine.read_ahead, engine.read_buf + remaining,
                                                      DECODE_BUFFER_SIZE - remaining, 0);
    engine.buf_pos = 0;
}

// Everything read and decoded?
static bool track_done(void) {
    return engine.file_eof && xStreamBufferIsEmpty(engine.read_ahead);
}

// Decode the next audio frame; returns samples per channel, 0 at the end of
// the track, or -1 if the read-ahead has run dry (the card is slow)
static int decode_frame(mp3dec_frame_info_t *info) {
    for (;;) {
        refill();
        size_t avail = engine.buf_len - engine.buf_pos;
        if (avail == 0) {
            return track_done() ? 0 : -1;
        }

        int samples = mp3dec_decode_frame(&engine.mp3d, engine.read_buf + engine.buf_pos,
                                          avail, engine.pcm_buf, info);
        if (info->frame_bytes == 0) {
            // No whole frame in what we have: more may be on its way, at the
            // end of the file it's junk
            if (track_done()) {
                return 0;
            }
            if (avail >= DECODE_BUFFER_SIZE / 2) {
                engine.buf_pos = engine.buf_len;    // A full buffer without a frame: junk
            }
            return -1;
        }

        engine.buf_pos += info->frame_bytes;
        if (samples > 0) {
            return samples;
        }
    }
}

// ---------------------------------------------------------------------------
// Engine task
// ---------------------------------------------------------------------------

// How hard the engine works: time spent decoding and shaping each second of
// program, as a percentage of that second (100 = can't keep up)
static volatile uint32_t load_percent = 0;

static void count_load(int64_t busy_us, int samples) {
    static int64_t busy = 0;
    static uint32_t counted = 0;
    busy += busy_us;
    counted += samples;
    if (counted >= engine.sample_rate) {
        load_percent = (uint32_t)(busy * engine.sample_rate / counted / 10000);
        busy = 0;
        counted = 0;
    }
}

static void handle_command(const audio_cmd_t *cmd) {
    switch (cmd->type) {
    case CMD_PLAY:
        open_track(cmd);
        break;
    case CMD_STOP:
        close_track();
        engine.open_failures = 0;
        break;
    }
}

static void engine_task(void *arg) {
    ESP_LOGI(TAG, "Audio engine running - warming up");

    // If the engine ever stops (stuck SD read, dead I2S), the task watchdog
    // restarts the radio rather than leaving it silent in the cabinet
    esp_task_wdt_add(NULL);

    for (;;) {
        esp_task_wdt_reset();

        // New items only start after the dead-air gap (a failed open starts one too)
        audio_cmd_t cmd;
        while (engine.gap_samples == 0 && xQueueReceive(engine.queue, &cmd, 0) == pdTRUE) {
            handle_command(&cmd);
        }

        if (engine.file && engine.gap_samples == 0) {
            mp3dec_frame_info_t info;
            int64_t started = esp_timer_get_time();
            int samples = decode_frame(&info);
            if (samples < 0) {
                // The card is slow and the read-ahead ran dry: the signal
                // fades into static for a moment instead of going silent
                radio_dsp_process(&engine.dsp, NULL, engine.pcm_buf, BED_BLOCK_SAMPLES);
                write_mono(engine.pcm_buf, BED_BLOCK_SAMPLES);
                if (engine.track_started) {
                    engine.dry_samples += BED_BLOCK_SAMPLES;
                }
                continue;
            }
            if (samples > 0) {
                engine.track_started = true;
                set_sample_rate(info.hz);

                // Stereo to mono, in place
                if (info.channels == 2) {
                    for (int i = 0; i < samples; i++) {
                        engine.pcm_buf[i] = (int16_t)(((int32_t)engine.pcm_buf[i * 2] +
                                                       engine.pcm_buf[i * 2 + 1]) / 2);
                    }
                }

                radio_dsp_process(&engine.dsp, engine.pcm_buf, engine.pcm_buf, samples);
                count_load(esp_timer_get_time() - started, samples);
                write_mono(engine.pcm_buf, samples);
                continue;
            }

            ESP_LOGI(TAG, "Track finished");
            close_track();
            engine.gap_samples = TRACK_GAP_MS * engine.sample_rate / 1000;
            if (engine.end_callback) {
                engine.end_callback();      // Queues the next item
            }
            continue;
        }

        // Idle or between items: the receiver's static bed only
        int n = BED_BLOCK_SAMPLES;
        if (engine.gap_samples > 0) {
            if ((uint32_t)n > engine.gap_samples) {
                n = (int)engine.gap_samples;
            }
            engine.gap_samples -= n;
        }
        radio_dsp_process(&engine.dsp, NULL, engine.pcm_buf, n);
        write_mono(engine.pcm_buf, n);
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

esp_err_t audio_player_init(void) {
    ESP_LOGI(TAG, "Initializing audio engine");

    // Read buffer in PSRAM (file I/O is slow anyway); decode/output buffers
    // in internal RAM for fast DSP and I2S DMA access
    engine.read_buf = heap_caps_malloc(DECODE_BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // SD reads land in internal RAM: SD DMA straight into PSRAM can jam when
    // it coincides with a flash write (PSRAM and flash share a bus). The CPU
    // copies on into the PSRAM read-ahead, and simply pauses during a write.
    engine.chunk_buf = heap_caps_malloc(AUDIO_READ_CHUNK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    uint8_t *ahead_storage = heap_caps_malloc(AUDIO_BUFFER_SIZE + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    static StaticStreamBuffer_t ahead_struct;
    engine.read_ahead = ahead_storage
        ? xStreamBufferCreateStatic(AUDIO_BUFFER_SIZE, 1, ahead_storage, &ahead_struct) : NULL;
    engine.file_lock = xSemaphoreCreateMutex();
    engine.pcm_buf = heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    engine.output_buf = heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    engine.queue = xQueueCreate(2, sizeof(audio_cmd_t));
    if (!engine.read_buf || !engine.chunk_buf || !engine.read_ahead || !engine.file_lock ||
        !engine.pcm_buf || !engine.output_buf || !engine.queue) {
        ESP_LOGE(TAG, "Failed to allocate audio buffers");
        return ESP_ERR_NO_MEM;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = I2S_DMA_BUF_COUNT;
    chan_cfg.dma_frame_num = I2S_DMA_BUF_LEN;
    chan_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &engine.tx_handle, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(I2S_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCLK_PIN,
            .ws   = I2S_LRCK_PIN,
            .dout = I2S_DOUT_PIN,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(engine.tx_handle, &std_cfg));
    i2s_event_callbacks_t callbacks = { .on_sent = on_sent };
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(engine.tx_handle, &callbacks, NULL));
    ESP_ERROR_CHECK(i2s_channel_enable(engine.tx_handle));
    engine.sample_rate = I2S_SAMPLE_RATE;

    radio_dsp_config_t dsp_cfg;
    radio_dsp_default_config(&dsp_cfg);
    radio_dsp_init(&engine.dsp, &dsp_cfg, (float)I2S_SAMPLE_RATE, esp_random());
    audio_player_set_volume(DEFAULT_VOLUME_KNOB);

    // Core 1 keeps audio away from WiFi (core 0)
    BaseType_t ret = xTaskCreatePinnedToCore(engine_task, "audio_engine", ENGINE_STACK_SIZE,
                                             NULL, 10, &engine_handle, 1);
    // The reader shares core 0 with WiFi; it only waits on the SD card
    if (ret == pdPASS) {
        ret = xTaskCreatePinnedToCore(reader_task, "audio_reader", READER_STACK_SIZE,
                                      NULL, 6, NULL, 0);
    }
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create audio engine task");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Audio engine started (%d DMA buffers x %d frames)", I2S_DMA_BUF_COUNT, I2S_DMA_BUF_LEN);
    return ESP_OK;
}

static esp_err_t send_command(const audio_cmd_t *cmd) {
    // The engine empties the queue itself, so it must never wait for room
    TickType_t wait = xTaskGetCurrentTaskHandle() == engine_handle ? 0 : pdMS_TO_TICKS(1000);
    if (xQueueSend(engine.queue, cmd, wait) != pdTRUE) {
        ESP_LOGE(TAG, "Audio command queue full");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t audio_player_play_from(const char *filepath, float position) {
    if (!filepath || strlen(filepath) >= MAX_FILENAME_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    audio_cmd_t cmd = {
        .type = CMD_PLAY,
        .start_pos = position < 0.0f ? 0.0f : (position > 0.95f ? 0.95f : position),
    };
    strcpy(cmd.path, filepath);
    return send_command(&cmd);
}

esp_err_t audio_player_play(const char *filepath) {
    return audio_player_play_from(filepath, 0.0f);
}

esp_err_t audio_player_stop(void) {
    audio_cmd_t cmd = { .type = CMD_STOP };
    return send_command(&cmd);
}

void audio_player_set_volume(float knob) {
    engine.volume = knob;
    radio_dsp_set_volume(&engine.dsp, knob);
}

void audio_player_set_detune(float detune) {
    radio_dsp_set_detune(&engine.dsp, detune);
}

float audio_player_get_volume(void) {
    return engine.volume;
}

void audio_player_get_current(char *buf, size_t len) {
    taskENTER_CRITICAL(&current_lock);
    strlcpy(buf, engine.current, len);
    taskEXIT_CRITICAL(&current_lock);
}

uint32_t audio_player_buffer_ms(void) {
    int32_t level = (int32_t)(frames_queued - frames_played);
    return level > 0 ? (uint32_t)((uint64_t)level * 1000 / engine.sample_rate) : 0;
}

uint32_t audio_player_get_gap_ms(void) {
    return (uint32_t)((uint64_t)frames_starved * 1000 / engine.sample_rate);
}

void audio_player_hold_sd_reads(bool hold) {
    if (!engine.file_lock) {
        return;
    }
    if (hold) {
        xSemaphoreTake(engine.file_lock, portMAX_DELAY);
    } else {
        xSemaphoreGive(engine.file_lock);
    }
}

uint32_t audio_player_get_load(void) {
    return load_percent;
}

uint32_t audio_player_get_dry_ms(void) {
    return (uint32_t)(engine.dry_samples * 1000 / engine.sample_rate);
}

uint32_t audio_player_get_open_failures(void) {
    return engine.open_failures;
}

void audio_player_set_end_callback(void (*callback)(void)) {
    engine.end_callback = callback;
}
