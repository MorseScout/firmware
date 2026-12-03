#include "app_adv_presets.h"
#include "app_settings.h"
#include "app_sidetone_presets.h"
#include "esp_log.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "adv_presets";

enum {
    ADV_PRESET_SCHEMA_VERSION = 1,
    ADV_PRESET_JSON_MAX_BYTES = 8 * 1024,
    SIDETONE_FREQUENCY_MIN_HZ = 100,
    SIDETONE_FREQUENCY_MAX_HZ = 2000,
};

static ui_adv_preset_model_t s_model;
static uint8_t s_sidetone_indices[UI_ADV_PRESET_COUNT];
static app_sidetone_settings_t s_baseline;
static bool s_initialized;
static bool s_override_active;

typedef struct {
    const char *begin;
    const char *end;
} json_view_t;

static const char *skip_ws(const char *cursor, const char *end)
{
    while (cursor < end && isspace((unsigned char)*cursor)) {
        cursor++;
    }
    return cursor;
}

static const char *skip_string(const char *cursor, const char *end)
{
    if (cursor >= end || *cursor != '"') {
        return NULL;
    }
    cursor++;
    while (cursor < end) {
        if (*cursor == '\\') {
            cursor += 2;
            continue;
        }
        if (*cursor == '"') {
            return cursor + 1;
        }
        cursor++;
    }
    return NULL;
}

static const char *find_key_value(json_view_t view, const char *key)
{
    const char *cursor = view.begin;
    size_t key_len = strlen(key);
    while (cursor < view.end) {
        cursor = skip_ws(cursor, view.end);
        if (cursor >= view.end) {
            break;
        }
        if (*cursor != '"') {
            cursor++;
            continue;
        }

        const char *key_begin = cursor + 1;
        const char *after_key = skip_string(cursor, view.end);
        if (after_key == NULL) {
            return NULL;
        }
        const char *key_end = after_key - 1;
        cursor = skip_ws(after_key, view.end);
        if (cursor >= view.end || *cursor != ':') {
            continue;
        }
        cursor = skip_ws(cursor + 1, view.end);
        if ((size_t)(key_end - key_begin) == key_len &&
            strncmp(key_begin, key, key_len) == 0) {
            return cursor;
        }
    }
    return NULL;
}

static bool extract_balanced(const char *value, const char *end,
                             char open, char close, json_view_t *view)
{
    value = skip_ws(value, end);
    if (value >= end || *value != open || view == NULL) {
        return false;
    }

    int depth = 0;
    const char *cursor = value;
    while (cursor < end) {
        if (*cursor == '"') {
            cursor = skip_string(cursor, end);
            if (cursor == NULL) {
                return false;
            }
            continue;
        }
        if (*cursor == open) {
            depth++;
        } else if (*cursor == close && --depth == 0) {
            view->begin = value;
            view->end = cursor + 1;
            return true;
        }
        cursor++;
    }
    return false;
}

static bool array_for_key(json_view_t view, const char *key, json_view_t *array)
{
    const char *value = find_key_value(view, key);
    return value != NULL && extract_balanced(value, view.end, '[', ']', array);
}

static int int_for_key(json_view_t view, const char *key, int fallback)
{
    const char *value = find_key_value(view, key);
    if (value == NULL) {
        return fallback;
    }
    char *parse_end = NULL;
    long parsed = strtol(value, &parse_end, 10);
    return parse_end == value ? fallback : (int)parsed;
}

static bool string_for_key(json_view_t view, const char *key,
                           char *output, size_t output_size)
{
    const char *value = find_key_value(view, key);
    if (value == NULL || output == NULL || output_size == 0U || *value != '"') {
        return false;
    }

    const char *cursor = value + 1;
    size_t used = 0;
    while (cursor < view.end && *cursor != '"') {
        char ch = *cursor++;
        if (ch == '\\' && cursor < view.end) {
            ch = *cursor++;
        }
        if (used + 1U < output_size) {
            output[used++] = ch;
        }
    }
    output[used] = '\0';
    return cursor < view.end && *cursor == '"';
}

static bool next_array_object(json_view_t array, const char **cursor,
                              json_view_t *object)
{
    const char *next = *cursor == NULL ? array.begin + 1 : *cursor;
    while (next < array.end && *next != '{') {
        next++;
    }
    if (next >= array.end ||
        !extract_balanced(next, array.end, '{', '}', object)) {
        *cursor = array.end;
        return false;
    }
    *cursor = object->end;
    return true;
}

static void reset_model(void)
{
    memset(&s_model, 0, sizeof(s_model));
    memset(s_sidetone_indices, 0, sizeof(s_sidetone_indices));
    s_model.count = UI_ADV_PRESET_COUNT;
    for (uint8_t i = 0; i < UI_ADV_PRESET_COUNT; i++) {
        s_model.presets[i].id = (uint8_t)(i + 1U);
    }
}

static bool parse_json(const char *text, const char *source)
{
    json_view_t root = { text, text + strlen(text) };
    json_view_t presets;
    if (int_for_key(root, "version", 0) != ADV_PRESET_SCHEMA_VERSION ||
        !array_for_key(root, "presets", &presets)) {
        ESP_LOGW(TAG, "Unsupported schema in %s", source);
        return false;
    }

    reset_model();
    uint8_t valid_count = 0;
    const char *cursor = NULL;
    json_view_t item;
    while (next_array_object(presets, &cursor, &item)) {
        int id = int_for_key(item, "id", 0);
        int frequency = int_for_key(item, "frequencyHz", 0);
        char sidetone_id[24];
        if (!string_for_key(item, "sidetonePresetId", sidetone_id,
                            sizeof(sidetone_id)) ||
            id < 1 || id > UI_ADV_PRESET_COUNT ||
            frequency < SIDETONE_FREQUENCY_MIN_HZ ||
            frequency > SIDETONE_FREQUENCY_MAX_HZ) {
            ESP_LOGW(TAG, "Skipping malformed advanced preset entry in %s", source);
            continue;
        }

        uint8_t slot = (uint8_t)(id - 1);
        if (s_model.presets[slot].available) {
            ESP_LOGW(TAG, "Skipping duplicate advanced preset id %d in %s",
                     id, source);
            continue;
        }

        int sidetone_index = app_sidetone_preset_find_id(sidetone_id);
        if (sidetone_index < 0 || sidetone_index > UINT8_MAX) {
            ESP_LOGW(TAG, "Preset %d references unknown sidetone id '%s'",
                     id, sidetone_id);
            continue;
        }

        ui_adv_preset_t *preset = &s_model.presets[slot];
        const app_sidetone_preset_t *sidetone =
            app_sidetone_preset_get((size_t)sidetone_index);
        preset->frequency_hz = (uint16_t)frequency;
        preset->available = true;
        strlcpy(preset->name, sidetone->name, sizeof(preset->name));
        s_sidetone_indices[slot] = (uint8_t)sidetone_index;
        valid_count++;
    }

    if (valid_count == 0U) {
        ESP_LOGW(TAG, "No usable advanced presets in %s", source);
        return false;
    }

    ESP_LOGI(TAG, "Loaded %u/%u advanced presets from %s",
             (unsigned)valid_count, (unsigned)UI_ADV_PRESET_COUNT, source);
    return true;
}

static bool load_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }

    long length = ftell(file);
    if (length <= 0 || length > ADV_PRESET_JSON_MAX_BYTES ||
        fseek(file, 0, SEEK_SET) != 0) {
        ESP_LOGW(TAG, "Invalid advanced preset file size for %s (%ld)", path, length);
        fclose(file);
        return false;
    }

    char *text = malloc((size_t)length + 1U);
    if (text == NULL) {
        fclose(file);
        return false;
    }

    size_t read_count = fread(text, 1U, (size_t)length, file);
    fclose(file);
    text[read_count] = '\0';
    bool loaded = read_count == (size_t)length && parse_json(text, path);
    free(text);
    return loaded;
}

esp_err_t app_adv_presets_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    reset_model();
    s_initialized = true;
    if (load_file("/spiflash/adv_presets.json") ||
        load_file("/sdcard/adv_presets.json")) {
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Advanced presets unavailable; preset buttons will be disabled");
    return ESP_ERR_NOT_FOUND;
}

const ui_adv_preset_model_t *app_adv_presets_model(void)
{
    if (!s_initialized) {
        (void)app_adv_presets_init();
    }
    return &s_model;
}

esp_err_t app_adv_presets_post_model(void)
{
    ui_event_t event = {
        .type = UI_EVENT_SEND_PRESET_MODEL,
        .data.adv_presets = app_adv_presets_model(),
    };
    return ui_event_post(&event);
}

esp_err_t app_adv_presets_apply(uint8_t preset_id)
{
    if (!s_initialized) {
        (void)app_adv_presets_init();
    }
    if (preset_id < 1U || preset_id > UI_ADV_PRESET_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t slot = (uint8_t)(preset_id - 1U);
    const ui_adv_preset_t *preset = &s_model.presets[slot];
    if (!preset->available) {
        return ESP_ERR_NOT_FOUND;
    }

    app_settings_t settings;
    app_settings_get(&settings);
    if (!s_override_active) {
        s_baseline = settings.sidetone;
        s_override_active = true;
    }
    settings.sidetone.preset_index = s_sidetone_indices[slot];
    settings.sidetone.frequency_hz = preset->frequency_hz;

    esp_err_t ret = app_settings_apply(&settings, false);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Applied override %u: %s at %u Hz",
                 (unsigned)preset_id, preset->name,
                 (unsigned)preset->frequency_hz);
    }
    return ret;
}

esp_err_t app_adv_presets_clear_override(void)
{
    if (!s_override_active) {
        return ESP_OK;
    }

    app_settings_t settings;
    app_settings_get(&settings);
    settings.sidetone = s_baseline;
    s_override_active = false;
    esp_err_t ret = app_settings_apply(&settings, false);
    ESP_LOGI(TAG, "Restored sidetone settings after advanced preset override");
    return ret;
}

bool app_adv_presets_override_active(void)
{
    return s_override_active;
}
