#define DIAGNOSTIC_SERVICE_IMPLEMENTATION 1
#include "diagnostic_service.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "system_config.h"

/*
 * See diagnostic_service.h for the three-facility overview (passive
 * summaries / event traces / connectivity self-test). Implementation notes
 * specific to this file:
 *
 *  - s_policy is the runtime configuration snapshot, read once from
 *    system_config in diagnostic_service_init() and never mutated after
 *    (bool/uint fields only, so unsynchronized reads from other tasks are
 *    safe by construction — no atomics needed on s_policy itself).
 *  - s_stats holds the running counters/gauges behind passive summaries and
 *    the connectivity snapshot. Every field is an atomic updated with
 *    memory_order_relaxed from whichever task or ISR owns that signal;
 *    diagnostic_task only ever reads them when it logs.
 *  - The trace queue (s_trace_queue) is a fixed-depth, PSRAM-backed ring of
 *    diagnostic_trace_record_t created once in diagnostic_service_init() and
 *    drained here by diagnostic_task in bounded bursts
 *    (DIAGNOSTIC_DRAIN_BURST) so a burst of events cannot starve the report
 *    loop. A full queue drops the record and counts it in s_trace_dropped
 *    rather than blocking the producer — see trace_try_write().
 *  - The connectivity self-test is a small state machine
 *    (IDLE -> ACTIVE -> STOPPING -> IDLE) guarded by a single atomic
 *    (s_connectivity_state) via compare-exchange, so start/stop/finish race
 *    safely against each other and against the poller in app_tasks.c.
 *    diagnostic_connectivity_is_exclusive() is what other input owners
 *    (morse_input, encoder_input, sleep button) poll to yield the hardware
 *    to the test while ACTIVE.
 */

static const char *TAG = "diag";
static const char *TRACE_TAG = "diag_trace";

enum {
    DIAGNOSTIC_TRACE_MAX_RECORDS = SYSTEM_CONFIG_MAX_TRACE_EVENTS,
    DIAGNOSTIC_TASK_STACK = 4096,
    DIAGNOSTIC_TASK_PRIORITY = 1,
    DIAGNOSTIC_DRAIN_BURST = 16,
    DIAGNOSTIC_IDLE_MS = 50,
    DIAGNOSTIC_MORSE_SIGNAL_COUNT = SYSTEM_CONFIG_KEY_INPUT_COUNT * 2,
};

/* Fixed pass criteria of the Diagnostics-screen connectivity session. */
enum {
    CONNECTIVITY_TIMEOUT_MS = 600000,
    CONNECTIVITY_MIN_POT_SPAN_PERCENT = 60,
    CONNECTIVITY_SERIAL_REPORT_MS = 5000,
    CONNECTIVITY_SLEEP_INDEX = 6,
};

typedef enum {
    TRACE_KIND_MORSE_RAW = 1,
    TRACE_KIND_MORSE_FILTERED,
    TRACE_KIND_MORSE_REJECTED,
    TRACE_KIND_MORSE_OWNERSHIP,
    TRACE_KIND_MORSE_BOUNDARY,
    TRACE_KIND_ENCODER_PHASE,
    TRACE_KIND_ENCODER_DETENT,
    TRACE_KIND_ENCODER_BUTTON,
    TRACE_KIND_POT_SAMPLE,
    TRACE_KIND_AUDIO_GATE,
    TRACE_KIND_AUDIO_ERROR,
    TRACE_KIND_NETWORK_DISCONNECT,
    TRACE_KIND_NETWORK_CONNECTED,
    TRACE_KIND_NETWORK_RSSI,
    TRACE_KIND_NETWORK_BSSID,
    TRACE_KIND_NETWORK_CERTIFICATE,
} trace_kind_t;

typedef enum {
    TRACE_PROVIDER_MORSE = 0,
    TRACE_PROVIDER_ENCODER,
    TRACE_PROVIDER_POTENTIOMETER,
    TRACE_PROVIDER_AUDIO,
    TRACE_PROVIDER_NETWORK,
    TRACE_PROVIDER_COUNT,
} trace_provider_t;

// One fixed-size, polymorphic trace record. The a/b/c/d payload fields have no
// fixed meaning of their own — each (provider, kind) pair in log_trace_record()
// defines what they hold (e.g. MORSE_OWNERSHIP: a=previous input, b=current
// input; POT_SAMPLE packs raw/filtered/applied percent into byte-sized
// sub-fields of c and d to fit four values). This keeps every record the same
// 32 bytes regardless of source, which is what makes a single fixed-depth
// queue and RAM budget (see the _Static_assert below) work for every trace
// provider at once.
typedef struct {
    uint64_t timestamp_us;
    uint32_t sequence;
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
    uint8_t provider;
    uint8_t kind;
    uint16_t reserved;
} diagnostic_trace_record_t;

_Static_assert(sizeof(diagnostic_trace_record_t) == 32,
               "trace record RAM budget changed");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2,
               "diagnostic hot-path counters require lock-free 32-bit atomics");
_Static_assert(sizeof(diagnostic_trace_record_t) * DIAGNOSTIC_TRACE_MAX_RECORDS <=
                   (16U * 1024U),
               "trace record storage exceeds DC-NFR-006");

typedef struct {
    bool feature[DIAGNOSTIC_FEATURE_COUNT];
    bool input_raw;
    bool input_filtered;
    bool input_rejected;
    bool input_ownership;
    bool encoder_phases;
    bool encoder_invalid;
    bool encoder_detents;
    bool encoder_buttons;
    bool pot_raw;
    bool pot_millivolts;
    bool pot_filtered;
    bool pot_applied;
    bool audio_gates;
    bool audio_errors;
    bool network_rssi;
    bool network_reconnect;
    bool network_bssid;
    bool network_certificate;
    uint32_t report_interval_ms;
    uint32_t trace_report_interval_ms;
    uint32_t morse_debounce_us;
    uint32_t pot_report_interval_us;
    uint16_t trace_depth;
} diagnostic_policy_t;

typedef struct {
    atomic_uint current_mask;
    atomic_uint transition_count[DIAGNOSTIC_MORSE_SIGNAL_COUNT];
    atomic_uint valid_encoder_transitions;
    atomic_uint invalid_encoder_transitions;
    atomic_uint encoder_cw;
    atomic_uint encoder_ccw;
    atomic_uint encoder_short;
    atomic_uint encoder_long;
    atomic_uint pot_current;
    atomic_int pot_raw;
    atomic_int pot_millivolts;
    atomic_bool pot_sampled;
    atomic_uint pot_min;
    atomic_uint pot_max;
    atomic_uint pot_applied;
    atomic_uint pot_failures;
    atomic_bool pot_calibrated;
    atomic_uint audio_gate_transitions;
    atomic_uint audio_write_errors;
    atomic_uint internal_free;
    atomic_uint internal_min;
    atomic_uint spiram_free;
    atomic_uint network_disconnects;
    atomic_uint network_reconnects;
    atomic_uint network_last_reason;
    atomic_int network_rssi;
    atomic_bool network_seen_disconnect;
} diagnostic_stats_t;

static diagnostic_policy_t s_policy;
static diagnostic_stats_t s_stats;
static atomic_bool s_initialized;
static atomic_bool s_trace_active;
static atomic_uint s_sequence;
static atomic_uint s_counters[DIAGNOSTIC_COUNTER_COUNT];
static atomic_uint s_trace_captured[TRACE_PROVIDER_COUNT];
static atomic_uint s_trace_dropped[TRACE_PROVIDER_COUNT];
static QueueHandle_t s_trace_queue;
static StaticQueue_t s_trace_queue_state;
static uint8_t *s_trace_queue_storage;
static uint64_t s_start_us;
static uint64_t s_next_trace_report_us;
static uint16_t s_morse_raw_mask;
static uint16_t s_morse_filtered_mask;
static uint16_t s_morse_pending_mask;
static uint32_t s_morse_raw_change_us[DIAGNOSTIC_MORSE_SIGNAL_COUNT];
static bool s_morse_initialized;
static uint32_t s_last_pot_trace_us;
static uint8_t s_last_bssid[6];
static bool s_bssid_initialized;
static atomic_uint s_connectivity_state;
static atomic_uint s_connectivity_session;
static atomic_uint s_connectivity_stop_reason;
static atomic_ullong s_connectivity_deadline_us;
static atomic_uint s_connectivity_initial_mask;
static atomic_uint s_connectivity_sampled_mask;
static atomic_uint s_connectivity_current_mask;
static atomic_uint s_connectivity_seen_active;
static atomic_uint s_connectivity_seen_inactive;
static atomic_uint s_connectivity_transitions[DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT];
static atomic_bool s_connectivity_encoder_button;
static atomic_bool s_connectivity_encoder_button_initial;
static atomic_bool s_connectivity_encoder_sampled;
static atomic_bool s_connectivity_encoder_button_pressed;
static atomic_bool s_connectivity_encoder_button_released;
static uint64_t s_next_connectivity_report_us;
static atomic_bool s_morse_observer_reset_pending;

static bool connectivity_running(void)
{
    return atomic_load_explicit(&s_connectivity_state, memory_order_acquire) !=
           DIAGNOSTIC_CONNECTIVITY_IDLE;
}

static void connectivity_digital_sample(unsigned index, bool active)
{
    if (!connectivity_running() || index >= DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT) return;
    const unsigned bit = 1U << index;
    unsigned sampled = atomic_fetch_or_explicit(&s_connectivity_sampled_mask, bit,
                                                 memory_order_relaxed);
    if ((sampled & bit) == 0U) {
        if (active) {
            atomic_fetch_or_explicit(&s_connectivity_initial_mask, bit,
                                     memory_order_relaxed);
            atomic_fetch_or_explicit(&s_connectivity_current_mask, bit,
                                     memory_order_relaxed);
            atomic_fetch_or_explicit(&s_connectivity_seen_active, bit,
                                     memory_order_relaxed);
        } else {
            atomic_fetch_and_explicit(&s_connectivity_current_mask, ~bit,
                                      memory_order_relaxed);
            atomic_fetch_or_explicit(&s_connectivity_seen_inactive, bit,
                                     memory_order_relaxed);
        }
        return;
    }
    unsigned previous = active ?
        atomic_fetch_or_explicit(&s_connectivity_current_mask, bit,
                                 memory_order_relaxed) :
        atomic_fetch_and_explicit(&s_connectivity_current_mask, ~bit,
                                  memory_order_relaxed);
    bool old_active = (previous & bit) != 0U;
    if (active) atomic_fetch_or_explicit(&s_connectivity_seen_active, bit, memory_order_relaxed);
    else atomic_fetch_or_explicit(&s_connectivity_seen_inactive, bit, memory_order_relaxed);
    if (old_active != active) {
        atomic_fetch_add_explicit(&s_connectivity_transitions[index], 1U,
                                  memory_order_relaxed);
    }
}

static const char *provider_name(trace_provider_t provider)
{
    static const char *const names[] = {
        "morse", "encoder", "potentiometer", "audio", "network"
    };
    return provider < TRACE_PROVIDER_COUNT ? names[provider] : "unknown";
}

static const char *kind_name(trace_kind_t kind)
{
    switch (kind) {
    case TRACE_KIND_MORSE_RAW: return "raw";
    case TRACE_KIND_MORSE_FILTERED: return "filtered";
    case TRACE_KIND_MORSE_REJECTED: return "rejected";
    case TRACE_KIND_MORSE_OWNERSHIP: return "ownership";
    case TRACE_KIND_MORSE_BOUNDARY: return "boundary";
    case TRACE_KIND_ENCODER_PHASE: return "phase";
    case TRACE_KIND_ENCODER_DETENT: return "detent";
    case TRACE_KIND_ENCODER_BUTTON: return "button";
    case TRACE_KIND_POT_SAMPLE: return "sample";
    case TRACE_KIND_AUDIO_GATE: return "gate";
    case TRACE_KIND_AUDIO_ERROR: return "write_error";
    case TRACE_KIND_NETWORK_DISCONNECT: return "disconnect";
    case TRACE_KIND_NETWORK_CONNECTED: return "connected";
    case TRACE_KIND_NETWORK_RSSI: return "rssi";
    case TRACE_KIND_NETWORK_BSSID: return "bssid";
    case TRACE_KIND_NETWORK_CERTIFICATE: return "certificate";
    default: return "unknown";
    }
}

bool diagnostic_feature_enabled(diagnostic_feature_t feature)
{
#if CONFIG_APP_DIAGNOSTICS
    if ((unsigned)feature >= DIAGNOSTIC_FEATURE_COUNT ||
        !atomic_load_explicit(&s_initialized, memory_order_acquire)) {
        return false;
    }
    if (feature == DIAGNOSTIC_FEATURE_MORSE_CAPTURE) {
        return connectivity_running() ||
            s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_INPUT] ||
            (s_policy.feature[DIAGNOSTIC_FEATURE_INPUT_TRACE] &&
             atomic_load_explicit(&s_trace_active, memory_order_relaxed));
    }
    if ((feature == DIAGNOSTIC_FEATURE_INPUT_TRACE ||
         feature == DIAGNOSTIC_FEATURE_ENCODER_TRACE ||
         feature == DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE ||
         feature == DIAGNOSTIC_FEATURE_AUDIO_TRACE ||
         feature == DIAGNOSTIC_FEATURE_NETWORK_TRACE) &&
        !atomic_load_explicit(&s_trace_active, memory_order_relaxed)) {
        return false;
    }
    return s_policy.feature[feature];
#else
    (void)feature;
    return false;
#endif
}

bool diagnostic_connectivity_available(void)
{
#if CONFIG_APP_DIAGNOSTICS
    return atomic_load_explicit(&s_initialized, memory_order_acquire);
#else
    return false;
#endif
}

bool diagnostic_connectivity_is_exclusive(void)
{
    return connectivity_running();
}

esp_err_t diagnostic_connectivity_start(void)
{
    if (!diagnostic_connectivity_available()) return ESP_ERR_NOT_SUPPORTED;
    // 3U is a private "starting" state, not one of the public
    // diagnostic_connectivity_state_t values (IDLE=0/ACTIVE=1/STOPPING=2). The
    // CAS below claims IDLE exclusively so two racing start requests cannot
    // both proceed; the state is only published as ACTIVE once every stat
    // below has been reset, so a snapshot taken mid-reset never observes a
    // half-cleared ACTIVE session.
    unsigned expected = DIAGNOSTIC_CONNECTIVITY_IDLE;
    if (!atomic_compare_exchange_strong_explicit(
            &s_connectivity_state, &expected, 3U,
            memory_order_acq_rel, memory_order_acquire)) {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_store_explicit(&s_connectivity_initial_mask, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_sampled_mask, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_current_mask, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_seen_active, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_seen_inactive, 0U, memory_order_relaxed);
    for (unsigned i = 0; i < DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT; i++) {
        atomic_store_explicit(&s_connectivity_transitions[i], 0U, memory_order_relaxed);
    }
    atomic_store_explicit(&s_stats.encoder_cw, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.encoder_ccw, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.encoder_short, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.encoder_long, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_min, UINT8_MAX, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_max, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_sampled, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_encoder_button, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_encoder_button_initial, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_encoder_sampled, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_encoder_button_pressed, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_encoder_button_released, false, memory_order_relaxed);
    atomic_store_explicit(&s_connectivity_stop_reason,
                          DIAGNOSTIC_CONNECTIVITY_STOP_USER, memory_order_relaxed);
    atomic_store_explicit(&s_morse_observer_reset_pending, true, memory_order_release);
    uint64_t now = (uint64_t)esp_timer_get_time();
    atomic_store_explicit(&s_connectivity_deadline_us,
                          now + (uint64_t)CONNECTIVITY_TIMEOUT_MS * 1000ULL,
                          memory_order_release);
    uint32_t session = atomic_fetch_add_explicit(&s_connectivity_session, 1U,
                                                  memory_order_relaxed) + 1U;
    s_next_connectivity_report_us = now;
    atomic_store_explicit(&s_connectivity_state, DIAGNOSTIC_CONNECTIVITY_ACTIVE,
                          memory_order_release);
    ESP_LOGI(TAG, "fmt=1 event=connectivity_start session=%lu duration_ms=%lu",
             (unsigned long)session, (unsigned long)CONNECTIVITY_TIMEOUT_MS);
    return ESP_OK;
}

void diagnostic_connectivity_request_stop(diagnostic_connectivity_stop_reason_t reason)
{
    unsigned expected = DIAGNOSTIC_CONNECTIVITY_ACTIVE;
    (void)atomic_compare_exchange_strong_explicit(
        &s_connectivity_state, &expected, DIAGNOSTIC_CONNECTIVITY_STOPPING,
        memory_order_acq_rel, memory_order_acquire);
    atomic_store_explicit(&s_connectivity_stop_reason, (unsigned)reason,
                          memory_order_relaxed);
}

void diagnostic_connectivity_finish(void)
{
    unsigned state = atomic_exchange_explicit(&s_connectivity_state,
                                               DIAGNOSTIC_CONNECTIVITY_IDLE,
                                               memory_order_acq_rel);
    if (state != DIAGNOSTIC_CONNECTIVITY_IDLE) {
        ESP_LOGI(TAG, "fmt=1 event=connectivity_stop session=%lu reason=%u",
                 (unsigned long)atomic_load_explicit(&s_connectivity_session,
                                                     memory_order_relaxed),
                 atomic_load_explicit(&s_connectivity_stop_reason,
                                      memory_order_relaxed));
    }
}

void diagnostic_connectivity_sleep_sample(bool active)
{
    connectivity_digital_sample(CONNECTIVITY_SLEEP_INDEX, active);
}

void diagnostic_connectivity_encoder_sample(bool a_active, bool b_active,
                                             bool button_active)
{
    (void)a_active;
    (void)b_active;
    if (!connectivity_running()) return;
    if (!atomic_exchange_explicit(&s_connectivity_encoder_sampled, true,
                                  memory_order_relaxed)) {
        atomic_store_explicit(&s_connectivity_encoder_button_initial,
                              button_active, memory_order_relaxed);
    }
    atomic_store_explicit(&s_connectivity_encoder_button, button_active,
                          memory_order_relaxed);
    if (button_active) {
        atomic_store_explicit(&s_connectivity_encoder_button_pressed, true,
                              memory_order_relaxed);
    } else {
        atomic_store_explicit(&s_connectivity_encoder_button_released, true,
                              memory_order_relaxed);
    }
}

void diagnostic_connectivity_get_snapshot(diagnostic_connectivity_snapshot_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    out->state = (diagnostic_connectivity_state_t)atomic_load_explicit(
        &s_connectivity_state, memory_order_acquire);
    out->stop_reason = (diagnostic_connectivity_stop_reason_t)atomic_load_explicit(
        &s_connectivity_stop_reason, memory_order_relaxed);
    out->session = atomic_load_explicit(&s_connectivity_session, memory_order_relaxed);
    uint64_t now = (uint64_t)esp_timer_get_time();
    uint64_t deadline = atomic_load_explicit(&s_connectivity_deadline_us,
                                             memory_order_acquire);
    out->remaining_ms = now < deadline ? (uint32_t)((deadline - now + 999U) / 1000U) : 0U;
    unsigned initial = atomic_load_explicit(&s_connectivity_initial_mask, memory_order_relaxed);
    unsigned current = atomic_load_explicit(&s_connectivity_current_mask, memory_order_relaxed);
    unsigned seen_active = atomic_load_explicit(&s_connectivity_seen_active, memory_order_relaxed);
    unsigned seen_inactive = atomic_load_explicit(&s_connectivity_seen_inactive, memory_order_relaxed);
    bool all = true;
    for (unsigned i = 0; i < DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT; i++) {
        diagnostic_connectivity_digital_t *d = &out->digital[i];
        unsigned bit = 1U << i;
        d->initial_active = (initial & bit) != 0U;
        d->current_active = (current & bit) != 0U;
        d->seen_active = (seen_active & bit) != 0U;
        d->seen_inactive = (seen_inactive & bit) != 0U;
        d->transitions = atomic_load_explicit(&s_connectivity_transitions[i], memory_order_relaxed);
        d->passed = d->seen_active && d->seen_inactive && d->transitions != 0U;
        if (!d->passed) all = false;
    }
    out->encoder_cw = atomic_load_explicit(&s_stats.encoder_cw, memory_order_relaxed);
    out->encoder_ccw = atomic_load_explicit(&s_stats.encoder_ccw, memory_order_relaxed);
    out->encoder_button_current = atomic_load_explicit(&s_connectivity_encoder_button, memory_order_relaxed);
    out->encoder_button_initial = atomic_load_explicit(&s_connectivity_encoder_button_initial, memory_order_relaxed);
    out->encoder_button_seen_pressed = atomic_load_explicit(&s_connectivity_encoder_button_pressed, memory_order_relaxed);
    out->encoder_button_seen_released = atomic_load_explicit(&s_connectivity_encoder_button_released, memory_order_relaxed);
    out->encoder_long_seen = atomic_load_explicit(&s_stats.encoder_long, memory_order_relaxed) != 0U;
    out->encoder_passed = out->encoder_cw != 0U && out->encoder_ccw != 0U &&
                          out->encoder_button_seen_pressed &&
                          out->encoder_button_seen_released;
    if (!out->encoder_passed) all = false;
    out->potentiometer_current = (uint8_t)atomic_load_explicit(&s_stats.pot_current, memory_order_relaxed);
    unsigned pot_min = atomic_load_explicit(&s_stats.pot_min, memory_order_relaxed);
    out->potentiometer_min = pot_min == UINT8_MAX ? out->potentiometer_current : (uint8_t)pot_min;
    out->potentiometer_max = (uint8_t)atomic_load_explicit(&s_stats.pot_max, memory_order_relaxed);
    out->potentiometer_raw = atomic_load_explicit(&s_stats.pot_raw,
                                                  memory_order_relaxed);
    out->potentiometer_millivolts = atomic_load_explicit(&s_stats.pot_millivolts,
                                                         memory_order_relaxed);
    out->potentiometer_sampled = atomic_load_explicit(&s_stats.pot_sampled,
                                                      memory_order_relaxed);
    out->potentiometer_passed = out->potentiometer_max >= out->potentiometer_min &&
        (out->potentiometer_max - out->potentiometer_min) >=
            CONNECTIVITY_MIN_POT_SPAN_PERCENT;
    if (!out->potentiometer_passed) all = false;
    out->all_required_passed = all;
    unsigned sampled = atomic_load_explicit(&s_connectivity_sampled_mask,
                                            memory_order_relaxed);
    const unsigned safety_mask = (1U << DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT) - 1U;
    bool safety_sampled = (sampled & safety_mask) == safety_mask &&
        atomic_load_explicit(&s_connectivity_encoder_sampled,
                             memory_order_relaxed);
    out->all_neutral = safety_sampled && (current & safety_mask) == 0U &&
                       !out->encoder_button_current;
}

static bool trace_try_write(trace_provider_t provider, trace_kind_t kind,
                            uint32_t timestamp_us, int32_t a, int32_t b,
                            int32_t c, int32_t d)
{
    if (s_trace_queue == NULL || provider >= TRACE_PROVIDER_COUNT ||
        !atomic_load_explicit(&s_trace_active, memory_order_relaxed)) {
        return false;
    }
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    uint64_t event_us = (now_us & ~UINT64_C(0xffffffff)) | timestamp_us;
    if (event_us > now_us && event_us - now_us > (UINT64_C(1) << 31)) {
        event_us -= UINT64_C(1) << 32;
    } else if (now_us > event_us && now_us - event_us > (UINT64_C(1) << 31)) {
        event_us += UINT64_C(1) << 32;
    }
    diagnostic_trace_record_t record = {
        .timestamp_us = event_us - s_start_us,
        .sequence = atomic_fetch_add_explicit(&s_sequence, 1U,
                                              memory_order_relaxed) + 1U,
        .a = a, .b = b, .c = c, .d = d,
        .provider = (uint8_t)provider,
        .kind = (uint8_t)kind,
    };
    if (xQueueSend(s_trace_queue, &record, 0) != pdTRUE) {
        atomic_fetch_add_explicit(&s_trace_dropped[provider], 1U,
                                  memory_order_relaxed);
        return false;
    }
    atomic_fetch_add_explicit(&s_trace_captured[provider], 1U,
                              memory_order_relaxed);
    return true;
}

static void log_trace_record(const diagnostic_trace_record_t *record)
{
    const unsigned long seq = (unsigned long)record->sequence;
    const unsigned long long timestamp =
        (unsigned long long)record->timestamp_us;
    switch ((trace_provider_t)record->provider) {
    case TRACE_PROVIDER_MORSE:
        if (record->kind == TRACE_KIND_MORSE_OWNERSHIP) {
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=morse_ownership session=1 seq=%lu timestamp_us=%llu previous=%ld current=%ld",
                     seq, timestamp, (long)record->a, (long)record->b);
        } else if (record->kind == TRACE_KIND_MORSE_BOUNDARY) {
            const char *boundary = record->a == DIAGNOSTIC_MORSE_BOUNDARY_ELEMENT ?
                "element" : record->a == DIAGNOSTIC_MORSE_BOUNDARY_CHARACTER ?
                "character" : "word";
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=morse_boundary session=1 seq=%lu timestamp_us=%llu boundary=%s value=%ld pattern_length=%ld",
                     seq, timestamp, boundary, (long)record->b,
                     (long)record->c);
        } else {
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=morse_trace session=1 seq=%lu timestamp_us=%llu signal=%ld kind=%s state=%s elapsed_us=%ld",
                     seq, timestamp, (long)record->a,
                     kind_name((trace_kind_t)record->kind),
                     record->b ? "active" : "inactive", (long)record->c);
        }
        break;
    case TRACE_PROVIDER_ENCODER:
        ESP_LOGI(TRACE_TAG,
                 "fmt=1 event=encoder_trace session=1 seq=%lu timestamp_us=%llu kind=%s old_ab=%ld new_ab=%ld delta=%ld value=%ld",
                 seq, timestamp, kind_name((trace_kind_t)record->kind),
                 (long)record->a, (long)record->b,
                 (long)record->c, (long)record->d);
        break;
    case TRACE_PROVIDER_POTENTIOMETER:
        ESP_LOGI(TRACE_TAG,
                 "fmt=1 event=pot_trace session=1 seq=%lu timestamp_us=%llu raw=%ld millivolts=%ld raw_pct=%ld filtered_pct=%ld applied_pct=%ld applied=%s",
                 seq, timestamp, (long)record->a, (long)record->b,
                 (long)(record->c & 0xff),
                 (long)((record->c >> 8) & 0xff),
                 (long)(record->d & 0xff),
                 (record->d & 0x100) ? "true" : "false");
        break;
    case TRACE_PROVIDER_AUDIO:
        ESP_LOGI(TRACE_TAG,
                 "fmt=1 event=audio_trace session=1 seq=%lu timestamp_us=%llu kind=%s gate=%s error=%ld",
                 seq, timestamp, kind_name((trace_kind_t)record->kind),
                 record->a ? "true" : "false", (long)record->b);
        break;
    case TRACE_PROVIDER_NETWORK:
        if (record->kind == TRACE_KIND_NETWORK_BSSID) {
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=network_bssid session=1 seq=%lu timestamp_us=%llu bssid=%08lx%04lx rssi_dbm=%ld",
                     seq, timestamp, (unsigned long)(uint32_t)record->a,
                     (unsigned long)(record->b & 0xffff), (long)record->c);
        } else if (record->kind == TRACE_KIND_NETWORK_CERTIFICATE) {
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=network_certificate session=1 seq=%lu timestamp_us=%llu state=%ld attempt=%ld",
                     seq, timestamp, (long)record->a, (long)record->b);
        } else {
            ESP_LOGI(TRACE_TAG,
                     "fmt=1 event=network_trace session=1 seq=%lu timestamp_us=%llu kind=%s reason=%ld reconnect=%s rssi_dbm=%ld",
                     seq, timestamp, kind_name((trace_kind_t)record->kind),
                     (long)record->a, record->b ? "true" : "false",
                     (long)record->c);
        }
        break;
    default:
        break;
    }
}

static void log_trace_drops(void)
{
    for (unsigned provider = 0; provider < TRACE_PROVIDER_COUNT; provider++) {
        uint32_t captured = atomic_load_explicit(&s_trace_captured[provider],
                                                 memory_order_relaxed);
        uint32_t dropped = atomic_load_explicit(&s_trace_dropped[provider],
                                                memory_order_relaxed);
        bool enabled =
            (provider == TRACE_PROVIDER_MORSE && s_policy.feature[DIAGNOSTIC_FEATURE_INPUT_TRACE]) ||
            (provider == TRACE_PROVIDER_ENCODER && s_policy.feature[DIAGNOSTIC_FEATURE_ENCODER_TRACE]) ||
            (provider == TRACE_PROVIDER_POTENTIOMETER && s_policy.feature[DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE]) ||
            (provider == TRACE_PROVIDER_AUDIO && s_policy.feature[DIAGNOSTIC_FEATURE_AUDIO_TRACE]) ||
            (provider == TRACE_PROVIDER_NETWORK && s_policy.feature[DIAGNOSTIC_FEATURE_NETWORK_TRACE]);
        if (enabled) {
            ESP_LOGW(TRACE_TAG,
                     "fmt=1 event=trace_drop session=1 provider=%s captured=%lu dropped=%lu",
                     provider_name((trace_provider_t)provider),
                     (unsigned long)captured, (unsigned long)dropped);
        }
    }
}

static void log_passive_summaries(void)
{
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_INPUT]) {
        ESP_LOGI("diag_input",
                 "fmt=1 event=input_summary session=1 state_mask=0x%03lx transitions=%lu,%lu,%lu,%lu,%lu,%lu event_drops=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.current_mask, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[0], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[1], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[2], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[3], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[4], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.transition_count[5], memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_counters[DIAGNOSTIC_COUNTER_MORSE_EVENT_DROPS], memory_order_relaxed));
    }
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_ENCODER]) {
        ESP_LOGI("diag_encoder",
                 "fmt=1 event=encoder_summary session=1 valid=%lu invalid=%lu cw=%lu ccw=%lu short=%lu long=%lu ui_drops=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.valid_encoder_transitions, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.invalid_encoder_transitions, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.encoder_cw, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.encoder_ccw, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.encoder_short, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.encoder_long, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_counters[DIAGNOSTIC_COUNTER_ENCODER_UI_DROPS], memory_order_relaxed));
    }
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_POTENTIOMETER]) {
        ESP_LOGI("diag_pot",
                 "fmt=1 event=pot_summary session=1 current_pct=%lu min_pct=%lu max_pct=%lu applied_pct=%lu calibrated=%s failures=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.pot_current, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.pot_min, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.pot_max, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.pot_applied, memory_order_relaxed),
                 atomic_load_explicit(&s_stats.pot_calibrated, memory_order_relaxed) ? "true" : "false",
                 (unsigned long)atomic_load_explicit(&s_stats.pot_failures, memory_order_relaxed));
    }
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_AUDIO]) {
        ESP_LOGI("diag_audio",
                 "fmt=1 event=audio_summary session=1 gate_transitions=%lu write_errors=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.audio_gate_transitions, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.audio_write_errors, memory_order_relaxed));
    }
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_HEALTH]) {
        ESP_LOGI("diag_health",
                 "fmt=1 event=health_summary session=1 internal_free=%lu internal_min=%lu spiram_free=%lu trace_drops=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.internal_free, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.internal_min, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.spiram_free, memory_order_relaxed),
                 (unsigned long)(atomic_load_explicit(&s_trace_dropped[0], memory_order_relaxed) +
                                 atomic_load_explicit(&s_trace_dropped[1], memory_order_relaxed) +
                                 atomic_load_explicit(&s_trace_dropped[2], memory_order_relaxed) +
                                 atomic_load_explicit(&s_trace_dropped[3], memory_order_relaxed) +
                                 atomic_load_explicit(&s_trace_dropped[4], memory_order_relaxed)));
    }
    if (s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_NETWORK]) {
        ESP_LOGI("diag_network",
                 "fmt=1 event=network_summary session=1 disconnects=%lu reconnects=%lu rssi_dbm=%ld last_reason=%lu",
                 (unsigned long)atomic_load_explicit(&s_stats.network_disconnects, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.network_reconnects, memory_order_relaxed),
                 (long)atomic_load_explicit(&s_stats.network_rssi, memory_order_relaxed),
                 (unsigned long)atomic_load_explicit(&s_stats.network_last_reason, memory_order_relaxed));
    }
}

static void diagnostic_task(void *arg)
{
    (void)arg;
    uint64_t next_report_us = s_start_us +
        (uint64_t)s_policy.report_interval_ms * 1000ULL;
    for (;;) {
        uint64_t now_us = (uint64_t)esp_timer_get_time();
        if (s_trace_queue != NULL) {
            diagnostic_trace_record_t record;
            unsigned drained = 0;
            while (drained < DIAGNOSTIC_DRAIN_BURST &&
                   xQueueReceive(s_trace_queue, &record, 0) == pdTRUE) {
                log_trace_record(&record);
                drained++;
            }
            if (now_us >= s_next_trace_report_us) {
                log_trace_drops();
                s_next_trace_report_us = now_us +
                    (uint64_t)s_policy.trace_report_interval_ms * 1000ULL;
            }
        }

        if (now_us >= next_report_us) {
            log_passive_summaries();
            next_report_us = now_us +
                (uint64_t)s_policy.report_interval_ms * 1000ULL;
        }
        if (connectivity_running() && now_us >= s_next_connectivity_report_us) {
            diagnostic_connectivity_snapshot_t snapshot;
            diagnostic_connectivity_get_snapshot(&snapshot);
            ESP_LOGI("diag_connectivity",
                     "fmt=1 event=connectivity_summary session=%lu state=%u remaining_ms=%lu keys_pass=%u encoder_pass=%u pot_min=%u pot_max=%u pot_pass=%u overall_pass=%u",
                     (unsigned long)snapshot.session, (unsigned)snapshot.state,
                     (unsigned long)snapshot.remaining_ms,
                     (unsigned)(snapshot.digital[0].passed && snapshot.digital[1].passed &&
                                snapshot.digital[2].passed && snapshot.digital[3].passed &&
                                snapshot.digital[4].passed && snapshot.digital[5].passed),
                     snapshot.encoder_passed ? 1U : 0U,
                     snapshot.potentiometer_min, snapshot.potentiometer_max,
                     snapshot.potentiometer_passed ? 1U : 0U,
                     snapshot.all_required_passed ? 1U : 0U);
            s_next_connectivity_report_us = now_us +
                (uint64_t)CONNECTIVITY_SERIAL_REPORT_MS * 1000ULL;
        }
        vTaskDelay(pdMS_TO_TICKS(DIAGNOSTIC_IDLE_MS));
    }
}

esp_err_t diagnostic_service_init(void)
{
#if !CONFIG_APP_DIAGNOSTICS
    atomic_store_explicit(&s_initialized, true, memory_order_release);
    return ESP_OK;
#else
    if (atomic_load_explicit(&s_initialized, memory_order_acquire)) {
        return ESP_OK;
    }
    const system_config_t *config = system_config_get();
    if (config == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const system_config_diagnostics_t *diag = &config->diagnostics;
    s_policy.report_interval_ms = (uint32_t)diag->passive.report_interval_ms;
    s_policy.trace_report_interval_ms =
        (uint32_t)diag->input_trace.duration_ms;
    // Version-1 printEveryEvent remains accepted for file compatibility.
    // Enabled traces are always streamed by the bounded low-priority drain.
    s_policy.morse_debounce_us =
        (uint32_t)config->input_tuning.morse.contact_debounce_ms * 1000U;
    s_policy.pot_report_interval_us =
        (uint32_t)diag->potentiometer_trace.report_interval_ms * 1000U;
    s_policy.trace_depth = (uint16_t)diag->input_trace.buffer_events;
    s_policy.input_raw = diag->input_trace.capture_raw_edges;
    s_policy.input_filtered = diag->input_trace.capture_filtered_edges;
    s_policy.input_rejected = diag->input_trace.capture_rejected_pulses;
    s_policy.input_ownership = diag->input_trace.capture_input_ownership;
    s_policy.encoder_phases = diag->encoder_trace.capture_raw_phases;
    s_policy.encoder_invalid = diag->encoder_trace.capture_invalid_transitions;
    s_policy.encoder_detents = diag->encoder_trace.capture_detents;
    s_policy.encoder_buttons = diag->encoder_trace.capture_button_durations;
    s_policy.pot_raw = diag->potentiometer_trace.capture_raw_adc;
    s_policy.pot_millivolts = diag->potentiometer_trace.capture_millivolts;
    s_policy.pot_filtered = diag->potentiometer_trace.capture_filtered_percent;
    s_policy.pot_applied = diag->potentiometer_trace.capture_applied_percent;
    s_policy.audio_gates = diag->audio_trace.capture_gate_transitions;
    s_policy.audio_errors = diag->audio_trace.capture_underruns;
    s_policy.network_rssi = diag->network_trace.include_rssi;
    s_policy.network_reconnect = diag->network_trace.include_reconnect_state;
    s_policy.network_bssid = diag->network_trace.include_bssid_selection;
    s_policy.network_certificate =
        diag->network_trace.include_certificate_probe_state;
    s_start_us = (uint64_t)esp_timer_get_time();
    atomic_store_explicit(&s_stats.pot_min, UINT8_MAX, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_millivolts, -1, memory_order_relaxed);
    if (!diag->enabled) {
        atomic_store_explicit(&s_initialized, true, memory_order_release);
        return ESP_OK;
    }

    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_INPUT] =
        diag->passive.enabled && diag->passive.inputs;
    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_ENCODER] =
        diag->passive.enabled && diag->passive.encoder;
    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_POTENTIOMETER] =
        diag->passive.enabled && diag->passive.potentiometer;
    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_AUDIO] =
        diag->passive.enabled && diag->passive.audio;
    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_HEALTH] =
        diag->passive.enabled && diag->passive.health;
    s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_NETWORK] =
        diag->passive.enabled && diag->passive.network;
    s_policy.feature[DIAGNOSTIC_FEATURE_INPUT_TRACE] = diag->input_trace.enabled;
    s_policy.feature[DIAGNOSTIC_FEATURE_ENCODER_TRACE] = diag->encoder_trace.enabled;
    s_policy.feature[DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE] = diag->potentiometer_trace.enabled;
    s_policy.feature[DIAGNOSTIC_FEATURE_AUDIO_TRACE] = diag->audio_trace.enabled;
    s_policy.feature[DIAGNOSTIC_FEATURE_NETWORK_TRACE] = diag->network_trace.enabled;
    s_policy.feature[DIAGNOSTIC_FEATURE_MORSE_CAPTURE] =
        s_policy.feature[DIAGNOSTIC_FEATURE_PASSIVE_INPUT] ||
        s_policy.feature[DIAGNOSTIC_FEATURE_INPUT_TRACE];

    bool trace_enabled = diag->input_trace.enabled || diag->encoder_trace.enabled ||
        diag->potentiometer_trace.enabled || diag->audio_trace.enabled ||
        diag->network_trace.enabled;
    atomic_store_explicit(&s_stats.network_rssi, -127, memory_order_relaxed);

    if (trace_enabled) {
        size_t trace_storage_size =
            (size_t)s_policy.trace_depth * sizeof(diagnostic_trace_record_t);
        s_trace_queue_storage = heap_caps_malloc(
            trace_storage_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_trace_queue_storage == NULL) {
            ESP_LOGE(TAG, "failed to allocate %u-byte trace buffer in PSRAM",
                     (unsigned)trace_storage_size);
            return ESP_ERR_NO_MEM;
        }
        s_trace_queue = xQueueCreateStatic(s_policy.trace_depth,
                                           sizeof(diagnostic_trace_record_t),
                                           s_trace_queue_storage,
                                           &s_trace_queue_state);
        if (s_trace_queue == NULL) {
            heap_caps_free(s_trace_queue_storage);
            s_trace_queue_storage = NULL;
            return ESP_ERR_NO_MEM;
        }
        s_next_trace_report_us = s_start_us +
            (uint64_t)s_policy.trace_report_interval_ms * 1000ULL;
        atomic_store_explicit(&s_trace_active, true, memory_order_release);
    }
    atomic_store_explicit(&s_initialized, true, memory_order_release);

    // The task also emits the serial connectivity_summary of a Diagnostics
    // session, so it runs whenever the diagnostics master switch is on.
    if (xTaskCreate(diagnostic_task, "diagnostic", DIAGNOSTIC_TASK_STACK,
                    NULL, DIAGNOSTIC_TASK_PRIORITY, NULL) != pdPASS) {
        atomic_store_explicit(&s_initialized, false, memory_order_release);
        atomic_store_explicit(&s_trace_active, false, memory_order_release);
        if (s_trace_queue != NULL) {
            vQueueDelete(s_trace_queue);
            s_trace_queue = NULL;
        }
        heap_caps_free(s_trace_queue_storage);
        s_trace_queue_storage = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=diagnostic_init enabled=true task=true trace=%s",
             trace_enabled ? "true" : "false");
    return ESP_OK;
#endif
}

void diagnostic_counter_add(diagnostic_counter_t counter, uint32_t amount)
{
    bool enabled = counter == DIAGNOSTIC_COUNTER_MORSE_EVENT_DROPS ?
        diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_INPUT) :
        diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_ENCODER);
    if ((unsigned)counter < DIAGNOSTIC_COUNTER_COUNT && enabled) {
        atomic_fetch_add_explicit(&s_counters[counter], amount, memory_order_relaxed);
    }
}

void diagnostic_morse_sample(uint16_t raw_mask, uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_MORSE_CAPTURE)) return;
    if (atomic_exchange_explicit(&s_morse_observer_reset_pending, false,
                                 memory_order_acq_rel)) {
        s_morse_initialized = false;
        s_morse_pending_mask = 0U;
    }
    const uint16_t mask_limit = (1U << DIAGNOSTIC_MORSE_SIGNAL_COUNT) - 1U;
    raw_mask &= mask_limit;
    if (!s_morse_initialized) {
        s_morse_initialized = true;
        s_morse_raw_mask = raw_mask;
        s_morse_filtered_mask = raw_mask;
        atomic_store_explicit(&s_stats.current_mask, raw_mask, memory_order_relaxed);
        for (unsigned i = 0; i < DIAGNOSTIC_MORSE_SIGNAL_COUNT; i++) {
            s_morse_raw_change_us[i] = timestamp_us;
            if (connectivity_running()) {
                connectivity_digital_sample(i, (raw_mask & (1U << i)) != 0U);
            }
        }
        return;
    }
    uint16_t raw_changed = raw_mask ^ s_morse_raw_mask;
    for (unsigned i = 0; i < DIAGNOSTIC_MORSE_SIGNAL_COUNT; i++) {
        uint16_t bit = (uint16_t)(1U << i);
        if ((raw_changed & bit) != 0U) {
            bool active = (raw_mask & bit) != 0U;
            uint32_t elapsed = timestamp_us - s_morse_raw_change_us[i];
            s_morse_raw_change_us[i] = timestamp_us;
            if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_INPUT_TRACE) &&
                s_policy.input_raw) {
                (void)trace_try_write(TRACE_PROVIDER_MORSE, TRACE_KIND_MORSE_RAW,
                                      timestamp_us, (int32_t)i, active, elapsed, 0);
            }
            if ((s_morse_pending_mask & bit) != 0U &&
                active == ((s_morse_filtered_mask & bit) != 0U)) {
                if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_INPUT_TRACE) &&
                    s_policy.input_rejected) {
                    (void)trace_try_write(TRACE_PROVIDER_MORSE,
                                          TRACE_KIND_MORSE_REJECTED,
                                          timestamp_us, (int32_t)i, active,
                                          elapsed, 0);
                }
                s_morse_pending_mask &= (uint16_t)~bit;
            } else {
                s_morse_pending_mask |= bit;
            }
        }
        bool raw_active = (raw_mask & bit) != 0U;
        bool filtered_active = (s_morse_filtered_mask & bit) != 0U;
        if (raw_active != filtered_active &&
            timestamp_us - s_morse_raw_change_us[i] >= s_policy.morse_debounce_us) {
            if (raw_active) s_morse_filtered_mask |= bit;
            else s_morse_filtered_mask &= (uint16_t)~bit;
            atomic_fetch_add_explicit(&s_stats.transition_count[i], 1U,
                                      memory_order_relaxed);
            if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_INPUT_TRACE) &&
                s_policy.input_filtered) {
                (void)trace_try_write(TRACE_PROVIDER_MORSE,
                                      TRACE_KIND_MORSE_FILTERED,
                                      timestamp_us, (int32_t)i, raw_active,
                                      timestamp_us - s_morse_raw_change_us[i], 0);
            }
            s_morse_pending_mask &= (uint16_t)~bit;
        }
    }
    s_morse_raw_mask = raw_mask;
    atomic_store_explicit(&s_stats.current_mask, s_morse_filtered_mask, memory_order_relaxed);
    if (connectivity_running()) {
        for (unsigned i = 0; i < DIAGNOSTIC_MORSE_SIGNAL_COUNT; i++) {
            connectivity_digital_sample(i, (s_morse_filtered_mask & (1U << i)) != 0U);
        }
    }
}

void diagnostic_encoder_transition(uint8_t old_ab, uint8_t new_ab,
                                   int8_t delta, int8_t accumulation,
                                   int8_t detent, uint32_t timestamp_us)
{
    if (!connectivity_running() &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_ENCODER) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_ENCODER_TRACE)) return;
    if (delta == 0) {
        atomic_fetch_add_explicit(&s_stats.invalid_encoder_transitions, 1U,
                                  memory_order_relaxed);
    } else {
        atomic_fetch_add_explicit(&s_stats.valid_encoder_transitions, 1U,
                                  memory_order_relaxed);
    }
    if (detent > 0) atomic_fetch_add_explicit(&s_stats.encoder_cw, 1U, memory_order_relaxed);
    if (detent < 0) atomic_fetch_add_explicit(&s_stats.encoder_ccw, 1U, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_ENCODER_TRACE)) {
        bool emit = detent != 0 ? s_policy.encoder_detents :
            (delta == 0 ? s_policy.encoder_invalid : s_policy.encoder_phases);
        if (emit) {
            (void)trace_try_write(TRACE_PROVIDER_ENCODER,
                                  detent == 0 ? TRACE_KIND_ENCODER_PHASE : TRACE_KIND_ENCODER_DETENT,
                                  timestamp_us, old_ab, new_ab, delta,
                                  detent == 0 ? accumulation : detent);
        }
    }
}

void diagnostic_morse_ownership(uint8_t previous_input, uint8_t current_input,
                                uint32_t timestamp_us)
{
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_INPUT_TRACE) &&
        s_policy.input_ownership) {
        (void)trace_try_write(TRACE_PROVIDER_MORSE, TRACE_KIND_MORSE_OWNERSHIP,
                              timestamp_us, previous_input, current_input, 0, 0);
    }
}

void diagnostic_morse_boundary(diagnostic_morse_boundary_t boundary,
                               char value, uint8_t pattern_length,
                               uint32_t timestamp_us)
{
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_INPUT_TRACE) &&
        s_policy.input_ownership) {
        (void)trace_try_write(TRACE_PROVIDER_MORSE, TRACE_KIND_MORSE_BOUNDARY,
                              timestamp_us, boundary, (uint8_t)value,
                              pattern_length, 0);
    }
}

void diagnostic_encoder_button(diagnostic_encoder_button_event_t event,
                               uint32_t held_us, uint32_t timestamp_us)
{
    if (!connectivity_running() &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_ENCODER) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_ENCODER_TRACE)) return;
    if (connectivity_running()) {
        if (event == DIAGNOSTIC_ENCODER_BUTTON_PRESS) {
            atomic_store_explicit(&s_connectivity_encoder_button, true, memory_order_relaxed);
            atomic_store_explicit(&s_connectivity_encoder_button_pressed, true, memory_order_relaxed);
        } else {
            atomic_store_explicit(&s_connectivity_encoder_button, false, memory_order_relaxed);
            atomic_store_explicit(&s_connectivity_encoder_button_released, true, memory_order_relaxed);
        }
    }
    if (event == DIAGNOSTIC_ENCODER_BUTTON_SHORT) {
        atomic_fetch_add_explicit(&s_stats.encoder_short, 1U, memory_order_relaxed);
    } else if (event == DIAGNOSTIC_ENCODER_BUTTON_LONG) {
        atomic_fetch_add_explicit(&s_stats.encoder_long, 1U, memory_order_relaxed);
    }
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_ENCODER_TRACE) &&
        s_policy.encoder_buttons) {
        (void)trace_try_write(TRACE_PROVIDER_ENCODER, TRACE_KIND_ENCODER_BUTTON,
                              timestamp_us, event, (int32_t)held_us, 0, 0);
    }
}

static void atomic_update_min(atomic_uint *value, unsigned next)
{
    unsigned current = atomic_load_explicit(value, memory_order_relaxed);
    while (next < current &&
           !atomic_compare_exchange_weak_explicit(value, &current, next,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {}
}

static void atomic_update_max(atomic_uint *value, unsigned next)
{
    unsigned current = atomic_load_explicit(value, memory_order_relaxed);
    while (next > current &&
           !atomic_compare_exchange_weak_explicit(value, &current, next,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {}
}

void diagnostic_potentiometer_sample(const diagnostic_pot_sample_t *sample,
                                     uint32_t timestamp_us)
{
    if (sample == NULL ||
        (!connectivity_running() &&
         !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_POTENTIOMETER) &&
         !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE))) return;
    atomic_store_explicit(&s_stats.pot_current, sample->filtered_percent, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_raw, sample->raw, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_millivolts, sample->millivolts,
                          memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_sampled, true, memory_order_release);
    atomic_update_min(&s_stats.pot_min, sample->filtered_percent);
    atomic_update_max(&s_stats.pot_max, sample->filtered_percent);
    atomic_store_explicit(&s_stats.pot_applied, sample->applied_percent, memory_order_relaxed);
    atomic_store_explicit(&s_stats.pot_calibrated, sample->calibrated, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE) &&
        (s_last_pot_trace_us == 0U ||
         timestamp_us - s_last_pot_trace_us >= s_policy.pot_report_interval_us)) {
        s_last_pot_trace_us = timestamp_us;
        (void)trace_try_write(TRACE_PROVIDER_POTENTIOMETER, TRACE_KIND_POT_SAMPLE,
                              timestamp_us,
                              s_policy.pot_raw ? sample->raw : -1,
                              s_policy.pot_millivolts ? sample->millivolts : -1,
                              sample->raw_percent |
                                  ((int32_t)(s_policy.pot_filtered ? sample->filtered_percent : 0xffU) << 8),
                              (s_policy.pot_applied ? sample->applied_percent : 0xffU) |
                                  (sample->applied && s_policy.pot_applied ? 0x100 : 0));
    }
}

void diagnostic_potentiometer_read_failed(void)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_POTENTIOMETER) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE)) return;
    atomic_fetch_add_explicit(&s_stats.pot_failures, 1U, memory_order_relaxed);
}

void diagnostic_audio_gate(bool enabled, uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_AUDIO) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_AUDIO_TRACE)) return;
    atomic_fetch_add_explicit(&s_stats.audio_gate_transitions, 1U, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_AUDIO_TRACE) &&
        s_policy.audio_gates) {
        (void)trace_try_write(TRACE_PROVIDER_AUDIO, TRACE_KIND_AUDIO_GATE,
                              timestamp_us, enabled, 0, 0, 0);
    }
}

void diagnostic_audio_write_error(esp_err_t error, uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_AUDIO) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_AUDIO_TRACE)) return;
    atomic_fetch_add_explicit(&s_stats.audio_write_errors, 1U, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_AUDIO_TRACE) &&
        s_policy.audio_errors) {
        (void)trace_try_write(TRACE_PROVIDER_AUDIO, TRACE_KIND_AUDIO_ERROR,
                              timestamp_us, 0, error, 0, 0);
    }
}

void diagnostic_health_sample(uint32_t internal_free_bytes,
                              uint32_t internal_min_bytes,
                              uint32_t spiram_free_bytes)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_HEALTH)) return;
    atomic_store_explicit(&s_stats.internal_free, internal_free_bytes, memory_order_relaxed);
    atomic_store_explicit(&s_stats.internal_min, internal_min_bytes, memory_order_relaxed);
    atomic_store_explicit(&s_stats.spiram_free, spiram_free_bytes, memory_order_relaxed);
}

void diagnostic_network_disconnect(uint16_t reason, bool reconnect_pending,
                                   uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_NETWORK) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE)) return;
    atomic_fetch_add_explicit(&s_stats.network_disconnects, 1U, memory_order_relaxed);
    atomic_store_explicit(&s_stats.network_last_reason, reason, memory_order_relaxed);
    atomic_store_explicit(&s_stats.network_seen_disconnect, true, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE) &&
        s_policy.network_reconnect) {
        (void)trace_try_write(TRACE_PROVIDER_NETWORK, TRACE_KIND_NETWORK_DISCONNECT,
                              timestamp_us, reason, reconnect_pending, 0, 0);
    }
}

void diagnostic_network_connected(uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_NETWORK) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE)) return;
    if (atomic_exchange_explicit(&s_stats.network_seen_disconnect, false,
                                 memory_order_relaxed)) {
        atomic_fetch_add_explicit(&s_stats.network_reconnects, 1U,
                                  memory_order_relaxed);
    }
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE) &&
        s_policy.network_reconnect) {
        (void)trace_try_write(TRACE_PROVIDER_NETWORK, TRACE_KIND_NETWORK_CONNECTED,
                              timestamp_us, 0, 1, 0, 0);
    }
}

void diagnostic_network_rssi(int8_t rssi_dbm, uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_PASSIVE_NETWORK) &&
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE)) return;
    atomic_store_explicit(&s_stats.network_rssi, rssi_dbm, memory_order_relaxed);
    if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE) &&
        s_policy.network_rssi) {
        (void)trace_try_write(TRACE_PROVIDER_NETWORK, TRACE_KIND_NETWORK_RSSI,
                              timestamp_us, 0, 0, rssi_dbm, 0);
    }
}

void diagnostic_network_bssid(const uint8_t bssid[6], int8_t rssi_dbm,
                              uint32_t timestamp_us)
{
    if (bssid == NULL ||
        !diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE) ||
        !s_policy.network_bssid) return;
    if (s_bssid_initialized && memcmp(s_last_bssid, bssid, sizeof(s_last_bssid)) == 0) {
        return;
    }
    memcpy(s_last_bssid, bssid, sizeof(s_last_bssid));
    s_bssid_initialized = true;
    uint32_t first = ((uint32_t)bssid[0] << 24) | ((uint32_t)bssid[1] << 16) |
                     ((uint32_t)bssid[2] << 8) | bssid[3];
    uint16_t last = ((uint16_t)bssid[4] << 8) | bssid[5];
    (void)trace_try_write(TRACE_PROVIDER_NETWORK, TRACE_KIND_NETWORK_BSSID,
                          timestamp_us, (int32_t)first, last, rssi_dbm, 0);
}

void diagnostic_network_certificate_state(diagnostic_cert_probe_state_t state,
                                          uint32_t attempt_id,
                                          uint32_t timestamp_us)
{
    if (!diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_NETWORK_TRACE) ||
        !s_policy.network_certificate) return;
    (void)trace_try_write(TRACE_PROVIDER_NETWORK, TRACE_KIND_NETWORK_CERTIFICATE,
                          timestamp_us, state, (int32_t)attempt_id, 0, 0);
}
