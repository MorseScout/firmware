#include "app_settings.h"
#include "app_sidetone_presets.h"
#include "backlight_policy.h"
#include "board_support.h"
#include "time_sync.h"
#include "morse_audio.h"
#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "app_settings";

enum {
    COPY_CALL_RECORD_VERSION = 1,
    COPY_CALL_RECORD_SIZE = 10,
};

/*
 * User preferences live in NVS; board/timing policy lives in the device
 * configuration layer.
 * s_settings_lock protects short snapshot copies for timing-critical readers.
 * s_apply_lock serializes longer apply/save operations and their side effects.
 * Never move NVS writes or hardware calls into the settings critical section:
 * those operations can block while input/audio readers need a quick snapshot.
 */
static app_settings_t s_current;
/*
 * Computer Link "Vail sets speed" overlay (#100, D62), under s_apply_lock.
 * While active, s_current holds Vail's speed and s_speed_overlay_saved the
 * operator's own, which is what every persisting apply saves.
 */
static bool s_speed_overlay_active;
static uint8_t s_speed_overlay_wpm;
static app_speed_settings_t s_speed_overlay_saved;
static bool s_initialized;
static portMUX_TYPE s_settings_lock = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_apply_lock_storage;
static SemaphoreHandle_t s_apply_lock;
static atomic_uint_least32_t s_settings_generation = 0;

enum {
    KEYER_SETTINGS_VERSION = 2,
};

static int clamp_i32(int value, int min_value, int max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static uint8_t clamp_u8(int value, int min_value, int max_value)
{
    return (uint8_t)clamp_i32(value, min_value, max_value);
}

void app_settings_defaults(app_settings_t *settings)
{
    if (settings == NULL) {
        return;
    }

    settings->speed.char_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    settings->speed.farnsworth_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    settings->speed.extra_word_spaces = 0;

    settings->sidetone.preset_index = 0;
    settings->sidetone.frequency_hz = app_settings_sidetone_preset_frequency(0);
    settings->sidetone.output_volume = APP_SETTINGS_SIDETONE_VOLUME_DEFAULT;

    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
        app_key_input_settings_t *input = &settings->keyer.inputs[i];
        input->key_type = APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED;
        input->keyer_mode = APP_SETTINGS_KEYER_MODE_IAMBIC_A;
        input->contact_order = APP_SETTINGS_KEYER_TIP_IS_DIT;
        input->bug_tweaks_enabled = false;
        input->bug_leading_dit_debounce_ms = APP_SETTINGS_KEYER_BUG_DEBOUNCE_DEFAULT_MS;
        input->bug_trailing_dit_debounce_ms = APP_SETTINGS_KEYER_BUG_DEBOUNCE_DEFAULT_MS;
    }

    settings->prosigns.enabled_mask = APP_PROSIGN_ALL;
    settings->prosigns.display_mode = APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE;

    settings->device.startup_animation_enabled = true;
    settings->device.color_theme = APP_SETTINGS_COLOR_THEME_DARK;
    settings->device.brightness = APP_SETTINGS_DEVICE_BRIGHTNESS_DEFAULT;
    settings->device.volume = APP_SETTINGS_DEVICE_VOLUME_DEFAULT;
    settings->device.speech_volume = APP_SETTINGS_DEVICE_SPEECH_VOLUME_DEFAULT;
    settings->device.time_sync_mode = APP_SETTINGS_TIME_SYNC_AUTOMATIC;
    settings->device.time_zone = APP_SETTINGS_TIME_ZONE_DEFAULT;
    settings->device.time_display = APP_SETTINGS_TIME_DISPLAY_LOCAL;

    settings->advanced.advanced_controls = false;
    settings->copy_call = (app_copy_call_settings_t){
        .include_us = true,
        .include_canada = true,
        .include_international = true,
        .show_country = true,
        .advanced_options = false,
        .us_weight = 80U,
        .canada_weight = 15U,
        .international_weight = 5U,
        .remembered_weight = {80U, 15U, 5U},
        .locked_origin = -1,
    };
    // All empty: the device is not personalized.
    memset(&settings->station, 0, sizeof(settings->station));
}

static bool copy_call_settings_valid(const app_copy_call_settings_t *settings)
{
    const bool enabled[] = {settings->include_us, settings->include_canada,
                            settings->include_international};
    const uint8_t weight[] = {settings->us_weight, settings->canada_weight,
                              settings->international_weight};
    uint8_t enabled_count = 0U;
    uint16_t total = 0U;
    for (uint8_t i = 0U; i < 3U; ++i) {
        if (settings->remembered_weight[i] < 1U ||
            settings->remembered_weight[i] > 100U) return false;
        if (enabled[i]) {
            if (weight[i] < 1U) return false;
            ++enabled_count;
            total += weight[i];
        } else if (weight[i] != 0U) {
            return false;
        }
    }
    if (enabled_count == 0U || total != 100U) return false;
    return settings->locked_origin == -1 ||
           (enabled_count > 1U && settings->locked_origin >= 0 &&
            settings->locked_origin < 3 && enabled[settings->locked_origin]);
}

void app_settings_normalize(app_settings_t *settings)
{
    if (settings == NULL) {
        return;
    }

    settings->speed.char_wpm = clamp_u8(settings->speed.char_wpm,
                                        APP_SETTINGS_SPEED_MIN_WPM,
                                        APP_SETTINGS_SPEED_MAX_WPM);
    settings->speed.farnsworth_wpm = clamp_u8(settings->speed.farnsworth_wpm,
                                              APP_SETTINGS_SPEED_MIN_WPM,
                                              APP_SETTINGS_SPEED_MAX_WPM);
    if (settings->speed.farnsworth_wpm > settings->speed.char_wpm) {
        settings->speed.farnsworth_wpm = settings->speed.char_wpm;
    }
    settings->speed.extra_word_spaces =
        clamp_u8(settings->speed.extra_word_spaces,
                 APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MIN,
                 APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MAX);

    if (settings->sidetone.preset_index >= app_settings_sidetone_preset_count()) {
        settings->sidetone.preset_index = 0;
    }
    settings->sidetone.frequency_hz =
        (uint16_t)clamp_i32(settings->sidetone.frequency_hz,
                            APP_SETTINGS_SIDETONE_FREQ_MIN_HZ,
                            APP_SETTINGS_SIDETONE_FREQ_MAX_HZ);
    settings->sidetone.output_volume =
        clamp_u8(settings->sidetone.output_volume, 0, 100);

    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
        app_key_input_settings_t *input = &settings->keyer.inputs[i];
        if (input->key_type < APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED ||
            input->key_type > APP_SETTINGS_KEYER_TYPE_BUG) {
            input->key_type = APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED;
        }
        if (input->keyer_mode != APP_SETTINGS_KEYER_MODE_IAMBIC_A &&
            input->keyer_mode != APP_SETTINGS_KEYER_MODE_IAMBIC_B) {
            input->keyer_mode = APP_SETTINGS_KEYER_MODE_IAMBIC_A;
        }
        if (input->contact_order != APP_SETTINGS_KEYER_TIP_IS_DIT &&
            input->contact_order != APP_SETTINGS_KEYER_TIP_IS_DAH) {
            input->contact_order = APP_SETTINGS_KEYER_TIP_IS_DIT;
        }
        if (input->key_type != APP_SETTINGS_KEYER_TYPE_BUG) {
            input->bug_tweaks_enabled = false;
        }
        input->bug_leading_dit_debounce_ms =
            clamp_u8(input->bug_leading_dit_debounce_ms,
                     APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                     APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS);
        input->bug_trailing_dit_debounce_ms =
            clamp_u8(input->bug_trailing_dit_debounce_ms,
                     APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                     APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS);
    }

    if (settings->prosigns.display_mode != APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE &&
        settings->prosigns.display_mode != APP_SETTINGS_PROSIGNS_DISPLAY_OVERLINE) {
        settings->prosigns.display_mode = APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE;
    }
    settings->prosigns.enabled_mask &= APP_PROSIGN_ALL;

    settings->device.brightness = clamp_u8(settings->device.brightness, 0, 100);
    settings->device.volume = clamp_u8(settings->device.volume, 0, 100);
    settings->device.speech_volume = clamp_u8(settings->device.speech_volume, 0, 100);
    if (settings->device.color_theme != APP_SETTINGS_COLOR_THEME_DARK &&
        settings->device.color_theme != APP_SETTINGS_COLOR_THEME_LIGHT) {
        settings->device.color_theme = APP_SETTINGS_COLOR_THEME_DARK;
    }
    if (settings->device.time_sync_mode != APP_SETTINGS_TIME_SYNC_AUTOMATIC &&
        settings->device.time_sync_mode != APP_SETTINGS_TIME_SYNC_MANUAL) {
        settings->device.time_sync_mode = APP_SETTINGS_TIME_SYNC_AUTOMATIC;
    }
    if (settings->device.time_zone >= time_sync_tz_count()) {
        settings->device.time_zone = APP_SETTINGS_TIME_ZONE_DEFAULT;
    }
    if (settings->device.time_display != APP_SETTINGS_TIME_DISPLAY_LOCAL &&
        settings->device.time_display != APP_SETTINGS_TIME_DISPLAY_UTC) {
        settings->device.time_display = APP_SETTINGS_TIME_DISPLAY_LOCAL;
    }

    station_profile_normalize(&settings->station);
}

static void current_set_locked(const app_settings_t *settings)
{
    taskENTER_CRITICAL(&s_settings_lock);
    s_current = *settings;
    s_initialized = true;
    taskEXIT_CRITICAL(&s_settings_lock);
    atomic_fetch_add_explicit(&s_settings_generation, 1U, memory_order_release);
}

void app_settings_get(app_settings_t *out_settings)
{
    if (out_settings == NULL) {
        return;
    }

    taskENTER_CRITICAL(&s_settings_lock);
    *out_settings = s_current;
    taskEXIT_CRITICAL(&s_settings_lock);

    if (!s_initialized) {
        app_settings_defaults(out_settings);
    }
}

uint32_t app_settings_generation(void)
{
    return (uint32_t)atomic_load_explicit(&s_settings_generation,
                                          memory_order_acquire);
}

static bool nvs_get_i32_default(nvs_handle_t handle, const char *key, int32_t *value)
{
    int32_t stored = 0;
    esp_err_t ret = nvs_get_i32(handle, key, &stored);
    if (ret == ESP_OK) {
        *value = stored;
        return true;
    }
    return false;
}

static bool nvs_get_bool_default(nvs_handle_t handle, const char *key, bool *value)
{
    uint8_t stored = 0;
    esp_err_t ret = nvs_get_u8(handle, key, &stored);
    if (ret == ESP_OK) {
        *value = stored != 0;
        return true;
    }
    return false;
}

static void load_speed(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("speed", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "speed settings not found; using defaults");
        return;
    }

    int32_t value = 0;
    if (nvs_get_i32_default(handle, "charSpeed", &value)) {
        settings->speed.char_wpm = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "codeSpeed", &value)) {
        settings->speed.farnsworth_wpm = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "xSpaces", &value)) {
        settings->speed.extra_word_spaces = (uint8_t)value;
    }

    nvs_close(handle);
}

static void load_sidetone(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("sidetone", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "sidetone settings not found; using defaults");
        return;
    }

    int32_t value = 0;
    if (nvs_get_i32_default(handle, "sidetonePreset", &value)) {
        settings->sidetone.preset_index = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "sidetoneFreq", &value)) {
        settings->sidetone.frequency_hz = (uint16_t)value;
    }
    if (nvs_get_i32_default(handle, "volume", &value)) {
        settings->sidetone.output_volume = (uint8_t)value;
    }

    nvs_close(handle);
}

static void load_keyer(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("keyer", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "keyer settings not found; using defaults");
        return;
    }

    uint8_t version = 0;
    int32_t value = 0;
    if (nvs_get_u8(handle, "cfgVer", &version) == ESP_OK &&
        version == KEYER_SETTINGS_VERSION) {
        for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
            app_key_input_settings_t *input = &settings->keyer.inputs[i];
            char key[12];
            snprintf(key, sizeof(key), "type%u", (unsigned)i);
            if (nvs_get_i32_default(handle, key, &value)) input->key_type = value;
            snprintf(key, sizeof(key), "mode%u", (unsigned)i);
            if (nvs_get_i32_default(handle, key, &value)) input->keyer_mode = value;
            snprintf(key, sizeof(key), "order%u", (unsigned)i);
            if (nvs_get_i32_default(handle, key, &value)) input->contact_order = value;
            snprintf(key, sizeof(key), "bugEn%u", (unsigned)i);
            (void)nvs_get_bool_default(handle, key, &input->bug_tweaks_enabled);
            snprintf(key, sizeof(key), "bugLead%u", (unsigned)i);
            if (nvs_get_i32_default(handle, key, &value)) {
                input->bug_leading_dit_debounce_ms = (uint8_t)value;
            }
            snprintf(key, sizeof(key), "bugTrail%u", (unsigned)i);
            if (nvs_get_i32_default(handle, key, &value)) {
                input->bug_trailing_dit_debounce_ms = (uint8_t)value;
            }
        }
    } else if (nvs_get_i32_default(handle, "keyType", &value)) {
        // Legacy values were Straight=0, Paddle=1, Bug=2. Migrate the complete
        // singleton profile into Input 1; unused new inputs remain disconnected.
        app_key_input_settings_t *input = &settings->keyer.inputs[0];
        switch (value) {
        case 1: input->key_type = APP_SETTINGS_KEYER_TYPE_PADDLE; break;
        case 2: input->key_type = APP_SETTINGS_KEYER_TYPE_BUG; break;
        case 0:
        default: input->key_type = APP_SETTINGS_KEYER_TYPE_STRAIGHT; break;
        }
        if (nvs_get_i32_default(handle, "keyerMode", &value)) input->keyer_mode = value;
        (void)nvs_get_bool_default(handle, "bugTweakEn", &input->bug_tweaks_enabled);
        if (nvs_get_i32_default(handle, "bugLeadDit", &value)) {
            input->bug_leading_dit_debounce_ms = (uint8_t)value;
        }
        if (nvs_get_i32_default(handle, "bugTrailDit", &value)) {
            input->bug_trailing_dit_debounce_ms = (uint8_t)value;
        }
        ESP_LOGI(TAG, "migrated legacy keyer settings to Input 1");
    }

    nvs_close(handle);
}

static void load_prosigns(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("prosigns", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "prosign settings not found; using defaults");
        return;
    }

    int32_t value = 0;
    uint16_t enabled_mask = 0;
    if (nvs_get_u16(handle, "mask", &enabled_mask) == ESP_OK) {
        settings->prosigns.enabled_mask = enabled_mask;
    } else {
        bool legacy_punctuation = false;
        nvs_get_bool_default(handle, "punct", &legacy_punctuation);
        settings->prosigns.enabled_mask = legacy_punctuation ? 0U : APP_PROSIGN_ALL;
    }
    if (nvs_get_i32_default(handle, "display", &value)) {
        settings->prosigns.display_mode = (app_settings_prosigns_display_t)value;
    }

    nvs_close(handle);
}

static esp_err_t save_speed(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("speed", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_i32(handle, "charSpeed", settings->speed.char_wpm);
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "codeSpeed", settings->speed.farnsworth_wpm);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "xSpaces", settings->speed.extra_word_spaces);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t save_sidetone(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("sidetone", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_i32(handle, "sidetonePreset", settings->sidetone.preset_index);
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "sidetoneFreq", settings->sidetone.frequency_hz);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "volume", settings->sidetone.output_volume);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t save_keyer(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("keyer", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT && ret == ESP_OK; i++) {
        const app_key_input_settings_t *input = &settings->keyer.inputs[i];
        char key[12];
        snprintf(key, sizeof(key), "type%u", (unsigned)i);
        ret = nvs_set_i32(handle, key, input->key_type);
        if (ret == ESP_OK) {
            snprintf(key, sizeof(key), "mode%u", (unsigned)i);
            ret = nvs_set_i32(handle, key, input->keyer_mode);
        }
        if (ret == ESP_OK) {
            snprintf(key, sizeof(key), "order%u", (unsigned)i);
            ret = nvs_set_i32(handle, key, input->contact_order);
        }
        if (ret == ESP_OK) {
            snprintf(key, sizeof(key), "bugEn%u", (unsigned)i);
            ret = nvs_set_u8(handle, key, input->bug_tweaks_enabled ? 1 : 0);
        }
        if (ret == ESP_OK) {
            snprintf(key, sizeof(key), "bugLead%u", (unsigned)i);
            ret = nvs_set_i32(handle, key, input->bug_leading_dit_debounce_ms);
        }
        if (ret == ESP_OK) {
            snprintf(key, sizeof(key), "bugTrail%u", (unsigned)i);
            ret = nvs_set_i32(handle, key, input->bug_trailing_dit_debounce_ms);
        }
    }
    if (ret == ESP_OK) ret = nvs_set_u8(handle, "cfgVer", KEYER_SETTINGS_VERSION);
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

bool app_settings_load_startup_animation_enabled(void)
{
    bool enabled = true;
    nvs_handle_t handle;
    if (nvs_open("device", NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_bool_default(handle, "startup_anim", &enabled);
        nvs_close(handle);
    }
    return enabled;
}

app_settings_color_theme_t app_settings_load_color_theme(void)
{
    uint8_t theme = APP_SETTINGS_COLOR_THEME_DARK;
    nvs_handle_t handle;
    if (nvs_open("device", NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_u8(handle, "color_theme", &theme);
        nvs_close(handle);
    }
    return theme == APP_SETTINGS_COLOR_THEME_LIGHT
               ? APP_SETTINGS_COLOR_THEME_LIGHT
               : APP_SETTINGS_COLOR_THEME_DARK;
}

static void load_device(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("device", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "device settings not found; using defaults");
        return;
    }

    int32_t value = 0;
    (void)nvs_get_bool_default(handle, "startup_anim",
                               &settings->device.startup_animation_enabled);
    uint8_t color_theme = APP_SETTINGS_COLOR_THEME_DARK;
    if (nvs_get_u8(handle, "color_theme", &color_theme) == ESP_OK) {
        settings->device.color_theme = (app_settings_color_theme_t)color_theme;
    }
    if (nvs_get_i32_default(handle, "brightness", &value)) {
        settings->device.brightness = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "volume", &value)) {
        settings->device.volume = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "speech_vol", &value)) {
        settings->device.speech_volume = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "time_sync", &value)) {
        settings->device.time_sync_mode = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "time_zone", &value)) {
        settings->device.time_zone = (uint8_t)value;
    }
    if (nvs_get_i32_default(handle, "time_disp", &value)) {
        settings->device.time_display = (uint8_t)value;
    }

    nvs_close(handle);
}

static void load_advanced(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("advanced", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "advanced settings not found; using defaults");
        return;
    }

    (void)nvs_get_bool_default(handle, "controls",
                               &settings->advanced.advanced_controls);
    nvs_close(handle);
}

static void load_copy_call(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t open_ret = nvs_open("copy_call", NVS_READONLY, &handle);
    if (open_ret != ESP_OK) {
        ESP_LOGI(TAG, "Copy Call setup not found (%s); using defaults",
                 esp_err_to_name(open_ret));
        return;
    }
    uint8_t record[COPY_CALL_RECORD_SIZE];
    size_t size = sizeof(record);
    esp_err_t ret = nvs_get_blob(handle, "setup_v1", record, &size);
    nvs_close(handle);
    if (ret != ESP_OK || size != sizeof(record) ||
        record[0] != COPY_CALL_RECORD_VERSION) {
        ESP_LOGW(TAG, "Copy Call setup record unavailable: ret=%s size=%u version=%u",
                 esp_err_to_name(ret), (unsigned)size,
                 ret == ESP_OK && size > 0U ? (unsigned)record[0] : 0U);
        return;
    }

    app_copy_call_settings_t loaded = {
        .include_us = (record[1] & 0x01U) != 0U,
        .include_canada = (record[1] & 0x02U) != 0U,
        .include_international = (record[1] & 0x04U) != 0U,
        .show_country = (record[1] & 0x08U) != 0U,
        .advanced_options = (record[1] & 0x10U) != 0U,
        .us_weight = record[2],
        .canada_weight = record[3],
        .international_weight = record[4],
        .remembered_weight = {record[5], record[6], record[7]},
        .locked_origin = (int8_t)record[8] - 1,
    };
    if ((record[1] & 0xE0U) == 0U && record[9] == 0U &&
        copy_call_settings_valid(&loaded)) {
        settings->copy_call = loaded;
        ESP_LOGI(TAG,
                 "Copy Call setup loaded: advanced=%d weights=%u/%u/%u lock=%d",
                 loaded.advanced_options ? 1 : 0, loaded.us_weight,
                 loaded.canada_weight, loaded.international_weight,
                 (int)loaded.locked_origin);
    } else {
        ESP_LOGW(TAG, "invalid Copy Call setup in NVS; using defaults");
    }
}

static bool station_nvs_read(void *ctx, const char *key, char *out, size_t out_size)
{
    nvs_handle_t handle = *(const nvs_handle_t *)ctx;
    size_t length = out_size;
    return nvs_get_str(handle, key, out, &length) == ESP_OK;
}

static void load_station(app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("station", NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        ESP_LOGI(TAG, "station details not found (%s); not personalized",
                 esp_err_to_name(ret));
        return;
    }
    // A missing, unreadable or invalid key loads as empty (station_profile.h).
    station_profile_load(&settings->station, station_nvs_read, &handle);
    nvs_close(handle);
    ESP_LOGI(TAG, "station details loaded: %s",
             station_profile_is_complete(&settings->station) ? "complete" : "incomplete");
}

static esp_err_t save_station(const app_station_settings_t *station)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("station", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }
    app_station_settings_t values = *station;
    for (int f = 0; f < STATION_FIELD_COUNT && ret == ESP_OK; f++) {
        station_field_t field = (station_field_t)f;
        ret = nvs_set_str(handle, station_field_key(field),
                          station_profile_field(&values, field, NULL));
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

void app_settings_load_copy_call(app_copy_call_settings_t *out_copy_call)
{
    if (out_copy_call == NULL) return;
    app_settings_t settings;
    app_settings_defaults(&settings);
    load_copy_call(&settings);
    *out_copy_call = settings.copy_call;
}

static esp_err_t save_copy_call(const app_copy_call_settings_t *settings)
{
    if (!copy_call_settings_valid(settings)) return ESP_ERR_INVALID_ARG;
    uint8_t flags = (settings->include_us ? 0x01U : 0U) |
                    (settings->include_canada ? 0x02U : 0U) |
                    (settings->include_international ? 0x04U : 0U) |
                    (settings->show_country ? 0x08U : 0U) |
                    (settings->advanced_options ? 0x10U : 0U);
    const uint8_t record[COPY_CALL_RECORD_SIZE] = {
        COPY_CALL_RECORD_VERSION, flags, settings->us_weight,
        settings->canada_weight, settings->international_weight,
        settings->remembered_weight[0], settings->remembered_weight[1],
        settings->remembered_weight[2], (uint8_t)(settings->locked_origin + 1), 0U,
    };
    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open("copy_call", NVS_READWRITE, &handle);
    if (ret == ESP_OK) ret = nvs_set_blob(handle, "setup_v1", record, sizeof(record));
    if (ret == ESP_OK) ret = nvs_commit(handle);
    if (handle) nvs_close(handle);
    return ret;
}

static esp_err_t save_prosigns(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("prosigns", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u16(handle, "mask", settings->prosigns.enabled_mask);
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "display", settings->prosigns.display_mode);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t save_device(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("device", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u8(handle, "startup_anim",
                     settings->device.startup_animation_enabled ? 1U : 0U);
    if (ret == ESP_OK) {
        ret = nvs_set_u8(handle, "color_theme", (uint8_t)settings->device.color_theme);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "brightness", settings->device.brightness);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "volume", settings->device.volume);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "speech_vol", settings->device.speech_volume);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "time_sync", settings->device.time_sync_mode);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "time_zone", settings->device.time_zone);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_i32(handle, "time_disp", settings->device.time_display);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t save_advanced(const app_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("advanced", NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u8(handle, "controls",
                     settings->advanced.advanced_controls ? 1U : 0U);
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static esp_err_t save_all(const app_settings_t *settings)
{
    esp_err_t ret = save_speed(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "speed settings save failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    ret = save_sidetone(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "sidetone settings save failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    ret = save_keyer(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "keyer settings save failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    ret = save_prosigns(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "prosign settings save failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    ret = save_device(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "device settings save failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    ret = save_advanced(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "advanced settings save failed (%s)", esp_err_to_name(ret));
    }
    return ret;
}

static esp_err_t apply_runtime_effects(const app_settings_t *settings)
{
    morse_audio_set_frequency(settings->sidetone.frequency_hz);
    const app_sidetone_preset_t *preset =
        app_sidetone_preset_get(settings->sidetone.preset_index);
    if (preset != NULL) {
        morse_audio_apply_sidetone_preset(preset);
    }
    morse_audio_set_sidetone_volume(settings->sidetone.output_volume);
    morse_audio_set_speech_volume(settings->device.speech_volume);

    // The policy lowers it for battery, idle and low voltage (AL-FR-089I).
    esp_err_t bl_ret = backlight_policy_set_user(settings->device.brightness);
    if (bl_ret != ESP_OK) {
        ESP_LOGW(TAG, "backlight apply failed (%s)", esp_err_to_name(bl_ret));
    }

    esp_err_t vol_ret = morse_audio_set_output_volume(settings->device.volume);
    if (vol_ret != ESP_OK) {
        ESP_LOGW(TAG, "audio volume apply failed (%s)", esp_err_to_name(vol_ret));
    }

    return bl_ret != ESP_OK ? bl_ret : vol_ret;
}

esp_err_t app_settings_init(void)
{
    if (s_apply_lock == NULL) {
        s_apply_lock = xSemaphoreCreateMutexStatic(&s_apply_lock_storage);
    }
    esp_err_t presets_ret = app_sidetone_presets_init();
    if (presets_ret != ESP_OK) {
        ESP_LOGW(TAG, "sidetone preset init failed (%s); using built-in defaults",
                 esp_err_to_name(presets_ret));
    }

    app_settings_t settings;
    app_settings_defaults(&settings);

    load_speed(&settings);
    load_sidetone(&settings);
    load_keyer(&settings);
    load_prosigns(&settings);
    load_device(&settings);
    load_advanced(&settings);
    load_copy_call(&settings);
    load_station(&settings);

    app_settings_normalize(&settings);
    current_set_locked(&settings);
    apply_runtime_effects(&settings);

    ESP_LOGI(TAG,
             "settings loaded: speed %u/%u WPM, sidetone %s %u Hz vol %u%%, presets=%s, keys=%s/%s/%s",
             settings.speed.char_wpm,
             settings.speed.farnsworth_wpm,
             app_settings_sidetone_preset_name(settings.sidetone.preset_index),
             settings.sidetone.frequency_hz,
             settings.sidetone.output_volume,
             app_sidetone_preset_source(),
             app_settings_keyer_type_label(settings.keyer.inputs[0].key_type),
             app_settings_keyer_type_label(settings.keyer.inputs[1].key_type),
             app_settings_keyer_type_label(settings.keyer.inputs[2].key_type));

    return ESP_OK;
}

// What a persisting apply saves while the Vail speed overlay is on (#100,
// D62): the operator's own speed, never Vail's. Settings that change the
// speed are the operator's change: theirs is kept and the overlay ends until
// Vail's next change. Called with s_apply_lock held.
static void speed_overlay_settings_to_save(const app_settings_t *applied,
                                           app_settings_t *to_save)
{
    *to_save = *applied;
    if (!s_speed_overlay_active) {
        return;
    }
    if (applied->speed.char_wpm == s_speed_overlay_wpm &&
        applied->speed.farnsworth_wpm == s_speed_overlay_wpm) {
        to_save->speed = s_speed_overlay_saved;
    } else {
        s_speed_overlay_active = false;
    }
}

esp_err_t app_settings_apply(const app_settings_t *settings, bool persist)
{
    if (settings == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_apply_lock == NULL) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_apply_lock, portMAX_DELAY);

    app_settings_t normalized = *settings;
    // Station details change only through app_settings_set_station(). A
    // settings draft taken before a Personalization save must not roll them
    // back in RAM.
    app_settings_t current;
    app_settings_get(&current);
    normalized.station = current.station;
    app_settings_normalize(&normalized);
    current_set_locked(&normalized);

    app_settings_t to_save;
    speed_overlay_settings_to_save(&normalized, &to_save);

    esp_err_t runtime_ret = apply_runtime_effects(&normalized);
    esp_err_t save_ret = ESP_OK;
    if (persist) {
        save_ret = save_all(&to_save);
    }
    xSemaphoreGive(s_apply_lock);

    if (save_ret != ESP_OK) {
        return save_ret;
    }
    if (runtime_ret != ESP_OK) {
        ESP_LOGW(TAG, "settings saved but one or more runtime effects failed (%s)",
                 esp_err_to_name(runtime_ret));
    }
    if (persist) {
        return ESP_OK;
    }
    return runtime_ret;
}

esp_err_t app_settings_set_device_volume_runtime(uint8_t volume)
{
    if (volume > 100) {
        volume = 100;
    }

    if (s_apply_lock == NULL) return ESP_ERR_INVALID_STATE;
    // Serialize the read/modify/write and codec effect with full settings
    // application. Timing-critical readers still only use s_settings_lock.
    xSemaphoreTake(s_apply_lock, portMAX_DELAY);
    app_settings_t settings;
    app_settings_get(&settings);
    if (settings.device.volume == volume) {
        xSemaphoreGive(s_apply_lock);
        return ESP_OK;
    }

    settings.device.volume = volume;
    app_settings_normalize(&settings);
    current_set_locked(&settings);

    esp_err_t ret = morse_audio_set_output_volume(settings.device.volume);
    xSemaphoreGive(s_apply_lock);
    return ret;
}

esp_err_t app_settings_set_speed_overlay(uint8_t wpm)
{
    if (s_apply_lock == NULL) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_apply_lock, portMAX_DELAY);
    app_settings_t settings;
    app_settings_get(&settings);
    if (wpm != 0U) {
        if (!s_speed_overlay_active) {
            s_speed_overlay_saved = settings.speed;
        }
        settings.speed.char_wpm = wpm;
        settings.speed.farnsworth_wpm = wpm;
        app_settings_normalize(&settings);
        s_speed_overlay_wpm = settings.speed.char_wpm;
        s_speed_overlay_active = true;
        current_set_locked(&settings);
    } else if (s_speed_overlay_active) {
        s_speed_overlay_active = false;
        settings.speed = s_speed_overlay_saved;
        current_set_locked(&settings);
    }
    xSemaphoreGive(s_apply_lock);
    return ESP_OK;
}

esp_err_t app_settings_set_copy_call(const app_copy_call_settings_t *copy_call)
{
    if (copy_call == NULL || !copy_call_settings_valid(copy_call)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_apply_lock == NULL) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_apply_lock, portMAX_DELAY);
    app_settings_t settings;
    app_settings_get(&settings);
    settings.copy_call = *copy_call;
    esp_err_t ret = save_copy_call(copy_call);
    if (ret == ESP_OK) current_set_locked(&settings);
    xSemaphoreGive(s_apply_lock);
    return ret;
}

esp_err_t app_settings_set_station(const app_station_settings_t *station)
{
    if (station == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    app_station_settings_t normalized = *station;
    station_profile_normalize(&normalized);
    if (!station_profile_is_complete(&normalized)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_apply_lock == NULL) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_apply_lock, portMAX_DELAY);
    esp_err_t ret = save_station(&normalized);
    if (ret == ESP_OK) {
        app_settings_t settings;
        app_settings_get(&settings);
        settings.station = normalized;
        current_set_locked(&settings);
    }
    xSemaphoreGive(s_apply_lock);
    return ret;
}

bool app_settings_get_station(app_station_settings_t *out_station)
{
    app_settings_t settings;
    app_settings_get(&settings);
    if (out_station != NULL) {
        *out_station = settings.station;
    }
    return station_profile_is_complete(&settings.station);
}

size_t app_settings_format_qth(char *out, size_t out_size)
{
    app_station_settings_t station;
    (void)app_settings_get_station(&station);
    return station_profile_format_qth(&station, out, out_size);
}

uint16_t app_settings_dit_ms(const app_speed_settings_t *settings)
{
    app_speed_settings_t active;
    if (settings != NULL) {
        active = *settings;
    } else {
        app_settings_t current;
        app_settings_get(&current);
        active = current.speed;
    }

    uint8_t wpm = active.char_wpm;
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM || wpm > APP_SETTINGS_SPEED_MAX_WPM) {
        wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    }
    return (uint16_t)(1200U / (unsigned)wpm);
}

size_t app_settings_sidetone_preset_count(void)
{
    return app_sidetone_preset_count();
}

const char *app_settings_sidetone_preset_name(size_t index)
{
    return app_sidetone_preset_name(index);
}

uint16_t app_settings_sidetone_preset_frequency(size_t index)
{
    return app_sidetone_preset_frequency(index);
}

void app_settings_sidetone_build_options(char *buffer, size_t buffer_size)
{
    app_sidetone_build_options(buffer, buffer_size);
}

const char *app_settings_keyer_type_label(app_settings_keyer_type_t key_type)
{
    switch (key_type) {
    case APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED:
        return "Not Connected";
    case APP_SETTINGS_KEYER_TYPE_PADDLE:
        return "Paddle";
    case APP_SETTINGS_KEYER_TYPE_BUG:
        return "Bug";
    case APP_SETTINGS_KEYER_TYPE_STRAIGHT:
        return "Straight Key";
    default:
        return "Not Connected";
    }
}

const char *app_settings_keyer_contact_order_label(app_settings_keyer_contact_order_t order)
{
    return order == APP_SETTINGS_KEYER_TIP_IS_DAH ? "Tip = Dah" : "Tip = Dit";
}

bool app_settings_has_manual_key_input(const app_settings_t *settings)
{
    if (settings == NULL) {
        return false;
    }
    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
        app_settings_keyer_type_t type = settings->keyer.inputs[i].key_type;
        if (type == APP_SETTINGS_KEYER_TYPE_STRAIGHT ||
            type == APP_SETTINGS_KEYER_TYPE_BUG) {
            return true;
        }
    }
    return false;
}

const char *app_settings_keyer_mode_label(app_settings_keyer_mode_t keyer_mode)
{
    return (keyer_mode == APP_SETTINGS_KEYER_MODE_IAMBIC_A) ? "Iambic-A" : "Iambic-B";
}

const char *app_settings_prosigns_display_label(app_settings_prosigns_display_t mode)
{
    switch (mode) {
    case APP_SETTINGS_PROSIGNS_DISPLAY_OVERLINE:
        return "Overline";
    case APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE:
    default:
        return "Angle Brackets";
    }
}
