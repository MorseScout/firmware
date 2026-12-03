#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Optional, config-gated instrumentation for board bring-up and field
 * debugging. Three independent facilities share one module:
 *
 *  - Passive summaries: low-rate ESP_LOGI snapshots of running counters
 *    (input transitions, encoder detents, potentiometer range, audio gate
 *    toggles, heap headroom, Wi-Fi reconnects). Cheap enough to leave on.
 *  - Event traces: per-event records (raw/filtered edges, encoder phases,
 *    network state changes, ...) queued from producer tasks/ISRs and drained
 *    to the log by one low-priority task, so a slow log sink never blocks a
 *    real-time producer. Feature-gated per source; see diagnostic_feature_t.
 *  - Connectivity self-test: an EXCLUSIVE, one-at-a-time procedure, started
 *    by the Settings -> Diagnostics screen, that walks a technician through
 *    exercising every key contact, the sleep button, the encoder, and the
 *    volume potentiometer, and reports pass/fail per signal against fixed
 *    criteria. Only one can run at a time (diagnostic_connectivity_is_exclusive
 *    tells callers to suppress normal input handling while it does).
 *
 * All of this is compiled out to no-ops when CONFIG_APP_DIAGNOSTICS is off
 * (see the macro block below). Passive summaries and traces are gated further
 * per-feature by system_config's diagnostics section at runtime; the
 * connectivity self-test is not. Callers can call these functions
 * unconditionally without checking a build flag first.
 *
 * Threading: setters below (diagnostic_counter_add, diagnostic_*_sample,
 * diagnostic_*_transition, ...) are called from many different tasks and one
 * ISR (encoder/morse GPIO edges) and update only lock-free atomics or push to
 * a bounded queue — never block, never take a mutex. Only diagnostic_task
 * (started by diagnostic_service_init) drains the trace queue and logs.
 */

typedef enum {
    DIAGNOSTIC_FEATURE_PASSIVE_INPUT = 0,
    DIAGNOSTIC_FEATURE_PASSIVE_ENCODER,
    DIAGNOSTIC_FEATURE_PASSIVE_POTENTIOMETER,
    DIAGNOSTIC_FEATURE_PASSIVE_AUDIO,
    DIAGNOSTIC_FEATURE_PASSIVE_HEALTH,
    DIAGNOSTIC_FEATURE_PASSIVE_NETWORK,
    DIAGNOSTIC_FEATURE_INPUT_TRACE,
    DIAGNOSTIC_FEATURE_ENCODER_TRACE,
    DIAGNOSTIC_FEATURE_POTENTIOMETER_TRACE,
    DIAGNOSTIC_FEATURE_AUDIO_TRACE,
    DIAGNOSTIC_FEATURE_NETWORK_TRACE,
    DIAGNOSTIC_FEATURE_MORSE_CAPTURE,
    DIAGNOSTIC_FEATURE_COUNT,
} diagnostic_feature_t;

typedef enum {
    DIAGNOSTIC_COUNTER_MORSE_EVENT_DROPS = 0,
    DIAGNOSTIC_COUNTER_ENCODER_UI_DROPS,
    DIAGNOSTIC_COUNTER_COUNT,
} diagnostic_counter_t;

typedef enum {
    DIAGNOSTIC_ENCODER_BUTTON_PRESS = 1,
    DIAGNOSTIC_ENCODER_BUTTON_SHORT,
    DIAGNOSTIC_ENCODER_BUTTON_LONG,
} diagnostic_encoder_button_event_t;

typedef enum {
    DIAGNOSTIC_MORSE_BOUNDARY_ELEMENT = 1,
    DIAGNOSTIC_MORSE_BOUNDARY_CHARACTER,
    DIAGNOSTIC_MORSE_BOUNDARY_WORD,
} diagnostic_morse_boundary_t;

typedef enum {
    DIAGNOSTIC_CERT_PROBE_READY = 1,
    DIAGNOSTIC_CERT_PROBE_ARMED,
    DIAGNOSTIC_CERT_PROBE_RESULT_AVAILABLE,
    DIAGNOSTIC_CERT_PROBE_CLEARED,
    DIAGNOSTIC_CERT_PROBE_ERROR,
} diagnostic_cert_probe_state_t;

typedef struct {
    int raw;
    int millivolts;
    uint8_t raw_percent;
    uint8_t filtered_percent;
    uint8_t applied_percent;
    bool calibrated;
    bool applied;
} diagnostic_pot_sample_t;

#define DIAGNOSTIC_CONNECTIVITY_KEY_SIGNAL_COUNT 6
/* Digital rows: 0..5 key tip/ring contacts, 6 sleep button. */
#define DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT 7

typedef enum {
    DIAGNOSTIC_CONNECTIVITY_IDLE = 0,
    DIAGNOSTIC_CONNECTIVITY_ACTIVE,
    DIAGNOSTIC_CONNECTIVITY_STOPPING,
} diagnostic_connectivity_state_t;

typedef enum {
    DIAGNOSTIC_CONNECTIVITY_STOP_USER = 0,
    DIAGNOSTIC_CONNECTIVITY_STOP_TIMEOUT,
    DIAGNOSTIC_CONNECTIVITY_STOP_ERROR,
} diagnostic_connectivity_stop_reason_t;

typedef struct {
    bool initial_active;
    bool current_active;
    bool seen_active;
    bool seen_inactive;
    bool passed;
    uint32_t transitions;
} diagnostic_connectivity_digital_t;

typedef struct {
    diagnostic_connectivity_state_t state;
    diagnostic_connectivity_stop_reason_t stop_reason;
    uint32_t session;
    uint32_t remaining_ms;
    diagnostic_connectivity_digital_t digital[DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT];
    uint32_t encoder_cw;
    uint32_t encoder_ccw;
    bool encoder_button_current;
    bool encoder_button_initial;
    bool encoder_button_seen_pressed;
    bool encoder_button_seen_released;
    bool encoder_long_seen;
    bool encoder_passed;
    uint8_t potentiometer_current;
    uint8_t potentiometer_min;
    uint8_t potentiometer_max;
    int32_t potentiometer_raw;
    int32_t potentiometer_millivolts;
    bool potentiometer_sampled;
    bool potentiometer_passed;
    bool all_required_passed;
    bool all_neutral;
} diagnostic_connectivity_snapshot_t;

esp_err_t diagnostic_service_init(void);
bool diagnostic_feature_enabled(diagnostic_feature_t feature);
bool diagnostic_connectivity_available(void);
bool diagnostic_connectivity_is_exclusive(void);
esp_err_t diagnostic_connectivity_start(void);
void diagnostic_connectivity_request_stop(diagnostic_connectivity_stop_reason_t reason);
void diagnostic_connectivity_finish(void);
void diagnostic_connectivity_get_snapshot(diagnostic_connectivity_snapshot_t *out);
void diagnostic_connectivity_sleep_sample(bool active);
void diagnostic_connectivity_encoder_sample(bool a_active, bool b_active,
                                             bool button_active);

void diagnostic_counter_add(diagnostic_counter_t counter, uint32_t amount);
void diagnostic_morse_sample(uint16_t raw_mask, uint32_t timestamp_us);
void diagnostic_morse_ownership(uint8_t previous_input, uint8_t current_input,
                                uint32_t timestamp_us);
void diagnostic_morse_boundary(diagnostic_morse_boundary_t boundary,
                               char value, uint8_t pattern_length,
                               uint32_t timestamp_us);
void diagnostic_encoder_transition(uint8_t old_ab, uint8_t new_ab,
                                   int8_t delta, int8_t accumulation,
                                   int8_t detent, uint32_t timestamp_us);
void diagnostic_encoder_button(diagnostic_encoder_button_event_t event,
                               uint32_t held_us, uint32_t timestamp_us);
void diagnostic_potentiometer_sample(const diagnostic_pot_sample_t *sample,
                                     uint32_t timestamp_us);
void diagnostic_potentiometer_read_failed(void);
void diagnostic_audio_gate(bool enabled, uint32_t timestamp_us);
void diagnostic_audio_write_error(esp_err_t error, uint32_t timestamp_us);
void diagnostic_health_sample(uint32_t internal_free_bytes,
                              uint32_t internal_min_bytes,
                              uint32_t spiram_free_bytes);
void diagnostic_network_disconnect(uint16_t reason, bool reconnect_pending,
                                   uint32_t timestamp_us);
void diagnostic_network_connected(uint32_t timestamp_us);
void diagnostic_network_rssi(int8_t rssi_dbm, uint32_t timestamp_us);
void diagnostic_network_bssid(const uint8_t bssid[6], int8_t rssi_dbm,
                              uint32_t timestamp_us);
void diagnostic_network_certificate_state(diagnostic_cert_probe_state_t state,
                                          uint32_t attempt_id,
                                          uint32_t timestamp_us);

#if !CONFIG_APP_DIAGNOSTICS && !defined(DIAGNOSTIC_SERVICE_IMPLEMENTATION)
#define diagnostic_service_init() (ESP_OK)
#define diagnostic_feature_enabled(feature) (false)
#define diagnostic_connectivity_available() (false)
#define diagnostic_connectivity_is_exclusive() (false)
#define diagnostic_connectivity_start() (ESP_ERR_NOT_SUPPORTED)
#define diagnostic_connectivity_request_stop(reason) ((void)0)
#define diagnostic_connectivity_finish() ((void)0)
#define diagnostic_connectivity_get_snapshot(out) ((void)0)
#define diagnostic_connectivity_sleep_sample(active) ((void)0)
#define diagnostic_connectivity_encoder_sample(a, b, button) ((void)0)
#define diagnostic_counter_add(counter, amount) ((void)0)
#define diagnostic_morse_sample(raw_mask, timestamp_us) ((void)0)
#define diagnostic_morse_ownership(previous_input, current_input, timestamp_us) ((void)0)
#define diagnostic_morse_boundary(boundary, value, pattern_length, timestamp_us) ((void)0)
#define diagnostic_encoder_transition(old_ab, new_ab, delta, accumulation, detent, timestamp_us) ((void)0)
#define diagnostic_encoder_button(event, held_us, timestamp_us) ((void)0)
#define diagnostic_potentiometer_sample(sample, timestamp_us) ((void)0)
#define diagnostic_potentiometer_read_failed() ((void)0)
#define diagnostic_audio_gate(enabled, timestamp_us) ((void)0)
#define diagnostic_audio_write_error(error, timestamp_us) ((void)0)
#define diagnostic_health_sample(internal_free_bytes, internal_min_bytes, spiram_free_bytes) ((void)0)
#define diagnostic_network_disconnect(reason, reconnect_pending, timestamp_us) ((void)0)
#define diagnostic_network_connected(timestamp_us) ((void)0)
#define diagnostic_network_rssi(rssi_dbm, timestamp_us) ((void)0)
#define diagnostic_network_bssid(bssid, rssi_dbm, timestamp_us) ((void)0)
#define diagnostic_network_certificate_state(state, attempt_id, timestamp_us) ((void)0)
#endif

#ifdef __cplusplus
}
#endif
