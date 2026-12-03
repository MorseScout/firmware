#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYSTEM_CONFIG_SCHEMA_VERSION       1
#define SYSTEM_CONFIG_MAX_FILE_BYTES       (16U * 1024U)
#define SYSTEM_CONFIG_TTS_EQ_BAND_COUNT     6U
#define SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT    5U
#if CONFIG_APP_BOARD_WAVESHARE
#define SYSTEM_CONFIG_BOARD_ID             "waveshare-esp32-p4-wifi6-touch-lcd-7b"
#elif CONFIG_APP_BOARD_ELECROW
#define SYSTEM_CONFIG_BOARD_ID             "elecrow-crowpanel-p4-7-v1.1"
#else
#error "Exactly one board profile must be selected"
#endif
#define SYSTEM_CONFIG_IO_REVISION           "custom-io-v1"
#define SYSTEM_CONFIG_KEY_INPUT_COUNT       3U
#define SYSTEM_CONFIG_MAX_ACCESSORY_INPUTS  1U
#define SYSTEM_CONFIG_ID_MAX_LEN            31U
#define SYSTEM_CONFIG_MAX_TRACE_EVENTS      512U
#define SYSTEM_CONFIG_TIME_SERVER_MAX_LEN   253U
#define SYSTEM_CONFIG_DEFAULT_TIME_SERVER   "pool.ntp.org"
#define SYSTEM_CONFIG_MAX_HEAP_WARNING_KB   1024
#define SYSTEM_CONFIG_MAX_HEAP_CRITICAL_KB  32

typedef enum {
    SYSTEM_CONFIG_PULL_NONE = 0,
    SYSTEM_CONFIG_PULL_INTERNAL_UP,
    SYSTEM_CONFIG_PULL_INTERNAL_DOWN,
} system_config_pull_t;

typedef enum {
    SYSTEM_CONFIG_SOURCE_COMPILED_DEFAULTS = 0,
    SYSTEM_CONFIG_SOURCE_INTERNAL_FLASH,
} system_config_source_t;

typedef enum {
    SYSTEM_CONFIG_GPIO_UNROUTED = 0,
    SYSTEM_CONFIG_GPIO_NOT_CONNECTED,
    SYSTEM_CONFIG_GPIO_SLEEP_WAKE,
    SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,
    SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,
    SYSTEM_CONFIG_GPIO_FIXED_BATTERY_ADC,
    SYSTEM_CONFIG_GPIO_FIXED_CAN,
    SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,
    SYSTEM_CONFIG_GPIO_FIXED_USB_JTAG,
    SYSTEM_CONFIG_GPIO_FIXED_RS485,
    SYSTEM_CONFIG_GPIO_KEY_INPUT,
    SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,
    SYSTEM_CONFIG_GPIO_FIXED_DEBUG_UART,
    SYSTEM_CONFIG_GPIO_FIXED_SDMMC,
    SYSTEM_CONFIG_GPIO_ENCODER,
    SYSTEM_CONFIG_GPIO_VOLUME_ADC,
    SYSTEM_CONFIG_GPIO_ACCESSORY,
    SYSTEM_CONFIG_GPIO_FIXED_PA,
    SYSTEM_CONFIG_GPIO_FIXED_UART_HEADER,
    SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,
    SYSTEM_CONFIG_GPIO_FIXED_CAMERA,
    SYSTEM_CONFIG_GPIO_FIXED_CRYSTAL,
} system_config_gpio_class_t;

enum {
    SYSTEM_CONFIG_ROLE_NONE         = 0,
    SYSTEM_CONFIG_ROLE_KEY_CONTACT  = 1U << 0,
    SYSTEM_CONFIG_ROLE_ENCODER_A    = 1U << 1,
    SYSTEM_CONFIG_ROLE_ENCODER_B    = 1U << 2,
    SYSTEM_CONFIG_ROLE_ENCODER_SW   = 1U << 3,
    SYSTEM_CONFIG_ROLE_VOLUME_ADC   = 1U << 4,
    SYSTEM_CONFIG_ROLE_SLEEP_WAKE   = 1U << 5,
    SYSTEM_CONFIG_ROLE_ACCESSORY    = 1U << 6,
};

typedef struct {
    uint8_t gpio;
    system_config_gpio_class_t classification;
    uint32_t allowed_roles;
    int8_t adc_unit;
    int8_t adc_channel;
    bool ext1_wake_capable;
} system_config_gpio_capability_t;

typedef struct {
    char id[SYSTEM_CONFIG_ID_MAX_LEN + 1U];
    int gpio;
    bool active_low;
    system_config_pull_t pull;
} system_config_digital_input_t;

typedef struct {
    char id[SYSTEM_CONFIG_ID_MAX_LEN + 1U];
    int tip_gpio;
    int ring_gpio;
    bool active_low;
    system_config_pull_t pull;
} system_config_key_input_t;

typedef struct {
    int a_gpio;
    int b_gpio;
    int button_gpio;
    bool active_low;
    system_config_pull_t pull;
} system_config_encoder_hw_t;

typedef struct {
    int gpio;
    int adc_unit;
    int adc_channel;
    int attenuation_db;
    bool invert;
} system_config_volume_hw_t;

typedef struct {
    system_config_digital_input_t input;
} system_config_accessory_t;

typedef struct {
    system_config_key_input_t key_inputs[SYSTEM_CONFIG_KEY_INPUT_COUNT];
    system_config_encoder_hw_t encoder;
    system_config_volume_hw_t volume;
    system_config_digital_input_t sleep_wake;
    system_config_accessory_t accessories[SYSTEM_CONFIG_MAX_ACCESSORY_INPUTS];
    size_t accessory_count;
} system_config_hardware_t;

typedef struct { int fallback_poll_ms, contact_debounce_ms, neutral_arm_ms; } system_config_morse_tuning_t;
typedef struct { int poll_ms, steps_per_detent, button_debounce_ms, long_press_ms; bool reverse_direction; } system_config_encoder_tuning_t;
typedef struct { int samples_per_reading, poll_ms, deadband_percent, endpoint_deadband_percent, minimum_mv, maximum_mv; } system_config_volume_tuning_t;
typedef struct { int poll_ms, debounce_ms; } system_config_sleep_tuning_t;
typedef struct {
    system_config_morse_tuning_t morse;
    system_config_encoder_tuning_t encoder;
    system_config_volume_tuning_t volume;
    system_config_sleep_tuning_t sleep_wake;
} system_config_input_tuning_t;

typedef struct { int poll_ms, low_threshold_mv, low_clear_hysteresis_mv; } system_config_battery_t;
typedef struct { int poll_ms, warning_threshold_kb, critical_threshold_kb, critical_samples_required; } system_config_heap_t;
typedef struct { int poll_ms, strong_threshold_dbm, medium_threshold_dbm; } system_config_wifi_signal_t;
typedef struct { int can_bitrate, rs485_baud; } system_config_communications_t;
typedef struct { char server[SYSTEM_CONFIG_TIME_SERVER_MAX_LEN + 1U]; } system_config_time_sync_t;
typedef struct {
    system_config_battery_t battery;
    system_config_heap_t heap;
    system_config_wifi_signal_t wifi;
    system_config_communications_t communications;
    system_config_time_sync_t time_sync;
} system_config_operational_t;

typedef struct {
    float frequency_hz;
    float gain_db;
    float q;
} system_config_tts_eq_band_t;

typedef struct {
    bool enabled;
    float low_frequency_hz;
    float high_frequency_hz;
    float threshold_dbfs;
    float reduction_db;
    float attack_ms;
    float release_ms;
} system_config_tts_deesser_t;

typedef struct {
    float delay_ms;
    float gain_db;
    int polarity;
} system_config_tts_room_tap_t;

typedef struct {
    bool enabled;
    float pre_delay_ms;
    float rt60_seconds;
    float highpass_hz;
    float lowpass_hz;
    float wet_mix;
    system_config_tts_room_tap_t taps[SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT];
} system_config_tts_room_t;

typedef struct {
    bool enabled;
    float highpass_hz;
    float lowpass_hz;
    float limiter_ceiling_dbfs;
    system_config_tts_eq_band_t bands[SYSTEM_CONFIG_TTS_EQ_BAND_COUNT];
    system_config_tts_deesser_t deesser;
    system_config_tts_room_t room;
} system_config_tts_processing_t;

typedef struct {
    float noise_scale;
    float duration_scale;
    float sibilant_beta;
    float word_boundary_scale;
    float punctuation_scale;
    system_config_tts_processing_t processing;
} system_config_tts_t;

typedef struct { bool enabled, inputs, encoder, potentiometer, audio, health, network; int report_interval_ms; } system_config_passive_diag_t;
typedef struct {
    bool enabled, capture_raw_edges, capture_filtered_edges, capture_rejected_pulses;
    bool capture_input_ownership, print_every_event;
    int duration_ms, buffer_events;
} system_config_input_trace_diag_t;
typedef struct { bool enabled, capture_raw_phases, capture_invalid_transitions, capture_detents, capture_button_durations; } system_config_encoder_trace_diag_t;
typedef struct { bool enabled, capture_raw_adc, capture_millivolts, capture_filtered_percent, capture_applied_percent; int report_interval_ms; } system_config_pot_trace_diag_t;
typedef struct { bool enabled, capture_gate_transitions, capture_underruns; } system_config_audio_trace_diag_t;
typedef struct { bool enabled, include_bssid_selection, include_rssi, include_reconnect_state, include_certificate_probe_state; } system_config_network_trace_diag_t;
typedef struct { bool heap_summary, task_stacks, queue_drops, trace_drops; } system_config_health_diag_t;
typedef struct { bool pkcs12_fixtures; bool screen_teardown; bool mixer_load; } system_config_self_tests_t;
typedef struct {
    bool enabled;
    system_config_passive_diag_t passive;
    system_config_input_trace_diag_t input_trace;
    system_config_encoder_trace_diag_t encoder_trace;
    system_config_pot_trace_diag_t potentiometer_trace;
    system_config_audio_trace_diag_t audio_trace;
    system_config_network_trace_diag_t network_trace;
    system_config_health_diag_t health;
    system_config_self_tests_t self_tests;
} system_config_diagnostics_t;

typedef struct {
    int schema_version;
    char board_id[48];
    char io_revision[24];
    system_config_hardware_t hardware;
    system_config_input_tuning_t input_tuning;
    system_config_operational_t operational;
    system_config_tts_t tts;
    system_config_diagnostics_t diagnostics;
} system_config_t;

enum {
    SYSTEM_CONFIG_SECTION_HARDWARE       = 1U << 0,
    SYSTEM_CONFIG_SECTION_MORSE          = 1U << 1,
    SYSTEM_CONFIG_SECTION_ENCODER        = 1U << 2,
    SYSTEM_CONFIG_SECTION_VOLUME         = 1U << 3,
    SYSTEM_CONFIG_SECTION_SLEEP          = 1U << 4,
    SYSTEM_CONFIG_SECTION_BATTERY        = 1U << 5,
    SYSTEM_CONFIG_SECTION_HEAP           = 1U << 6,
    SYSTEM_CONFIG_SECTION_WIFI           = 1U << 7,
    SYSTEM_CONFIG_SECTION_COMMUNICATIONS = 1U << 8,
    SYSTEM_CONFIG_SECTION_TIME_SYNC      = 1U << 9,
    SYSTEM_CONFIG_SECTION_DIAGNOSTICS    = 1U << 10,
    SYSTEM_CONFIG_SECTION_TTS            = 1U << 11,
};

typedef struct {
    bool initialized;
    bool file_found;
    bool file_accepted;
    system_config_source_t source;
    uint32_t accepted_sections;
    uint32_t rejected_sections;
    uint32_t warning_count;
    size_t file_size;
    uint32_t file_hash;
} system_config_status_t;

esp_err_t system_config_init(void);
// The compiled sleep/wake button. Usable before system_config_init(), for
// example by early boot code.
system_config_digital_input_t system_config_default_sleep_wake(void);
const system_config_t *system_config_get(void);
const system_config_status_t *system_config_get_status(void);
/* Immutable external-control descriptor selected for this boot. */
const system_config_hardware_t *system_config_get_hardware(void);
bool system_config_runtime_pin_overrides_active(void);
bool system_config_section_uses_external(uint32_t section);
const system_config_gpio_capability_t *system_config_board_gpio_capabilities(size_t *count);

#ifdef __cplusplus
}
#endif
