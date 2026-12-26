/**
 * @file ota_update.c
 * @brief OTA update implementation with automatic rollback
 */

#include "ota_update.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_attr.h"
#include "esp_debug_helpers.h"
#include "esp_cpu_utils.h"
#include "esp_private/panic_internal.h"
#include "xtensa_context.h"
#include "audio_player.h"

static const char *TAG = "OTA";

static esp_ota_handle_t ota_handle = 0;
static const esp_partition_t *update_partition = NULL;
static bool ota_active = false;
static char version_str[64];

static bool is_pending_verify(void) {
    esp_ota_img_states_t state;
    const esp_partition_t *running = esp_ota_get_running_partition();
    return esp_ota_get_state_partition(running, &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

esp_err_t ota_init(void) {
    const esp_app_desc_t *app = esp_app_get_description();
    char elf_sha[9];
    esp_app_get_elf_sha256(elf_sha, sizeof(elf_sha));
    snprintf(version_str, sizeof(version_str), "%s (%s)", app->version, elf_sha);

    const esp_partition_t *running = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "Firmware %s, running from %s", version_str, running->label);

    if (is_pending_verify()) {
        ESP_LOGW(TAG, "New firmware on trial - it will be confirmed once it has run stably");
    }

    update_partition = esp_ota_get_next_update_partition(NULL);
    if (update_partition) {
        ESP_LOGI(TAG, "Next update partition: %s (%lu KB)",
                 update_partition->label, update_partition->size / 1024);
    }

    return ESP_OK;
}

static void confirm_timer_cb(TimerHandle_t timer) {
    audio_player_hold_sd_reads(true);
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    audio_player_hold_sd_reads(false);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "✅ New firmware confirmed - rollback cancelled");
    } else {
        ESP_LOGE(TAG, "Failed to confirm firmware: %s", esp_err_to_name(err));
    }
    xTimerDelete(timer, 0);
}

void ota_schedule_confirm(uint32_t delay_ms) {
    if (!is_pending_verify()) {
        return;
    }
    TimerHandle_t timer = xTimerCreate("ota_confirm", pdMS_TO_TICKS(delay_ms), pdFALSE, NULL, confirm_timer_cb);
    if (!timer || xTimerStart(timer, 0) != pdPASS) {
        // Better to keep a working firmware than to roll it back for this
        ESP_LOGW(TAG, "Confirm timer failed - confirming now");
        esp_ota_mark_app_valid_cancel_rollback();
        return;
    }
    ESP_LOGI(TAG, "Firmware will be confirmed in %lu s", (unsigned long)(delay_ms / 1000));
}

esp_err_t ota_begin_update(size_t image_size) {
    if (ota_active) {
        ESP_LOGE(TAG, "OTA already in progress!");
        return ESP_ERR_INVALID_STATE;
    }

    update_partition = esp_ota_get_next_update_partition(NULL);
    if (!update_partition) {
        ESP_LOGE(TAG, "No OTA partition found!");
        return ESP_ERR_NOT_FOUND;
    }
    if (image_size > update_partition->size) {
        ESP_LOGE(TAG, "Image (%u bytes) larger than partition (%lu bytes)",
                 (unsigned)image_size, update_partition->size);
        return ESP_ERR_INVALID_SIZE;
    }

    ESP_LOGI(TAG, "Starting OTA: %u bytes -> %s", (unsigned)image_size, update_partition->label);

    // Erase as we go, so the web server never stalls for seconds up front
    esp_err_t err = esp_ota_begin(update_partition, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
        return err;
    }

    ota_active = true;
    return ESP_OK;
}

esp_err_t ota_write_data(const uint8_t *data, size_t len) {
    if (!ota_active) {
        return ESP_ERR_INVALID_STATE;
    }

    // Also rejects non-firmware files: the first byte must be the image magic
    esp_err_t err = esp_ota_write(ota_handle, data, len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA write failed: %s", esp_err_to_name(err));
        ota_abort_update();
    }
    return err;
}

esp_err_t ota_end_update(bool activate) {
    if (!ota_active) {
        return ESP_ERR_INVALID_STATE;
    }
    ota_active = false;

    // Verifies the image checksum and SHA-256
    esp_err_t err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA image invalid: %s", esp_err_to_name(err));
        return err;
    }

    if (!activate) {
        ESP_LOGI(TAG, "Test upload verified - not installed");
        return ESP_OK;
    }

    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Set boot partition failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "OTA update written - next boot: %s (on trial)", update_partition->label);
    return ESP_OK;
}

void ota_abort_update(void) {
    if (ota_active) {
        esp_ota_abort(ota_handle);
        ota_active = false;
        ESP_LOGW(TAG, "OTA update aborted");
    }
}

const char* ota_get_version(void) {
    return version_str;
}

// What the task watchdog saw, kept across the restart it causes
#define HANG_NOTE_MAGIC 0x48414E47
static RTC_NOINIT_ATTR uint32_t hang_note_magic;
static RTC_NOINIT_ATTR char hang_note[160];

static void IRAM_ATTR hang_note_add(void *opaque, const char *msg) {
    size_t n = strnlen(hang_note, sizeof(hang_note));
    for (; *msg && n < sizeof(hang_note) - 1; msg++) {
        hang_note[n++] = *msg;
    }
    hang_note[n] = '\0';
}

// Called by the task watchdog just before it restarts the radio
void esp_task_wdt_isr_user_handler(void) {
    hang_note[0] = '\0';
    // Skip the caption; keep the stuck tasks and what each CPU was running
    esp_task_wdt_print_triggered_tasks(hang_note_add, NULL, NULL);
    const char *caption_end = strchr(hang_note, ':');
    if (caption_end) {
        memmove(hang_note, caption_end + 1, strlen(caption_end + 1) + 1);
    }
    for (int cpu = 0; cpu < 2; cpu++) {
        TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(cpu);
        hang_note_add(NULL, cpu ? "; CPU1 running " : "; CPU0 running ");
        hang_note_add(NULL, t ? pcTaskGetName(t) : "?");
    }
    hang_note_magic = HANG_NOTE_MAGIC;
}

const char* ota_get_hang_note(void) {
    if (hang_note_magic != HANG_NOTE_MAGIC) {
        return "";
    }
    hang_note[sizeof(hang_note) - 1] = '\0';
    return hang_note;
}

// Where the radio crashed, kept across the restart. The addresses can be looked
// up with addr2line in the .elf of the version named in the note
#define CRASH_NOTE_MAGIC 0x43524153
#define CRASH_NOTE_DEPTH 8
static RTC_NOINIT_ATTR uint32_t crash_note_magic;
static RTC_NOINIT_ATTR char crash_note[256];

extern char *g_panic_abort_details;
void __real_esp_panic_handler(panic_info_t *info);

// Linked in ahead of ESP-IDF's own handler (--wrap in CMakeLists.txt)
void __wrap_esp_panic_handler(panic_info_t *info) {
    TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(info->core);
    const char *why = g_panic_abort_details && g_panic_abort_details[0] ? g_panic_abort_details : info->reason;
    crash_note_magic = 0;
    int n = snprintf(crash_note, sizeof(crash_note), "%s, task %s: %.80s at",
                     version_str, task ? pcTaskGetName(task) : "?", why ? why : "?");
    const XtExcFrame *regs = info->frame;
    if (regs) {
        esp_backtrace_frame_t frame = { .pc = regs->pc, .sp = regs->a1, .next_pc = regs->a0, .exc_frame = regs };
        for (int i = 0; i < CRASH_NOTE_DEPTH && n > 0 && n < (int)sizeof(crash_note); i++) {
            n += snprintf(crash_note + n, sizeof(crash_note) - n, " %08lx",
                          (unsigned long)esp_cpu_process_stack_pc(frame.pc));
            if (frame.next_pc == 0 || !esp_backtrace_get_next_frame(&frame)) {
                break;
            }
        }
    }
    crash_note_magic = CRASH_NOTE_MAGIC;
    __real_esp_panic_handler(info);
}

const char* ota_get_crash_note(void) {
    if (crash_note_magic != CRASH_NOTE_MAGIC) {
        return "";
    }
    crash_note[sizeof(crash_note) - 1] = '\0';
    return crash_note;
}

const char* ota_get_last_restart(void) {
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "power on";
    case ESP_RST_SW:        return "restart (update or low memory)";
    case ESP_RST_PANIC:     return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return "watchdog (hang)";
    case ESP_RST_BROWNOUT:  return "power dip (brownout)";
    case ESP_RST_EXT:       return "reset button";
    default:                return "other";
    }
}

const char* ota_get_state(void) {
    return is_pending_verify() ? "pending" : "valid";
}

void ota_get_partition_info(char *buf, size_t len) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);

    snprintf(buf, len, "Running: %s | Next: %s",
             running ? running->label : "unknown",
             next ? next->label : "unknown");
}
