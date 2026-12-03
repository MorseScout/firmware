// Battery-calibration power test harness (test builds only; absent from normal
// builds). work/ideas/elecrow-battery-soc-estimator/spec.md, increment 1:
// a USB-powered canonical workload run with the phase marker and seconds
// clock visible to a camera, and CSV telemetry on the SD card.
//
// Two tasks:
// - the sequencer walks the phase schedule and drives the UI through the
//   real navigation paths (ui_app_power_test_*), the Send injection and the
//   Settings walk;
// - the sampler records telemetry, watches the encoder hold gesture and
//   synchronizes the buffered CSV streams to the SD card.
//
// At every test-build boot, with or without a run, the harness also probes
// the optional INA219 battery current module (TF-FR-017A) and, if present,
// logs the battery current to the serial console every five seconds. A run
// uses the module only when its configuration sets current_sensor to ina219:
// the sampler then reads it at every 100 ms poll, integrates charge and
// energy, and the sensor-check profile (spec section 4.4) measures its zero
// offset and gain.
//
// The boot probe also looks for the optional USB input module at 0x41
// (TF-FR-017B, increment 2A.1 step 1) and logs its input current, voltage
// and power on the same five-second serial line. A run uses it when its
// configuration sets usb_sensor to ina219.

#include "power_test.h"
#include "power_test_plan.h"
#include "app_router.h"
#include "app_settings.h"
#include "backlight_policy.h"
#include "app_tasks.h"
#include "morse_input.h"
#include "wifi_manager.h"
#include "ui_app.h"
#include "board_support.h"
#include "board_rtc.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "nvs.h"
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static const char *TAG = "power_test";

// Set at boot by power_test_start(), and again by a run's start check.
static bool s_ina219_detected;
// Shunt settings used to convert readings: the bench's battery module values
// until a run configures the channel (TF-FR-017A).
static volatile uint32_t s_shunt_uohm = POWER_TEST_INA219_BENCH_SHUNT_UOHM;
static volatile int32_t s_offset_uv = POWER_TEST_INA219_BENCH_OFFSET_UV;
// Set at boot when the USB input module answers at 0x41 (TF-FR-017B), and
// again by a run's start check. Stock shunt and no offset until a run
// configures the channel.
static bool s_usb_detected;
static volatile uint32_t s_usb_shunt_uohm = POWER_TEST_INA219_DEFAULT_SHUNT_UOHM;
static volatile int32_t s_usb_offset_uv;
// True while the run badge (phase or error code) is shown; the on-screen
// INA219 readout pauses then.
static volatile bool s_run_ui_active;

#define BENCH_DIR "/sdcard/test-bench"
#define CONFIG_PATH BENCH_DIR "/power-test.json"
#define RESULTS_DIR BENCH_DIR "/results"
#define RESULT_SCHEMA_VERSION 1

enum {
    CONFIG_MAX_BYTES = 2048,
    STREAM_BUFFER_BYTES = 32 * 1024,
    SEQUENCER_STACK = 8192,
    SAMPLER_STACK = 6144,
    TASK_PRIORITY = 2,
    POLL_MS = 100,
    DISPLAY_LOCK_MS = 2000,
    FINAL_UI_ATTEMPTS = 30,          // wind-down retries of DISPLAY_LOCK_MS each
    // The STC8 can see the unplug before the USB channel does (about 1 s in
    // battery-2026-11-18-a), so Full this recently still counts as Full at
    // the unplug.
    UNPLUG_FULL_WINDOW_MS = 5000,
    CANCEL_HOLD_MS = 5000,
    SD_WAIT_MS = 30000,
    BOOK_READY_TIMEOUT_MS = 30000,
    SETTINGS_DWELL_MS = 5000,
    SETTINGS_GAP_MS = 1500,
    SEND_TAIL_MS = 1000,
    ACTIVITY_START_TIMEOUT_MS = 5000,
    DONE_DISPLAY_MS = 60000,
    SLEEP_SAMPLER_WAIT_MS = 3000,    // sampler stop before a deep sleep
    SD_FAILURES_FATAL = 3,
    INA219_STACK = 6144,             // two log lines and the LVGL readout update
    INA219_LOG_MS = 5000,
    INA219_SCREEN_MS = 1000,         // on-screen readout refresh (no serial needed)
    INA219_FIRST_READ_MS = 200,      // first shunt and bus conversions (2 x 68 ms)
    INA219_NO_CURRENT_UA = 5000,     // |current| below this is logged as no current
    SAMPLE_LINE_BYTES = 768,
    BURST_ROW_BYTES = 160,
    BURST_BUFFER_BYTES = 32 * 1024,
    C6_HEADROOM_BUFFER_BYTES = 512 * 1024,
    SD_WRITE_CHUNK_BYTES = 4 * 1024,
    C6_HEADROOM_SYNC_S = 10,
    // Card writes hold the shared SDMMC controller (board_sdmmc_lock) and
    // never the run lock. A sync still unfinished after SD_STALL_MS fails the
    // run on screen with E06 SDW (SD hang of m3-2026-11-30-a).
    SD_LOCK_MS = 10000,
    SD_STALL_MS = 30000,
};
#define SD_STALL_MAGIC 0x53445354u  // "SDST"

// Survives a reset (not a power-off): a stalled sync is reported in the next
// run's meta.json.
static RTC_NOINIT_ATTR uint32_t s_sd_stall_noinit;
static volatile int64_t s_sync_started_us;
// Where a sync is, for the stall report: the step, the stream and its bytes.
static const char *volatile s_sync_stage = "idle";
static const char *volatile s_sync_stream = "";
static volatile size_t s_sync_bytes;

// Settings screens walked in P06, in Settings-menu order (TF-FR-007).
static const ui_settings_screen_t SETTINGS_WALK[] = {
    UI_SETTINGS_SCREEN_KEYER,      UI_SETTINGS_SCREEN_SPEED,
    UI_SETTINGS_SCREEN_SIDETONE,   UI_SETTINGS_SCREEN_DEVICE,
    UI_SETTINGS_SCREEN_APPEARANCE, UI_SETTINGS_SCREEN_TIME,
    UI_SETTINGS_SCREEN_PROSIGNS,
};

// Fixed injected sending text (TF-FR-006).
static const char SEND_TEXT[] = "CQ CQ DE MORSE SCOUT TEST K ";

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    FILE *file;
    // Records taken from `data` for the card. Written outside the run lock,
    // so a slow card never blocks sampling or the sequencer; a failed write
    // keeps its remainder here for the next sync.
    char *pending;
    size_t pending_length;
} stream_t;

// One INA219 current channel during a run.
typedef struct {
    bool active;                     // configured and passed its start check
    power_test_meter_t meter;
    power_test_ina219_reading_t latest;
    bool latest_ok;
    int64_t sample_net_ua_ms;        // net (positive-direction) charge at the previous sample
    int64_t sample_net_nw_ms;        // net energy at the previous sample
    uint32_t sample_integrated_ms;   // integrated time at the previous sample
} channel_t;

typedef struct {
    power_test_config_t config;
    char dir[96];
    char config_sha256[65];
    char book_path[RECEIVE_BOOK_PATH_LEN];
    long book_size;
    uint32_t book_crc32;
    app_settings_t original_settings;
    bool original_wifi_enabled;
    uint8_t active_brightness;

    SemaphoreHandle_t lock;          // streams, counters and live state
    SemaphoreHandle_t io_lock;       // one sync at a time; stream files
    stream_t events;
    stream_t samples;
    uint32_t event_seq;
    uint32_t sample_seq;
    uint32_t sd_errors;
    uint32_t sd_failures_in_row;
    uint32_t syncs;
    uint32_t last_durable_sample_seq;

    int64_t run_start_us;
    const char *phase_code;          // current marker text
    uint32_t cycle;
    size_t phases_completed;
    uint32_t cycles_completed;
    uint8_t wifi_associated[101];    // per cycle; index 0 = settle
    ui_wifi_conn_state_t wifi_state;
    bool wifi_state_known;
    uint32_t morse_drops_start;
    size_t heap_min_free;

    bool running;                    // workload started, end not yet recorded (under lock)
    volatile bool cancel_requested;
    volatile bool fatal;
    volatile bool sampler_stop;
    char fatal_code[POWER_TEST_CODE_MAX + 1];
    char fatal_reason[96];
    TaskHandle_t sampler;

    // Battery (TF-FR-017A) and USB input (TF-FR-017B) current channels. The
    // meters, latest readings and statistics are written by the sampler under
    // `lock`.
    channel_t bat;
    channel_t usb;
    power_test_stat_t zero_shunt_uv; // sensor-check P01 ZERO, raw
    power_test_stat_t gain_shunt_uv; // sensor-check P04 GAIN, raw
    power_test_stat_t gain_cell_mv;
    power_test_hold_t cell_hold;
    volatile bool cell_connected;
    // sensor-check USB input statistics (section 4.4, TF-FR-017B)
    power_test_stat_t usb_zero_uw, usb_zero_mv, usb_zero_ua;
    power_test_stat_t usb_gain_uw, usb_gain_mv, usb_gain_ua;

    power_test_kind_t kind;
    int64_t limit_us;                // monotonic safety-limit deadline; 0 = none
    volatile bool limit_reached;

    // STC8 state, polled by the sampler once per second in the battery
    // profiles (every poll during an unplug burst).
    bool stc8_ok;
    board_battery_state_t stc8;
    bool start_stc8_ok;
    board_battery_state_t start_stc8;
    bool stc8_state_known;
    board_battery_charge_state_t stc8_last_state;
    int64_t next_stc8_us;
    int64_t fast_until_us;           // 1 s samples until then (TF-FR-018)
    bool low_voltage;                // 10 s syncs once set (TF-FR-018)

    // Charge-to-full (section 4.3)
    power_test_hold_t full_hold;
    volatile bool full_reported;
    int64_t full_us;
    int32_t full_bat_ua;             // battery current when Full was reported
    int32_t full_cell_mv;
    bool last_chg_ok;                // last P01 CHG reading still charging
    int64_t last_chg_us;
    int32_t last_chg_bat_ua;
    int32_t last_chg_cell_mv;
    power_test_stat_t chg_bat_ua, chg_usb_uw, chg_usb_mv;   // P01 CHG, both read
    power_test_stat_t full_usb_uw;                          // P02 FULL

    // Battery run (section 5, TF-FR-009)
    volatile bool window_open;       // P00 USB / P00 UNPL
    bool full_before_unplug;         // P00 USB saw Full (5 s hold)
    bool unplug_stc8_full;           // STC8 reported Full within UNPLUG_FULL_WINDOW_MS of the unplug
    int64_t stc8_full_us;            // last STC8 reading of Full (0: none)
    int64_t window_deadline_us;      // P00 UNPL timeout
    int64_t schedule_base_us;        // canonical schedule origin (battery run)
    uint32_t schedule_cycles;
    volatile bool unplugged;
    int64_t unplug_us;
    const char *unplug_source;       // "usb", "battery" or "timeout"
    power_test_hold_t usb_low_hold, bat_dis_hold, usb_high_hold;
    bool bat_discharge_logged;
    bool usb_present;                // after the unplug: USB came back
    uint32_t usb_plug_events;
    stream_t burst;
    int64_t burst_until_us;
    char *preroll;                   // ring of formatted burst rows
    size_t preroll_next, preroll_count;
    uint32_t burst_rows;
} power_test_t;

static power_test_t *s_pt;

// ---------------------------------------------------------------------------
// Time and formatting
// ---------------------------------------------------------------------------

static int64_t mono_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void utc_now(char *out, size_t size, int64_t *epoch_s)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm utc;
    gmtime_r(&tv.tv_sec, &utc);
    snprintf(out, size, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
             utc.tm_min, utc.tm_sec, (int)(tv.tv_usec / 1000));
    if (epoch_s != NULL) *epoch_s = (int64_t)tv.tv_sec;
}

// CSV detail fields never contain separators or line breaks.
static void csv_clean(char *text)
{
    for (char *p = text; *p != '\0'; p++) {
        if (*p == ',' || *p == '\n' || *p == '\r' || *p == '"') *p = ';';
    }
}

// ---------------------------------------------------------------------------
// Buffered streams
// ---------------------------------------------------------------------------

static void stream_append(stream_t *stream, const char *line)
{
    size_t length = strlen(line);
    if (stream->data == NULL || stream->length + length >= stream->capacity) {
        s_pt->sd_errors++;  // dropped record; counted as an SD-path error
        return;
    }
    memcpy(stream->data + stream->length, line, length);
    stream->length += length;
}

typedef struct {
    const char *stream;
    size_t requested;
    size_t written;
    int write_errno;
    int flush_errno;
    int sync_errno;
} stream_flush_result_t;

// Moves buffered records to the stream's pending area. Run lock held.
static void take_for_sync(stream_t *stream)
{
    if (stream->pending == NULL || stream->length == 0) return;
    size_t room = stream->capacity - stream->pending_length;
    size_t moved = stream->length < room ? stream->length : room;
    memcpy(stream->pending + stream->pending_length, stream->data, moved);
    stream->pending_length += moved;
    memmove(stream->data, stream->data + moved, stream->length - moved);
    stream->length -= moved;
}

// Keep individual writes modest. A large buffered flush coincided with the
// first E06 failure in c6-headroom-2026-11-30-b. Sync lock held, run lock not.
static bool flush_stream(stream_t *stream, const char *name, stream_flush_result_t *result)
{
    *result = (stream_flush_result_t) {
        .stream = name,
        .requested = stream->pending_length,
    };
    if (stream->file == NULL) return strcmp(name, "burst.csv") == 0;

    while (result->written < result->requested) {
        size_t remaining = result->requested - result->written;
        size_t chunk = remaining < SD_WRITE_CHUNK_BYTES ? remaining : SD_WRITE_CHUNK_BYTES;
        errno = 0;
        s_sync_stage = "fwrite";
        s_sync_stream = name;
        s_sync_bytes = result->written;
        size_t wrote = fwrite(stream->pending + result->written, 1, chunk, stream->file);
        result->written += wrote;
        if (wrote != chunk) {
            result->write_errno = errno;
            if (result->written > 0) {
                memmove(stream->pending, stream->pending + result->written,
                        stream->pending_length - result->written);
                stream->pending_length -= result->written;
            }
            clearerr(stream->file);
            return false;
        }
    }
    // fwrite has accepted these bytes and advanced the file position. Do not
    // retry them if a later durability operation fails, or CSV rows duplicate.
    stream->pending_length = 0;
    errno = 0;
    s_sync_stage = "fflush";
    if (fflush(stream->file) != 0) {
        result->flush_errno = errno;
        clearerr(stream->file);
        return false;
    }
    errno = 0;
    s_sync_stage = "fsync";
    if (fsync(fileno(stream->file)) != 0) {
        result->sync_errno = errno;
        clearerr(stream->file);
        return false;
    }
    return true;
}

// Best effort only: the primary SD path may already be unhealthy. This small
// independent record is useful when buffered CSV diagnostics cannot be made
// durable, and is replaced by the most recent failure.
static void write_sd_error_record(const char *reason, const stream_flush_result_t *result)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/sd-error.txt", s_pt->dir);
    FILE *file = fopen(path, "w");
    if (file == NULL) return;
    fprintf(file,
            "mono_ms=%lld reason=%s stream=%s requested=%u written=%u "
            "write_errno=%d flush_errno=%d sync_errno=%d\n",
            (long long)mono_ms(), reason, result->stream,
            (unsigned)result->requested, (unsigned)result->written,
            result->write_errno, result->flush_errno, result->sync_errno);
    (void)fflush(file);
    (void)fsync(fileno(file));
    (void)fclose(file);
}

static void log_event(const char *event, const char *fmt, ...)
{
    char utc[48];
    int64_t epoch_s = 0;
    utc_now(utc, sizeof(utc), &epoch_s);
    char detail[288] = "";
    if (fmt != NULL) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(detail, sizeof(detail), fmt, args);
        va_end(args);
        csv_clean(detail);
    }
    char line[448];
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    snprintf(line, sizeof(line), "%lu,%s,%lld,%lld,%s,%lu,%s,%s\n",
             (unsigned long)++s_pt->event_seq, utc, (long long)epoch_s,
             (long long)mono_ms(),
             s_pt->phase_code != NULL ? s_pt->phase_code : "",
             (unsigned long)s_pt->cycle, event, detail);
    stream_append(&s_pt->events, line);
    xSemaphoreGive(s_pt->lock);
    ESP_LOGI(TAG, "%s %s", event, detail);
}

// Writes buffered records and makes them durable. Called by the sampler and
// once more at the end of the run.
static void sync_streams(const char *reason)
{
    int64_t begin_ms = mono_ms();
    log_event("SYNC_BEGIN", "reason=%s", reason);
    xSemaphoreTake(s_pt->io_lock, portMAX_DELAY);
    stream_t *streams[] = { &s_pt->events, &s_pt->samples, &s_pt->burst };
    const char *names[] = { "events.csv", "samples.csv", "burst.csv" };
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    for (size_t i = 0; i < 3; i++) take_for_sync(streams[i]);
    uint32_t taken_sample_seq = s_pt->sample_seq;
    xSemaphoreGive(s_pt->lock);

    s_sync_started_us = esp_timer_get_time();
    s_sync_stage = "sdmmc-lock";
    s_sync_stream = "";
    bool sdmmc_locked = board_sdmmc_lock(SD_LOCK_MS);
    if (!sdmmc_locked) {
        ESP_LOGW(TAG, "sync %s: SDMMC lock not free after %d ms", reason, SD_LOCK_MS);
    }
    if (!sdmmc_locked) ESP_LOGW(TAG, "SDMMC controller busy; writing the card anyway");
    bool ok = true;
    stream_flush_result_t failure = { 0 };
    for (size_t i = 0; i < 3; i++) {
        stream_flush_result_t result;
        bool stream_ok = flush_stream(streams[i], names[i], &result);
        if (!stream_ok) {
            if (failure.stream == NULL) failure = result;
            ok = false;
        }
    }
    if (sdmmc_locked) board_sdmmc_unlock();
    s_sync_started_us = 0;
    s_sync_stage = "idle";
    int64_t took_ms = mono_ms() - begin_ms;
    if (took_ms > 2000) {
        ESP_LOGW(TAG, "slow sync %s: %lld ms, SDMMC lock %s", reason, (long long)took_ms,
                 sdmmc_locked ? "held" : "not held");
    }
    xSemaphoreGive(s_pt->io_lock);

    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    if (ok) {
        s_pt->syncs++;
        s_pt->sd_failures_in_row = 0;
        s_pt->last_durable_sample_seq = taken_sample_seq;
    } else {
        s_pt->sd_errors++;
        s_pt->sd_failures_in_row++;
    }
    uint32_t failures = s_pt->sd_failures_in_row;
    uint32_t durable = s_pt->last_durable_sample_seq;
    xSemaphoreGive(s_pt->lock);
    if (!ok && failure.stream != NULL) {
        ESP_LOGE(TAG,
                 "SD sync failed reason=%s stream=%s requested=%u written=%u "
                 "write_errno=%d flush_errno=%d sync_errno=%d failures=%lu",
                 reason, failure.stream, (unsigned)failure.requested,
                 (unsigned)failure.written, failure.write_errno,
                 failure.flush_errno, failure.sync_errno, (unsigned long)failures);
        write_sd_error_record(reason, &failure);
    }
    log_event(ok ? "SYNC_END" : "SYNC_ERROR", "duration_ms=%lld last_durable_sample=%lu",
              (long long)(mono_ms() - begin_ms), (unsigned long)durable);
    if (!ok && failures >= SD_FAILURES_FATAL && !s_pt->fatal) {
        snprintf(s_pt->fatal_code, sizeof(s_pt->fatal_code), "E06 SDW");
        snprintf(s_pt->fatal_reason, sizeof(s_pt->fatal_reason),
                 "SD write/sync failed %lu times in a row", (unsigned long)failures);
        s_pt->fatal = true;
    }
}

// ---------------------------------------------------------------------------
// UI helpers (display lock held for every LVGL call)
// ---------------------------------------------------------------------------

static bool set_marker(const char *code)
{
    for (unsigned attempt = 1; attempt <= 3; attempt++) {
        bool confirmed = false;
        if (board_display_lock(DISPLAY_LOCK_MS)) {
            confirmed = ui_app_power_test_set_marker(code);
            board_display_unlock();
        }
        if (confirmed) return true;
        ESP_LOGW(TAG, "phase marker update retry code=%s attempt=%u", code, attempt);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    ESP_LOGE(TAG, "phase marker update failed code=%s", code);
    return false;
}

static bool navigate(ui_power_test_nav_t target)
{
    bool ok = false;
    if (board_display_lock(DISPLAY_LOCK_MS)) {
        ok = ui_app_power_test_navigate(target);
        board_display_unlock();
    }
    return ok;
}

static void fail(const char *code, const char *fmt, ...)
{
    if (s_pt->fatal) return;
    snprintf(s_pt->fatal_code, sizeof(s_pt->fatal_code), "%s", code);
    va_list args;
    va_start(args, fmt);
    vsnprintf(s_pt->fatal_reason, sizeof(s_pt->fatal_reason), fmt, args);
    va_end(args);
    s_pt->fatal = true;
}

// A card write that never returns keeps the run lock free but stops the
// log; fail the run visibly instead of running on unrecorded.
static void sd_stall_report(void)
{
    int64_t started = s_sync_started_us;
    if (started == 0) return;
    ESP_LOGE(TAG, "SD stall: %lld s in %s, stream %s at byte %u",
             (long long)((esp_timer_get_time() - started) / 1000000), s_sync_stage,
             s_sync_stream, (unsigned)s_sync_bytes);
}

static void sd_stall_check(void)
{
    int64_t started = s_sync_started_us;
    if (started == 0 || s_pt->fatal) return;
    if (esp_timer_get_time() - started < (int64_t)SD_STALL_MS * 1000) return;
    s_sd_stall_noinit = SD_STALL_MAGIC;
    ESP_LOGE(TAG, "SD card write stalled for %d s; the run log is not being saved",
             SD_STALL_MS / 1000);
    sd_stall_report();
    snprintf(s_pt->fatal_code, sizeof(s_pt->fatal_code), "E06 SDW");
    snprintf(s_pt->fatal_reason, sizeof(s_pt->fatal_reason),
             "SD card write did not return within %d s", SD_STALL_MS / 1000);
    s_pt->fatal = true;
}

static bool stop_requested(void)
{
    sd_stall_check();
    return s_pt->fatal || s_pt->cancel_requested || s_pt->limit_reached;
}

// Sleeps until `deadline_us` (monotonic), returning false early on cancel or
// failure.
static bool wait_until(int64_t deadline_us)
{
    while (esp_timer_get_time() < deadline_us) {
        if (stop_requested()) return false;
        int64_t remaining_ms = (deadline_us - esp_timer_get_time()) / 1000;
        if (remaining_ms > POLL_MS) remaining_ms = POLL_MS;
        if (remaining_ms < 1) remaining_ms = 1;
        vTaskDelay(pdMS_TO_TICKS(remaining_ms));
    }
    return !stop_requested();
}

static bool wait_ms(uint32_t ms)
{
    return wait_until(esp_timer_get_time() + (int64_t)ms * 1000);
}

// Waits for a phase end, stopping at the safety limit (TF-FR-010, section
// 4.3) and recording it.
static bool wait_phase_end(int64_t end_us)
{
    if (s_pt->limit_us > 0 && end_us >= s_pt->limit_us) {
        if (!wait_until(s_pt->limit_us)) return false;
        s_pt->limit_reached = true;
        log_event("SAFETY_LIMIT", "limit_s=%lu",
                  (unsigned long)power_test_plan_safety_limit_s(&s_pt->config));
        return false;
    }
    return wait_until(end_us);
}

// ---------------------------------------------------------------------------
// Configuration and pre-start checks
// ---------------------------------------------------------------------------

static bool json_uint(const cJSON *item, uint32_t *out)
{
    if (!cJSON_IsNumber(item) || item->valuedouble < 0 ||
        item->valuedouble > 4294967295.0 ||
        item->valuedouble != (double)(uint32_t)item->valuedouble) {
        return false;
    }
    *out = (uint32_t)item->valuedouble;
    return true;
}

static bool json_int(const cJSON *item, int32_t *out)
{
    if (!cJSON_IsNumber(item) || item->valuedouble < -2147483648.0 ||
        item->valuedouble > 2147483647.0 ||
        item->valuedouble != (double)(int32_t)item->valuedouble) {
        return false;
    }
    *out = (int32_t)item->valuedouble;
    return true;
}

static bool json_text(const cJSON *item, char *out, size_t size)
{
    if (!cJSON_IsString(item) || strlen(item->valuestring) >= size) return false;
    snprintf(out, size, "%s", item->valuestring);
    return true;
}

// Returns NULL on success, otherwise the reason. The run_id, when present and
// valid, is copied even on failure so the rejection can be recorded.
// A sensor field: absent keeps the default; otherwise "none" or "ina219".
static bool json_sensor(const cJSON *item, power_test_sensor_t *out)
{
    if (item == NULL) return true;
    if (!cJSON_IsString(item)) return false;
    if (strcmp(item->valuestring, "none") == 0) *out = POWER_TEST_SENSOR_NONE;
    else if (strcmp(item->valuestring, "ina219") == 0) *out = POWER_TEST_SENSOR_INA219;
    else return false;
    return true;
}

static const char *parse_config(const char *text, size_t length, power_test_config_t *config)
{
    static const char *const KNOWN[] = {
        "schema_version", "run_id", "profile", "cycles", "seed",
        "sample_interval_s", "sync_interval_s", "brightness_percent",
        "send_wpm", "battery_fitted", "current_sensor", "shunt_uohm",
        "shunt_offset_uv", "usb_sensor", "usb_shunt_uohm", "usb_shunt_offset_uv",
        "safety_limit_h", "auto_brightness",
    };
    power_test_plan_config_defaults(config);
    cJSON *root = cJSON_ParseWithLengthOpts(text, length, NULL, false);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return "not a JSON object";
    }
    const char *reason = NULL;
    for (const cJSON *item = root->child; item != NULL && reason == NULL; item = item->next) {
        bool known = false;
        for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
            if (strcmp(item->string, KNOWN[i]) == 0) known = true;
        }
        if (!known) reason = "unknown key";
    }
    const cJSON *item;
    if (reason == NULL && !json_uint(cJSON_GetObjectItemCaseSensitive(root, "schema_version"),
                                     &config->schema_version)) {
        reason = "schema_version must be an integer";
    }
    if (reason == NULL && !json_text(cJSON_GetObjectItemCaseSensitive(root, "run_id"),
                                     config->run_id, sizeof(config->run_id))) {
        reason = "run_id must be a string of at most 31 characters";
    }
    if (reason == NULL && !json_text(cJSON_GetObjectItemCaseSensitive(root, "profile"),
                                     config->profile, sizeof(config->profile))) {
        reason = "profile must be a string";
    }
    struct { const char *key; uint32_t *value; } numbers[] = {
        { "cycles", &config->cycles },
        { "seed", &config->seed },
        { "sample_interval_s", &config->sample_interval_s },
        { "sync_interval_s", &config->sync_interval_s },
        { "brightness_percent", &config->brightness_percent },
        { "send_wpm", &config->send_wpm },
        { "shunt_uohm", &config->shunt_uohm },
        { "usb_shunt_uohm", &config->usb_shunt_uohm },
        { "safety_limit_h", &config->safety_limit_h },
    };
    for (size_t i = 0; reason == NULL && i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        item = cJSON_GetObjectItemCaseSensitive(root, numbers[i].key);
        if (item != NULL && !json_uint(item, numbers[i].value)) {
            reason = "numeric fields must be non-negative integers";
        }
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "battery_fitted");
    if (reason == NULL && item != NULL) {
        if (!cJSON_IsBool(item)) reason = "battery_fitted must be true or false";
        else config->battery_fitted = cJSON_IsTrue(item);
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "auto_brightness");
    if (reason == NULL && item != NULL) {
        if (!cJSON_IsBool(item)) reason = "auto_brightness must be true or false";
        else config->auto_brightness = cJSON_IsTrue(item);
    }
    if (reason == NULL &&
        !json_sensor(cJSON_GetObjectItemCaseSensitive(root, "current_sensor"),
                     &config->current_sensor)) {
        reason = "current_sensor must be none or ina219";
    }
    if (reason == NULL &&
        !json_sensor(cJSON_GetObjectItemCaseSensitive(root, "usb_sensor"),
                     &config->usb_sensor)) {
        reason = "usb_sensor must be none or ina219";
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "shunt_offset_uv");
    if (reason == NULL && item != NULL && !json_int(item, &config->shunt_offset_uv)) {
        reason = "shunt_offset_uv must be an integer";
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "usb_shunt_offset_uv");
    if (reason == NULL && item != NULL && !json_int(item, &config->usb_shunt_offset_uv)) {
        reason = "usb_shunt_offset_uv must be an integer";
    }
    cJSON_Delete(root);
    if (reason != NULL) return reason;
    power_test_config_error_t error = power_test_plan_validate(config);
    if (error != POWER_TEST_CFG_OK) {
        static char message[48];
        snprintf(message, sizeof(message), "invalid %s",
                 power_test_plan_config_error_name(error));
        return message;
    }
    return NULL;
}

static void sha256_hex(const unsigned char *data, size_t length, char out[65])
{
    uint8_t digest[32] = { 0 };
    size_t digest_size = 0;
    psa_status_t status = psa_crypto_init();
    if (status == PSA_SUCCESS) {
        status = psa_hash_compute(PSA_ALG_SHA_256, data, length, digest,
                                  sizeof(digest), &digest_size);
    }
    if (status != PSA_SUCCESS || digest_size != sizeof(digest)) {
        snprintf(out, 65, "unavailable");
        return;
    }
    for (size_t i = 0; i < sizeof(digest); i++) {
        snprintf(out + i * 2, 3, "%02x", digest[i]);
    }
}

// TF-FR-005: the book Receive Book would reopen (AL-FR-175) must open.
static const char *check_book(void)
{
    nvs_handle_t handle;
    if (nvs_open("recv_book", NVS_READONLY, &handle) != ESP_OK) {
        return "no stored Receive Book";
    }
    size_t required = sizeof(s_pt->book_path);
    esp_err_t ret = nvs_get_str(handle, "last_path", s_pt->book_path, &required);
    nvs_close(handle);
    if (ret != ESP_OK || s_pt->book_path[0] == '\0') return "no stored Receive Book";
    FILE *file = fopen(s_pt->book_path, "rb");
    if (file == NULL) return "stored Receive Book cannot be opened";
    unsigned char *chunk = heap_caps_malloc(4096, MALLOC_CAP_DEFAULT);
    if (chunk == NULL) {
        fclose(file);
        return "out of memory";
    }
    uint32_t crc = 0;
    long size = 0;
    size_t count;
    while ((count = fread(chunk, 1, 4096, file)) > 0) {
        crc = esp_rom_crc32_le(crc, chunk, count);
        size += (long)count;
    }
    bool read_error = ferror(file);
    fclose(file);
    heap_caps_free(chunk);
    if (read_error) return "stored Receive Book read error";
    if (size == 0) return "stored Receive Book is empty";
    s_pt->book_size = size;
    s_pt->book_crc32 = crc;
    return NULL;
}

// ---------------------------------------------------------------------------
// Result files
// ---------------------------------------------------------------------------

// Formats microamps as milliamps with one decimal, e.g. -431.6.
static void format_ma(char *buf, size_t size, int32_t current_ua)
{
    int32_t tenths = current_ua >= 0 ? (current_ua + 50) / 100 : -((-current_ua + 50) / 100);
    int32_t magnitude = tenths < 0 ? -tenths : tenths;
    snprintf(buf, size, "%s%ld.%ld", tenths < 0 ? "-" : "", (long)(magnitude / 10),
             (long)(magnitude % 10));
}

// Formats a value in micro-units as milli-units with three decimals.
static void format_milli(char *buf, size_t size, int64_t micro)
{
    int64_t magnitude = micro < 0 ? -micro : micro;
    snprintf(buf, size, "%s%lld.%03lld", micro < 0 ? "-" : "",
             (long long)(magnitude / 1000), (long long)(magnitude % 1000));
}

static bool ina219_sample(power_test_ina219_reading_t *reading)
{
    uint16_t shunt = 0;
    uint16_t bus = 0;
    return s_ina219_detected &&
           board_ina219_read(POWER_TEST_INA219_ADDRESS, &shunt, &bus) == ESP_OK &&
           power_test_ina219_decode(shunt, bus, s_offset_uv, s_shunt_uohm, reading);
}

// USB input module (TF-FR-017B). In the decoded reading, bus_mv is the board
// side (VIN-) and cell_mv is the charger side (VIN+).
static bool usb_sample(power_test_ina219_reading_t *reading)
{
    uint16_t shunt = 0;
    uint16_t bus = 0;
    return s_usb_detected &&
           board_ina219_read(POWER_TEST_INA219_USB_ADDRESS, &shunt, &bus) == ESP_OK &&
           power_test_ina219_decode(shunt, bus, s_usb_offset_uv, s_usb_shunt_uohm, reading);
}

static bool sensor_check(void)
{
    return power_test_plan_is_sensor_check(&s_pt->config);
}

static bool charge_profile(void)
{
    return s_pt->kind == POWER_TEST_KIND_CHARGE_FULL;
}

static bool battery_run(void)
{
    return s_pt->kind == POWER_TEST_KIND_BATTERY;
}

static bool load_matrix(void)
{
    return s_pt->kind == POWER_TEST_KIND_LOAD_MATRIX;
}

static bool c6_headroom(void)
{
    return s_pt->kind == POWER_TEST_KIND_C6_HEADROOM;
}

static const power_test_phase_t C6_HEADROOM_PHASES[] = {
    { "C0 OFF", POWER_TEST_ACT_IDLE, 5u, true },
    { "C1 W0",  POWER_TEST_ACT_IDLE, 10u, true },
    { "C2 ON0", POWER_TEST_ACT_IDLE, 10u, true },
    { "C3 OFF", POWER_TEST_ACT_IDLE, 5u, true },
    { "C4 W1",  POWER_TEST_ACT_IDLE, 10u, true },
    { "C5 ON1", POWER_TEST_ACT_IDLE, 10u, true },
};

#define C6_HEADROOM_PHASE_COUNT \
    (sizeof(C6_HEADROOM_PHASES) / sizeof(C6_HEADROOM_PHASES[0]))

// Profiles that run the canonical workload (and so need the Receive Book).
static bool workload_profile(void)
{
    return s_pt->kind == POWER_TEST_KIND_USB_WORKLOAD || load_matrix() || battery_run();
}

static const char BURST_HEADER[] =
    "mono_ms,stage,bat_shunt_uv,bat_bus_mv,bat_cell_mv,bat_ma,stc8_mv,stc8_pct,"
    "stc8_charge_state,usb_shunt_uv,usb_bus_mv,usb_ma\n";

static void add_phase_entry(cJSON *phases, const power_test_phase_t *phase, const char *note)
{
    cJSON *entry = cJSON_CreateObject();
    cJSON_AddStringToObject(entry, "code", phase->code);
    cJSON_AddNumberToObject(entry, "duration_s", phase->duration_s);
    cJSON_AddBoolToObject(entry, "measured", phase->measured);
    if (note != NULL) cJSON_AddStringToObject(entry, "note", note);
    cJSON_AddItemToArray(phases, entry);
}

static const char EVENTS_HEADER[] =
    "event_seq,utc,utc_epoch_s,mono_ms,phase,cycle,event,detail\n";
static const char SAMPLES_HEADER[] =
    "sample_seq,utc,utc_epoch_s,mono_ms,phase,cycle,app_mode,screen_id,"
    "brightness_req_pct,brightness_eff_pct,wifi_state,wifi_rssi_dbm,"
    "wifi_radio_enabled,wifi_radio_sleeping,master_volume_pct,stc8_mv,"
    "stc8_pct,stc8_charge_state,morse_drops,sd_errors,heap_free_internal_b,"
    "heap_free_psram_b,heap_min_free_b,ina219_detected,bat_shunt_uv,bat_bus_mv,"
    "bat_cell_mv,bat_ma,bat_ma_mean,bat_dis_mah,bat_chg_mah,bat_dis_mwh,bat_chg_mwh,"
    "ina_read_errors,ina_gap_ms,usb_detected,usb_shunt_uv,usb_bus_mv,usb_ma,usb_ma_mean,"
    "usb_mw_mean,usb_in_mah,usb_in_mwh,usb_read_errors,usb_gap_ms,"
    "est_displayed_pct,est_ppm,est_source,est_anchor,est_bound_pct,est_model_mw,"
    "est_model_ma,est_low\n";

static bool write_text_file(const char *name, const char *text)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", s_pt->dir, name);
    FILE *file = fopen(path, "w");
    if (file == NULL) return false;
    size_t length = strlen(text);
    bool ok = fwrite(text, 1, length, file) == length && fflush(file) == 0 &&
              fsync(fileno(file)) == 0;
    ok = (fclose(file) == 0) && ok;
    return ok;
}

static bool write_json_file(const char *name, cJSON *root)
{
    char *text = cJSON_Print(root);
    bool ok = text != NULL && write_text_file(name, text);
    cJSON_free(text);
    return ok;
}

static cJSON *config_json(void)
{
    const power_test_config_t *c = &s_pt->config;
    cJSON *config = cJSON_CreateObject();
    cJSON_AddNumberToObject(config, "schema_version", c->schema_version);
    cJSON_AddStringToObject(config, "run_id", c->run_id);
    cJSON_AddStringToObject(config, "profile", c->profile);
    cJSON_AddNumberToObject(config, "cycles", c->cycles);
    cJSON_AddNumberToObject(config, "seed", c->seed);
    cJSON_AddNumberToObject(config, "sample_interval_s", c->sample_interval_s);
    cJSON_AddNumberToObject(config, "sync_interval_s", c->sync_interval_s);
    cJSON_AddNumberToObject(config, "brightness_percent", c->brightness_percent);
    cJSON_AddNumberToObject(config, "send_wpm", c->send_wpm);
    cJSON_AddBoolToObject(config, "battery_fitted", c->battery_fitted);
    cJSON_AddBoolToObject(config, "auto_brightness", c->auto_brightness);
    cJSON_AddStringToObject(config, "current_sensor",
                            c->current_sensor == POWER_TEST_SENSOR_INA219 ? "ina219" : "none");
    cJSON_AddNumberToObject(config, "shunt_uohm", c->shunt_uohm);
    cJSON_AddNumberToObject(config, "shunt_offset_uv", c->shunt_offset_uv);
    cJSON_AddStringToObject(config, "usb_sensor",
                            c->usb_sensor == POWER_TEST_SENSOR_INA219 ? "ina219" : "none");
    cJSON_AddNumberToObject(config, "usb_shunt_uohm", c->usb_shunt_uohm);
    cJSON_AddNumberToObject(config, "usb_shunt_offset_uv", c->usb_shunt_offset_uv);
    cJSON_AddNumberToObject(config, "safety_limit_h", c->safety_limit_h);
    return config;
}

static void add_workload_metadata(cJSON *root, cJSON *phases)
{
    cJSON *workload = cJSON_AddObjectToObject(root, "workload");
    cJSON_AddStringToObject(workload, "receive_words",
                            "list 0, paddle sender, average skill, 2 min, recognition 2 s, "
                            "say after on, setup not saved");
    cJSON_AddStringToObject(workload, "send_injection",
                            "virtual straight key on input 1 tip; no GPIO driven");
    cJSON_AddStringToObject(workload, "send_text", SEND_TEXT);
    cJSON_AddNumberToObject(workload, "send_wpm", s_pt->config.send_wpm);
    cJSON_AddStringToObject(workload, "settings_walk",
                            "Keyer, Speed, Sidetone, Device, Appearance, Time, Prosigns; "
                            "each opened then cancelled, nothing saved");

    cJSON *fixtures = cJSON_AddArrayToObject(root, "fixtures");
    cJSON *book = cJSON_CreateObject();
    cJSON_AddStringToObject(book, "role", "receive_book (stored last book, saved position)");
    cJSON_AddStringToObject(book, "path", s_pt->book_path);
    cJSON_AddNumberToObject(book, "size_bytes", (double)s_pt->book_size);
    char crc[16];
    snprintf(crc, sizeof(crc), "%08lx", (unsigned long)s_pt->book_crc32);
    cJSON_AddStringToObject(book, "crc32", crc);
    cJSON_AddStringToObject(book, "positions", "BOOK_POSITION events at each P04 start and end");
    cJSON_AddItemToArray(fixtures, book);

    const power_test_phase_t *settle = power_test_plan_settle();
    cJSON *entry = cJSON_CreateObject();
    cJSON_AddStringToObject(entry, "code", settle->code);
    cJSON_AddNumberToObject(entry, "duration_s", settle->duration_s);
    cJSON_AddBoolToObject(entry, "measured", settle->measured);
    cJSON_AddItemToArray(phases, entry);
    for (size_t i = 0; i < power_test_plan_cycle_phase_count(); i++) {
        const power_test_phase_t *phase = power_test_plan_cycle_phase(i);
        entry = cJSON_CreateObject();
        cJSON_AddStringToObject(entry, "code", phase->code);
        cJSON_AddNumberToObject(entry, "duration_s", phase->duration_s);
        cJSON_AddBoolToObject(entry, "measured", phase->measured);
        cJSON_AddItemToArray(phases, entry);
    }
}

static bool write_metadata(void)
{
    char utc[48];
    utc_now(utc, sizeof(utc), NULL);
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "result_schema_version", RESULT_SCHEMA_VERSION);
    cJSON_AddStringToObject(root, "run_id", s_pt->config.run_id);
    cJSON_AddStringToObject(root, "profile", s_pt->config.profile);
    cJSON_AddStringToObject(root, "status", "in_progress");
    cJSON_AddStringToObject(root, "start_utc", utc);
    cJSON_AddBoolToObject(root, "rtc_valid", board_rtc_time_is_valid());
    if (s_sd_stall_noinit == SD_STALL_MAGIC) {
        // The previous run, since the last power-on, failed with a card write
        // that never returned (E06 SDW).
        cJSON_AddBoolToObject(root, "previous_run_sd_stall", true);
        s_sd_stall_noinit = 0;
    }
    cJSON_AddStringToObject(root, "time_base", "UTC; mono_ms is milliseconds since boot");

    cJSON *firmware = cJSON_AddObjectToObject(root, "firmware");
    cJSON_AddStringToObject(firmware, "version", ui_app_firmware_version());
    cJSON_AddStringToObject(firmware, "app_version", app->version);
    cJSON_AddStringToObject(firmware, "build_date", app->date);
    cJSON_AddStringToObject(firmware, "build_time", app->time);
    cJSON_AddStringToObject(firmware, "idf_version", esp_get_idf_version());
    cJSON_AddStringToObject(firmware, "board_profile", "elecrow");
    cJSON_AddStringToObject(firmware, "build", "power-test (MORSESCOUT_POWER_TEST)");

    cJSON_AddItemToObject(root, "config", config_json());
    cJSON_AddStringToObject(root, "config_sha256", s_pt->config_sha256);

    cJSON *conditions = cJSON_AddObjectToObject(root, "conditions");
    cJSON_AddBoolToObject(conditions, "battery_fitted", s_pt->config.battery_fitted);
    const char *power = "USB through an external inline tester; no battery";
    if (charge_profile()) {
        power = "USB charger with the battery fitted and charging; the battery is isolated "
                "from the board load while USB is present";
    } else if (battery_run()) {
        power = "USB with the battery fitted, then battery only after the operator unplugs "
                "USB in P00 UNPL; runs until shutdown or the safety limit";
    } else if (c6_headroom()) {
        power = "battery only through the configured INA219 shunt";
    } else if (sensor_check()) {
        power = "USB through an external inline tester; the cell is connected to the "
                "INA219 during P02 CONN";
    } else if (s_pt->config.battery_fitted) {
        power = "USB with the battery fitted; the operator may unplug USB";
    }
    cJSON_AddStringToObject(conditions, "power", power);
    if (s_pt->usb.active) {
        cJSON_AddStringToObject(conditions, "usb_input",
                                "INA219 USB input module at 0x41 in VBUS (TF-FR-017B); the "
                                "board sees the supply voltage less the shunt drop, about "
                                "45-90 mV at typical currents");
    }
    if (load_matrix()) {
        cJSON_AddStringToObject(conditions, "brightness_policy",
                                "automatic 0,25,50,75,100 percent at every activity");
        cJSON_AddStringToObject(conditions, "wifi_policy",
                                "automatic off/on pair at every brightness; original setting restored");
    } else if (c6_headroom()) {
        cJSON_AddStringToObject(conditions, "wifi_policy",
                                "alternating cold starts with 0 ms and 1000 ms post-transport settling");
        cJSON_AddNumberToObject(conditions, "brightness_requested_pct",
                                s_pt->config.brightness_percent);
    } else {
        cJSON_AddNumberToObject(conditions, "brightness_requested_pct",
                                s_pt->config.brightness_percent);
    }
    cJSON_AddNumberToObject(conditions, "brightness_user_setting_pct",
                            s_pt->original_settings.device.brightness);
    cJSON_AddNumberToObject(conditions, "master_volume_start_pct",
                            s_pt->original_settings.device.volume);
    cJSON_AddStringToObject(conditions, "audio",
                            workload_profile() ? "enabled" : "not used (main screen only)");
    if (!load_matrix() && !c6_headroom()) cJSON_AddStringToObject(conditions, "wifi_policy",
                            charge_profile()
                                ? "radio stopped at run start; the user's Wi-Fi setting is "
                                  "not changed (section 4.3)"
                            : !workload_profile()
                                ? "not requested by the harness"
                                : "connected and idle; continue on association failure "
                                  "(TF-FR-024)");
    cJSON_AddBoolToObject(conditions, "wifi_enabled_by_user", wifi_manager_is_enabled());
    cJSON_AddStringToObject(conditions, "seed_note",
                            "recorded only; activities use their normal random selection");

    uint32_t limit_s = power_test_plan_safety_limit_s(&s_pt->config);
    if (limit_s > 0) cJSON_AddNumberToObject(root, "safety_limit_s", limit_s);
    if (s_pt->start_stc8_ok) {
        cJSON *start = cJSON_AddObjectToObject(root, "stc8_at_start");
        cJSON_AddNumberToObject(start, "mv", s_pt->start_stc8.voltage_mv);
        cJSON_AddNumberToObject(start, "pct", s_pt->start_stc8.estimated_percent);
        cJSON_AddNumberToObject(start, "charge_state", s_pt->start_stc8.charge_state);
    }
    cJSON *phases = cJSON_AddArrayToObject(root, "phases");
    if (c6_headroom()) {
        for (size_t i = 0; i < C6_HEADROOM_PHASE_COUNT; i++) {
            add_phase_entry(phases, &C6_HEADROOM_PHASES[i],
                            i == 1 ? "cold start with no additional settling" :
                            i == 4 ? "cold start with 1000 ms settling after transport ready" : NULL);
        }
    } else if (sensor_check()) {
        for (size_t i = 0; i < power_test_plan_sensor_check_phase_count(); i++) {
            add_phase_entry(phases, power_test_plan_sensor_check_phase(i),
                            i == POWER_TEST_SENSOR_CHECK_CONN
                                ? "ends when charge current is seen; duration is the timeout"
                                : NULL);
        }
    } else if (charge_profile()) {
        for (size_t i = 0; i < power_test_plan_charge_phase_count(); i++) {
            add_phase_entry(phases, power_test_plan_charge_phase(i),
                            i == POWER_TEST_CHARGE_CHG
                                ? "ends when the STC8 reports Full for 5 s; bounded by the "
                                  "safety limit"
                                : NULL);
        }
    } else {
        if (battery_run()) {
            add_phase_entry(phases, power_test_plan_battery_window(0),
                            "baseline on USB before the unplug prompt");
            add_phase_entry(phases, power_test_plan_battery_window(1),
                            "ends at the detected unplug; duration is the timeout");
        }
        add_workload_metadata(root, phases);
        if (battery_run()) {
            cJSON_AddStringToObject(root, "battery_schedule",
                                    "canonical cycles P01-P07 repeat from the unplug until "
                                    "shutdown, cancellation or the safety limit; the P00 SETL "
                                    "entry is not used");
        }
    }

    cJSON *streams = cJSON_AddObjectToObject(root, "streams");
    cJSON_AddStringToObject(streams, "events.csv", EVENTS_HEADER);
    cJSON_AddStringToObject(streams, "samples.csv", SAMPLES_HEADER);
    if (battery_run() || c6_headroom()) {
        cJSON_AddStringToObject(streams, "burst.csv", BURST_HEADER);
        cJSON_AddStringToObject(streams, "burst_units",
                                c6_headroom()
                                    ? "every 100 ms INA219 poll; stage is the C6 sequence phase; "
                                      "STC8 fields refresh once per second"
                                    : "every 100 ms channel poll from 5 s before to 120 s after the "
                                      "detected unplug; stage pre or post; same units as samples.csv; "
                                      "stc8_* from the STC8 read at that poll");
    }
    cJSON_AddStringToObject(streams, "units",
                            "utc ISO-8601 Z; utc_epoch_s seconds; mono_ms ms since boot; "
                            "*_pct percent; wifi_rssi_dbm dBm; stc8_mv millivolts; *_b bytes; "
                            "bat_shunt_uv microvolts (raw); bat_bus_mv, bat_cell_mv "
                            "millivolts; bat_ma milliamps at the sample, bat_ma_mean mean "
                            "since the previous sample, both positive = discharge; "
                            "bat_*_mah, bat_*_mwh cumulative discharge and charge; "
                            "ina_gap_ms cumulative time excluded after failed reads. "
                            "With battery_fitted=false the STC8 columns are charger-side "
                            "readings, not battery data. ina219_detected=1 when the run uses "
                            "the current channel; the bat_* columns are empty otherwise, and "
                            "the instantaneous ones are empty after a failed read. "
                            "usb_detected=1 when the run uses the USB input channel "
                            "(TF-FR-017B): usb_shunt_uv microvolts (raw); usb_bus_mv board-side "
                            "millivolts; usb_ma at the sample and usb_ma_mean since the "
                            "previous sample, positive = charger to board; usb_mw_mean mean "
                            "board-side power since the previous sample; usb_in_mah, "
                            "usb_in_mwh cumulative input (reverse totals in summary.json); "
                            "usb_gap_ms cumulative time excluded after failed reads. "
                            "est_* is the battery estimator after its latest 2 s step, as "
                            "shown on the title bar: est_displayed_pct empty until the "
                            "first estimate; est_ppm estimate in parts per million of the "
                            "Full-to-empty charge; est_source 0 unknown, 1 battery, 2 "
                            "charging, 3 full; est_anchor last anchor name; est_bound_pct "
                            "active voltage bound or empty; est_model_mw, est_model_ma "
                            "model input of the step; est_low 0 none, 1 warning, 2 "
                            "critical. All est_* columns are empty without an estimator.");

    cJSON *sensor = cJSON_AddObjectToObject(root, "current_sensor");
    cJSON_AddStringToObject(sensor, "type", s_pt->bat.active ? "ina219" : "none");
    cJSON_AddBoolToObject(sensor, "detected_at_boot", s_ina219_detected);
    if (s_pt->bat.active) {
        cJSON_AddNumberToObject(sensor, "address", POWER_TEST_INA219_ADDRESS);
        cJSON_AddNumberToObject(sensor, "config_register", POWER_TEST_INA219_CONFIG);
        cJSON_AddNumberToObject(sensor, "shunt_uohm", s_pt->config.shunt_uohm);
        cJSON_AddNumberToObject(sensor, "shunt_offset_uv", s_pt->config.shunt_offset_uv);
        cJSON_AddStringToObject(sensor, "wiring",
                                "VIN+ to the cell, VIN- to J3 VBAT; positive current = "
                                "discharge; bat_cell_mv = bus + shunt voltage");
        cJSON_AddStringToObject(sensor, "integration",
                                "read every 100 ms (68 ms averaged conversions), trapezoid "
                                "rule; estimated charge, not true coulomb counting");
    }
    cJSON *usb = cJSON_AddObjectToObject(root, "usb_sensor");
    cJSON_AddStringToObject(usb, "type", s_pt->usb.active ? "ina219" : "none");
    cJSON_AddBoolToObject(usb, "detected_at_boot", s_usb_detected);
    if (s_pt->usb.active) {
        cJSON_AddNumberToObject(usb, "address", POWER_TEST_INA219_USB_ADDRESS);
        cJSON_AddNumberToObject(usb, "config_register", POWER_TEST_INA219_CONFIG);
        cJSON_AddNumberToObject(usb, "shunt_uohm", s_pt->config.usb_shunt_uohm);
        cJSON_AddNumberToObject(usb, "shunt_offset_uv", s_pt->config.usb_shunt_offset_uv);
        cJSON_AddStringToObject(usb, "wiring",
                                "VBUS only: VIN+ to the charger side, VIN- to the board; "
                                "positive current = charger to board; power at the board "
                                "side (usb_bus_mv)");
        cJSON_AddStringToObject(usb, "integration",
                                "read every 100 ms with the battery channel, trapezoid rule");
        cJSON_AddStringToObject(usb, "trust",
                                "logged reference for input energy; read about 3% below "
                                "the external meter in check-2026-11-15-a, accepted "
                                "(calibration closed)");
    }
    bool ok = write_json_file("meta.json", root);
    cJSON_Delete(root);
    return ok;
}

// One sensor-check phase's USB input means (section 4.4, TF-FR-017B).
static void add_usb_phase(cJSON *parent, const char *name, const power_test_stat_t *ua,
                          const power_test_stat_t *uw, const power_test_stat_t *mv)
{
    cJSON *phase = cJSON_AddObjectToObject(parent, name);
    cJSON_AddNumberToObject(phase, "readings", ua->count);
    if (ua->count == 0) return;
    cJSON_AddNumberToObject(phase, "mean_ma", (double)power_test_stat_mean(ua) / 1000.0);
    cJSON_AddNumberToObject(phase, "mean_mw", (double)power_test_stat_mean(uw) / 1000.0);
    cJSON_AddNumberToObject(phase, "mean_mv", power_test_stat_mean(mv));
}

// The logged gain check (section 4.4) and the USB channel's own tester check
// (TF-FR-017B requirement 6).
static void add_usb_check(cJSON *check, int32_t battery_charge_ua)
{
    cJSON *usb = cJSON_AddObjectToObject(check, "usb");
    add_usb_phase(usb, "zero", &s_pt->usb_zero_ua, &s_pt->usb_zero_uw, &s_pt->usb_zero_mv);
    add_usb_phase(usb, "gain", &s_pt->usb_gain_ua, &s_pt->usb_gain_uw, &s_pt->usb_gain_mv);
    cJSON_AddStringToObject(usb, "tester_check",
                            "zero.mean_ma and gain.mean_ma must match the USB tester's current "
                            "in P01 ZERO and P04 GAIN within 2% plus its resolution");
    if (s_pt->usb_zero_ua.count == 0 || s_pt->usb_gain_ua.count == 0) return;
    int32_t input_ua = power_test_charger_input_ua(power_test_stat_mean(&s_pt->usb_zero_uw),
                                                   power_test_stat_mean(&s_pt->usb_gain_uw),
                                                   power_test_stat_mean(&s_pt->usb_gain_mv));
    cJSON_AddNumberToObject(usb, "charger_input_ma", (double)input_ua / 1000.0);
    if (battery_charge_ua > 0 && input_ua > 0) {
        cJSON_AddNumberToObject(usb, "gain_ratio",
                                (double)battery_charge_ua / (double)input_ua);
        cJSON_AddStringToObject(usb, "gain_rule",
                                "battery mean_charge_ma / charger_input_ma; outside 0.98-1.02, "
                                "use shunt_uohm x gain_ratio in later configurations");
    }
}

static void add_channel_summary(cJSON *root)
{
    const power_test_meter_t *m = &s_pt->bat.meter;
    cJSON *channel = cJSON_AddObjectToObject(root, "current_channel");
    cJSON_AddNumberToObject(channel, "read_errors", m->read_errors);
    cJSON_AddNumberToObject(channel, "integrated_ms", m->integrated_ms);
    cJSON_AddNumberToObject(channel, "gap_ms", m->gap_ms);
    cJSON_AddNumberToObject(channel, "max_gap_ms", m->max_gap_ms);
    cJSON_AddNumberToObject(channel, "discharge_mah",
                            (double)power_test_ua_ms_to_uah(m->discharge_ua_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "charge_mah",
                            (double)power_test_ua_ms_to_uah(m->charge_ua_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "discharge_mwh",
                            (double)power_test_nw_ms_to_uwh(m->discharge_nw_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "charge_mwh",
                            (double)power_test_nw_ms_to_uwh(m->charge_nw_ms) / 1000.0);
    if (!sensor_check()) return;

    cJSON *check = cJSON_AddObjectToObject(root, "sensor_check");
    const power_test_stat_t *zero = &s_pt->zero_shunt_uv;
    cJSON *z = cJSON_AddObjectToObject(check, "zero");
    cJSON_AddNumberToObject(z, "readings", zero->count);
    if (zero->count > 0) {
        cJSON_AddNumberToObject(z, "mean_uv", (double)zero->sum / (double)zero->count);
        cJSON_AddNumberToObject(z, "min_uv", zero->min);
        cJSON_AddNumberToObject(z, "max_uv", zero->max);
        cJSON_AddNumberToObject(z, "shunt_offset_uv_to_enter", power_test_stat_mean(zero));
    }
    cJSON_AddBoolToObject(check, "cell_connected", s_pt->cell_connected);
    const power_test_stat_t *gain = &s_pt->gain_shunt_uv;
    int32_t battery_charge_ua = 0;
    cJSON *g = cJSON_AddObjectToObject(check, "gain");
    cJSON_AddNumberToObject(g, "readings", gain->count);
    if (gain->count > 0 && zero->count > 0) {
        int32_t offset = power_test_stat_mean(zero);
        int32_t current = power_test_current_ua(power_test_stat_mean(gain), offset,
                                                s_pt->config.shunt_uohm);
        battery_charge_ua = -current;
        cJSON_AddNumberToObject(g, "offset_applied_uv", offset);
        cJSON_AddNumberToObject(g, "mean_shunt_uv", (double)gain->sum / (double)gain->count);
        cJSON_AddNumberToObject(g, "mean_charge_ma", (double)-current / 1000.0);
        cJSON_AddNumberToObject(g, "mean_cell_mv", power_test_stat_mean(&s_pt->gain_cell_mv));
        cJSON_AddStringToObject(g, "check",
                                "compare mean_charge_ma with (P04 GAIN mean W - P01 ZERO mean "
                                "W) / P04 GAIN mean V from the USB tester (runbook section 7)");
    }
    if (s_pt->usb.active) add_usb_check(check, battery_charge_ua);
}

static void add_usb_summary(cJSON *root)
{
    const power_test_meter_t *m = &s_pt->usb.meter;
    cJSON *channel = cJSON_AddObjectToObject(root, "usb_channel");
    cJSON_AddNumberToObject(channel, "read_errors", m->read_errors);
    cJSON_AddNumberToObject(channel, "integrated_ms", m->integrated_ms);
    cJSON_AddNumberToObject(channel, "gap_ms", m->gap_ms);
    cJSON_AddNumberToObject(channel, "max_gap_ms", m->max_gap_ms);
    cJSON_AddNumberToObject(channel, "input_mah",
                            (double)power_test_ua_ms_to_uah(m->discharge_ua_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "input_mwh",
                            (double)power_test_nw_ms_to_uwh(m->discharge_nw_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "reverse_mah",
                            (double)power_test_ua_ms_to_uah(m->charge_ua_ms) / 1000.0);
    cJSON_AddNumberToObject(channel, "reverse_mwh",
                            (double)power_test_nw_ms_to_uwh(m->charge_nw_ms) / 1000.0);
}

static void add_stc8(cJSON *parent, const char *name, bool ok,
                     const board_battery_state_t *state)
{
    if (!ok) return;
    cJSON *o = cJSON_AddObjectToObject(parent, name);
    cJSON_AddNumberToObject(o, "mv", state->voltage_mv);
    cJSON_AddNumberToObject(o, "pct", state->estimated_percent);
    cJSON_AddNumberToObject(o, "charge_state", state->charge_state);
}

// Charge-to-full results (section 4.3) and the passive gain cross-check of
// the battery channel against the USB channel.
static void add_charge_summary(cJSON *root)
{
    cJSON *charge = cJSON_AddObjectToObject(root, "charge");
    add_stc8(charge, "stc8_at_start", s_pt->start_stc8_ok, &s_pt->start_stc8);
    cJSON_AddBoolToObject(charge, "start_was_full",
                          s_pt->start_stc8_ok &&
                              s_pt->start_stc8.charge_state == BOARD_BATTERY_CHARGE_FULL);
    cJSON_AddBoolToObject(charge, "full_reported", s_pt->full_reported);
    if (s_pt->full_reported) {
        cJSON_AddNumberToObject(charge, "full_after_s",
                                (double)((s_pt->full_us - s_pt->run_start_us) / 1000000));
        if (s_pt->bat.active) {
            cJSON_AddNumberToObject(charge, "full_charge_ma",
                                    (double)-s_pt->full_bat_ua / 1000.0);
            cJSON_AddNumberToObject(charge, "full_cell_mv", s_pt->full_cell_mv);
            if (s_pt->last_chg_ok) {
                cJSON *last = cJSON_AddObjectToObject(charge, "last_charging");
                cJSON_AddNumberToObject(last, "before_full_ms",
                                        (double)((s_pt->full_us - s_pt->last_chg_us) / 1000));
                cJSON_AddNumberToObject(last, "charge_ma",
                                        (double)-s_pt->last_chg_bat_ua / 1000.0);
                cJSON_AddNumberToObject(last, "cell_mv", s_pt->last_chg_cell_mv);
            }
        }
    }
    add_stc8(charge, "stc8_at_end", s_pt->stc8_ok, &s_pt->stc8);
    if (!s_pt->bat.active || !s_pt->usb.active || s_pt->chg_bat_ua.count == 0 ||
        s_pt->full_usb_uw.count == 0) {
        return;
    }
    cJSON *x = cJSON_AddObjectToObject(charge, "gain_cross_check");
    int32_t bat_ua = -power_test_stat_mean(&s_pt->chg_bat_ua);
    int32_t input_ua = power_test_charger_input_ua(power_test_stat_mean(&s_pt->full_usb_uw),
                                                   power_test_stat_mean(&s_pt->chg_usb_uw),
                                                   power_test_stat_mean(&s_pt->chg_usb_mv));
    cJSON_AddNumberToObject(x, "readings", s_pt->chg_bat_ua.count);
    cJSON_AddNumberToObject(x, "battery_charge_ma", (double)bat_ua / 1000.0);
    cJSON_AddNumberToObject(x, "board_only_mw",
                            (double)power_test_stat_mean(&s_pt->full_usb_uw) / 1000.0);
    cJSON_AddNumberToObject(x, "charger_input_ma", (double)input_ua / 1000.0);
    if (input_ua > 0) {
        cJSON_AddNumberToObject(x, "ratio", (double)bat_ua / (double)input_ua);
    }
    cJSON_AddStringToObject(x, "note",
                            "P01 CHG means: battery charge current against (USB power - P02 "
                            "FULL board-only power) / USB voltage; reported, not a gate");
}

// Battery run results (section 5).
static void add_battery_summary(cJSON *root)
{
    cJSON *b = cJSON_AddObjectToObject(root, "battery_run");
    add_stc8(b, "stc8_at_start", s_pt->start_stc8_ok, &s_pt->start_stc8);
    // Evidence needs Full at the unplug itself (within UNPLUG_FULL_WINDOW_MS);
    // switching the board on can restart the charger, so the start state
    // alone does not decide it.
    bool from_full = s_pt->unplugged && s_pt->unplug_stc8_full &&
                     strcmp(s_pt->unplug_source, "timeout") != 0;
    cJSON_AddBoolToObject(b, "full_before_unplug", s_pt->full_before_unplug);
    cJSON_AddBoolToObject(b, "unplug_from_full_evidence", from_full);
    cJSON_AddBoolToObject(b, "unplugged", s_pt->unplugged);
    if (s_pt->unplugged) {
        cJSON_AddStringToObject(b, "unplug_source", s_pt->unplug_source);
        cJSON_AddNumberToObject(b, "unplug_after_ms",
                                (double)((s_pt->unplug_us - s_pt->run_start_us) / 1000));
    }
    cJSON_AddNumberToObject(b, "burst_rows", s_pt->burst_rows);
    cJSON_AddNumberToObject(b, "usb_plug_events", s_pt->usb_plug_events);
    cJSON_AddBoolToObject(b, "low_voltage_reached", s_pt->low_voltage);
    add_stc8(b, "stc8_at_end", s_pt->stc8_ok, &s_pt->stc8);
}

static void write_summary(const char *disposition, const char *reason)
{
    char utc[48];
    utc_now(utc, sizeof(utc), NULL);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "result_schema_version", RESULT_SCHEMA_VERSION);
    cJSON_AddStringToObject(root, "run_id", s_pt->config.run_id);
    cJSON_AddStringToObject(root, "disposition", disposition);
    if (reason != NULL) cJSON_AddStringToObject(root, "reason", reason);
    cJSON_AddStringToObject(root, "end_utc", utc);
    cJSON_AddStringToObject(root, "profile", s_pt->config.profile);
    cJSON_AddNumberToObject(root, "phases_completed", (double)s_pt->phases_completed);
    if (charge_profile()) add_charge_summary(root);
    if (battery_run()) add_battery_summary(root);
    if (workload_profile()) {
        uint32_t cycles = load_matrix()
                              ? s_pt->config.cycles * power_test_plan_matrix_condition_count()
                              : battery_run() ? s_pt->cycles_completed : s_pt->config.cycles;
        if (!battery_run()) cJSON_AddNumberToObject(root, "cycles_configured", cycles);
        if (load_matrix()) cJSON_AddNumberToObject(root, "matrix_repeats_configured",
                                                   s_pt->config.cycles);
        cJSON_AddNumberToObject(root, "cycles_completed", s_pt->cycles_completed);
        cJSON *wifi = cJSON_AddArrayToObject(root, "wifi_associated_by_cycle");
        for (uint32_t c = 1; c <= cycles && c < 101; c++) {
            cJSON_AddItemToArray(wifi, cJSON_CreateBool(s_pt->wifi_associated[c] != 0));
        }
        cJSON_AddBoolToObject(root, "wifi_associated_during_settle",
                              s_pt->wifi_associated[0] != 0);
    }
    if (s_pt->bat.active) add_channel_summary(root);
    if (s_pt->usb.active) add_usb_summary(root);
    cJSON_AddNumberToObject(root, "samples", s_pt->sample_seq);
    cJSON_AddNumberToObject(root, "events", s_pt->event_seq);
    cJSON_AddNumberToObject(root, "sd_errors", s_pt->sd_errors);
    cJSON_AddNumberToObject(root, "sd_syncs", s_pt->syncs);
    cJSON_AddNumberToObject(root, "morse_input_drops",
                            morse_input_event_drop_count() - s_pt->morse_drops_start);
    cJSON_AddNumberToObject(root, "heap_min_free_b", (double)s_pt->heap_min_free);
    cJSON_AddNumberToObject(root, "last_durable_sample", s_pt->last_durable_sample_seq);
    if (!write_json_file("summary.json", root)) {
        ESP_LOGE(TAG, "summary.json could not be written");
    }
    cJSON_Delete(root);
}

// Records a run that never started. Writes only into a directory this call
// creates, so an earlier run is never overwritten (TF-FR-004).
static void record_rejection(const char *code, const char *reason)
{
    ESP_LOGE(TAG, "Run rejected (%s): %s", code, reason);
    if (s_pt->config.run_id[0] == '\0') {
        // No run folder without a run_id: leave the reason next to the
        // configuration so it can be read without the serial console.
        FILE *file = fopen(BENCH_DIR "/rejected.json", "w");
        if (file != NULL) {
            fprintf(file,
                    "{\n  \"result_schema_version\": %d,\n  \"run_id\": null,\n"
                    "  \"disposition\": \"rejected\",\n  \"code\": \"%s\",\n"
                    "  \"reason\": \"%s\"\n}\n",
                    RESULT_SCHEMA_VERSION, code, reason);
            fclose(file);
        }
        return;
    }
    snprintf(s_pt->dir, sizeof(s_pt->dir), RESULTS_DIR "/%s", s_pt->config.run_id);
    mkdir(BENCH_DIR, 0775);
    mkdir(RESULTS_DIR, 0775);
    if (mkdir(s_pt->dir, 0775) != 0) return;
    char text[256];
    snprintf(text, sizeof(text),
             "{\n  \"result_schema_version\": %d,\n  \"run_id\": \"%s\",\n"
             "  \"disposition\": \"rejected\",\n  \"code\": \"%s\",\n  \"reason\": \"%s\"\n}\n",
             RESULT_SCHEMA_VERSION, s_pt->config.run_id, code, reason);
    (void)write_text_file("summary.json", text);
}

// ---------------------------------------------------------------------------
// Sampler
// ---------------------------------------------------------------------------

static const char *wifi_state_name(ui_wifi_conn_state_t state)
{
    switch (state) {
    case UI_WIFI_CONN_IDLE: return "idle";
    case UI_WIFI_CONN_CONNECTING: return "connecting";
    case UI_WIFI_CONN_CONNECTED: return "associated";
    case UI_WIFI_CONN_FAILED: return "failed";
    case UI_WIFI_CONN_RETRY_WAIT: return "retry_wait";
    }
    return "unknown";
}

// Mean current (uA) and mean power (uW) of a channel since the previous
// sample, positive in the channel's positive direction; false when no time
// was integrated. Advances the channel's sample marks. Called with `lock` held.
static bool channel_means(channel_t *ch, int32_t *mean_ua, int32_t *mean_uw)
{
    const power_test_meter_t *m = &ch->meter;
    int64_t net_ua_ms = m->discharge_ua_ms - m->charge_ua_ms;
    int64_t net_nw_ms = m->discharge_nw_ms - m->charge_nw_ms;
    uint32_t span_ms = m->integrated_ms - ch->sample_integrated_ms;
    if (span_ms > 0) {
        *mean_ua = (int32_t)((net_ua_ms - ch->sample_net_ua_ms) / (int64_t)span_ms);
        *mean_uw = (int32_t)((net_nw_ms - ch->sample_net_nw_ms) / (int64_t)span_ms / 1000);
    }
    ch->sample_net_ua_ms = net_ua_ms;
    ch->sample_net_nw_ms = net_nw_ms;
    ch->sample_integrated_ms = m->integrated_ms;
    return span_ms > 0;
}

// Battery-channel sample columns from the sampler's latest reading and meter.
// Called with `lock` held.
static void channel_fields(char *out, size_t size)
{
    channel_t *ch = &s_pt->bat;
    if (!ch->active) {
        snprintf(out, size, "0,,,,,,,,,,,");
        return;
    }
    char instant[64] = ",,,";
    if (ch->latest_ok) {
        char current[16];
        format_ma(current, sizeof(current), ch->latest.current_ua);
        snprintf(instant, sizeof(instant), "%ld,%ld,%ld,%s", (long)ch->latest.shunt_uv,
                 (long)ch->latest.bus_mv, (long)ch->latest.cell_mv, current);
    }
    int32_t mean_ua = 0, mean_uw = 0;
    char mean[16] = "";
    if (channel_means(ch, &mean_ua, &mean_uw)) format_ma(mean, sizeof(mean), mean_ua);
    const power_test_meter_t *m = &ch->meter;
    char dis_mah[24], chg_mah[24], dis_mwh[24], chg_mwh[24];
    format_milli(dis_mah, sizeof(dis_mah), power_test_ua_ms_to_uah(m->discharge_ua_ms));
    format_milli(chg_mah, sizeof(chg_mah), power_test_ua_ms_to_uah(m->charge_ua_ms));
    format_milli(dis_mwh, sizeof(dis_mwh), power_test_nw_ms_to_uwh(m->discharge_nw_ms));
    format_milli(chg_mwh, sizeof(chg_mwh), power_test_nw_ms_to_uwh(m->charge_nw_ms));
    snprintf(out, size, "1,%s,%s,%s,%s,%s,%s,%lu,%lu", instant, mean, dis_mah, chg_mah,
             dis_mwh, chg_mwh, (unsigned long)m->read_errors, (unsigned long)m->gap_ms);
}

// USB-channel sample columns (TF-FR-017B requirement 5). Called with `lock`
// held.
static void usb_fields(char *out, size_t size)
{
    channel_t *ch = &s_pt->usb;
    if (!ch->active) {
        snprintf(out, size, "0,,,,,,,,,");
        return;
    }
    char instant[48] = ",,";
    if (ch->latest_ok) {
        char current[16];
        format_ma(current, sizeof(current), ch->latest.current_ua);
        snprintf(instant, sizeof(instant), "%ld,%ld,%s", (long)ch->latest.shunt_uv,
                 (long)ch->latest.bus_mv, current);
    }
    int32_t mean_ua = 0, mean_uw = 0;
    char mean_ma[16] = "", mean_mw[24] = "";
    if (channel_means(ch, &mean_ua, &mean_uw)) {
        format_ma(mean_ma, sizeof(mean_ma), mean_ua);
        format_milli(mean_mw, sizeof(mean_mw), mean_uw);
    }
    const power_test_meter_t *m = &ch->meter;
    char in_mah[24], in_mwh[24];
    format_milli(in_mah, sizeof(in_mah), power_test_ua_ms_to_uah(m->discharge_ua_ms));
    format_milli(in_mwh, sizeof(in_mwh), power_test_nw_ms_to_uwh(m->discharge_nw_ms));
    snprintf(out, size, "1,%s,%s,%s,%s,%s,%lu,%lu", instant, mean_ma, mean_mw, in_mah, in_mwh,
             (unsigned long)m->read_errors, (unsigned long)m->gap_ms);
}

static bool in_sensor_check_phase(const char *phase, size_t index)
{
    return sensor_check() && phase == power_test_plan_sensor_check_phase(index)->code;
}

// Reads the configured current channels at the sampler poll (TF-FR-017A
// requirement 5, TF-FR-017B requirement 4).
static void channel_poll(uint32_t now_ms)
{
    power_test_ina219_reading_t reading = { 0 };
    power_test_ina219_reading_t usb = { 0 };
    bool ok = s_pt->bat.active && ina219_sample(&reading);
    bool usb_ok = s_pt->usb.active && usb_sample(&usb);
    const char *phase = NULL;
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    phase = s_pt->phase_code;
    if (s_pt->bat.active) {
        power_test_meter_add(&s_pt->bat.meter, now_ms, ok ? &reading : NULL);
        s_pt->bat.latest_ok = ok;
        if (ok) s_pt->bat.latest = reading;
        if (ok && in_sensor_check_phase(phase, POWER_TEST_SENSOR_CHECK_ZERO)) {
            power_test_stat_add(&s_pt->zero_shunt_uv, reading.shunt_uv);
        } else if (ok && in_sensor_check_phase(phase, POWER_TEST_SENSOR_CHECK_GAIN)) {
            power_test_stat_add(&s_pt->gain_shunt_uv, reading.shunt_uv);
            power_test_stat_add(&s_pt->gain_cell_mv, reading.cell_mv);
        }
    }
    if (s_pt->usb.active) {
        power_test_usb_meter_add(&s_pt->usb.meter, now_ms, usb_ok ? &usb : NULL);
        s_pt->usb.latest_ok = usb_ok;
        if (usb_ok) s_pt->usb.latest = usb;
        int32_t uw = power_test_power_uw(usb.bus_mv, usb.current_ua);
        if (usb_ok && in_sensor_check_phase(phase, POWER_TEST_SENSOR_CHECK_ZERO)) {
            power_test_stat_add(&s_pt->usb_zero_uw, uw);
            power_test_stat_add(&s_pt->usb_zero_mv, usb.bus_mv);
            power_test_stat_add(&s_pt->usb_zero_ua, usb.current_ua);
        } else if (usb_ok && in_sensor_check_phase(phase, POWER_TEST_SENSOR_CHECK_GAIN)) {
            power_test_stat_add(&s_pt->usb_gain_uw, uw);
            power_test_stat_add(&s_pt->usb_gain_mv, usb.bus_mv);
            power_test_stat_add(&s_pt->usb_gain_ua, usb.current_ua);
        }
    }
    xSemaphoreGive(s_pt->lock);
    if (in_sensor_check_phase(phase, POWER_TEST_SENSOR_CHECK_CONN) &&
        power_test_hold_update(&s_pt->cell_hold,
                               ok && reading.current_ua < POWER_TEST_CELL_CONNECTED_UA,
                               now_ms, POWER_TEST_CELL_CONNECTED_MS)) {
        s_pt->cell_connected = true;
    }
}

// One burst.csv row from the latest readings (TF-FR-009).
static void format_burst_row(char *out, size_t size, uint32_t now_ms, const char *stage)
{
    char bat[64] = ",,,";
    if (s_pt->bat.active && s_pt->bat.latest_ok) {
        char current[16];
        format_ma(current, sizeof(current), s_pt->bat.latest.current_ua);
        snprintf(bat, sizeof(bat), "%ld,%ld,%ld,%s", (long)s_pt->bat.latest.shunt_uv,
                 (long)s_pt->bat.latest.bus_mv, (long)s_pt->bat.latest.cell_mv, current);
    }
    char stc8[32] = ",,";
    if (s_pt->stc8_ok) {
        snprintf(stc8, sizeof(stc8), "%lu,%u,%d", (unsigned long)s_pt->stc8.voltage_mv,
                 (unsigned)s_pt->stc8.estimated_percent, (int)s_pt->stc8.charge_state);
    }
    char usb[48] = ",,";
    if (s_pt->usb.active && s_pt->usb.latest_ok) {
        char current[16];
        format_ma(current, sizeof(current), s_pt->usb.latest.current_ua);
        snprintf(usb, sizeof(usb), "%ld,%ld,%s", (long)s_pt->usb.latest.shunt_uv,
                 (long)s_pt->usb.latest.bus_mv, current);
    }
    snprintf(out, size, "%lu,%s,%s,%s,%s\n", (unsigned long)now_ms, stage, bat, stc8, usb);
}

static void burst_append(const char *row)
{
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    stream_append(&s_pt->burst, row);
    s_pt->burst_rows++;
    xSemaphoreGive(s_pt->lock);
}

// Records the unplug (TF-FR-009): event, burst window with the pre-roll, and
// one-second sampling for 30 minutes.
static void mark_unplug(int64_t now_us, const char *source)
{
    s_pt->unplug_us = now_us;
    s_pt->unplug_source = source;
    int64_t full_age_ms = s_pt->stc8_full_us > 0 ? (now_us - s_pt->stc8_full_us) / 1000 : -1;
    s_pt->unplug_stc8_full = full_age_ms >= 0 && full_age_ms <= UNPLUG_FULL_WINDOW_MS;
    s_pt->burst_until_us = now_us + (int64_t)POWER_TEST_BURST_S * 1000000;
    s_pt->fast_until_us = now_us + (int64_t)POWER_TEST_FAST_SAMPLING_S * 1000000;
    if (strcmp(source, "timeout") == 0) {
        log_event("UNPLUG_TIMEOUT", "no unplug detected within the window");
    } else {
        log_event("USB_UNPLUG", "source=%s stc8_state=%d full_age_ms=%lld", source,
                  s_pt->stc8_ok ? (int)s_pt->stc8.charge_state : -1, (long long)full_age_ms);
    }
    size_t count = s_pt->preroll_count;
    size_t first = (s_pt->preroll_next + POWER_TEST_BURST_PREROLL - count) %
                   POWER_TEST_BURST_PREROLL;
    for (size_t i = 0; s_pt->preroll != NULL && i < count; i++) {
        burst_append(s_pt->preroll + ((first + i) % POWER_TEST_BURST_PREROLL) * BURST_ROW_BYTES);
    }
    s_pt->unplugged = true;
}

// Battery-profile polling at every sampler poll: STC8 state, charge-state
// events, Full detection (section 4.3), unplug/replug detection and burst
// rows (TF-FR-009), low-voltage sync (TF-FR-018). Runs in the sampler task,
// which is the only writer of the channel readings it uses.
static void power_poll(int64_t now_us)
{
    uint32_t now_ms = (uint32_t)(now_us / 1000);
    bool fine = battery_run() && (s_pt->window_open || now_us < s_pt->burst_until_us);
    if (fine || now_us >= s_pt->next_stc8_us) {
        board_battery_state_t state;
        s_pt->stc8_ok = board_battery_get_state(&state) == ESP_OK;
        if (s_pt->stc8_ok) {
            if (s_pt->stc8_state_known && state.charge_state != s_pt->stc8_last_state) {
                log_event("CHARGE_STATE", "from=%d to=%d stc8_mv=%lu pct=%u",
                          (int)s_pt->stc8_last_state, (int)state.charge_state,
                          (unsigned long)state.voltage_mv, (unsigned)state.estimated_percent);
                s_pt->fast_until_us = now_us + (int64_t)POWER_TEST_FAST_SAMPLING_S * 1000000;
            }
            s_pt->stc8 = state;
            if (state.charge_state == POWER_TEST_STC8_FULL) s_pt->stc8_full_us = now_us;
            s_pt->stc8_last_state = state.charge_state;
            s_pt->stc8_state_known = true;
        }
        if (now_us >= s_pt->next_stc8_us) {
            s_pt->next_stc8_us = now_us + 1000000;
            if (charge_profile() && !s_pt->full_reported &&
                s_pt->phase_code == power_test_plan_charge_phase(POWER_TEST_CHARGE_CHG)->code &&
                power_test_hold_update(&s_pt->full_hold,
                                       s_pt->stc8_ok &&
                                           s_pt->stc8.charge_state == POWER_TEST_STC8_FULL,
                                       now_ms, POWER_TEST_FULL_HOLD_MS)) {
                s_pt->full_bat_ua = s_pt->bat.latest_ok ? s_pt->bat.latest.current_ua : 0;
                s_pt->full_cell_mv = s_pt->bat.latest_ok ? s_pt->bat.latest.cell_mv : 0;
                s_pt->full_us = now_us;
                s_pt->full_reported = true;
            }
        }
    }

    bool bat_ok = s_pt->bat.active && s_pt->bat.latest_ok;
    bool usb_ok = s_pt->usb.active && s_pt->usb.latest_ok;
    if (charge_profile() && bat_ok && !s_pt->full_reported &&
        s_pt->phase_code == power_test_plan_charge_phase(POWER_TEST_CHARGE_CHG)->code &&
        s_pt->bat.latest.current_ua <= -POWER_TEST_CHARGING_UA) {
        // The STC8 is polled once per second and the 5 s Full hold follows,
        // so the reading at FULL_REPORTED is after the charger stopped.
        s_pt->last_chg_ok = true;
        s_pt->last_chg_us = now_us;
        s_pt->last_chg_bat_ua = s_pt->bat.latest.current_ua;
        s_pt->last_chg_cell_mv = s_pt->bat.latest.cell_mv;
    }
    if (charge_profile() && bat_ok && usb_ok) {
        const char *phase = s_pt->phase_code;
        int32_t uw = power_test_power_uw(s_pt->usb.latest.bus_mv, s_pt->usb.latest.current_ua);
        if (phase == power_test_plan_charge_phase(POWER_TEST_CHARGE_CHG)->code) {
            power_test_stat_add(&s_pt->chg_bat_ua, s_pt->bat.latest.current_ua);
            power_test_stat_add(&s_pt->chg_usb_uw, uw);
            power_test_stat_add(&s_pt->chg_usb_mv, s_pt->usb.latest.bus_mv);
        } else if (phase == power_test_plan_charge_phase(POWER_TEST_CHARGE_FULL)->code) {
            power_test_stat_add(&s_pt->full_usb_uw, uw);
        }
    }
    if (c6_headroom()) {
        char row[BURST_ROW_BYTES];
        format_burst_row(row, sizeof(row), now_ms,
                         s_pt->phase_code != NULL ? s_pt->phase_code : "startup");
        burst_append(row);
        return;
    }
    if (!battery_run()) return;

    int32_t usb_ua = usb_ok ? s_pt->usb.latest.current_ua : 0;
    int32_t bat_ua = bat_ok ? s_pt->bat.latest.current_ua : 0;
    bool usb_low = power_test_hold_update(&s_pt->usb_low_hold,
                                          usb_ok && usb_ua < POWER_TEST_UNPLUG_USB_UA, now_ms,
                                          POWER_TEST_TRANSITION_HOLD_MS);
    bool bat_dis = power_test_hold_update(&s_pt->bat_dis_hold,
                                          bat_ok && bat_ua > POWER_TEST_DISCHARGE_UA, now_ms,
                                          POWER_TEST_TRANSITION_HOLD_MS);
    bool usb_high = power_test_hold_update(&s_pt->usb_high_hold,
                                           usb_ok && usb_ua > POWER_TEST_PLUG_USB_UA, now_ms,
                                           POWER_TEST_TRANSITION_HOLD_MS);
    if (bat_dis && !s_pt->bat_discharge_logged) {
        s_pt->bat_discharge_logged = true;
        char current[16];
        format_ma(current, sizeof(current), bat_ua);
        log_event("BAT_DISCHARGE", "current_ma=%s", current);
    }

    char row[BURST_ROW_BYTES];
    if (s_pt->window_open && !s_pt->unplugged) {
        if (s_pt->preroll != NULL) {
            format_burst_row(s_pt->preroll + s_pt->preroll_next * BURST_ROW_BYTES,
                             BURST_ROW_BYTES, now_ms, "pre");
            s_pt->preroll_next = (s_pt->preroll_next + 1) % POWER_TEST_BURST_PREROLL;
            if (s_pt->preroll_count < POWER_TEST_BURST_PREROLL) s_pt->preroll_count++;
        }
        const char *source = NULL;
        if (s_pt->usb.active) {
            if (usb_low) source = "usb";
        } else if (s_pt->bat.active && bat_dis) {
            source = "battery";
        }
        if (source == NULL && now_us >= s_pt->window_deadline_us) source = "timeout";
        if (source != NULL) mark_unplug(now_us, source);
        return;
    }
    if (!s_pt->unplugged) return;

    if (now_us < s_pt->burst_until_us) {
        format_burst_row(row, sizeof(row), now_ms, "post");
        burst_append(row);
    }
    // Later replugs and unplugs (TF-FR-009).
    if (usb_high && !s_pt->usb_present) {
        s_pt->usb_present = true;
        s_pt->usb_plug_events++;
        s_pt->fast_until_us = now_us + (int64_t)POWER_TEST_FAST_SAMPLING_S * 1000000;
        log_event("USB_PLUG", "usb_ma=%ld", (long)(usb_ua / 1000));
    } else if (usb_low && s_pt->usb_present) {
        s_pt->usb_present = false;
        s_pt->fast_until_us = now_us + (int64_t)POWER_TEST_FAST_SAMPLING_S * 1000000;
        log_event("USB_UNPLUG", "source=usb repeat=1");
    }
    int32_t cell_mv = bat_ok ? s_pt->bat.latest.cell_mv
                             : (s_pt->stc8_ok ? (int32_t)s_pt->stc8.voltage_mv : 0);
    if (!s_pt->low_voltage && !s_pt->usb_present && cell_mv > 0 &&
        cell_mv < POWER_TEST_LOW_VOLTAGE_MV) {
        s_pt->low_voltage = true;
        log_event("LOW_VOLTAGE", "cell_mv=%ld sync_s=%u", (long)cell_mv,
                  (unsigned)POWER_TEST_LOW_VOLTAGE_SYNC_S);
    }
}

static void take_sample(void)
{
    char utc[48];
    int64_t epoch_s = 0;
    utc_now(utc, sizeof(utc), &epoch_s);

    ui_wifi_conn_state_t wifi = UI_WIFI_CONN_IDLE;
    int8_t rssi = 0;
    bool radio_enabled = false, radio_sleeping = false;
    bool wifi_known = wifi_manager_get_connection(&wifi, &rssi, &radio_enabled,
                                                  &radio_sleeping);
    if (wifi_known && (!s_pt->wifi_state_known || wifi != s_pt->wifi_state)) {
        log_event("WIFI_STATE", "%s", wifi_state_name(wifi));
        if (wifi == UI_WIFI_CONN_CONNECTED && workload_profile()) {
            // finish_connect_success() re-arms the idle stop; hold the radio
            // again so it stays associated (TF-FR-024). Other profiles leave
            // the product's normal idle stop in place.
            wifi_manager_set_details_visible(true);
        }
        s_pt->wifi_state = wifi;
        s_pt->wifi_state_known = true;
    }
    if (wifi_known && wifi == UI_WIFI_CONN_CONNECTED && s_pt->cycle < 101) {
        s_pt->wifi_associated[s_pt->cycle] = 1;
    }

    board_battery_state_t battery = { 0 };
    bool battery_ok = board_battery_get_state(&battery) == ESP_OK;
    app_settings_t settings;
    app_settings_get(&settings);
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT);
    if (s_pt->heap_min_free == 0 || min_free < s_pt->heap_min_free) {
        s_pt->heap_min_free = min_free;
    }

    // Empty STC8 fields mean the read failed; an empty RSSI means not associated.
    char battery_fields[40] = ",,";
    if (battery_ok) {
        snprintf(battery_fields, sizeof(battery_fields), "%lu,%u,%d",
                 (unsigned long)battery.voltage_mv, (unsigned)battery.estimated_percent,
                 (int)battery.charge_state);
    }
    char rssi_field[8] = "";
    if (wifi_known && wifi == UI_WIFI_CONN_CONNECTED) {
        snprintf(rssi_field, sizeof(rssi_field), "%d", (int)rssi);
    }
    char estimate_fields[96] = ",,,,,,,";
    battery_estimator_t estimate;
    if (app_tasks_battery_estimate_snapshot(&estimate)) {
        char displayed[4] = "";
        char bound[4] = "";
        if (estimate.displayed <= 100U) {
            snprintf(displayed, sizeof(displayed), "%u", (unsigned)estimate.displayed);
        }
        if (estimate.bound_percent <= 100U) {
            snprintf(bound, sizeof(bound), "%u", (unsigned)estimate.bound_percent);
        }
        snprintf(estimate_fields, sizeof(estimate_fields), "%s,%lld,%d,%s,%s,%lu,%lu,%d",
                 displayed,
                 estimate.estimate_valid ? (long long)(estimate.estimate_ppb / 1000) : 0LL,
                 (int)estimate.source, battery_estimator_anchor_name(estimate.anchor), bound,
                 (unsigned long)estimate.model_mw, (unsigned long)estimate.model_ma,
                 (int)estimate.low);
    }

    char line[SAMPLE_LINE_BYTES];
    char ina_fields[200];
    char usb_columns[160];
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    channel_fields(ina_fields, sizeof(ina_fields));
    usb_fields(usb_columns, sizeof(usb_columns));
    snprintf(line, sizeof(line),
             "%lu,%s,%lld,%lld,%s,%lu,%s,%d,%lu,%u,%s,%s,%d,%d,%u,%s,%lu,%lu,%u,%u,%u,%s,%s,%s\n",
             (unsigned long)++s_pt->sample_seq, utc, (long long)epoch_s,
             (long long)mono_ms(), s_pt->phase_code != NULL ? s_pt->phase_code : "",
             (unsigned long)s_pt->cycle, app_router_mode_name(app_router_get_mode()),
             ui_app_power_test_active_screen(),
             (unsigned long)s_pt->active_brightness,
             (unsigned)backlight_policy_effective(),
             wifi_known ? wifi_state_name(wifi) : "unknown", rssi_field,
             radio_enabled ? 1 : 0, radio_sleeping ? 1 : 0,
             (unsigned)settings.device.volume, battery_fields,
             (unsigned long)(morse_input_event_drop_count() - s_pt->morse_drops_start),
             (unsigned long)s_pt->sd_errors, (unsigned)free_internal,
             (unsigned)free_psram, (unsigned)min_free, ina_fields, usb_columns,
             estimate_fields);
    stream_append(&s_pt->samples, line);
    bool flush_now = s_pt->samples.length > s_pt->samples.capacity * 3 / 4 ||
                     s_pt->events.length > s_pt->events.capacity * 3 / 4 ||
                     (s_pt->burst.capacity > 0 &&
                      s_pt->burst.length > s_pt->burst.capacity * 3 / 4);
    xSemaphoreGive(s_pt->lock);
    if (flush_now) sync_streams("buffer");
}

static void sampler_task(void *arg)
{
    (void)arg;
    power_test_hold_t hold = { 0 };
    int64_t next_sample_us = esp_timer_get_time();
    int64_t next_sync_us = esp_timer_get_time() +
                           (int64_t)s_pt->config.sync_interval_s * 1000000;
    while (!s_pt->sampler_stop) {
        int64_t now = esp_timer_get_time();

        board_morse_input_state_t inputs = { 0 };
        if (board_morse_inputs_read(&inputs) == ESP_OK &&
            power_test_hold_update(&hold, inputs.encoder_sw_active,
                                   (uint32_t)(now / 1000), CANCEL_HOLD_MS) &&
            !s_pt->cancel_requested) {
            s_pt->cancel_requested = true;
            log_event("CANCEL_REQUESTED", "encoder held %d ms", CANCEL_HOLD_MS);
        }

        if (s_pt->bat.active || s_pt->usb.active) channel_poll((uint32_t)(now / 1000));
        if (charge_profile() || battery_run() || c6_headroom()) {
            power_poll(now);
            if (s_pt->burst.capacity > 0 &&
                s_pt->burst.length > s_pt->burst.capacity * 3 / 4) {
                sync_streams("buffer");
            }
        }
        if (now >= next_sample_us) {
            take_sample();
            uint32_t interval_s = s_pt->config.sample_interval_s;
            if (now < s_pt->fast_until_us) {
                interval_s = 1;   // after a power-state change (TF-FR-018)
            } else if (s_pt->kind == POWER_TEST_KIND_USB_WORKLOAD) {
                interval_s = power_test_plan_sample_interval_s(
                    (uint32_t)((now - s_pt->run_start_us) / 1000000), s_pt->config.cycles,
                    s_pt->config.sample_interval_s);
            } else if (battery_run()) {
                interval_s = !s_pt->unplugged
                                 ? 1
                                 : power_test_plan_sample_interval_s(
                                       (uint32_t)((now - s_pt->schedule_base_us) / 1000000),
                                       s_pt->schedule_cycles, s_pt->config.sample_interval_s);
            }
            next_sample_us += (int64_t)interval_s * 1000000;
            if (next_sample_us < now) next_sample_us = now;
        }
        if (now >= next_sync_us) {
            sync_streams("interval");
            uint32_t sync_s = s_pt->low_voltage ? POWER_TEST_LOW_VOLTAGE_SYNC_S
                                                : s_pt->config.sync_interval_s;
            next_sync_us = now + (int64_t)sync_s * 1000000;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    s_pt->sampler = NULL;
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------------------
// Phases
// ---------------------------------------------------------------------------

static void log_book_position(const char *when)
{
    ui_power_test_book_t book = { 0 };
    if (board_display_lock(DISPLAY_LOCK_MS)) {
        ui_app_power_test_book_status(&book);
        board_display_unlock();
    }
    log_event("BOOK_POSITION", "%s page=%lu of=%lu playing=%d", when,
              (unsigned long)book.current_page, (unsigned long)book.total_pages,
              book.playing ? 1 : 0);
}

static void run_book(void)
{
    if (!navigate(UI_POWER_TEST_NAV_RECEIVE_BOOK)) {
        fail("E05 ACT", "Receive Book screen did not open");
        return;
    }
    int64_t deadline = esp_timer_get_time() + (int64_t)BOOK_READY_TIMEOUT_MS * 1000;
    while (!stop_requested()) {
        ui_power_test_book_t book = { 0 };
        if (board_display_lock(DISPLAY_LOCK_MS)) {
            ui_app_power_test_book_status(&book);
            board_display_unlock();
        }
        if (book.valid && book.error[0] != '\0') {
            fail("E03 BOOK", "Receive Book error: %s", book.error);
            return;
        }
        if (book.valid && !book.indexing && book.total_pages > 0) break;
        if (esp_timer_get_time() > deadline) {
            fail("E03 BOOK", "Receive Book did not finish opening in %d s",
                 BOOK_READY_TIMEOUT_MS / 1000);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    if (stop_requested()) return;
    log_book_position("start");
    navigate(UI_POWER_TEST_NAV_RECEIVE_BOOK_PLAY);
    log_event("ACTIVITY", "receive_book play requested");
}

static void run_send(int64_t phase_end_us)
{
    if (!navigate(UI_POWER_TEST_NAV_SEND_PRACTICE)) {
        fail("E05 ACT", "Send Practice screen did not open");
        return;
    }
    if (!wait_ms(1000)) return;
    morse_input_test_arm(true, s_pt->config.send_wpm);
    log_event("INJECT_START", "wpm=%lu text=%s", (unsigned long)s_pt->config.send_wpm,
              SEND_TEXT);
    power_test_keyer_t keyer;
    power_test_keyer_init(&keyer, SEND_TEXT);
    int64_t step_end = esp_timer_get_time();
    uint32_t elements = 0;
    while (!stop_requested()) {
        power_test_key_step_t step = power_test_keyer_next(&keyer, s_pt->config.send_wpm);
        if (step_end + (int64_t)step.duration_ms * 1000 >
            phase_end_us - (int64_t)SEND_TAIL_MS * 1000) {
            break;
        }
        morse_input_test_set_key(step.down);
        if (step.down) elements++;
        step_end += (int64_t)step.duration_ms * 1000;
        if (!wait_until(step_end)) break;
    }
    morse_input_test_set_key(false);
    morse_input_test_arm(false, s_pt->config.send_wpm);
    log_event("INJECT_END", "elements=%lu", (unsigned long)elements);
}

static void run_settings(int64_t phase_end_us)
{
    if (!navigate(UI_POWER_TEST_NAV_SETTINGS_MENU)) {
        fail("E05 ACT", "Settings menu did not open");
        return;
    }
    if (!wait_ms(SETTINGS_GAP_MS)) return;
    for (size_t i = 0; i < sizeof(SETTINGS_WALK) / sizeof(SETTINGS_WALK[0]); i++) {
        int64_t needed = (int64_t)(SETTINGS_DWELL_MS + SETTINGS_GAP_MS) * 1000;
        if (esp_timer_get_time() + needed > phase_end_us) break;
        bool opened = false;
        if (board_display_lock(DISPLAY_LOCK_MS)) {
            opened = ui_app_power_test_open_settings(SETTINGS_WALK[i]);
            board_display_unlock();
        }
        log_event("SETTINGS_OPEN", "screen=%d ok=%d", (int)SETTINGS_WALK[i], opened ? 1 : 0);
        if (!wait_ms(SETTINGS_DWELL_MS)) break;
        if (board_display_lock(DISPLAY_LOCK_MS)) {
            ui_app_power_test_cancel_settings();
            board_display_unlock();
        }
        if (!wait_ms(SETTINGS_GAP_MS)) break;
    }
    navigate(UI_POWER_TEST_NAV_SETTINGS_MENU);
}

static void run_phase(const power_test_phase_t *phase, int64_t phase_end_us)
{
    bool ok = true;
    switch (phase->activity) {
    case POWER_TEST_ACT_IDLE:
        ok = navigate(UI_POWER_TEST_NAV_HOME);
        break;
    case POWER_TEST_ACT_RECEIVE_LETTERS:
        ok = navigate(UI_POWER_TEST_NAV_RECEIVE_LETTERS);
        break;
    case POWER_TEST_ACT_RECEIVE_WORDS:
        ok = navigate(UI_POWER_TEST_NAV_RECEIVE_WORDS);
        break;
    case POWER_TEST_ACT_RECEIVE_BOOK:
        run_book();
        break;
    case POWER_TEST_ACT_SEND:
        run_send(phase_end_us);
        break;
    case POWER_TEST_ACT_SETTINGS:
        run_settings(phase_end_us);
        break;
    }
    if (!ok) fail("E05 ACT", "%s: screen did not open", phase->code);
    if (stop_requested()) return;

    // The start request is queued; the router publishes the new mode only
    // after the activity has started. Wait for it rather than logging the
    // previous (idle) mode, and treat a start that never happens as an
    // activity-start failure (TF-FR-023).
    app_mode_t expected = APP_MODE_IDLE;
    if (phase->activity == POWER_TEST_ACT_RECEIVE_LETTERS) expected = APP_MODE_RECEIVE;
    if (phase->activity == POWER_TEST_ACT_RECEIVE_WORDS) expected = APP_MODE_RECEIVE_WORDS;
    int64_t requested_us = esp_timer_get_time();
    if (expected != APP_MODE_IDLE) {
        int64_t deadline = requested_us + (int64_t)ACTIVITY_START_TIMEOUT_MS * 1000;
        while (app_router_get_mode() != expected && esp_timer_get_time() < deadline) {
            if (!wait_ms(50)) return;
        }
        if (app_router_get_mode() != expected) {
            fail("E05 ACT", "%s: %s did not start within %d ms", phase->code,
                 app_router_mode_name(expected), ACTIVITY_START_TIMEOUT_MS);
            return;
        }
    }
    log_event("ACTIVITY", "mode=%s screen=%d after_ms=%lld",
              app_router_mode_name(app_router_get_mode()),
              ui_app_power_test_active_screen(),
              (long long)((esp_timer_get_time() - requested_us) / 1000));
}

// Walks the schedule. Phase start times are fixed offsets from the run start,
// so slow transitions never accumulate drift.
static void run_schedule(int64_t base_us, uint32_t cycles, uint32_t first_elapsed_s)
{
    uint32_t total_s = power_test_plan_total_s(cycles);
    uint32_t elapsed_s = first_elapsed_s;
    while (elapsed_s < total_s && !stop_requested()) {
        power_test_position_t position = power_test_plan_position(elapsed_s, cycles);
        const power_test_phase_t *phase = power_test_plan_phase_for(&position);
        int64_t start_us = base_us + (int64_t)position.phase_start_s * 1000000;
        int64_t end_us = base_us + (int64_t)position.phase_end_s * 1000000;
        if (s_pt->limit_us > 0 && start_us >= s_pt->limit_us) {
            (void)wait_phase_end(start_us);
            break;
        }
        if (!wait_until(start_us)) break;

        if (position.phase_index == 1) log_event("CYCLE_START", "cycle=%lu",
                                                 (unsigned long)position.cycle);
        set_marker(phase->code);
        xSemaphoreTake(s_pt->lock, portMAX_DELAY);
        s_pt->phase_code = phase->code;
        s_pt->cycle = position.cycle;
        xSemaphoreGive(s_pt->lock);
        log_event("PHASE_START", "duration_s=%lu measured=%d",
                  (unsigned long)phase->duration_s, phase->measured ? 1 : 0);

        if (position.phase_index == 0) {
            ui_power_test_nav_t home = UI_POWER_TEST_NAV_HOME;
            if (!navigate(home)) fail("E05 ACT", "main screen did not open");
            // TF-FR-024: request association, then keep the radio held.
            wifi_manager_set_details_visible(true);
            esp_err_t ret = wifi_manager_refresh();
            log_event("WIFI_REQUEST", "user_enabled=%d result=%s",
                      wifi_manager_is_enabled() ? 1 : 0, esp_err_to_name(ret));
        } else {
            run_phase(phase, end_us);
        }

        if (!wait_phase_end(end_us)) break;
        if (phase->activity == POWER_TEST_ACT_RECEIVE_BOOK) log_book_position("end");
        log_event("PHASE_END", NULL);
        s_pt->phases_completed++;
        if (position.phase_index == power_test_plan_cycle_phase_count()) {
            s_pt->cycles_completed = position.cycle;
            log_event("CYCLE_END", "cycle=%lu", (unsigned long)position.cycle);
        }
        elapsed_s = position.phase_end_s;
    }
}

static void start_phase(const power_test_phase_t *phase, uint32_t duration_s);
static void end_phase(void);

// Issue #79: one unattended repeat covers every brightness, both Wi-Fi
// states, and every canonical activity. A short excluded settle follows each
// state change; samples carry the activity mode, screen id and effective
// brightness, while the USB INA219 supplies the power measurement.
static void run_load_matrix(void)
{
    uint32_t condition_cycle = 0;
    for (uint32_t repeat = 1; repeat <= s_pt->config.cycles && !stop_requested(); repeat++) {
        for (size_t b = 0; b < POWER_TEST_MATRIX_BRIGHTNESS_COUNT && !stop_requested(); b++) {
            for (size_t w = 0; w < POWER_TEST_MATRIX_WIFI_COUNT && !stop_requested(); w++) {
                uint8_t brightness = power_test_plan_matrix_brightness(b);
                bool wifi_on = power_test_plan_matrix_wifi_on(w);
                condition_cycle++;

                app_settings_t settings;
                app_settings_get(&settings);
                settings.device.brightness = brightness;
                esp_err_t settings_result = app_settings_apply(&settings, false);
                esp_err_t wifi_result = wifi_manager_set_enabled(wifi_on);
                wifi_manager_set_details_visible(wifi_on);
                if (wifi_on) (void)wifi_manager_refresh();

                xSemaphoreTake(s_pt->lock, portMAX_DELAY);
                s_pt->active_brightness = brightness;
                s_pt->cycle = condition_cycle;
                s_pt->phase_code = "M00 SET";
                xSemaphoreGive(s_pt->lock);
                set_marker("M00 SET");
                log_event("MATRIX_CONDITION",
                          "repeat=%lu brightness=%u wifi_on=%d settings=%s wifi=%s",
                          (unsigned long)repeat, (unsigned)brightness, wifi_on ? 1 : 0,
                          esp_err_to_name(settings_result), esp_err_to_name(wifi_result));
                log_event("PHASE_START", "duration_s=%u measured=0",
                          (unsigned)POWER_TEST_MATRIX_CONDITION_SETTLE_S);
                if (!wait_ms(POWER_TEST_MATRIX_CONDITION_SETTLE_S * 1000u)) break;
                log_event("PHASE_END", NULL);
                s_pt->phases_completed++;

                for (size_t i = 0; i < power_test_plan_cycle_phase_count() && !stop_requested(); i++) {
                    const power_test_phase_t *phase = power_test_plan_cycle_phase(i);
                    int64_t end_us = esp_timer_get_time() + (int64_t)phase->duration_s * 1000000;
                    set_marker(phase->code);
                    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
                    s_pt->phase_code = phase->code;
                    xSemaphoreGive(s_pt->lock);
                    log_event("PHASE_START", "duration_s=%lu measured=1 brightness=%u wifi_on=%d",
                              (unsigned long)phase->duration_s, (unsigned)brightness,
                              wifi_on ? 1 : 0);
                    run_phase(phase, end_us);
                    if (!wait_phase_end(end_us)) break;
                    if (phase->activity == POWER_TEST_ACT_RECEIVE_BOOK) log_book_position("end");
                    log_event("PHASE_END", NULL);
                    s_pt->phases_completed++;
                }
                s_pt->cycles_completed = condition_cycle;
            }
        }
    }
}

static bool run_c6_headroom_phase(const power_test_phase_t *phase)
{
    int64_t end_us = esp_timer_get_time() + (int64_t)phase->duration_s * 1000000;
    start_phase(phase, phase->duration_s);
    bool turning_off = strcmp(phase->code, "C0 OFF") == 0 ||
                       strcmp(phase->code, "C3 OFF") == 0;
    if (turning_off) {
        wifi_manager_set_details_visible(false);
        esp_err_t ret = wifi_manager_set_enabled(false);
        log_event("C6_SEQUENCE", "action=power_down result=%s", esp_err_to_name(ret));
    } else if (strcmp(phase->code, "C1 W0") == 0 ||
               strcmp(phase->code, "C4 W1") == 0) {
        uint32_t delay_ms = phase->code[4] == '1' ? 1000U : 0U;
        wifi_manager_power_test_set_cold_start_settle_ms(delay_ms);
        wifi_manager_set_details_visible(true);
        esp_err_t enable = wifi_manager_set_enabled(true);
        // Enabling already performs the initial scan and saved-profile join.
        // Do not queue a second refresh: this profile must compare one
        // identical RF event sequence on each side of the delay A/B.
        log_event("C6_SEQUENCE", "action=wake_scan delay_ms=%lu enable=%s",
                  (unsigned long)delay_ms, esp_err_to_name(enable));
    }
    bool completed = wait_phase_end(end_us);
    end_phase();
    return completed;
}

// Battery-side C6 wake headroom A/B. Each cycle repeats the exact same
// shutdown/wake/scan sequence first without a delay and then with one second
// between ESP-Hosted transport readiness and remote Wi-Fi initialization.
static void run_c6_headroom(void)
{
    if (!navigate(UI_POWER_TEST_NAV_HOME)) {
        fail("E05 ACT", "main screen did not open");
        return;
    }
    for (uint32_t cycle = 1; cycle <= s_pt->config.cycles && !stop_requested(); cycle++) {
        xSemaphoreTake(s_pt->lock, portMAX_DELAY);
        s_pt->cycle = cycle;
        xSemaphoreGive(s_pt->lock);
        log_event("CYCLE_START", "cycle=%lu", (unsigned long)cycle);
        for (size_t i = 0; i < C6_HEADROOM_PHASE_COUNT && !stop_requested(); i++) {
            if (!run_c6_headroom_phase(&C6_HEADROOM_PHASES[i])) break;
        }
        s_pt->cycles_completed = cycle;
        log_event("CYCLE_END", "cycle=%lu", (unsigned long)cycle);
    }
}

// Sensor check profile (spec section 4.4). Phases run back to back; P02 CONN
// ends as soon as the sampler sees charge current.
static void run_sensor_check(void)
{
    for (size_t i = 0; i < power_test_plan_sensor_check_phase_count() && !stop_requested();
         i++) {
        const power_test_phase_t *phase = power_test_plan_sensor_check_phase(i);
        int64_t start_us = esp_timer_get_time();
        int64_t end_us = start_us + (int64_t)phase->duration_s * 1000000;
        set_marker(phase->code);
        xSemaphoreTake(s_pt->lock, portMAX_DELAY);
        s_pt->phase_code = phase->code;
        xSemaphoreGive(s_pt->lock);
        log_event("PHASE_START", "duration_s=%lu measured=%d",
                  (unsigned long)phase->duration_s, phase->measured ? 1 : 0);
        if (i == 0 && !navigate(UI_POWER_TEST_NAV_HOME)) {
            fail("E05 ACT", "main screen did not open");
            break;
        }
        if (i == POWER_TEST_SENSOR_CHECK_CONN) {
            while (!s_pt->cell_connected && esp_timer_get_time() < end_us) {
                if (!wait_ms(POLL_MS)) break;
            }
            if (stop_requested()) break;
            if (!s_pt->cell_connected) {
                fail("E10 CELL", "cell not connected: no charge current within %lu s",
                     (unsigned long)phase->duration_s);
                break;
            }
            log_event("CELL_CONNECTED", "after_ms=%lld",
                      (long long)((esp_timer_get_time() - start_us) / 1000));
        } else if (!wait_until(end_us)) {
            break;
        }
        if (i == POWER_TEST_SENSOR_CHECK_ZERO) {
            xSemaphoreTake(s_pt->lock, portMAX_DELAY);
            power_test_stat_t zero = s_pt->zero_shunt_uv;
            xSemaphoreGive(s_pt->lock);
            log_event("ZERO_RESULT", "readings=%lu mean_uv=%ld min_uv=%ld max_uv=%ld",
                      (unsigned long)zero.count, (long)power_test_stat_mean(&zero),
                      (long)zero.min, (long)zero.max);
        }
        log_event("PHASE_END", NULL);
        s_pt->phases_completed++;
    }
}

static void start_phase(const power_test_phase_t *phase, uint32_t duration_s)
{
    set_marker(phase->code);
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    s_pt->phase_code = phase->code;
    xSemaphoreGive(s_pt->lock);
    log_event("PHASE_START", "duration_s=%lu measured=%d", (unsigned long)duration_s,
              phase->measured ? 1 : 0);
}

static void end_phase(void)
{
    log_event("PHASE_END", NULL);
    s_pt->phases_completed++;
}

// Charge-to-full profile (spec section 4.3): settle, charge until the STC8
// reports Full, then 30 minutes of post-Full behaviour. Bounded by the
// safety limit measured from the run start.
static void run_charge(void)
{
    uint32_t limit_s = power_test_plan_safety_limit_s(&s_pt->config);
    for (size_t i = 0; i < power_test_plan_charge_phase_count() && !stop_requested(); i++) {
        const power_test_phase_t *phase = power_test_plan_charge_phase(i);
        int64_t start_us = esp_timer_get_time();
        start_phase(phase, i == POWER_TEST_CHARGE_CHG ? limit_s : phase->duration_s);
        if (i == POWER_TEST_CHARGE_SETTLE) {
            // Section 4.3: Wi-Fi off. Reconnect bursts sag the supply, and in
            // T1 one ended the charge early. The persisted setting is kept.
            wifi_manager_set_details_visible(false);
            esp_err_t wifi_ret = wifi_manager_stop_after_time_sync();
            log_event("WIFI_REQUEST", "off result=%s", esp_err_to_name(wifi_ret));
            if (!navigate(UI_POWER_TEST_NAV_HOME)) {
                fail("E05 ACT", "main screen did not open");
                break;
            }
            if (!wait_phase_end(start_us + (int64_t)phase->duration_s * 1000000)) break;
        } else if (i == POWER_TEST_CHARGE_CHG) {
            while (!s_pt->full_reported) {
                if (s_pt->limit_us > 0 && esp_timer_get_time() >= s_pt->limit_us) {
                    (void)wait_phase_end(s_pt->limit_us);
                    break;
                }
                if (!wait_ms(POLL_MS)) break;
            }
            if (!s_pt->full_reported) break;
            char current[16] = "";
            char last[16] = "";
            if (s_pt->bat.active) format_ma(current, sizeof(current), -s_pt->full_bat_ua);
            if (s_pt->last_chg_ok) format_ma(last, sizeof(last), -s_pt->last_chg_bat_ua);
            log_event("FULL_REPORTED",
                      "after_s=%lld charge_ma=%s cell_mv=%ld stc8_mv=%lu pct=%u "
                      "last_charge_ma=%s last_cell_mv=%ld last_before_full_ms=%lld",
                      (long long)((s_pt->full_us - s_pt->run_start_us) / 1000000), current,
                      (long)s_pt->full_cell_mv, (unsigned long)s_pt->stc8.voltage_mv,
                      (unsigned)s_pt->stc8.estimated_percent, last,
                      s_pt->last_chg_ok ? (long)s_pt->last_chg_cell_mv : 0L,
                      s_pt->last_chg_ok
                          ? (long long)((s_pt->full_us - s_pt->last_chg_us) / 1000)
                          : -1LL);
        } else if (!wait_phase_end(start_us + (int64_t)phase->duration_s * 1000000)) {
            break;
        }
        end_phase();
    }
}

// Battery run (spec section 5): baseline on USB, unplug prompt, then the
// canonical workload from the unplug until shutdown, cancellation or the
// safety limit. Shutdown leaves no summary; the next boot recovers the run
// (TF-FR-011).
static void run_battery(void)
{
    const power_test_phase_t *baseline = power_test_plan_battery_window(0);
    const power_test_phase_t *prompt = power_test_plan_battery_window(1);
    int64_t start_us = esp_timer_get_time();
    start_phase(baseline, baseline->duration_s);
    if (!navigate(UI_POWER_TEST_NAV_HOME)) {
        fail("E05 ACT", "main screen did not open");
        return;
    }
    // TF-FR-024: request association now so it is settled before cycling.
    wifi_manager_set_details_visible(true);
    esp_err_t ret = wifi_manager_refresh();
    log_event("WIFI_REQUEST", "user_enabled=%d result=%s", wifi_manager_is_enabled() ? 1 : 0,
              esp_err_to_name(ret));
    // An unplug is detected from here on; until P00 UNPL starts, the timeout
    // lies beyond the Full wait.
    s_pt->window_deadline_us = start_us + (int64_t)(POWER_TEST_FULL_WAIT_S +
                                                    prompt->duration_s) * 1000000;
    s_pt->window_open = true;
    int64_t baseline_min = start_us + (int64_t)baseline->duration_s * 1000000;
    int64_t full_deadline = start_us + (int64_t)POWER_TEST_FULL_WAIT_S * 1000000;
    power_test_hold_t full_hold = { 0 };
    while (!s_pt->unplugged) {
        int64_t now = esp_timer_get_time();
        bool full = s_pt->stc8_ok && s_pt->stc8.charge_state == POWER_TEST_STC8_FULL;
        if (power_test_hold_update(&full_hold, full, (uint32_t)(now / 1000),
                                   POWER_TEST_FULL_HOLD_MS)) {
            if (!s_pt->full_before_unplug) {
                s_pt->full_before_unplug = true;
                char current[16] = "";
                if (s_pt->bat.active && s_pt->bat.latest_ok) {
                    format_ma(current, sizeof(current), -s_pt->bat.latest.current_ua);
                }
                log_event("FULL_REPORTED", "after_s=%lld charge_ma=%s stc8_mv=%lu pct=%u",
                          (long long)((now - start_us) / 1000000), current,
                          (unsigned long)s_pt->stc8.voltage_mv,
                          (unsigned)s_pt->stc8.estimated_percent);
            }
            if (now >= baseline_min) break;
        }
        if (now >= full_deadline) {
            log_event("FULL_WAIT_TIMEOUT", "no Full within %lu s; prompting anyway",
                      (unsigned long)POWER_TEST_FULL_WAIT_S);
            break;
        }
        if (!wait_ms(POLL_MS)) break;
    }
    if (stop_requested()) {
        s_pt->window_open = false;
        return;
    }
    end_phase();
    if (!s_pt->unplugged) {
        s_pt->window_deadline_us = esp_timer_get_time() +
                                   (int64_t)prompt->duration_s * 1000000;
        start_phase(prompt, prompt->duration_s);
        while (!s_pt->unplugged) {
            if (!wait_ms(POLL_MS)) break;
        }
        s_pt->window_open = false;
        if (stop_requested()) return;
        end_phase();
    }
    s_pt->window_open = false;

    // The canonical schedule starts at the unplug: its settle phase is
    // placed just before it, so cycle 1 begins at once.
    uint32_t settle_s = power_test_plan_settle()->duration_s;
    uint32_t limit_s = power_test_plan_safety_limit_s(&s_pt->config);
    // The Full wait and the prompt can take hours on USB; the battery run's
    // safety limit counts from the unplug.
    if (limit_s > 0) s_pt->limit_us = s_pt->unplug_us + (int64_t)limit_s * 1000000;
    s_pt->schedule_cycles = limit_s / 600u + 2u;
    s_pt->schedule_base_us = s_pt->unplug_us - (int64_t)settle_s * 1000000;
    run_schedule(s_pt->schedule_base_us, s_pt->schedule_cycles, settle_s);
}

// ---------------------------------------------------------------------------
// Recovery of runs that ended without a summary (TF-FR-011)
// ---------------------------------------------------------------------------

// Splits a CSV line in place; returns the number of fields.
static size_t csv_split(char *line, char **fields, size_t max)
{
    size_t n = 0;
    char *p = line;
    while (n < max) {
        fields[n++] = p;
        char *comma = strchr(p, ',');
        if (comma == NULL) break;
        *comma = '\0';
        p = comma + 1;
    }
    char *end = fields[n - 1] + strcspn(fields[n - 1], "\r\n");
    *end = '\0';
    return n;
}

// Reads a CSV file's header and last complete line. Returns false when the
// file has no data line.
static bool csv_header_and_last(const char *path, char *header, size_t header_size,
                                char *last, size_t last_size)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    bool ok = fgets(header, (int)header_size, file) != NULL;
    long data_start = ftell(file);
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    long from = size - (long)last_size + 1;
    if (from < data_start) from = data_start;
    fseek(file, from, SEEK_SET);
    size_t count = ok ? fread(last, 1, last_size - 1, file) : 0;
    fclose(file);
    last[count] = '\0';
    // Drop a trailing partial line, then keep the last complete one.
    char *end = strrchr(last, '\n');
    if (end == NULL) return false;
    *end = '\0';
    char *start = strrchr(last, '\n');
    if (start != NULL) memmove(last, start + 1, strlen(start + 1) + 1);
    else if (from != data_start) return false;
    return last[0] != '\0';
}

static const char *csv_column(char **names, size_t names_n, char **values, size_t values_n,
                              const char *name)
{
    for (size_t i = 0; i < names_n && i < values_n; i++) {
        if (strcmp(names[i], name) == 0) return values[i];
    }
    return "";
}

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_SW: return "software";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_EXT: return "external";
    default: return "other";
    }
}

static void recover_run(const char *dir, esp_reset_reason_t reason)
{
    char path[160];
    char *profile_text = NULL;
    snprintf(path, sizeof(path), "%.96s/meta.json", dir);
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        char *text = heap_caps_calloc(1, 16 * 1024, MALLOC_CAP_SPIRAM);
        if (text != NULL) {
            size_t n = fread(text, 1, 16 * 1024 - 1, file);
            cJSON *meta = cJSON_ParseWithLength(text, n);
            const cJSON *profile = cJSON_GetObjectItemCaseSensitive(meta, "profile");
            if (cJSON_IsString(profile)) profile_text = strdup(profile->valuestring);
            cJSON_Delete(meta);
            heap_caps_free(text);
        }
        fclose(file);
    }

    char *header = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    char *last = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    char *names[64];
    char *values[64];
    size_t names_n = 0, values_n = 0;
    snprintf(path, sizeof(path), "%.96s/samples.csv", dir);
    bool have_sample = header != NULL && last != NULL &&
                       csv_header_and_last(path, header, 1024, last, 1024);
    if (have_sample) {
        names_n = csv_split(header, names, 64);
        values_n = csv_split(last, values, 64);
    }
    int32_t cell_mv = 0;
    if (have_sample) {
        const char *bat = csv_column(names, names_n, values, values_n, "bat_cell_mv");
        const char *stc8 = csv_column(names, names_n, values, values_n, "stc8_mv");
        cell_mv = bat[0] != '\0' ? atoi(bat) : atoi(stc8);
    }
    power_test_reset_t reset = POWER_TEST_RESET_OTHER;
    if (reason == ESP_RST_POWERON || reason == ESP_RST_BROWNOUT) {
        reset = POWER_TEST_RESET_POWER_LOSS;
    } else if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
               reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) {
        reset = POWER_TEST_RESET_FAULT;
    }
    power_test_kind_t kind = power_test_plan_kind(profile_text);
    power_test_recovery_t result = power_test_plan_classify_recovery(kind, reset, cell_mv);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "result_schema_version", RESULT_SCHEMA_VERSION);
    const char *run_id = strrchr(dir, '/');
    cJSON_AddStringToObject(root, "run_id", run_id != NULL ? run_id + 1 : dir);
    cJSON_AddStringToObject(root, "disposition", power_test_plan_recovery_name(result));
    cJSON_AddStringToObject(root, "profile", profile_text != NULL ? profile_text : "unknown");
    cJSON_AddStringToObject(root, "recovered_at_boot_reset_reason", reset_reason_name(reason));
    cJSON_AddStringToObject(root, "note",
                            "recovered on a later boot; the run ended no later than the last "
                            "durable sample below (TF-FR-011)");
    if (have_sample) {
        cJSON *s = cJSON_AddObjectToObject(root, "last_durable_sample");
        static const char *const COLUMNS[] = {
            "sample_seq", "utc", "mono_ms", "phase", "cycle", "stc8_mv", "stc8_pct",
            "stc8_charge_state", "bat_cell_mv", "bat_ma", "bat_dis_mah", "bat_dis_mwh",
            "bat_chg_mah", "usb_ma", "usb_in_mah",
        };
        for (size_t i = 0; i < sizeof(COLUMNS) / sizeof(COLUMNS[0]); i++) {
            cJSON_AddStringToObject(s, COLUMNS[i],
                                    csv_column(names, names_n, values, values_n, COLUMNS[i]));
        }
    }
    snprintf(path, sizeof(path), "%.96s/events.csv", dir);
    if (header != NULL && last != NULL &&
        csv_header_and_last(path, header, 1024, last, 1024)) {
        cJSON_AddStringToObject(root, "last_durable_event", last);
    }
    char *text = cJSON_Print(root);
    snprintf(path, sizeof(path), "%.96s/summary.json", dir);
    file = text != NULL ? fopen(path, "w") : NULL;
    if (file != NULL) {
        fputs(text, file);
        fflush(file);
        fsync(fileno(file));
        fclose(file);
    }
    ESP_LOGW(TAG, "Recovered %s: %s (reset %s, last cell %ld mV)", dir,
             power_test_plan_recovery_name(result), reset_reason_name(reason), (long)cell_mv);
    cJSON_free(text);
    cJSON_Delete(root);
    heap_caps_free(header);
    heap_caps_free(last);
    free(profile_text);
}

// Writes a recovery summary for every result directory without one; such a
// run is never restarted (TF-FR-004, TF-FR-011).
static void recover_interrupted_runs(void)
{
    DIR *results = opendir(RESULTS_DIR);
    if (results == NULL) return;
    esp_reset_reason_t reason = esp_reset_reason();
    struct dirent *entry;
    char dir[160];
    char path[200];
    while ((entry = readdir(results)) != NULL) {
        // Result directories are run_ids (at most 31 characters).
        if (entry->d_name[0] == '.' || strlen(entry->d_name) > POWER_TEST_RUN_ID_MAX) continue;
        snprintf(dir, sizeof(dir), RESULTS_DIR "/%.31s", entry->d_name);
        struct stat st;
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        snprintf(path, sizeof(path), "%.96s/summary.json", dir);
        if (stat(path, &st) == 0) continue;
        recover_run(dir, reason);
    }
    closedir(results);
}

// ---------------------------------------------------------------------------
// Run lifecycle
// ---------------------------------------------------------------------------

static void show_error_until_reboot(const char *code)
{
    s_run_ui_active = true;
    if (board_display_lock(DISPLAY_LOCK_MS)) {
        ui_app_power_test_set_active(true);
        ui_app_power_test_set_marker(code);
        board_display_unlock();
    }
}

static bool open_streams(void)
{
    s_pt->events.data = heap_caps_malloc(STREAM_BUFFER_BYTES, MALLOC_CAP_SPIRAM);
    s_pt->samples.data = heap_caps_malloc(STREAM_BUFFER_BYTES, MALLOC_CAP_SPIRAM);
    s_pt->events.pending = heap_caps_malloc(STREAM_BUFFER_BYTES, MALLOC_CAP_SPIRAM);
    s_pt->samples.pending = heap_caps_malloc(STREAM_BUFFER_BYTES, MALLOC_CAP_SPIRAM);
    s_pt->events.capacity = STREAM_BUFFER_BYTES;
    s_pt->samples.capacity = STREAM_BUFFER_BYTES;
    if (s_pt->events.data == NULL || s_pt->samples.data == NULL ||
        s_pt->events.pending == NULL || s_pt->samples.pending == NULL) {
        return false;
    }
    char path[160];
    snprintf(path, sizeof(path), "%s/events.csv", s_pt->dir);
    s_pt->events.file = fopen(path, "w");
    snprintf(path, sizeof(path), "%s/samples.csv", s_pt->dir);
    s_pt->samples.file = fopen(path, "w");
    if (s_pt->events.file == NULL || s_pt->samples.file == NULL) return false;
    stream_append(&s_pt->events, EVENTS_HEADER);
    stream_append(&s_pt->samples, SAMPLES_HEADER);
    if (battery_run() || c6_headroom()) {
        s_pt->burst.capacity = c6_headroom() ? C6_HEADROOM_BUFFER_BYTES : BURST_BUFFER_BYTES;
        s_pt->burst.data = heap_caps_malloc(s_pt->burst.capacity, MALLOC_CAP_SPIRAM);
        s_pt->burst.pending = heap_caps_malloc(s_pt->burst.capacity, MALLOC_CAP_SPIRAM);
        if (battery_run()) {
            s_pt->preroll = heap_caps_calloc(POWER_TEST_BURST_PREROLL, BURST_ROW_BYTES,
                                             MALLOC_CAP_SPIRAM);
        }
        snprintf(path, sizeof(path), "%s/burst.csv", s_pt->dir);
        s_pt->burst.file = fopen(path, "w");
        if (s_pt->burst.data == NULL || s_pt->burst.pending == NULL ||
            (battery_run() && s_pt->preroll == NULL) || s_pt->burst.file == NULL) {
            return false;
        }
        stream_append(&s_pt->burst, BURST_HEADER);
    }
    return true;
}

static void close_streams(void)
{
    xSemaphoreTake(s_pt->io_lock, portMAX_DELAY);
    bool sdmmc_locked = board_sdmmc_lock(SD_LOCK_MS);
    if (s_pt->events.file != NULL) fclose(s_pt->events.file);
    if (s_pt->samples.file != NULL) fclose(s_pt->samples.file);
    if (s_pt->burst.file != NULL) fclose(s_pt->burst.file);
    s_pt->events.file = NULL;
    s_pt->samples.file = NULL;
    s_pt->burst.file = NULL;
    if (sdmmc_locked) board_sdmmc_unlock();
    xSemaphoreGive(s_pt->io_lock);
}

// The end of a run is recorded once: by the sequencer, or by a sleep at
// empty (power_test_before_deep_sleep). Returns true for the first caller.
static bool claim_run_end(void)
{
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    bool first = s_pt->running;
    s_pt->running = false;
    xSemaphoreGive(s_pt->lock);
    return first;
}

static void sequencer_task(void *arg)
{
    (void)arg;
    // TF-FR-002: only the SD activation file starts a run.
    int64_t sd_deadline = esp_timer_get_time() + (int64_t)SD_WAIT_MS * 1000;
    while (!board_sdcard_present() && esp_timer_get_time() < sd_deadline) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (board_sdcard_present()) recover_interrupted_runs();
    FILE *file = fopen(CONFIG_PATH, "rb");
    if (file == NULL) {
        ESP_LOGI(TAG, "No %s; normal operation", CONFIG_PATH);
        vTaskDelete(NULL);
        return;
    }
    char *text = heap_caps_calloc(1, CONFIG_MAX_BYTES + 1, MALLOC_CAP_DEFAULT);
    size_t length = text != NULL ? fread(text, 1, CONFIG_MAX_BYTES + 1, file) : 0;
    bool read_error = text == NULL || ferror(file);
    fclose(file);
    ESP_LOGW(TAG, "TEST BUILD: power test configuration found");

    const char *reason = NULL;
    if (read_error) reason = "configuration could not be read";
    else if (length > CONFIG_MAX_BYTES) reason = "configuration larger than 2 KiB";
    else reason = parse_config(text, length, &s_pt->config);
    if (text != NULL && !read_error) {
        sha256_hex((const unsigned char *)text, length, s_pt->config_sha256);
    }
    heap_caps_free(text);
    s_pt->kind = power_test_plan_kind(s_pt->config.profile);
    // This profile produces a continuous 100 ms stream. Keep its durability
    // window short even if an older example configuration requested 300 s.
    if (s_pt->kind == POWER_TEST_KIND_C6_HEADROOM) {
        s_pt->config.sync_interval_s = C6_HEADROOM_SYNC_S;
    }
    if (reason != NULL) {
        record_rejection("E02 CFG", reason);
        show_error_until_reboot("E02 CFG");
        vTaskDelete(NULL);
        return;
    }
    if (!board_rtc_time_is_valid()) {
        record_rejection("E07 RTC", "RTC time is not valid; the clock cannot be synchronized");
        show_error_until_reboot("E07 RTC");
        vTaskDelete(NULL);
        return;
    }

    // TF-FR-004: one-shot. An existing directory means the run already
    // started, completed, failed or was rejected; never overwrite it.
    snprintf(s_pt->dir, sizeof(s_pt->dir), RESULTS_DIR "/%s", s_pt->config.run_id);
    struct stat st;
    if (stat(s_pt->dir, &st) == 0) {
        ESP_LOGE(TAG, "run_id %s already used; not restarting", s_pt->config.run_id);
        show_error_until_reboot("E04 USED");
        vTaskDelete(NULL);
        return;
    }
    if (s_pt->config.current_sensor == POWER_TEST_SENSOR_INA219) {
        // TF-FR-017A requirement 2: write the configuration and read it back.
        esp_err_t ret = board_ina219_init(POWER_TEST_INA219_ADDRESS, POWER_TEST_INA219_CONFIG);
        if (ret != ESP_OK) {
            char reason[96];
            snprintf(reason, sizeof(reason), "battery INA219 start check failed at 0x%02X: %s",
                     (unsigned)POWER_TEST_INA219_ADDRESS, esp_err_to_name(ret));
            record_rejection("E09 CUR", reason);
            show_error_until_reboot("E09 CUR");
            vTaskDelete(NULL);
            return;
        }
        s_ina219_detected = true;
        s_shunt_uohm = s_pt->config.shunt_uohm;
        s_offset_uv = s_pt->config.shunt_offset_uv;
        power_test_meter_init(&s_pt->bat.meter);
        power_test_stat_init(&s_pt->zero_shunt_uv);
        power_test_stat_init(&s_pt->gain_shunt_uv);
        power_test_stat_init(&s_pt->gain_cell_mv);
        s_pt->bat.active = true;
    }
    if (s_pt->config.usb_sensor == POWER_TEST_SENSOR_INA219) {
        // TF-FR-017B requirement 2: the same start check at 0x41.
        esp_err_t ret = board_ina219_init(POWER_TEST_INA219_USB_ADDRESS,
                                          POWER_TEST_INA219_CONFIG);
        if (ret != ESP_OK) {
            char reason[96];
            snprintf(reason, sizeof(reason), "USB INA219 start check failed at 0x%02X: %s",
                     (unsigned)POWER_TEST_INA219_USB_ADDRESS, esp_err_to_name(ret));
            record_rejection("E09 CUR", reason);
            show_error_until_reboot("E09 CUR");
            vTaskDelete(NULL);
            return;
        }
        s_usb_detected = true;
        s_usb_shunt_uohm = s_pt->config.usb_shunt_uohm;
        s_usb_offset_uv = s_pt->config.usb_shunt_offset_uv;
        power_test_meter_init(&s_pt->usb.meter);
        power_test_stat_t *stats[] = { &s_pt->usb_zero_uw, &s_pt->usb_zero_mv,
                                       &s_pt->usb_zero_ua, &s_pt->usb_gain_uw,
                                       &s_pt->usb_gain_mv, &s_pt->usb_gain_ua };
        for (size_t i = 0; i < sizeof(stats) / sizeof(stats[0]); i++) {
            power_test_stat_init(stats[i]);
        }
        s_pt->usb.active = true;
    }
    const char *book_reason = workload_profile() ? check_book() : NULL;
    if (book_reason != NULL) {
        record_rejection("E03 BOOK", book_reason);
        show_error_until_reboot("E03 BOOK");
        vTaskDelete(NULL);
        return;
    }
    mkdir(BENCH_DIR, 0775);
    mkdir(RESULTS_DIR, 0775);
    app_settings_get(&s_pt->original_settings);
    s_pt->original_wifi_enabled = wifi_manager_is_enabled();
    s_pt->active_brightness = (uint8_t)s_pt->config.brightness_percent;
    s_pt->morse_drops_start = morse_input_event_drop_count();
    s_pt->start_stc8_ok = board_battery_get_state(&s_pt->start_stc8) == ESP_OK;
    bool storage_ok = mkdir(s_pt->dir, 0775) == 0 && write_metadata() && open_streams();
    if (storage_ok) {
        log_event("RUN_START",
                  "run_id=%s profile=%s cycles=%lu current_sensor=%s usb_sensor=%s",
                  s_pt->config.run_id, s_pt->config.profile,
                  (unsigned long)s_pt->config.cycles,
                  s_pt->bat.active ? "ina219" : "none", s_pt->usb.active ? "ina219" : "none");
        sync_streams("start");
        storage_ok = s_pt->sd_failures_in_row == 0;
    }
    if (!storage_ok) {
        // TF-FR-020: no load generation without a durable start record.
        ESP_LOGE(TAG, "Initial SD write failed; run not started");
        close_streams();
        show_error_until_reboot("E01 SD");
        vTaskDelete(NULL);
        return;
    }

    // 50 percent brightness without saving it; Settings cancels then restore
    // this runtime state rather than the user's stored value.
    app_settings_t run_settings = s_pt->original_settings;
    run_settings.device.brightness = (uint8_t)s_pt->config.brightness_percent;
    // The requested brightness holds unless the run measures the product's
    // automatic limits (AL-FR-089I); brightness_eff_pct records the result.
    backlight_policy_set_automatic(s_pt->config.auto_brightness);
    (void)app_settings_apply(&run_settings, false);
    s_run_ui_active = true;
    if (board_display_lock(DISPLAY_LOCK_MS)) {
        ui_app_power_test_set_active(true);
        board_display_unlock();
    }

    s_pt->run_start_us = esp_timer_get_time();
    uint32_t limit_s = power_test_plan_safety_limit_s(&s_pt->config);
    if (limit_s > 0) s_pt->limit_us = s_pt->run_start_us + (int64_t)limit_s * 1000000;
    char battery_start[256];
    if (app_tasks_battery_start_record(battery_start, sizeof(battery_start))) {
        log_event("BATTERY_START", "%s", battery_start);
    }
    if (s_pt->start_stc8_ok) {
        log_event("STC8_START", "mv=%lu pct=%u charge_state=%d",
                  (unsigned long)s_pt->start_stc8.voltage_mv,
                  (unsigned)s_pt->start_stc8.estimated_percent,
                  (int)s_pt->start_stc8.charge_state);
    }
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    s_pt->running = true;
    xSemaphoreGive(s_pt->lock);
    if (xTaskCreate(sampler_task, "power_sampler", SAMPLER_STACK, NULL, TASK_PRIORITY,
                    &s_pt->sampler) != pdPASS) {
        fail("E08 TASK", "sampler task could not start");
    }
    if (sensor_check()) run_sensor_check();
    else if (charge_profile()) run_charge();
    else if (battery_run()) run_battery();
    else if (load_matrix()) run_load_matrix();
    else if (c6_headroom()) run_c6_headroom();
    else run_schedule(s_pt->run_start_us, s_pt->config.cycles, 0);

    // Wind down: stop activity and injection, record the outcome.
    morse_input_test_set_key(false);
    morse_input_test_arm(false, s_pt->config.send_wpm);
    // Stop the activity even when the display lock is congested (issue #64).
    for (int i = 0; i < FINAL_UI_ATTEMPTS && !navigate(UI_POWER_TEST_NAV_HOME); i++) {
        log_event("UI_RETRY", "home attempt=%d", i + 1);
    }
    const char *disposition = "completed";
    const char *final_code = "DONE";
    const char *final_reason = NULL;
    if (s_pt->fatal) {
        disposition = "failed";
        final_code = s_pt->fatal_code;
        final_reason = s_pt->fatal_reason;
        log_event("RUN_FAILED", "%s %s", s_pt->fatal_code, s_pt->fatal_reason);
    } else if (s_pt->cancel_requested) {
        disposition = "cancelled";
        final_code = "CANCEL";
        log_event("RUN_CANCELLED", NULL);
    } else if (s_pt->limit_reached) {
        disposition = "safety_limit";
        final_code = "LIMIT";
        log_event("RUN_END", "safety limit; cycles=%lu phases=%lu",
                  (unsigned long)s_pt->cycles_completed, (unsigned long)s_pt->phases_completed);
    } else {
        log_event("RUN_END", "cycles=%lu phases=%lu", (unsigned long)s_pt->cycles_completed,
                  (unsigned long)s_pt->phases_completed);
    }
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    s_pt->phase_code = final_code;
    xSemaphoreGive(s_pt->lock);
    // The outcome badge must appear even if the UI is busy (issue #64).
    for (int i = 0; i < FINAL_UI_ATTEMPTS && !set_marker(final_code); i++) {
        log_event("UI_RETRY", "marker attempt=%d", i + 1);
    }
    if (!claim_run_end()) {
        // A sleep at empty has already recorded the end; deep sleep follows.
        vTaskDelete(NULL);
    }
    s_pt->sampler_stop = true;
    for (int waited = 0; s_pt->sampler != NULL; waited += POLL_MS) {
        // A stalled card write keeps the sampler; report where every 30 s.
        if (waited > 0 && waited % SD_STALL_MS == 0) sd_stall_report();
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    sync_streams("end");
    write_summary(disposition, final_reason);
    close_streams();
    wifi_manager_set_details_visible(false);
    wifi_manager_power_test_set_cold_start_settle_ms(0);
    if (load_matrix() || c6_headroom()) {
        (void)wifi_manager_set_enabled(s_pt->original_wifi_enabled);
    }
    backlight_policy_set_automatic(true);
    (void)app_settings_apply(&s_pt->original_settings, false);

    if (strcmp(disposition, "completed") == 0 || strcmp(disposition, "safety_limit") == 0) {
        // Leave DONE and the seconds clock up long enough to film the final
        // tester reading, then return to normal operation.
        vTaskDelay(pdMS_TO_TICKS(DONE_DISPLAY_MS));
        if (board_display_lock(DISPLAY_LOCK_MS)) {
            ui_app_power_test_set_active(false);
            board_display_unlock();
        }
        s_run_ui_active = false;
    }
    ESP_LOGW(TAG, "Power test %s", disposition);
    vTaskDelete(NULL);
}

// One readout line for the screen, e.g. "BAT +482.3 mA DIS  cell 3912 mV".
static void screen_line(char *out, size_t size, const char *name, uint8_t address,
                        bool detected, bool read_ok, const power_test_ina219_reading_t *r,
                        bool battery)
{
    if (!detected) {
        snprintf(out, size, "%s 0x%02X not detected", name, (unsigned)address);
        return;
    }
    if (!read_ok) {
        snprintf(out, size, "%s 0x%02X read failed", name, (unsigned)address);
        return;
    }
    char current[16];
    format_ma(current, sizeof(current), r->current_ua);
    const char *direction;
    if (r->current_ua > INA219_NO_CURRENT_UA) direction = battery ? "DIS " : "IN  ";
    else if (r->current_ua < -INA219_NO_CURRENT_UA) direction = battery ? "CHG " : "REV ";
    else direction = "ZERO";
    snprintf(out, size, "%s %s%s mA %s %s %ld mV", name, r->current_ua > 0 ? "+" : "",
             current, direction, battery ? "cell" : "board",
             (long)(battery ? r->cell_mv : r->bus_mv));
}

static void usb_monitor_line(const power_test_ina219_reading_t *reading, bool read_ok)
{
    if (!read_ok) {
        ESP_LOGW(TAG, "INA219 USB: read failed");
        return;
    }
    char current[16];
    char power[24];
    format_ma(current, sizeof(current), reading->current_ua);
    format_milli(power, sizeof(power),
                 power_test_power_uw(reading->bus_mv, reading->current_ua));
    const char *direction =
        reading->current_ua > INA219_NO_CURRENT_UA    ? "charger to board"
        : reading->current_ua < -INA219_NO_CURRENT_UA ? "reverse"
                                                      : "no current";
    ESP_LOGI(TAG, "INA219 USB: input current %s mA (%s), board %ld mV, power %s mW, "
                  "supply %ld mV, shunt %ld uV (%lu uOhm, offset %ld uV)",
             current, direction, (long)reading->bus_mv, power, (long)reading->cell_mv,
             (long)reading->shunt_uv, (unsigned long)s_usb_shunt_uohm, (long)s_usb_offset_uv);
}

static void battery_monitor_line(const power_test_ina219_reading_t *reading, bool read_ok)
{
    if (!read_ok) {
        ESP_LOGW(TAG, "INA219: read failed");
        return;
    }
    char current[16];
    format_ma(current, sizeof(current), reading->current_ua);
    const char *direction =
        reading->current_ua > INA219_NO_CURRENT_UA    ? "discharging"
        : reading->current_ua < -INA219_NO_CURRENT_UA ? "charging"
                                                      : "no current";
    ESP_LOGI(TAG, "INA219: battery current %s mA (%s), cell %ld mV, bus %ld mV, "
                  "shunt %ld uV (%lu uOhm, offset %ld uV)",
             current, direction, (long)reading->cell_mv, (long)reading->bus_mv,
             (long)reading->shunt_uv, (unsigned long)s_shunt_uohm, (long)s_offset_uv);
}

// Shows both channels on screen so the modules can be checked without a
// computer (the board may run from a charger with no data connection).
static void show_sensor_readout(bool bat_ok, const power_test_ina219_reading_t *bat,
                                bool usb_ok, const power_test_ina219_reading_t *usb)
{
    char bat_line[64];
    char usb_line[64];
    char text[136];
    screen_line(bat_line, sizeof(bat_line), "BAT", POWER_TEST_INA219_ADDRESS,
                s_ina219_detected, bat_ok, bat, true);
    screen_line(usb_line, sizeof(usb_line), "USB", POWER_TEST_INA219_USB_ADDRESS,
                s_usb_detected, usb_ok, usb, false);
    snprintf(text, sizeof(text), "%s\n%s", bat_line, usb_line);
    if (board_display_lock(DISPLAY_LOCK_MS)) {
        ui_app_power_test_set_sensor_text(text);
        board_display_unlock();
    }
}

// Module check independent of any run: an on-screen readout every second and
// the serial lines every five seconds. During a run (badge shown) only the
// serial lines continue, at their previous cadence, so measured phases see no
// extra rendering or I2C traffic.
static void ina219_monitor_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(INA219_FIRST_READ_MS));
    uint32_t since_log_ms = INA219_LOG_MS;
    for (;;) {
        bool log_now = since_log_ms >= INA219_LOG_MS;
        bool screen_now = !s_run_ui_active;
        if (log_now || screen_now) {
            power_test_ina219_reading_t bat = { 0 };
            power_test_ina219_reading_t usb = { 0 };
            bool usb_ok = s_usb_detected && usb_sample(&usb);
            bool bat_ok = s_ina219_detected && ina219_sample(&bat);
            if (log_now) {
                if (s_usb_detected) usb_monitor_line(&usb, usb_ok);
                if (s_ina219_detected) battery_monitor_line(&bat, bat_ok);
                since_log_ms = 0;
            }
            if (screen_now) show_sensor_readout(bat_ok, &bat, usb_ok, &usb);
        }
        vTaskDelay(pdMS_TO_TICKS(INA219_SCREEN_MS));
        since_log_ms += INA219_SCREEN_MS;
    }
}

static void ina219_probe(void)
{
    esp_err_t ret = board_ina219_init(POWER_TEST_INA219_ADDRESS, POWER_TEST_INA219_CONFIG);
    s_ina219_detected = ret == ESP_OK;
    if (s_ina219_detected) {
        ESP_LOGI(TAG, "INA219: detected at 0x%02X, config 0x%04X, shunt %lu uOhm, "
                      "offset %d uV, positive current = discharge",
                 (unsigned)POWER_TEST_INA219_ADDRESS, (unsigned)POWER_TEST_INA219_CONFIG,
                 (unsigned long)POWER_TEST_INA219_BENCH_SHUNT_UOHM,
                 (int)POWER_TEST_INA219_BENCH_OFFSET_UV);
    } else {
        ESP_LOGW(TAG, "INA219: not detected at 0x%02X (%s); battery current not measured",
                 (unsigned)POWER_TEST_INA219_ADDRESS, esp_err_to_name(ret));
    }
    ret = board_ina219_init(POWER_TEST_INA219_USB_ADDRESS, POWER_TEST_INA219_CONFIG);
    s_usb_detected = ret == ESP_OK;
    if (s_usb_detected) {
        ESP_LOGI(TAG, "INA219 USB: detected at 0x%02X, config 0x%04X, shunt %lu uOhm, "
                      "positive current = charger to board",
                 (unsigned)POWER_TEST_INA219_USB_ADDRESS, (unsigned)POWER_TEST_INA219_CONFIG,
                 (unsigned long)POWER_TEST_INA219_DEFAULT_SHUNT_UOHM);
    } else {
        ESP_LOGW(TAG, "INA219 USB: not detected at 0x%02X (%s); USB input not measured",
                 (unsigned)POWER_TEST_INA219_USB_ADDRESS, esp_err_to_name(ret));
    }
    if (!s_ina219_detected && !s_usb_detected) {
        // Nothing to poll; still say so on screen.
        show_sensor_readout(false, NULL, false, NULL);
        return;
    }
    if (xTaskCreate(ina219_monitor_task, "ina219_log", INA219_STACK, NULL, TASK_PRIORITY,
                    NULL) != pdPASS) {
        ESP_LOGW(TAG, "INA219: log task could not start");
    }
}

esp_err_t power_test_start(void)
{
    if (s_pt != NULL) return ESP_ERR_INVALID_STATE;
    ina219_probe();
    s_pt = heap_caps_calloc(1, sizeof(*s_pt), MALLOC_CAP_DEFAULT);
    ESP_RETURN_ON_FALSE(s_pt != NULL, ESP_ERR_NO_MEM, TAG, "state allocation failed");
    s_pt->lock = xSemaphoreCreateMutex();
    s_pt->io_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_pt->lock != NULL && s_pt->io_lock != NULL, ESP_ERR_NO_MEM, TAG,
                        "mutex allocation failed");
    ESP_LOGW(TAG, "TEST BUILD: battery-calibration power test harness compiled in");
    BaseType_t created = xTaskCreate(sequencer_task, "power_test", SEQUENCER_STACK, NULL,
                                     TASK_PRIORITY, NULL);
    return created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

// Runs in the app task's sleep path, after every fallible sleep step. The
// sequencer may still be mid-phase; it finds the end claimed and stops.
void power_test_before_deep_sleep(void)
{
    if (s_pt == NULL) return;
    xSemaphoreTake(s_pt->lock, portMAX_DELAY);
    bool running = s_pt->running;
    xSemaphoreGive(s_pt->lock);
    if (!running) return;

    battery_estimator_t estimate;
    bool estimate_ok = app_tasks_battery_estimate_snapshot(&estimate);
    bool at_empty = estimate_ok && estimate.empty;
    // Stop the sampler so the final row, the sync and the summary are not
    // raced; a sync in progress finishes first.
    s_pt->sampler_stop = true;
    for (int waited = 0; s_pt->sampler != NULL && waited < SLEEP_SAMPLER_WAIT_MS;
         waited += POLL_MS) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
    take_sample();   // the last row shows the estimator's state at the sleep
    log_event("DEEP_SLEEP", "at_empty=%d stc8_mv=%lu est_displayed_pct=%d est_anchor=%s",
              at_empty ? 1 : 0, s_pt->stc8_ok ? (unsigned long)s_pt->stc8.voltage_mv : 0UL,
              estimate_ok ? (int)estimate.displayed : -1,
              estimate_ok ? battery_estimator_anchor_name(estimate.anchor) : "");

    bool ends = power_test_plan_sleep_ends_run(s_pt->kind, s_pt->unplugged, at_empty) &&
                claim_run_end();
    if (!ends) {
        // Any other sleep: the records are durable, and the next boot's
        // recovery classifies the run (TF-FR-011).
        sync_streams("deep_sleep");
        return;
    }
    log_event("RUN_END", "sleep at empty; cycles=%lu phases=%lu",
              (unsigned long)s_pt->cycles_completed, (unsigned long)s_pt->phases_completed);
    sync_streams("end");
    write_summary("sleep_at_empty", NULL);
    close_streams();
    ESP_LOGW(TAG, "Power test sleep_at_empty");
}
