#include "system_config_private.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#define CONFIG_PATH             "/spiflash/device_config.json"
#define MAX_JSON_DEPTH          8U
#define MAX_OBJECT_MEMBERS      64U
#define MAX_ARRAY_ELEMENTS      16U
#define MAX_TOTAL_NODES         512U
#define MAX_UNKNOWN_WARNINGS    16U
#define ALL_SECTION_BITS        ((1U << 12) - 1U)

static const char *TAG = "system_config";
/* Boot-lifetime snapshot, initialized after /spiflash is mounted and before
 * runtime consumers start. Getters lend pointers into this storage; there is
 * no reload synchronization. A future live-reload feature must address those
 * retained pointers and consumers that copy tuning values during startup. */
static system_config_t s_config;
static system_config_hardware_t s_compiled_hardware;
static system_config_status_t s_status;

typedef struct {
    uint32_t warnings;
} parse_context_t;

static bool in_range(int value, int minimum, int maximum)
{
    return value >= minimum && value <= maximum;
}

static void copy_string(char *destination, size_t capacity, const char *source)
{
    if (capacity == 0) {
        return;
    }
    snprintf(destination, capacity, "%s", source != NULL ? source : "");
}

system_config_digital_input_t system_config_default_sleep_wake(void)
{
    return (system_config_digital_input_t) {
        .gpio = 2, .active_low = true, .pull = SYSTEM_CONFIG_PULL_NONE,
    };
}

void system_config_set_defaults(system_config_t *config)
{
    memset(config, 0, sizeof(*config));
    config->schema_version = SYSTEM_CONFIG_SCHEMA_VERSION;
    copy_string(config->board_id, sizeof(config->board_id), SYSTEM_CONFIG_BOARD_ID);
    copy_string(config->io_revision, sizeof(config->io_revision), SYSTEM_CONFIG_IO_REVISION);

#if CONFIG_APP_BOARD_WAVESHARE
    static const int tips[] = { 29, 5, 3 };
    static const int rings[] = { 30, 28, 4 };
    const system_config_encoder_hw_t encoder = {
        .a_gpio = 48, .b_gpio = 49, .button_gpio = 50,
        .active_low = true, .pull = SYSTEM_CONFIG_PULL_INTERNAL_UP,
    };
    const system_config_volume_hw_t volume = {
        .gpio = 51, .adc_unit = 2, .adc_channel = 2,
        .attenuation_db = 12, .invert = true,
    };
#elif CONFIG_APP_BOARD_ELECROW
    static const int tips[] = { 27, 5, 3 };
    static const int rings[] = { 28, 25, 4 };
    const system_config_encoder_hw_t encoder = {
        .a_gpio = 50, .b_gpio = 51, .button_gpio = 52,
        .active_low = true, .pull = SYSTEM_CONFIG_PULL_INTERNAL_UP,
    };
    const system_config_volume_hw_t volume = {
        .gpio = 49, .adc_unit = 2, .adc_channel = 0,
        .attenuation_db = 12, .invert = false,
    };
#endif
    static const char *const ids[] = { "input1", "input2", "input3" };
    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        copy_string(config->hardware.key_inputs[i].id,
                    sizeof(config->hardware.key_inputs[i].id), ids[i]);
        config->hardware.key_inputs[i].tip_gpio = tips[i];
        config->hardware.key_inputs[i].ring_gpio = rings[i];
        config->hardware.key_inputs[i].active_low = true;
        config->hardware.key_inputs[i].pull = SYSTEM_CONFIG_PULL_INTERNAL_UP;
    }
    config->hardware.encoder = encoder;
    config->hardware.volume = volume;
    config->hardware.sleep_wake = system_config_default_sleep_wake();
    config->hardware.accessory_count = 0;

    config->input_tuning.morse = (system_config_morse_tuning_t) { 1, 3, 20 };
    config->input_tuning.encoder = (system_config_encoder_tuning_t) { 2, 4, 25, 750, false };
    config->input_tuning.volume = (system_config_volume_tuning_t) { 8, 50, 1, 4, 0, 3300 };
    config->input_tuning.sleep_wake = (system_config_sleep_tuning_t) { 10, 40 };

#ifdef CONFIG_BATTERY_MONITOR_INTERVAL_MS
    const int battery_poll_ms = CONFIG_BATTERY_MONITOR_INTERVAL_MS;
#else
    const int battery_poll_ms = 2000;
#endif
#ifdef CONFIG_BATTERY_LOW_THRESHOLD_MV
    const int battery_low_mv = CONFIG_BATTERY_LOW_THRESHOLD_MV;
#else
    const int battery_low_mv = 3300;
#endif
#ifdef CONFIG_HEAP_WARN_THRESHOLD_KB
    const int heap_warning_kb = CONFIG_HEAP_WARN_THRESHOLD_KB;
#else
    const int heap_warning_kb = 32;
#endif
#ifdef CONFIG_HEAP_CRITICAL_THRESHOLD_KB
    const int heap_critical_kb = CONFIG_HEAP_CRITICAL_THRESHOLD_KB;
#else
    const int heap_critical_kb = 8;
#endif
#ifdef CONFIG_CAN_BITRATE_BPS
    const int can_bitrate = CONFIG_CAN_BITRATE_BPS;
#else
    const int can_bitrate = 500000;
#endif
#ifdef CONFIG_RS485_BAUD_RATE
    const int rs485_baud = CONFIG_RS485_BAUD_RATE;
#else
    const int rs485_baud = 115200;
#endif
    config->operational.battery = (system_config_battery_t) { battery_poll_ms, battery_low_mv, 50 };
    config->operational.heap = (system_config_heap_t) { 5000, heap_warning_kb, heap_critical_kb, 1 };
    config->operational.wifi = (system_config_wifi_signal_t) { 10000, -64, -79 };
    config->operational.communications = (system_config_communications_t) { can_bitrate, rs485_baud };
    copy_string(config->operational.time_sync.server,
                sizeof(config->operational.time_sync.server),
                SYSTEM_CONFIG_DEFAULT_TIME_SERVER);
    config->tts = (system_config_tts_t) {
        .noise_scale = 1.00f,
        .duration_scale = 1.08f,
        .sibilant_beta = 0.90f,
        .word_boundary_scale = 1.15f,
        .punctuation_scale = 1.30f,
        .processing = {
            .enabled = true,
            .highpass_hz = 80.0f,
            .lowpass_hz = 10200.0f,
            .limiter_ceiling_dbfs = -2.0f,
            .bands = {
                {220.0f, -2.0f, 1.2f}, {880.0f, -2.0f, 3.0f},
                {2600.0f, 1.5f, 1.0f}, {3780.0f, -1.0f, 5.0f},
                {6750.0f, -1.0f, 5.0f}, {8800.0f, -3.0f, 1.2f},
            },
            .deesser = {true, 5000.0f, 10000.0f, -37.0f, 5.0f, 1.0f, 70.0f},
            .room = {
                .enabled = true, .pre_delay_ms = 6.0f,
                .rt60_seconds = 0.18f, .highpass_hz = 250.0f,
                .lowpass_hz = 4200.0f, .wet_mix = 0.05f,
                .taps = {{7.0f,-10.0f,1}, {11.0f,-13.0f,-1},
                         {17.0f,-16.0f,1}, {23.0f,-19.0f,-1},
                         {31.0f,-23.0f,1}},
            },
        },
    };

    config->diagnostics.passive.report_interval_ms = 5000;
    config->diagnostics.passive.inputs = true;
    config->diagnostics.passive.encoder = true;
    config->diagnostics.passive.potentiometer = true;
    config->diagnostics.passive.health = true;
    config->diagnostics.input_trace.duration_ms = 30000;
    config->diagnostics.input_trace.buffer_events = 256;
    config->diagnostics.input_trace.capture_raw_edges = true;
    config->diagnostics.input_trace.capture_filtered_edges = true;
    config->diagnostics.input_trace.capture_rejected_pulses = true;
    config->diagnostics.input_trace.capture_input_ownership = true;
    config->diagnostics.encoder_trace.capture_raw_phases = true;
    config->diagnostics.encoder_trace.capture_invalid_transitions = true;
    config->diagnostics.encoder_trace.capture_detents = true;
    config->diagnostics.encoder_trace.capture_button_durations = true;
    config->diagnostics.potentiometer_trace.report_interval_ms = 200;
    config->diagnostics.potentiometer_trace.capture_raw_adc = true;
    config->diagnostics.potentiometer_trace.capture_millivolts = true;
    config->diagnostics.potentiometer_trace.capture_filtered_percent = true;
    config->diagnostics.potentiometer_trace.capture_applied_percent = true;
    config->diagnostics.audio_trace.capture_gate_transitions = true;
    config->diagnostics.audio_trace.capture_underruns = true;
    config->diagnostics.network_trace.include_bssid_selection = true;
    config->diagnostics.network_trace.include_rssi = true;
    config->diagnostics.network_trace.include_reconnect_state = true;
    config->diagnostics.health.queue_drops = true;
    config->diagnostics.health.trace_drops = true;
}

static uint32_t fnv1a(const uint8_t *data, size_t size)
{
    uint32_t hash = 2166136261U;
    for (size_t i = 0; i < size; ++i) {
        hash = (hash ^ data[i]) * 16777619U;
    }
    return hash;
}

static bool valid_utf8(const unsigned char *s, size_t length)
{
    size_t i = 0;
    while (i < length) {
        if (s[i] < 0x80) { ++i; continue; }
        size_t extra;
        uint32_t cp;
        if ((s[i] & 0xe0) == 0xc0) { extra = 1; cp = s[i] & 0x1f; if (cp < 2) return false; }
        else if ((s[i] & 0xf0) == 0xe0) { extra = 2; cp = s[i] & 0x0f; }
        else if ((s[i] & 0xf8) == 0xf0) { extra = 3; cp = s[i] & 0x07; }
        else return false;
        if (i + extra >= length) return false;
        for (size_t j = 1; j <= extra; ++j) {
            if ((s[i + j] & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (s[i + j] & 0x3f);
        }
        if ((extra == 2 && cp < 0x800) || (extra == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
        i += extra + 1;
    }
    return true;
}

static bool json_depth_ok(const char *text, size_t length)
{
    unsigned depth = 0;
    bool string = false, escaped = false;
    for (size_t i = 0; i < length; ++i) {
        const char c = text[i];
        if (string) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') string = false;
            continue;
        }
        if (c == '"') string = true;
        else if (c == '{' || c == '[') { if (++depth > MAX_JSON_DEPTH) return false; }
        else if ((c == '}' || c == ']') && depth > 0) --depth;
    }
    return true;
}

static bool contains_escaped_nul(const char *text, size_t length)
{
    for (size_t i = 0; i + 5U < length; ++i) {
        if (text[i] == '\\' && (text[i + 1U] == 'u' || text[i + 1U] == 'U') &&
            text[i + 2U] == '0' && text[i + 3U] == '0' &&
            text[i + 4U] == '0' && text[i + 5U] == '0') return true;
    }
    return false;
}

static bool secret_name(const char *name)
{
    static const char *const forbidden[] = {
        "password", "passphrase", "privatekey", "private_key", "certificate",
        "credential", "identity", "secret", "token"
    };
    char lower[40];
    size_t n = strlen(name != NULL ? name : "");
    if (n >= sizeof(lower)) n = sizeof(lower) - 1;
    for (size_t i = 0; i < n; ++i) lower[i] = (char)tolower((unsigned char)name[i]);
    lower[n] = '\0';
    /* These fields are boolean diagnostic gates; they never carry material. */
    if (strcmp(lower, "includecertificateprobestate") == 0 ||
        strcmp(lower, "pkcs12fixtures") == 0) {
        return false;
    }
    for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); ++i) {
        if (strstr(lower, forbidden[i]) != NULL) return true;
    }
    return false;
}

static bool tree_is_bounded(const cJSON *node, size_t *nodes)
{
    if (++(*nodes) > MAX_TOTAL_NODES) return false;
    size_t children = 0;
    for (const cJSON *child = node->child; child != NULL; child = child->next) {
        if (++children > (cJSON_IsArray(node) ? MAX_ARRAY_ELEMENTS : MAX_OBJECT_MEMBERS)) return false;
        if (cJSON_IsObject(node)) {
            if (child->string == NULL || secret_name(child->string)) return false;
            for (const cJSON *other = child->next; other != NULL; other = other->next) {
                if (other->string != NULL && strcmp(child->string, other->string) == 0) return false;
            }
        }
        if (!tree_is_bounded(child, nodes)) return false;
    }
    return true;
}

static const cJSON *member(const cJSON *object, const char *name)
{
    return cJSON_IsObject(object) ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

static bool integer_member(const cJSON *object, const char *name, int *value)
{
    const cJSON *item = member(object, name);
    if (!cJSON_IsNumber(item) || item->valuedouble != (double)item->valueint) return false;
    *value = item->valueint;
    return true;
}

static bool bool_member(const cJSON *object, const char *name, bool *value)
{
    const cJSON *item = member(object, name);
    if (!cJSON_IsBool(item)) return false;
    *value = cJSON_IsTrue(item);
    return true;
}

static bool float_member(const cJSON *object, const char *name, float *value)
{
    const cJSON *item = member(object, name);
    if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble)) return false;
    *value = (float)item->valuedouble;
    return true;
}

static bool string_member(const cJSON *object, const char *name, char *value, size_t capacity)
{
    const cJSON *item = member(object, name);
    if (!cJSON_IsString(item) || item->valuestring == NULL || strlen(item->valuestring) >= capacity) return false;
    copy_string(value, capacity, item->valuestring);
    return true;
}

static bool pull_member(const cJSON *object, system_config_pull_t *pull)
{
    char value[16];
    if (!string_member(object, "pullMode", value, sizeof(value))) return false;
    if (strcmp(value, "none") == 0) *pull = SYSTEM_CONFIG_PULL_NONE;
    else if (strcmp(value, "internal-up") == 0) *pull = SYSTEM_CONFIG_PULL_INTERNAL_UP;
    else if (strcmp(value, "internal-down") == 0) *pull = SYSTEM_CONFIG_PULL_INTERNAL_DOWN;
    else return false;
    return true;
}

static bool known(const char *name, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; ++i) if (strcmp(name, names[i]) == 0) return true;
    return false;
}

static void warn_unknown(parse_context_t *ctx, const cJSON *object, const char *path,
                         const char *const *names, size_t count)
{
    if (!cJSON_IsObject(object)) return;
    for (const cJSON *child = object->child; child != NULL; child = child->next) {
        if (!known(child->string, names, count)) {
            ++ctx->warnings;
            if (ctx->warnings <= MAX_UNKNOWN_WARNINGS) {
                ESP_LOGW(TAG, "fmt=1 event=config_unknown path=%s key=%s", path, child->string);
            }
        }
    }
}

#define WARN_KEYS(ctx, obj, path, ...) do { \
    const char *const keys_[] = { __VA_ARGS__ }; \
    warn_unknown((ctx), (obj), (path), keys_, sizeof(keys_) / sizeof(keys_[0])); \
} while (0)

static bool valid_id(const char *id)
{
    if (id == NULL || id[0] < 'a' || id[0] > 'z') return false;
    size_t length = strlen(id);
    if (length < 1 || length > SYSTEM_CONFIG_ID_MAX_LEN) return false;
    for (size_t i = 1; i < length; ++i) {
        if (!(islower((unsigned char)id[i]) || isdigit((unsigned char)id[i]) || id[i] == '_' || id[i] == '-')) return false;
    }
    return true;
}

static bool parse_hardware(parse_context_t *ctx, const cJSON *object, system_config_hardware_t *out)
{
    WARN_KEYS(ctx, object, "hardware", "keyInputs", "encoder", "volumePotentiometer", "sleepWakeButton", "accessoryInputs");
    const cJSON *keys = member(object, "keyInputs");
    if (!cJSON_IsArray(keys) || cJSON_GetArraySize(keys) != SYSTEM_CONFIG_KEY_INPUT_COUNT) return false;
    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        const cJSON *item = cJSON_GetArrayItem(keys, (int)i);
        WARN_KEYS(ctx, item, "hardware.keyInputs[]", "id", "tipGpio", "ringGpio", "activeLow", "pullMode");
        if (!string_member(item, "id", out->key_inputs[i].id, sizeof(out->key_inputs[i].id)) ||
            !valid_id(out->key_inputs[i].id) ||
            !integer_member(item, "tipGpio", &out->key_inputs[i].tip_gpio) ||
            !integer_member(item, "ringGpio", &out->key_inputs[i].ring_gpio) ||
            !bool_member(item, "activeLow", &out->key_inputs[i].active_low) ||
            !pull_member(item, &out->key_inputs[i].pull)) return false;
    }
    const cJSON *encoder = member(object, "encoder");
    WARN_KEYS(ctx, encoder, "hardware.encoder", "aGpio", "bGpio", "buttonGpio", "activeLow", "pullMode");
    if (!integer_member(encoder, "aGpio", &out->encoder.a_gpio) ||
        !integer_member(encoder, "bGpio", &out->encoder.b_gpio) ||
        !integer_member(encoder, "buttonGpio", &out->encoder.button_gpio) ||
        !bool_member(encoder, "activeLow", &out->encoder.active_low) || !pull_member(encoder, &out->encoder.pull)) return false;

    const cJSON *volume = member(object, "volumePotentiometer");
    WARN_KEYS(ctx, volume, "hardware.volumePotentiometer", "gpio", "adcUnit", "adcChannel", "attenuationDb", "invert");
    if (!integer_member(volume, "gpio", &out->volume.gpio) ||
        !integer_member(volume, "adcUnit", &out->volume.adc_unit) ||
        !integer_member(volume, "adcChannel", &out->volume.adc_channel) ||
        !integer_member(volume, "attenuationDb", &out->volume.attenuation_db) ||
        !bool_member(volume, "invert", &out->volume.invert)) return false;

    const cJSON *sleep = member(object, "sleepWakeButton");
    WARN_KEYS(ctx, sleep, "hardware.sleepWakeButton", "gpio", "activeLow", "pullMode");
    if (!integer_member(sleep, "gpio", &out->sleep_wake.gpio) ||
        !bool_member(sleep, "activeLow", &out->sleep_wake.active_low) || !pull_member(sleep, &out->sleep_wake.pull)) return false;

    const cJSON *accessories = member(object, "accessoryInputs");
    if (!cJSON_IsArray(accessories) || cJSON_GetArraySize(accessories) > SYSTEM_CONFIG_MAX_ACCESSORY_INPUTS) return false;
    out->accessory_count = (size_t)cJSON_GetArraySize(accessories);
    for (size_t i = 0; i < out->accessory_count; ++i) {
        const cJSON *item = cJSON_GetArrayItem(accessories, (int)i);
        WARN_KEYS(ctx, item, "hardware.accessoryInputs[]", "id", "gpio", "activeLow", "pullMode");
        if (!string_member(item, "id", out->accessories[i].input.id, sizeof(out->accessories[i].input.id)) ||
            !valid_id(out->accessories[i].input.id) ||
            !integer_member(item, "gpio", &out->accessories[i].input.gpio) ||
            !bool_member(item, "activeLow", &out->accessories[i].input.active_low) ||
            !pull_member(item, &out->accessories[i].input.pull)) return false;
    }
    return system_config_validate_hardware(out);
}

static bool parse_morse(parse_context_t *ctx, const cJSON *o, system_config_morse_tuning_t *v)
{
    WARN_KEYS(ctx, o, "inputTuning.morse", "fallbackPollMs", "contactDebounceMs", "neutralArmMs");
    return integer_member(o, "fallbackPollMs", &v->fallback_poll_ms) && in_range(v->fallback_poll_ms, 1, 10) &&
           integer_member(o, "contactDebounceMs", &v->contact_debounce_ms) && in_range(v->contact_debounce_ms, 0, 20) &&
           integer_member(o, "neutralArmMs", &v->neutral_arm_ms) && in_range(v->neutral_arm_ms, 1, 250);
}

static bool parse_encoder_tuning(parse_context_t *ctx, const cJSON *o, system_config_encoder_tuning_t *v)
{
    WARN_KEYS(ctx, o, "inputTuning.encoder", "pollMs", "stepsPerDetent", "reverseDirection", "buttonDebounceMs", "longPressMs");
    return integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 1, 20) &&
           integer_member(o, "stepsPerDetent", &v->steps_per_detent) &&
           (v->steps_per_detent == 1 || v->steps_per_detent == 2 || v->steps_per_detent == 4) &&
           bool_member(o, "reverseDirection", &v->reverse_direction) &&
           integer_member(o, "buttonDebounceMs", &v->button_debounce_ms) && in_range(v->button_debounce_ms, 1, 100) &&
           integer_member(o, "longPressMs", &v->long_press_ms) && in_range(v->long_press_ms, 250, 5000) &&
           v->long_press_ms > v->button_debounce_ms;
}

static bool parse_volume_tuning(parse_context_t *ctx, const cJSON *o, system_config_volume_tuning_t *v)
{
    WARN_KEYS(ctx, o, "inputTuning.volumePotentiometer", "samplesPerReading", "pollMs", "deadbandPercent", "endpointDeadbandPercent", "minimumMillivolts", "maximumMillivolts");
    return integer_member(o, "samplesPerReading", &v->samples_per_reading) && in_range(v->samples_per_reading, 1, 64) &&
           integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 20, 2000) &&
           integer_member(o, "deadbandPercent", &v->deadband_percent) && in_range(v->deadband_percent, 0, 20) &&
           integer_member(o, "endpointDeadbandPercent", &v->endpoint_deadband_percent) && in_range(v->endpoint_deadband_percent, 0, 49) &&
           integer_member(o, "minimumMillivolts", &v->minimum_mv) && in_range(v->minimum_mv, 0, 3300) &&
           integer_member(o, "maximumMillivolts", &v->maximum_mv) && in_range(v->maximum_mv, 0, 3300) &&
           v->maximum_mv - v->minimum_mv >= 100;
}

static bool parse_sleep_tuning(parse_context_t *ctx, const cJSON *o, system_config_sleep_tuning_t *v)
{
    WARN_KEYS(ctx, o, "inputTuning.sleepWakeButton", "pollMs", "debounceMs");
    return integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 1, 100) &&
           integer_member(o, "debounceMs", &v->debounce_ms) && in_range(v->debounce_ms, 5, 1000) && v->debounce_ms >= v->poll_ms;
}

static bool parse_battery(parse_context_t *ctx, const cJSON *o, system_config_battery_t *v)
{
    WARN_KEYS(ctx, o, "operational.battery", "pollMs", "lowThresholdMv", "lowClearHysteresisMv");
    return integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 500, 60000) &&
           integer_member(o, "lowThresholdMv", &v->low_threshold_mv) && in_range(v->low_threshold_mv, 3000, 3700) &&
           integer_member(o, "lowClearHysteresisMv", &v->low_clear_hysteresis_mv) && in_range(v->low_clear_hysteresis_mv, 0, 500);
}

static bool parse_heap(parse_context_t *ctx, const cJSON *o, system_config_heap_t *v)
{
    WARN_KEYS(ctx, o, "operational.heapProtection", "pollMs", "warningThresholdKb", "criticalThresholdKb", "criticalSamplesRequired");
    return integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 1000, 60000) &&
           integer_member(o, "warningThresholdKb", &v->warning_threshold_kb) &&
           in_range(v->warning_threshold_kb, 1, SYSTEM_CONFIG_MAX_HEAP_WARNING_KB) &&
           integer_member(o, "criticalThresholdKb", &v->critical_threshold_kb) &&
           in_range(v->critical_threshold_kb, 1, SYSTEM_CONFIG_MAX_HEAP_CRITICAL_KB) &&
           v->warning_threshold_kb > v->critical_threshold_kb &&
           integer_member(o, "criticalSamplesRequired", &v->critical_samples_required) && in_range(v->critical_samples_required, 1, 100);
}

static bool parse_wifi(parse_context_t *ctx, const cJSON *o, system_config_wifi_signal_t *v)
{
    WARN_KEYS(ctx, o, "operational.wifiSignal", "pollMs", "strongThresholdDbm", "mediumThresholdDbm");
    return integer_member(o, "pollMs", &v->poll_ms) && in_range(v->poll_ms, 1000, 60000) &&
           integer_member(o, "strongThresholdDbm", &v->strong_threshold_dbm) && in_range(v->strong_threshold_dbm, -100, -20) &&
           integer_member(o, "mediumThresholdDbm", &v->medium_threshold_dbm) && in_range(v->medium_threshold_dbm, -100, -20) &&
           v->strong_threshold_dbm > v->medium_threshold_dbm;
}

static bool supported_can(int rate)
{
    return rate == 125000 || rate == 250000 || rate == 500000 || rate == 1000000;
}

static bool parse_communications(parse_context_t *ctx, const cJSON *o, system_config_communications_t *v)
{
    WARN_KEYS(ctx, o, "operational.communications", "canBitrate", "rs485Baud");
    return integer_member(o, "canBitrate", &v->can_bitrate) && supported_can(v->can_bitrate) &&
           integer_member(o, "rs485Baud", &v->rs485_baud) && in_range(v->rs485_baud, 1200, 3000000);
}

static bool valid_time_server(const char *server)
{
    const size_t length = server != NULL ? strlen(server) : 0U;
    if (length == 0U || length > SYSTEM_CONFIG_TIME_SERVER_MAX_LEN) return false;

    bool numeric_ipv4_candidate = true;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = (unsigned char)server[i];
        if (c <= 0x20U || c >= 0x7fU || c == '/' || c == '\\' ||
            c == '?' || c == '#' || c == '@' || c == '%') return false;
        if (!(isdigit(c) || c == '.')) numeric_ipv4_candidate = false;
    }

    uint8_t address[16];
    if (strchr(server, ':') != NULL) {
        return inet_pton(AF_INET6, server, address) == 1;
    }
    if (numeric_ipv4_candidate) {
        return inet_pton(AF_INET, server, address) == 1;
    }

    size_t label_length = 0U;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = (unsigned char)server[i];
        if (c == '.') {
            if (label_length == 0U || server[i - 1U] == '-') return false;
            label_length = 0U;
        } else {
            if (!(isalnum(c) || c == '-') || (label_length == 0U && c == '-') ||
                ++label_length > 63U) return false;
        }
    }
    return label_length > 0U && server[length - 1U] != '-';
}

static bool parse_time_sync(parse_context_t *ctx, const cJSON *o,
                            system_config_time_sync_t *v)
{
    WARN_KEYS(ctx, o, "operational.timeSync", "server");
    return string_member(o, "server", v->server, sizeof(v->server)) &&
           valid_time_server(v->server);
}

static bool parse_tts(parse_context_t *ctx, const cJSON *o,
                      system_config_tts_t *v)
{
    WARN_KEYS(ctx, o, "tts", "noiseScale", "durationScale", "sibilantBeta",
              "wordBoundaryScale", "punctuationScale", "processing");
    const cJSON *processing = member(o, "processing");
    if (processing == NULL) goto voice_fields;
    if (!cJSON_IsObject(processing)) return false;
    WARN_KEYS(ctx, processing, "tts.processing", "enabled", "highpassHz",
              "lowpassHz", "limiterCeilingDbfs", "bands", "deesser",
              "roomReverb");
    bool valid = bool_member(processing, "enabled", &v->processing.enabled) &&
        float_member(processing, "highpassHz", &v->processing.highpass_hz) &&
        v->processing.highpass_hz >= 10.0f &&
        float_member(processing, "lowpassHz", &v->processing.lowpass_hz) &&
        v->processing.lowpass_hz > v->processing.highpass_hz &&
        v->processing.lowpass_hz <= 11500.0f &&
        float_member(processing, "limiterCeilingDbfs",
                     &v->processing.limiter_ceiling_dbfs) &&
        v->processing.limiter_ceiling_dbfs >= -12.0f &&
        v->processing.limiter_ceiling_dbfs <= -0.1f;
    const cJSON *bands = member(processing, "bands");
    valid = valid && cJSON_IsArray(bands) &&
            cJSON_GetArraySize(bands) == SYSTEM_CONFIG_TTS_EQ_BAND_COUNT;
    for (size_t i = 0; valid && i < SYSTEM_CONFIG_TTS_EQ_BAND_COUNT; ++i) {
        const cJSON *band = cJSON_GetArrayItem(bands, (int)i);
        valid = cJSON_IsObject(band) &&
            float_member(band, "frequencyHz", &v->processing.bands[i].frequency_hz) &&
            float_member(band, "gainDb", &v->processing.bands[i].gain_db) &&
            float_member(band, "q", &v->processing.bands[i].q) &&
            v->processing.bands[i].frequency_hz >= 20.0f &&
            v->processing.bands[i].frequency_hz < 11500.0f &&
            v->processing.bands[i].gain_db >= -18.0f &&
            v->processing.bands[i].gain_db <= 18.0f &&
            v->processing.bands[i].q >= 0.1f && v->processing.bands[i].q <= 20.0f;
    }
    const cJSON *deesser = member(processing, "deesser");
    system_config_tts_deesser_t *d = &v->processing.deesser;
    valid = valid && cJSON_IsObject(deesser) &&
        bool_member(deesser, "enabled", &d->enabled) &&
        float_member(deesser, "lowFrequencyHz", &d->low_frequency_hz) &&
        float_member(deesser, "highFrequencyHz", &d->high_frequency_hz) &&
        float_member(deesser, "thresholdDbfs", &d->threshold_dbfs) &&
        float_member(deesser, "reductionDb", &d->reduction_db) &&
        float_member(deesser, "attackMs", &d->attack_ms) &&
        float_member(deesser, "releaseMs", &d->release_ms) &&
        d->low_frequency_hz >= 1000.0f &&
        d->low_frequency_hz < d->high_frequency_hz &&
        d->high_frequency_hz <= 11500.0f && d->threshold_dbfs >= -80.0f &&
        d->threshold_dbfs <= -6.0f && d->reduction_db >= 0.0f &&
        d->reduction_db <= 18.0f && d->attack_ms >= 0.1f &&
        d->attack_ms <= 20.0f && d->release_ms >= 10.0f &&
        d->release_ms <= 500.0f;
    const cJSON *room = member(processing, "roomReverb");
    system_config_tts_room_t *r = &v->processing.room;
    valid = valid && cJSON_IsObject(room) &&
        bool_member(room, "enabled", &r->enabled) &&
        float_member(room, "preDelayMs", &r->pre_delay_ms) &&
        float_member(room, "rt60Seconds", &r->rt60_seconds) &&
        float_member(room, "highpassHz", &r->highpass_hz) &&
        float_member(room, "lowpassHz", &r->lowpass_hz) &&
        float_member(room, "wetMix", &r->wet_mix) &&
        r->pre_delay_ms >= 0.0f && r->pre_delay_ms <= 30.0f &&
        r->rt60_seconds >= 0.08f && r->rt60_seconds <= 0.50f &&
        r->highpass_hz >= 20.0f && r->highpass_hz < r->lowpass_hz &&
        r->lowpass_hz <= 10000.0f && r->wet_mix >= 0.0f && r->wet_mix <= 0.25f;
    const cJSON *taps = member(room, "earlyReflections");
    valid = valid && cJSON_IsArray(taps) &&
            cJSON_GetArraySize(taps) == SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT;
    for (size_t i = 0; valid && i < SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT; ++i) {
        const cJSON *tap = cJSON_GetArrayItem(taps, (int)i);
        valid = cJSON_IsObject(tap) &&
            float_member(tap, "delayMs", &r->taps[i].delay_ms) &&
            float_member(tap, "gainDb", &r->taps[i].gain_db) &&
            integer_member(tap, "polarity", &r->taps[i].polarity) &&
            r->taps[i].delay_ms >= 1.0f && r->taps[i].delay_ms <= 80.0f &&
            r->taps[i].gain_db >= -40.0f && r->taps[i].gain_db <= 0.0f &&
            (r->taps[i].polarity == -1 || r->taps[i].polarity == 1);
    }
voice_fields:
    return (processing == NULL || valid) &&
           float_member(o, "noiseScale", &v->noise_scale) &&
           v->noise_scale >= 0.25f && v->noise_scale <= 2.00f &&
           float_member(o, "durationScale", &v->duration_scale) &&
           v->duration_scale >= 0.75f && v->duration_scale <= 1.75f &&
           float_member(o, "sibilantBeta", &v->sibilant_beta) &&
           v->sibilant_beta >= 0.00f && v->sibilant_beta <= 2.00f &&
           float_member(o, "wordBoundaryScale", &v->word_boundary_scale) &&
           v->word_boundary_scale >= 0.50f && v->word_boundary_scale <= 3.00f &&
           float_member(o, "punctuationScale", &v->punctuation_scale) &&
           v->punctuation_scale >= 0.50f && v->punctuation_scale <= 4.00f;
}

#define GET_BOOL(o, json_name, target) bool_member((o), (json_name), &(target))
#define GET_INT(o, json_name, target) integer_member((o), (json_name), &(target))

static bool parse_passive(parse_context_t *ctx, const cJSON *o, system_config_passive_diag_t *v)
{
    WARN_KEYS(ctx, o, "diagnostics.passiveReporting", "enabled", "reportIntervalMs", "inputs", "encoder", "potentiometer", "audio", "health", "network");
    return GET_BOOL(o,"enabled",v->enabled) && GET_INT(o,"reportIntervalMs",v->report_interval_ms) && in_range(v->report_interval_ms,500,60000) &&
           GET_BOOL(o,"inputs",v->inputs) && GET_BOOL(o,"encoder",v->encoder) && GET_BOOL(o,"potentiometer",v->potentiometer) &&
           GET_BOOL(o,"audio",v->audio) && GET_BOOL(o,"health",v->health) && GET_BOOL(o,"network",v->network);
}

static bool parse_input_trace(parse_context_t *ctx, const cJSON *o, system_config_input_trace_diag_t *v)
{
    WARN_KEYS(ctx, o, "diagnostics.inputTimingTrace", "enabled", "durationMs", "bufferEvents", "captureRawEdges", "captureFilteredEdges", "captureRejectedPulses", "captureInputOwnership", "printEveryEvent");
    return GET_BOOL(o,"enabled",v->enabled) && GET_INT(o,"durationMs",v->duration_ms) && in_range(v->duration_ms,1000,300000) &&
           GET_INT(o,"bufferEvents",v->buffer_events) && in_range(v->buffer_events,1,SYSTEM_CONFIG_MAX_TRACE_EVENTS) &&
           GET_BOOL(o,"captureRawEdges",v->capture_raw_edges) && GET_BOOL(o,"captureFilteredEdges",v->capture_filtered_edges) &&
           GET_BOOL(o,"captureRejectedPulses",v->capture_rejected_pulses) && GET_BOOL(o,"captureInputOwnership",v->capture_input_ownership) &&
           GET_BOOL(o,"printEveryEvent",v->print_every_event);
}

static bool parse_encoder_trace(parse_context_t *ctx, const cJSON *o, system_config_encoder_trace_diag_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.encoderTrace","enabled","captureRawPhases","captureInvalidTransitions","captureDetents","captureButtonDurations");
    return GET_BOOL(o,"enabled",v->enabled) && GET_BOOL(o,"captureRawPhases",v->capture_raw_phases) &&
           GET_BOOL(o,"captureInvalidTransitions",v->capture_invalid_transitions) && GET_BOOL(o,"captureDetents",v->capture_detents) &&
           GET_BOOL(o,"captureButtonDurations",v->capture_button_durations);
}

static bool parse_pot_trace(parse_context_t *ctx, const cJSON *o, system_config_pot_trace_diag_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.potentiometerTrace","enabled","reportIntervalMs","captureRawAdc","captureMillivolts","captureFilteredPercent","captureAppliedPercent");
    return GET_BOOL(o,"enabled",v->enabled) && GET_INT(o,"reportIntervalMs",v->report_interval_ms) && in_range(v->report_interval_ms,20,60000) &&
           GET_BOOL(o,"captureRawAdc",v->capture_raw_adc) && GET_BOOL(o,"captureMillivolts",v->capture_millivolts) &&
           GET_BOOL(o,"captureFilteredPercent",v->capture_filtered_percent) && GET_BOOL(o,"captureAppliedPercent",v->capture_applied_percent);
}

static bool parse_audio_trace(parse_context_t *ctx, const cJSON *o, system_config_audio_trace_diag_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.audioTrace","enabled","captureGateTransitions","captureUnderruns");
    return GET_BOOL(o,"enabled",v->enabled) && GET_BOOL(o,"captureGateTransitions",v->capture_gate_transitions) && GET_BOOL(o,"captureUnderruns",v->capture_underruns);
}

static bool parse_network_trace(parse_context_t *ctx, const cJSON *o, system_config_network_trace_diag_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.networkTrace","enabled","includeBssidSelection","includeRssi","includeReconnectState","includeCertificateProbeState");
    return GET_BOOL(o,"enabled",v->enabled) && GET_BOOL(o,"includeBssidSelection",v->include_bssid_selection) &&
           GET_BOOL(o,"includeRssi",v->include_rssi) && GET_BOOL(o,"includeReconnectState",v->include_reconnect_state) &&
           GET_BOOL(o,"includeCertificateProbeState",v->include_certificate_probe_state);
}

static bool parse_health(parse_context_t *ctx, const cJSON *o, system_config_health_diag_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.healthReporting","heapSummary","taskStacks","queueDrops","traceDrops");
    return GET_BOOL(o,"heapSummary",v->heap_summary) && GET_BOOL(o,"taskStacks",v->task_stacks) &&
           GET_BOOL(o,"queueDrops",v->queue_drops) && GET_BOOL(o,"traceDrops",v->trace_drops);
}

static bool parse_self_tests(parse_context_t *ctx, const cJSON *o, system_config_self_tests_t *v)
{
    WARN_KEYS(ctx,o,"diagnostics.selfTests","pkcs12Fixtures","screenTeardown","mixerLoad");
    if (!GET_BOOL(o,"pkcs12Fixtures",v->pkcs12_fixtures)) return false;
    /* Optional (#40): a missing screenTeardown leaves the self-test off. */
    v->screen_teardown = false;
    if (member(o,"screenTeardown") != NULL &&
        !GET_BOOL(o,"screenTeardown",v->screen_teardown)) return false;
    /* Optional (#87): a missing mixerLoad leaves the mixer load test off. */
    v->mixer_load = false;
    return member(o,"mixerLoad") == NULL ||
           GET_BOOL(o,"mixerLoad",v->mixer_load);
}

static void reject_diagnostic_leaf(const char *name, bool *enabled, uint32_t *rejected)
{
    if (enabled != NULL) *enabled = false;
    *rejected |= SYSTEM_CONFIG_SECTION_DIAGNOSTICS;
    ESP_LOGW(TAG, "fmt=1 event=config_fallback section=diagnostics leaf=%s action=disabled", name);
}

static void parse_diagnostics(parse_context_t *ctx, const cJSON *o, system_config_diagnostics_t *v,
                              uint32_t *accepted, uint32_t *rejected)
{
    WARN_KEYS(ctx,o,"diagnostics","enabled","passiveReporting","inputTimingTrace","encoderTrace","potentiometerTrace","audioTrace","networkTrace","healthReporting","selfTests");
    bool master_valid = GET_BOOL(o, "enabled", v->enabled);
    if (!master_valid) { v->enabled = false; *rejected |= SYSTEM_CONFIG_SECTION_DIAGNOSTICS; }

#define PARSE_DIAG(json_name, field, parser, label) do { \
    __typeof__(v->field) candidate = v->field; \
    if (!(parser)(ctx, member(o, (json_name)), &candidate)) { \
        reject_diagnostic_leaf((label), &v->field.enabled, rejected); \
    } else { v->field = candidate; } \
} while (0)
    PARSE_DIAG("passiveReporting", passive, parse_passive, "passiveReporting");
    PARSE_DIAG("inputTimingTrace", input_trace, parse_input_trace, "inputTimingTrace");
    PARSE_DIAG("encoderTrace", encoder_trace, parse_encoder_trace, "encoderTrace");
    PARSE_DIAG("potentiometerTrace", potentiometer_trace, parse_pot_trace, "potentiometerTrace");
    PARSE_DIAG("audioTrace", audio_trace, parse_audio_trace, "audioTrace");
    PARSE_DIAG("networkTrace", network_trace, parse_network_trace, "networkTrace");
#undef PARSE_DIAG
    system_config_health_diag_t health = v->health;
    if (!parse_health(ctx, member(o,"healthReporting"), &health)) {
        memset(&health, 0, sizeof(health));
        *rejected |= SYSTEM_CONFIG_SECTION_DIAGNOSTICS;
    } else v->health = health;
    v->health = health;
    system_config_self_tests_t tests = v->self_tests;
    if (!parse_self_tests(ctx, member(o,"selfTests"), &tests)) {
        tests.pkcs12_fixtures = false;
        tests.screen_teardown = false;
        tests.mixer_load = false;
        *rejected |= SYSTEM_CONFIG_SECTION_DIAGNOSTICS;
    }
    v->self_tests = tests;
    if ((*rejected & SYSTEM_CONFIG_SECTION_DIAGNOSTICS) == 0) *accepted |= SYSTEM_CONFIG_SECTION_DIAGNOSTICS;
}

static void parse_group(parse_context_t *ctx, const cJSON *object, const char *name, void *destination,
                        size_t size, bool (*parser)(parse_context_t *, const cJSON *, void *),
                        uint32_t bit, uint32_t *accepted, uint32_t *rejected)
{
    uint8_t candidate[sizeof(system_config_time_sync_t)];
    if (size > sizeof(candidate)) { *rejected |= bit; return; }
    memcpy(candidate, destination, size);
    if (parser(ctx, member(object, name), candidate)) {
        memcpy(destination, candidate, size);
        *accepted |= bit;
    } else {
        *rejected |= bit;
        ESP_LOGW(TAG, "fmt=1 event=config_fallback section=%s action=compiled_defaults", name);
    }
}

static bool parse_document(cJSON *root, system_config_t *candidate, system_config_status_t *status)
{
    parse_context_t ctx = { 0 };
    WARN_KEYS(&ctx,root,"root","$schema","schemaVersion","board","hardware","inputTuning","operational","tts","diagnostics");
    int schema;
    const cJSON *board = member(root, "board");
    char board_id[sizeof(candidate->board_id)], revision[sizeof(candidate->io_revision)];
    WARN_KEYS(&ctx,board,"board","id","ioRevision");
    if (!integer_member(root, "schemaVersion", &schema) || schema != SYSTEM_CONFIG_SCHEMA_VERSION ||
        !string_member(board, "id", board_id, sizeof(board_id)) ||
        !string_member(board, "ioRevision", revision, sizeof(revision)) ||
        strcmp(board_id, SYSTEM_CONFIG_BOARD_ID) != 0 || strcmp(revision, SYSTEM_CONFIG_IO_REVISION) != 0) {
        return false;
    }

    const cJSON *hardware = member(root, "hardware");
    system_config_hardware_t hw = candidate->hardware;
    if (parse_hardware(&ctx, hardware, &hw)) {
        candidate->hardware = hw;
        status->accepted_sections |= SYSTEM_CONFIG_SECTION_HARDWARE;
    } else {
        status->rejected_sections |= SYSTEM_CONFIG_SECTION_HARDWARE;
        ESP_LOGW(TAG, "fmt=1 event=config_fallback section=hardware action=compiled_defaults");
    }

    const cJSON *tuning = member(root, "inputTuning");
    WARN_KEYS(&ctx,tuning,"inputTuning","morse","encoder","volumePotentiometer","sleepWakeButton");
    parse_group(&ctx,tuning,"morse",&candidate->input_tuning.morse,sizeof(candidate->input_tuning.morse),(bool(*)(parse_context_t*,const cJSON*,void*))parse_morse,SYSTEM_CONFIG_SECTION_MORSE,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,tuning,"encoder",&candidate->input_tuning.encoder,sizeof(candidate->input_tuning.encoder),(bool(*)(parse_context_t*,const cJSON*,void*))parse_encoder_tuning,SYSTEM_CONFIG_SECTION_ENCODER,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,tuning,"volumePotentiometer",&candidate->input_tuning.volume,sizeof(candidate->input_tuning.volume),(bool(*)(parse_context_t*,const cJSON*,void*))parse_volume_tuning,SYSTEM_CONFIG_SECTION_VOLUME,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,tuning,"sleepWakeButton",&candidate->input_tuning.sleep_wake,sizeof(candidate->input_tuning.sleep_wake),(bool(*)(parse_context_t*,const cJSON*,void*))parse_sleep_tuning,SYSTEM_CONFIG_SECTION_SLEEP,&status->accepted_sections,&status->rejected_sections);

    const cJSON *operational = member(root, "operational");
    WARN_KEYS(&ctx,operational,"operational","battery","heapProtection","wifiSignal","communications","timeSync");
    parse_group(&ctx,operational,"battery",&candidate->operational.battery,sizeof(candidate->operational.battery),(bool(*)(parse_context_t*,const cJSON*,void*))parse_battery,SYSTEM_CONFIG_SECTION_BATTERY,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,operational,"heapProtection",&candidate->operational.heap,sizeof(candidate->operational.heap),(bool(*)(parse_context_t*,const cJSON*,void*))parse_heap,SYSTEM_CONFIG_SECTION_HEAP,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,operational,"wifiSignal",&candidate->operational.wifi,sizeof(candidate->operational.wifi),(bool(*)(parse_context_t*,const cJSON*,void*))parse_wifi,SYSTEM_CONFIG_SECTION_WIFI,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,operational,"communications",&candidate->operational.communications,sizeof(candidate->operational.communications),(bool(*)(parse_context_t*,const cJSON*,void*))parse_communications,SYSTEM_CONFIG_SECTION_COMMUNICATIONS,&status->accepted_sections,&status->rejected_sections);
    parse_group(&ctx,operational,"timeSync",&candidate->operational.time_sync,sizeof(candidate->operational.time_sync),(bool(*)(parse_context_t*,const cJSON*,void*))parse_time_sync,SYSTEM_CONFIG_SECTION_TIME_SYNC,&status->accepted_sections,&status->rejected_sections);

    parse_group(&ctx,root,"tts",&candidate->tts,sizeof(candidate->tts),
                (bool(*)(parse_context_t*,const cJSON*,void*))parse_tts,
                SYSTEM_CONFIG_SECTION_TTS,&status->accepted_sections,
                &status->rejected_sections);

    parse_diagnostics(&ctx, member(root,"diagnostics"), &candidate->diagnostics,
                      &status->accepted_sections, &status->rejected_sections);
    status->warning_count = ctx.warnings;
    return true;
}

static esp_err_t load_file(char **buffer, size_t *length, bool *found)
{
    FILE *file = fopen(CONFIG_PATH, "rb");
    if (file == NULL) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    *found = true;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return ESP_FAIL; }
    long measured = ftell(file);
    if (measured < 0 || measured > (long)SYSTEM_CONFIG_MAX_FILE_BYTES) { fclose(file); return ESP_ERR_INVALID_SIZE; }
    rewind(file);
    char *data = malloc((size_t)measured + 1U);
    if (data == NULL) { fclose(file); return ESP_ERR_NO_MEM; }
    size_t read = fread(data, 1, (size_t)measured, file);
    bool failed = ferror(file) != 0 || read != (size_t)measured;
    fclose(file);
    if (failed) { free(data); return ESP_FAIL; }
    data[read] = '\0';
    *buffer = data;
    *length = read;
    return ESP_OK;
}

esp_err_t system_config_init(void)
{
    if (s_status.initialized) return ESP_OK;
    system_config_set_defaults(&s_config);
    s_compiled_hardware = s_config.hardware;
    memset(&s_status, 0, sizeof(s_status));
    s_status.source = SYSTEM_CONFIG_SOURCE_COMPILED_DEFAULTS;

    char *buffer = NULL;
    size_t length = 0;
    bool found = false;
    esp_err_t load_result = load_file(&buffer, &length, &found);
    s_status.file_found = found;
    if (load_result == ESP_OK) {
        s_status.file_size = length;
        s_status.file_hash = fnv1a((const uint8_t *)buffer, length);
        if (valid_utf8((const unsigned char *)buffer, length) &&
            json_depth_ok(buffer, length) && !contains_escaped_nul(buffer, length)) {
            const char *end = NULL;
            cJSON *root = cJSON_ParseWithLengthOpts(buffer, length + 1U, &end, true);
            size_t nodes = 0;
            if (root != NULL && cJSON_IsObject(root) && tree_is_bounded(root, &nodes)) {
                /* Parse transactionally from defaults. Document-level failure
                 * must not publish partial state; section-level acceptance is
                 * tracked separately so rejected groups retain their defaults. */
                system_config_t candidate = s_config;
                system_config_status_t candidate_status = s_status;
                if (parse_document(root, &candidate, &candidate_status)) {
                    s_config = candidate;
                    s_status = candidate_status;
                    s_status.source = SYSTEM_CONFIG_SOURCE_INTERNAL_FLASH;
                    s_status.file_accepted = true;
                }
            }
            cJSON_Delete(root);
        }
        free(buffer);
    } else if (load_result != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "fmt=1 event=config_read result=%s", esp_err_to_name(load_result));
    }

    if (!s_status.file_accepted) {
        s_status.accepted_sections = 0;
        s_status.rejected_sections = s_status.file_found ? ALL_SECTION_BITS : 0;
    }
    s_status.initialized = true;
    const bool pins_active = system_config_runtime_pin_overrides_active();
    ESP_LOGI(TAG,
             "fmt=1 event=config_load source=%s schema=%d board=%s io_revision=%s result=%s accepted=0x%03lx rejected=0x%03lx warnings=%lu size=%u hash=%08lx shadow=%s",
             s_status.source == SYSTEM_CONFIG_SOURCE_INTERNAL_FLASH ? "spiflash" : "compiled",
             s_config.schema_version, s_config.board_id, s_config.io_revision,
             s_status.file_accepted ? "accepted" : (s_status.file_found ? "rejected" : "missing"),
             (unsigned long)s_status.accepted_sections, (unsigned long)s_status.rejected_sections,
             (unsigned long)s_status.warning_count, (unsigned)s_status.file_size,
             (unsigned long)s_status.file_hash, pins_active ? "0" : "1");
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_hardware source=%s pin_overrides_active=%s io_revision=%s",
             pins_active ? "spiflash" : "compiled",
             pins_active ? "true" : "false", s_config.io_revision);
    return ESP_OK;
}

const system_config_t *system_config_get(void)
{
    return s_status.initialized ? &s_config : NULL;
}

const system_config_status_t *system_config_get_status(void)
{
    return s_status.initialized ? &s_status : NULL;
}

/* Accepted JSON hardware is not necessarily active hardware. This accessor
 * applies the build-time override gate; GPIO consumers must use it rather than
 * reading system_config_get()->hardware directly. */
const system_config_hardware_t *system_config_get_hardware(void)
{
    if (!s_status.initialized) {
        return NULL;
    }
    return system_config_runtime_pin_overrides_active() ?
           &s_config.hardware : &s_compiled_hardware;
}

bool system_config_runtime_pin_overrides_active(void)
{
#if defined(CONFIG_APP_RUNTIME_EXTERNAL_CONTROL_OVERRIDES) && CONFIG_APP_RUNTIME_EXTERNAL_CONTROL_OVERRIDES
    return system_config_section_uses_external(SYSTEM_CONFIG_SECTION_HARDWARE);
#else
    return false;
#endif
}

bool system_config_section_uses_external(uint32_t section)
{
    if (!s_status.initialized || section == 0U ||
        (section & (section - 1U)) != 0U) {
        return false;
    }
    return s_status.source == SYSTEM_CONFIG_SOURCE_INTERNAL_FLASH &&
           (s_status.accepted_sections & section) != 0U;
}
