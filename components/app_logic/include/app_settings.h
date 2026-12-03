#pragma once

#include "esp_err.h"
#include "station_profile.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    APP_SETTINGS_SPEED_DEFAULT_WPM = 13,
    APP_SETTINGS_SPEED_MIN_WPM = 3,
    APP_SETTINGS_SPEED_MAX_WPM = 50,
    APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MIN = 0,
    APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MAX = 20,

    APP_SETTINGS_SIDETONE_FREQ_MIN_HZ = 100,
    APP_SETTINGS_SIDETONE_FREQ_MAX_HZ = 2000,
    APP_SETTINGS_SIDETONE_FREQ_STEP_HZ = 10,
    APP_SETTINGS_SIDETONE_VOLUME_DEFAULT = 60,

    APP_SETTINGS_KEYER_BUG_DEBOUNCE_DEFAULT_MS = 10,
    APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS = 0,
    APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS = 50,
    APP_SETTINGS_KEY_INPUT_COUNT = 3,

    APP_SETTINGS_DEVICE_BRIGHTNESS_DEFAULT = 80,
    APP_SETTINGS_DEVICE_VOLUME_DEFAULT = 60,
    APP_SETTINGS_DEVICE_SPEECH_VOLUME_DEFAULT = 100,
};

typedef enum {
    APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED = 0,
    APP_SETTINGS_KEYER_TYPE_STRAIGHT = 1,
    APP_SETTINGS_KEYER_TYPE_PADDLE = 2,
    APP_SETTINGS_KEYER_TYPE_BUG = 3,
} app_settings_keyer_type_t;

typedef enum {
    APP_SETTINGS_KEYER_MODE_IAMBIC_A = 1,
    APP_SETTINGS_KEYER_MODE_IAMBIC_B = 2,
} app_settings_keyer_mode_t;

typedef enum {
    APP_SETTINGS_KEYER_TIP_IS_DIT = 0,
    APP_SETTINGS_KEYER_TIP_IS_DAH = 1,
} app_settings_keyer_contact_order_t;

typedef enum {
    APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE = 0,
    APP_SETTINGS_PROSIGNS_DISPLAY_OVERLINE = 1,
} app_settings_prosigns_display_t;

typedef enum {
    APP_PROSIGN_AR  = UINT16_C(1) << 0,
    APP_PROSIGN_AS  = UINT16_C(1) << 1,
    APP_PROSIGN_BT  = UINT16_C(1) << 2,
    APP_PROSIGN_KN  = UINT16_C(1) << 3,
    APP_PROSIGN_SK  = UINT16_C(1) << 4,
    APP_PROSIGN_KA  = UINT16_C(1) << 5,
    APP_PROSIGN_CL  = UINT16_C(1) << 6,
    APP_PROSIGN_BK  = UINT16_C(1) << 7,
    APP_PROSIGN_SOS = UINT16_C(1) << 8,
    APP_PROSIGN_ALL = (UINT16_C(1) << 9) - 1,
} app_prosign_mask_t;

typedef struct {
    uint8_t char_wpm;
    uint8_t farnsworth_wpm;
    uint8_t extra_word_spaces;
} app_speed_settings_t;

typedef struct {
    uint8_t preset_index;
    uint16_t frequency_hz;
    uint8_t output_volume;
} app_sidetone_settings_t;

typedef struct {
    app_settings_keyer_type_t key_type;
    app_settings_keyer_mode_t keyer_mode;
    app_settings_keyer_contact_order_t contact_order;
    bool bug_tweaks_enabled;
    uint8_t bug_leading_dit_debounce_ms;
    uint8_t bug_trailing_dit_debounce_ms;
} app_key_input_settings_t;

typedef struct {
    app_key_input_settings_t inputs[APP_SETTINGS_KEY_INPUT_COUNT];
} app_keyer_settings_t;

typedef struct {
    uint16_t enabled_mask;
    app_settings_prosigns_display_t display_mode;
} app_prosigns_settings_t;

typedef enum {
    APP_SETTINGS_TIME_SYNC_AUTOMATIC = 0, // NTP whenever Wi-Fi is connected
    APP_SETTINGS_TIME_SYNC_MANUAL = 1,    // user sets the clock by hand
} app_settings_time_sync_t;

typedef enum {
    APP_SETTINGS_TIME_DISPLAY_LOCAL = 0,
    APP_SETTINGS_TIME_DISPLAY_UTC = 1,
} app_settings_time_display_t;

typedef enum {
    APP_SETTINGS_COLOR_THEME_DARK = 0,
    APP_SETTINGS_COLOR_THEME_LIGHT = 1,
} app_settings_color_theme_t;

typedef struct {
    bool startup_animation_enabled;
    app_settings_color_theme_t color_theme;
    uint8_t brightness;
    uint8_t volume;
    uint8_t speech_volume;
    uint8_t time_sync_mode; // app_settings_time_sync_t
    uint8_t time_zone;      // index into the time_sync TZ table
    uint8_t time_display;   // app_settings_time_display_t
} app_device_settings_t;

typedef struct {
    bool advanced_controls;
} app_advanced_settings_t;

typedef struct {
    bool include_us;
    bool include_canada;
    bool include_international;
    bool show_country;
    bool advanced_options;
    uint8_t us_weight;
    uint8_t canada_weight;
    uint8_t international_weight;
    uint8_t remembered_weight[3];
    int8_t locked_origin;
} app_copy_call_settings_t;

/*
 * Operator station details from Settings -> Personalization (issue #82):
 * Callsign, Name, City and State, uppercase, each either valid or empty. The
 * field rules are owned by station_profile.h. Stored in NVS namespace
 * "station" (string keys callsign, name, city, state); all empty means the
 * device is not personalized.
 */
typedef station_profile_t app_station_settings_t;

/* Buffer size for app_settings_format_qth(): City, ", ", State and NUL. */
#define APP_SETTINGS_QTH_SIZE (STATION_CITY_MAX_LEN + 2 + STATION_STATE_MAX_LEN + 1)

typedef struct {
    app_speed_settings_t speed;
    app_sidetone_settings_t sidetone;
    app_keyer_settings_t keyer;
    app_prosigns_settings_t prosigns;
    app_device_settings_t device;
    app_advanced_settings_t advanced;
    app_copy_call_settings_t copy_call;
    app_station_settings_t station;
} app_settings_t;

/* Read after NVS init, before the UI and full settings initialization. */
bool app_settings_load_startup_animation_enabled(void);
app_settings_color_theme_t app_settings_load_color_theme(void);
void app_settings_load_copy_call(app_copy_call_settings_t *out_copy_call);
esp_err_t app_settings_init(void);
void app_settings_defaults(app_settings_t *settings);
void app_settings_normalize(app_settings_t *settings);
void app_settings_get(app_settings_t *out_settings);
uint32_t app_settings_generation(void);
esp_err_t app_settings_apply(const app_settings_t *settings, bool persist);
esp_err_t app_settings_set_device_volume_runtime(uint8_t volume);
/*
 * Computer Link "Vail sets speed" overlay (#100, D62): wpm (limited to the
 * speed range) becomes the character and Farnsworth speed for this session
 * but is never saved; a persisting apply saves the operator's own speed. 0
 * ends the overlay and restores the operator's speed. An apply that changes
 * the speed is the operator's change: it is kept, and ends the overlay.
 */
esp_err_t app_settings_set_speed_overlay(uint8_t wpm);
esp_err_t app_settings_set_copy_call(const app_copy_call_settings_t *copy_call);

/**
 * Read the operator's station details (Settings -> Personalization).
 *
 * Copies the current values into @p out_station. Each field is uppercase and
 * either valid or empty. Safe from any task; it takes only the short settings
 * snapshot lock.
 *
 * @return true when all four fields are set (the device is personalized).
 */
bool app_settings_get_station(app_station_settings_t *out_station);

/**
 * Compose the operator's QTH as "CITY, STATE" (for example "DELTA, BC"),
 * as used by QSO coaching ("Send your QTH: DELTA, BC").
 *
 * @return the length written, or 0 with an empty @p out when City or State is
 *         not set or @p out_size is too small (APP_SETTINGS_QTH_SIZE suffices).
 */
size_t app_settings_format_qth(char *out, size_t out_size);

/**
 * Validate and persist new station details. Only Settings -> Personalization
 * Save calls this; it runs on the application worker, never in an LVGL
 * callback. Writes NVS namespace "station" and then updates the current
 * settings.
 *
 * @return ESP_ERR_INVALID_ARG when any field is invalid or empty, otherwise
 *         the NVS result.
 */
esp_err_t app_settings_set_station(const app_station_settings_t *station);

uint16_t app_settings_dit_ms(const app_speed_settings_t *settings);

size_t app_settings_sidetone_preset_count(void);
const char *app_settings_sidetone_preset_name(size_t index);
uint16_t app_settings_sidetone_preset_frequency(size_t index);
void app_settings_sidetone_build_options(char *buffer, size_t buffer_size);

const char *app_settings_keyer_type_label(app_settings_keyer_type_t key_type);
const char *app_settings_keyer_mode_label(app_settings_keyer_mode_t keyer_mode);
const char *app_settings_keyer_contact_order_label(app_settings_keyer_contact_order_t order);
bool app_settings_has_manual_key_input(const app_settings_t *settings);
const char *app_settings_prosigns_display_label(app_settings_prosigns_display_t mode);

#ifdef __cplusplus
}
#endif
