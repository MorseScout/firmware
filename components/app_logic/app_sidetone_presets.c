#include "app_sidetone_presets.h"
#include "esp_log.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "sidetone_presets";

#define MAX_JSON_BYTES (12U * 1024U)

typedef struct {
    const char *begin;
    const char *end;
} json_view_t;

static app_sidetone_preset_t s_presets[APP_SIDETONE_MAX_PRESETS];
static size_t s_preset_count;
static char s_source[48] = "not loaded";

static const app_sidetone_preset_t BUILTIN_PRESETS[] = {
    {
        .id = "sine",
        .name = "Sine",
        .description = "Clean phase-continuous sine.",
        .frequency_hz = 700,
        .volume_permille = 1000,
        .envelope = {8, 8, 8, 10},
        .keepalive = {true, 64},
        .filter = {0, 0, false, 0},
        .harmonic_count = 1,
        .harmonics = {{1, 1000, 0}},
    },
    {
        .id = "tubesoft",
        .name = "TubeSoft",
        .description = "Warm sine, low harmonics.",
        .frequency_hz = 700,
        .volume_permille = 1000,
        .envelope = {5, 14, 5, 16},
        .keepalive = {true, 48},
        .filter = {3, 2, true, 0},
        .harmonic_count = 3,
        .harmonics = {{1, 1000, 0}, {2, 250, 0}, {3, 63, 0}},
    },
    {
        .id = "tentech",
        .name = "Ten-Tech",
        .description = "470 Hz, dominant 2nd.",
        .frequency_hz = 470,
        .volume_permille = 1000,
        .envelope = {18, 10, 18, 10},
        .keepalive = {true, 48},
        .filter = {2, 1, true, 0},
        .harmonic_count = 5,
        .harmonics = {{1, 420, 0}, {2, 600, 0}, {3, 170, 0}, {4, 110, 0}, {6, 50, 0}},
    },
    {
        .id = "yaesu",
        .name = "Yaesu",
        .description = "Measured 550 Hz Yaesu tone.",
        .frequency_hz = 550,
        .volume_permille = 1000,
        .envelope = {5, 5, 5, 5},
        .keepalive = {true, 48},
        .filter = {1, 1, false, 0},
        .harmonic_count = 3,
        .harmonics = {{1, 1000, 0}, {2, 55, 171}, {3, 3, -36}},
    },
    {
        .id = "chicken",
        .name = "Chicken",
        .description = "Cluck: AM, glide, transient.",
        .frequency_hz = 640,
        .volume_permille = 1000,
        .envelope = {12, 38, 12, 38},
        .keepalive = {true, 48},
        .filter = {2, 1, true, 0},
        .modulation = {true, 225, 450, 175, 38, 420, 28, 700},
        .harmonic_count = 5,
        .harmonics = {{1, 1000, 0}, {2, 100, 0}, {3, 80, 0}, {5, 50, 0}, {7, 40, 0}},
    },
    {
        .id = "vintage",
        .name = "Vintage",
        .description = "Warm subtle harmonics.",
        .frequency_hz = 700,
        .volume_permille = 1000,
        .envelope = {6, 10, 6, 12},
        .keepalive = {true, 48},
        .filter = {3, 1, true, 6},
        .harmonic_count = 3,
        .harmonics = {{1, 1000, 0}, {2, 31, 0}, {3, 4, 0}},
    },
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

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    strncpy(dst, src, dst_size - 1U);
    dst[dst_size - 1U] = '\0';
}

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && isspace((unsigned char)*p)) {
        p++;
    }
    return p;
}

static const char *skip_string(const char *p, const char *end)
{
    if (p >= end || *p != '"') {
        return NULL;
    }
    p++;
    while (p < end) {
        if (*p == '\\') {
            p += 2;
            continue;
        }
        if (*p == '"') {
            return p + 1;
        }
        p++;
    }
    return NULL;
}

static bool key_equals(const char *key_start, const char *key_end, const char *key)
{
    size_t key_len = strlen(key);
    return (size_t)(key_end - key_start) == key_len &&
           strncmp(key_start, key, key_len) == 0;
}

static const char *find_key_value(json_view_t view, const char *key)
{
    const char *p = view.begin;
    while (p < view.end) {
        p = skip_ws(p, view.end);
        if (p >= view.end) {
            break;
        }
        if (*p != '"') {
            p++;
            continue;
        }

        const char *key_start = p + 1;
        const char *after_key = skip_string(p, view.end);
        if (after_key == NULL) {
            return NULL;
        }
        const char *key_end = after_key - 1;
        p = skip_ws(after_key, view.end);
        if (p >= view.end || *p != ':') {
            continue;
        }
        p = skip_ws(p + 1, view.end);
        if (key_equals(key_start, key_end, key)) {
            return p;
        }
    }
    return NULL;
}

static bool extract_balanced(const char *value, const char *end,
                             char open_ch, char close_ch, json_view_t *out_view)
{
    value = skip_ws(value, end);
    if (value >= end || *value != open_ch || out_view == NULL) {
        return false;
    }

    const char *p = value;
    int depth = 0;
    while (p < end) {
        if (*p == '"') {
            p = skip_string(p, end);
            if (p == NULL) {
                return false;
            }
            continue;
        }
        if (*p == open_ch) {
            depth++;
        } else if (*p == close_ch) {
            depth--;
            if (depth == 0) {
                out_view->begin = value;
                out_view->end = p + 1;
                return true;
            }
        }
        p++;
    }
    return false;
}

static bool object_for_key(json_view_t view, const char *key, json_view_t *out_view)
{
    const char *value = find_key_value(view, key);
    return value != NULL && extract_balanced(value, view.end, '{', '}', out_view);
}

static bool array_for_key(json_view_t view, const char *key, json_view_t *out_view)
{
    const char *value = find_key_value(view, key);
    return value != NULL && extract_balanced(value, view.end, '[', ']', out_view);
}

static bool string_for_key(json_view_t view, const char *key, char *dst, size_t dst_size)
{
    const char *value = find_key_value(view, key);
    if (value == NULL || dst == NULL || dst_size == 0U) {
        return false;
    }
    value = skip_ws(value, view.end);
    if (value >= view.end || *value != '"') {
        return false;
    }

    const char *p = value + 1;
    size_t used = 0;
    while (p < view.end && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && p < view.end) {
            ch = *p++;
        }
        if (used + 1U < dst_size) {
            dst[used++] = ch;
        }
    }
    dst[used] = '\0';
    return p < view.end && *p == '"';
}

static int int_for_key(json_view_t view, const char *key, int fallback,
                       int min_value, int max_value)
{
    const char *value = find_key_value(view, key);
    if (value == NULL) {
        return clamp_i32(fallback, min_value, max_value);
    }
    value = skip_ws(value, view.end);
    char *parse_end = NULL;
    long parsed = strtol(value, &parse_end, 10);
    if (parse_end == value) {
        return clamp_i32(fallback, min_value, max_value);
    }
    return clamp_i32((int)parsed, min_value, max_value);
}

static bool bool_for_key(json_view_t view, const char *key, bool fallback)
{
    const char *value = find_key_value(view, key);
    if (value == NULL) {
        return fallback;
    }
    value = skip_ws(value, view.end);
    if ((view.end - value) >= 4 && strncmp(value, "true", 4) == 0) {
        return true;
    }
    if ((view.end - value) >= 5 && strncmp(value, "false", 5) == 0) {
        return false;
    }
    return fallback;
}

static bool next_object_in_array(json_view_t array, const char **cursor, json_view_t *out_view)
{
    if (cursor == NULL || out_view == NULL) {
        return false;
    }
    const char *p = *cursor;
    if (p == NULL) {
        p = array.begin + 1;
    }
    while (p < array.end && *p != '{') {
        p++;
    }
    if (p >= array.end) {
        *cursor = array.end;
        return false;
    }
    if (!extract_balanced(p, array.end, '{', '}', out_view)) {
        *cursor = array.end;
        return false;
    }
    *cursor = out_view->end;
    return true;
}

static void parse_envelope(json_view_t preset_view, app_sidetone_envelope_t *envelope)
{
    json_view_t view;
    if (!object_for_key(preset_view, "envelope", &view) || envelope == NULL) {
        return;
    }
    envelope->dit_attack_ms =
        (uint16_t)int_for_key(view, "ditAttackMs", envelope->dit_attack_ms, 1, 40);
    envelope->dit_decay_ms =
        (uint16_t)int_for_key(view, "ditDecayMs", envelope->dit_decay_ms, 1, 40);
    envelope->dah_attack_ms =
        (uint16_t)int_for_key(view, "dahAttackMs", envelope->dah_attack_ms, 1, 40);
    envelope->dah_decay_ms =
        (uint16_t)int_for_key(view, "dahDecayMs", envelope->dah_decay_ms, 1, 40);
}

static void parse_keepalive(json_view_t preset_view, app_sidetone_keepalive_t *keepalive)
{
    json_view_t view;
    if (!object_for_key(preset_view, "keepalive", &view) || keepalive == NULL) {
        return;
    }
    keepalive->enabled = bool_for_key(view, "enabled", keepalive->enabled);
    keepalive->amplitude = (int16_t)int_for_key(view, "amplitude", keepalive->amplitude, -512, 512);
}

static void parse_filter(json_view_t preset_view, app_sidetone_filter_t *filter)
{
    json_view_t view;
    if (!object_for_key(preset_view, "filter", &view) || filter == NULL) {
        return;
    }
    filter->lowpass_shift =
        (uint8_t)int_for_key(view, "lowpassShift", filter->lowpass_shift, 0, 8);
    filter->stages = (uint8_t)int_for_key(view, "stages", filter->stages, 0, 2);
    filter->soft_limit = bool_for_key(view, "softLimit", filter->soft_limit);
    filter->asymmetry_permille =
        (int16_t)int_for_key(view, "asymmetryPermille", filter->asymmetry_permille, -100, 100);
}

static void parse_modulation(json_view_t preset_view, app_sidetone_modulation_t *modulation)
{
    json_view_t view;
    if (!object_for_key(preset_view, "modulation", &view) || modulation == NULL) {
        return;
    }
    modulation->enabled = bool_for_key(view, "enabled", modulation->enabled);
    modulation->frequency_hz =
        (uint16_t)int_for_key(view, "frequencyHz", modulation->frequency_hz, 0, 2000);
    modulation->depth_permille =
        (uint16_t)int_for_key(view, "depthPermille", modulation->depth_permille, 0, 1000);
    modulation->second_depth_permille =
        (uint16_t)int_for_key(view, "secondDepthPermille", modulation->second_depth_permille, 0, 1000);
    modulation->glide_ms = (uint16_t)int_for_key(view, "glideMs", modulation->glide_ms, 0, 100);
    modulation->glide_permille =
        (uint16_t)int_for_key(view, "glidePermille", modulation->glide_permille, 0, 1000);
    modulation->transient_ms =
        (uint16_t)int_for_key(view, "transientMs", modulation->transient_ms, 0, 100);
    modulation->transient_gain_permille =
        (uint16_t)int_for_key(view, "transientGainPermille",
                              modulation->transient_gain_permille, 0, 1000);
}

static void parse_harmonics(json_view_t preset_view, app_sidetone_preset_t *preset)
{
    json_view_t array;
    if (!array_for_key(preset_view, "harmonics", &array) || preset == NULL) {
        return;
    }

    const char *cursor = NULL;
    json_view_t harmonic_view;
    uint8_t count = 0;
    while (next_object_in_array(array, &cursor, &harmonic_view)) {
        if (count >= APP_SIDETONE_MAX_HARMONICS) {
            break;
        }
        app_sidetone_harmonic_t harmonic = {
            .multiple = (uint8_t)int_for_key(harmonic_view, "multiple", 1, 1, 16),
            .gain_permille =
                (int16_t)int_for_key(harmonic_view, "gainPermille", 0, -1000, 1000),
            .phase_degrees =
                (int16_t)int_for_key(harmonic_view, "phaseDegrees", 0, -180, 180),
        };
        if (harmonic.gain_permille != 0) {
            preset->harmonics[count++] = harmonic;
        }
    }
    if (count > 0U) {
        preset->harmonic_count = count;
    }
}

static bool parse_preset(json_view_t view, app_sidetone_preset_t *preset)
{
    if (preset == NULL) {
        return false;
    }

    (void)string_for_key(view, "id", preset->id, sizeof(preset->id));
    (void)string_for_key(view, "name", preset->name, sizeof(preset->name));
    (void)string_for_key(view, "description", preset->description, sizeof(preset->description));
    if (preset->id[0] == '\0' || preset->name[0] == '\0') {
        return false;
    }

    preset->frequency_hz =
        (uint16_t)int_for_key(view, "frequencyHz", preset->frequency_hz, 100, 2000);
    preset->volume_permille =
        (uint16_t)int_for_key(view, "volumePermille", preset->volume_permille, 0, 1000);
    parse_envelope(view, &preset->envelope);
    parse_keepalive(view, &preset->keepalive);
    parse_filter(view, &preset->filter);
    parse_modulation(view, &preset->modulation);
    parse_harmonics(view, preset);
    return preset->harmonic_count > 0U;
}

static bool load_json_text(const char *text)
{
    if (text == NULL) {
        return false;
    }

    json_view_t root = {
        .begin = text,
        .end = text + strlen(text),
    };
    json_view_t presets_array;
    if (!array_for_key(root, "presets", &presets_array)) {
        return false;
    }

    app_sidetone_preset_t parsed[APP_SIDETONE_MAX_PRESETS];
    size_t count = 0;
    const char *cursor = NULL;
    json_view_t preset_view;
    while (next_object_in_array(presets_array, &cursor, &preset_view)) {
        if (count >= APP_SIDETONE_MAX_PRESETS) {
            break;
        }
        app_sidetone_preset_t candidate = BUILTIN_PRESETS[0];
        if (parse_preset(preset_view, &candidate)) {
            parsed[count++] = candidate;
        }
    }

    if (count == 0U) {
        return false;
    }
    memcpy(s_presets, parsed, count * sizeof(parsed[0]));
    s_preset_count = count;
    return true;
}

static bool load_from_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long size = ftell(file);
    if (size <= 0 || size > (long)MAX_JSON_BYTES || fseek(file, 0, SEEK_SET) != 0) {
        ESP_LOGW(TAG, "invalid preset file size for %s (%ld)", path, size);
        fclose(file);
        return false;
    }

    char *text = (char *)malloc((size_t)size + 1U);
    if (text == NULL) {
        ESP_LOGW(TAG, "failed to allocate %ld bytes for preset file", size);
        fclose(file);
        return false;
    }

    size_t read_count = fread(text, 1U, (size_t)size, file);
    fclose(file);
    text[read_count] = '\0';

    bool ok = load_json_text(text);
    free(text);
    if (ok) {
        copy_text(s_source, sizeof(s_source), path);
        ESP_LOGI(TAG, "Loaded %u sidetone presets from %s",
                 (unsigned)s_preset_count, path);
    } else {
        ESP_LOGW(TAG, "failed to parse sidetone preset file %s", path);
    }
    return ok;
}

static void load_builtin_defaults(void)
{
    s_preset_count = sizeof(BUILTIN_PRESETS) / sizeof(BUILTIN_PRESETS[0]);
    if (s_preset_count > APP_SIDETONE_MAX_PRESETS) {
        s_preset_count = APP_SIDETONE_MAX_PRESETS;
    }
    memcpy(s_presets, BUILTIN_PRESETS, s_preset_count * sizeof(s_presets[0]));
    copy_text(s_source, sizeof(s_source), "built-in defaults");
    ESP_LOGI(TAG, "Loaded %u built-in sidetone presets", (unsigned)s_preset_count);
}

esp_err_t app_sidetone_presets_init(void)
{
    if (s_preset_count > 0U) {
        return ESP_OK;
    }
    if (load_from_file("/spiflash/sidetone_presets.json") ||
        load_from_file("/sdcard/sidetone_presets.json")) {
        return ESP_OK;
    }
    load_builtin_defaults();
    return ESP_OK;
}

size_t app_sidetone_preset_count(void)
{
    if (s_preset_count == 0U) {
        load_builtin_defaults();
    }
    return s_preset_count;
}

const app_sidetone_preset_t *app_sidetone_preset_get(size_t index)
{
    if (app_sidetone_preset_count() == 0U) {
        return NULL;
    }
    if (index >= s_preset_count) {
        index = 0;
    }
    return &s_presets[index];
}

int app_sidetone_preset_find_id(const char *id)
{
    if (id == NULL || id[0] == '\0') {
        return -1;
    }

    size_t count = app_sidetone_preset_count();
    for (size_t i = 0; i < count; i++) {
        if (strcmp(s_presets[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

const char *app_sidetone_preset_name(size_t index)
{
    const app_sidetone_preset_t *preset = app_sidetone_preset_get(index);
    return (preset != NULL && preset->name[0] != '\0') ? preset->name : "Sine";
}

uint16_t app_sidetone_preset_frequency(size_t index)
{
    const app_sidetone_preset_t *preset = app_sidetone_preset_get(index);
    return preset != NULL ? preset->frequency_hz : 700U;
}

void app_sidetone_build_options(char *buffer, size_t buffer_size)
{
    if (buffer == NULL || buffer_size == 0U) {
        return;
    }

    buffer[0] = '\0';
    size_t used = 0;
    size_t count = app_sidetone_preset_count();
    for (size_t i = 0; i < count; i++) {
        int written = snprintf(buffer + used,
                               buffer_size - used,
                               "%s%s",
                               (i == 0U) ? "" : "\n",
                               app_sidetone_preset_name(i));
        if (written < 0) {
            break;
        }
        if ((size_t)written >= buffer_size - used) {
            buffer[buffer_size - 1U] = '\0';
            ESP_LOGW(TAG, "sidetone options truncated at preset %u", (unsigned)i);
            break;
        }
        used += (size_t)written;
    }
}

const char *app_sidetone_preset_source(void)
{
    return s_source;
}
