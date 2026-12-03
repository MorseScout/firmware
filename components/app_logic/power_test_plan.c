#include "power_test_plan.h"

// Increment-1 schedule (spec section 4.2). Codes are at most eight printable
// ASCII characters so they fit the camera-visible marker.
static const power_test_phase_t SETTLE = {
    "P00 SETL", POWER_TEST_ACT_IDLE, 120u, false,
};

static const power_test_phase_t CYCLE[] = {
    { "P01 IDLE", POWER_TEST_ACT_IDLE, 60u, true },
    { "P02 LTR", POWER_TEST_ACT_RECEIVE_LETTERS, 90u, true },
    { "P03 WORD", POWER_TEST_ACT_RECEIVE_WORDS, 90u, true },
    { "P04 BOOK", POWER_TEST_ACT_RECEIVE_BOOK, 150u, true },
    { "P05 SEND", POWER_TEST_ACT_SEND, 120u, true },
    { "P06 SET", POWER_TEST_ACT_SETTINGS, 60u, true },
    { "P07 IDLE", POWER_TEST_ACT_IDLE, 30u, true },
};

static const uint8_t MATRIX_BRIGHTNESS[] = { 0u, 25u, 50u, 75u, 100u };

#define CYCLE_COUNT (sizeof(CYCLE) / sizeof(CYCLE[0]))

// Sensor check profile (spec section 4.4).
static const power_test_phase_t SENSOR_CHECK[] = {
    { "P00 SETL", POWER_TEST_ACT_IDLE, 120u, false },
    { "P01 ZERO", POWER_TEST_ACT_IDLE, 120u, true },
    { "P02 CONN", POWER_TEST_ACT_IDLE, 600u, false },
    { "P03 SETL", POWER_TEST_ACT_IDLE, 60u, false },
    { "P04 GAIN", POWER_TEST_ACT_IDLE, 300u, true },
};

#define SENSOR_CHECK_COUNT (sizeof(SENSOR_CHECK) / sizeof(SENSOR_CHECK[0]))

// Charge-to-full profile (spec section 4.3). P01 CHG lasts until the STC8
// reports Full; its table duration is the default safety limit.
static const power_test_phase_t CHARGE[] = {
    { "P00 SETL", POWER_TEST_ACT_IDLE, 120u, false },
    { "P01 CHG", POWER_TEST_ACT_IDLE, 30u * 3600u, true },
    { "P02 FULL", POWER_TEST_ACT_IDLE, 1800u, true },
};

#define CHARGE_COUNT (sizeof(CHARGE) / sizeof(CHARGE[0]))

// Battery run unplug window (TF-FR-009).
static const power_test_phase_t BATTERY_WINDOW[] = {
    { "P00 USB", POWER_TEST_ACT_IDLE, 60u, false },
    { "P00 UNPL", POWER_TEST_ACT_IDLE, POWER_TEST_UNPLUG_WAIT_S, false },
};

size_t power_test_plan_charge_phase_count(void)
{
    return CHARGE_COUNT;
}

const power_test_phase_t *power_test_plan_charge_phase(size_t index)
{
    return index < CHARGE_COUNT ? &CHARGE[index] : (const power_test_phase_t *)0;
}

const power_test_phase_t *power_test_plan_battery_window(size_t index)
{
    return index < 2u ? &BATTERY_WINDOW[index] : (const power_test_phase_t *)0;
}

size_t power_test_plan_sensor_check_phase_count(void)
{
    return SENSOR_CHECK_COUNT;
}

const power_test_phase_t *power_test_plan_sensor_check_phase(size_t index)
{
    return index < SENSOR_CHECK_COUNT ? &SENSOR_CHECK[index] : (const power_test_phase_t *)0;
}

static uint32_t cycle_length_s(void)
{
    uint32_t total = 0;
    for (size_t i = 0; i < CYCLE_COUNT; i++) total += CYCLE[i].duration_s;
    return total;
}

const power_test_phase_t *power_test_plan_settle(void)
{
    return &SETTLE;
}

size_t power_test_plan_cycle_phase_count(void)
{
    return CYCLE_COUNT;
}

uint8_t power_test_plan_matrix_brightness(size_t index)
{
    return index < POWER_TEST_MATRIX_BRIGHTNESS_COUNT ? MATRIX_BRIGHTNESS[index] : 0u;
}

bool power_test_plan_matrix_wifi_on(size_t index)
{
    return index < POWER_TEST_MATRIX_WIFI_COUNT ? index != 0u : false;
}

size_t power_test_plan_matrix_condition_count(void)
{
    return POWER_TEST_MATRIX_BRIGHTNESS_COUNT * POWER_TEST_MATRIX_WIFI_COUNT;
}

const power_test_phase_t *power_test_plan_cycle_phase(size_t index)
{
    return index < CYCLE_COUNT ? &CYCLE[index] : (const power_test_phase_t *)0;
}

uint32_t power_test_plan_total_s(uint32_t cycles)
{
    return SETTLE.duration_s + cycles * cycle_length_s();
}

power_test_position_t power_test_plan_position(uint32_t elapsed_s, uint32_t cycles)
{
    power_test_position_t position = { 0 };
    if (elapsed_s < SETTLE.duration_s) {
        position.phase_end_s = SETTLE.duration_s;
        return position;
    }
    uint32_t total = power_test_plan_total_s(cycles);
    if (elapsed_s >= total) {
        position.done = true;
        position.cycle = cycles;
        position.phase_index = CYCLE_COUNT;
        position.phase_start_s = total;
        position.phase_end_s = total;
        return position;
    }
    uint32_t in_cycles = elapsed_s - SETTLE.duration_s;
    uint32_t length = cycle_length_s();
    uint32_t cycle_index = in_cycles / length;
    uint32_t offset = in_cycles % length;
    uint32_t start = SETTLE.duration_s + cycle_index * length;
    size_t phase = 0;
    while (phase < CYCLE_COUNT && offset >= CYCLE[phase].duration_s) {
        offset -= CYCLE[phase].duration_s;
        start += CYCLE[phase].duration_s;
        phase++;
    }
    position.cycle = cycle_index + 1u;
    position.phase_index = phase + 1u;
    position.phase_start_s = start;
    position.phase_end_s = start + CYCLE[phase].duration_s;
    return position;
}

const power_test_phase_t *power_test_plan_phase_for(const power_test_position_t *position)
{
    if (position == (const power_test_position_t *)0 || position->done) {
        return (const power_test_phase_t *)0;
    }
    if (position->phase_index == 0u) return &SETTLE;
    return power_test_plan_cycle_phase(position->phase_index - 1u);
}

uint32_t power_test_plan_sample_interval_s(uint32_t elapsed_s, uint32_t cycles,
                                           uint32_t normal_s)
{
    enum { NEAR_BOUNDARY_S = 5u };
    power_test_position_t position = power_test_plan_position(elapsed_s, cycles);
    if (position.done || normal_s <= 1u) return 1u;
    if (elapsed_s - position.phase_start_s < NEAR_BOUNDARY_S ||
        position.phase_end_s - elapsed_s <= NEAR_BOUNDARY_S) {
        return 1u;
    }
    return normal_s;
}

static void copy_text(char *dst, size_t capacity, const char *src)
{
    size_t i = 0;
    if (capacity == 0u) return;
    for (; src[i] != '\0' && i + 1u < capacity; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static bool text_equals(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

void power_test_plan_config_defaults(power_test_config_t *config)
{
    if (config == (power_test_config_t *)0) return;
    config->schema_version = 0u;
    config->run_id[0] = '\0';
    config->profile[0] = '\0';
    config->cycles = 3u;
    config->seed = 1u;
    config->sample_interval_s = 5u;
    config->sync_interval_s = 60u;
    config->brightness_percent = 50u;
    config->send_wpm = 15u;
    config->battery_fitted = false;
    config->auto_brightness = false;
    config->current_sensor = POWER_TEST_SENSOR_NONE;
    config->shunt_uohm = 0u;
    config->shunt_offset_uv = 0;
    config->usb_sensor = POWER_TEST_SENSOR_NONE;
    config->usb_shunt_uohm = 0u;
    config->usb_shunt_offset_uv = 0;
    config->safety_limit_h = 0u;
    copy_text(config->profile, sizeof(config->profile), "");
}

static bool run_id_valid(const char *run_id)
{
    size_t length = 0;
    for (const char *p = run_id; *p != '\0'; p++, length++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok || length >= POWER_TEST_RUN_ID_MAX) return false;
    }
    return length > 0u;
}

// One current channel's sensor, shunt and offset (TF-FR-003): shunt fields
// without the sensor are rejected rather than ignored.
static power_test_config_error_t validate_channel(power_test_sensor_t sensor,
                                                  uint32_t shunt_uohm, int32_t offset_uv,
                                                  power_test_config_error_t sensor_error,
                                                  power_test_config_error_t shunt_error,
                                                  power_test_config_error_t offset_error)
{
    if (sensor == POWER_TEST_SENSOR_NONE) {
        return shunt_uohm != 0u || offset_uv != 0 ? sensor_error : POWER_TEST_CFG_OK;
    }
    if (sensor != POWER_TEST_SENSOR_INA219) return sensor_error;
    if (shunt_uohm < POWER_TEST_SHUNT_UOHM_MIN || shunt_uohm > POWER_TEST_SHUNT_UOHM_MAX) {
        return shunt_error;
    }
    if (offset_uv < -POWER_TEST_SHUNT_OFFSET_UV_MAX ||
        offset_uv > POWER_TEST_SHUNT_OFFSET_UV_MAX) {
        return offset_error;
    }
    return POWER_TEST_CFG_OK;
}

power_test_config_error_t power_test_plan_validate(const power_test_config_t *config)
{
    if (config == (const power_test_config_t *)0 ||
        config->schema_version != POWER_TEST_SCHEMA_VERSION) {
        return POWER_TEST_CFG_SCHEMA;
    }
    if (!run_id_valid(config->run_id)) return POWER_TEST_CFG_RUN_ID;
    power_test_kind_t kind = power_test_plan_kind(config->profile);
    if (kind == POWER_TEST_KIND_UNKNOWN) return POWER_TEST_CFG_PROFILE;
    bool sensor_check = kind == POWER_TEST_KIND_SENSOR_CHECK;
    bool c6_headroom = kind == POWER_TEST_KIND_C6_HEADROOM;
    bool battery_profile = kind == POWER_TEST_KIND_CHARGE_FULL ||
                           kind == POWER_TEST_KIND_BATTERY;
    uint32_t max_cycles = kind == POWER_TEST_KIND_LOAD_MATRIX ? 10u : 100u;
    if (config->cycles < 1u || config->cycles > max_cycles) return POWER_TEST_CFG_CYCLES;
    if (config->sample_interval_s < 1u || config->sample_interval_s > 60u) {
        return POWER_TEST_CFG_SAMPLE;
    }
    if (config->sync_interval_s < 10u || config->sync_interval_s > 300u) {
        return POWER_TEST_CFG_SYNC;
    }
    if (config->brightness_percent > 100u) return POWER_TEST_CFG_BRIGHTNESS;
    if (config->send_wpm < 5u || config->send_wpm > 40u) return POWER_TEST_CFG_WPM;
    if (sensor_check && config->current_sensor != POWER_TEST_SENSOR_INA219) {
        return POWER_TEST_CFG_SENSOR;
    }
    if (c6_headroom && !config->battery_fitted) return POWER_TEST_CFG_BATTERY;
    if (c6_headroom && config->current_sensor != POWER_TEST_SENSOR_INA219) {
        return POWER_TEST_CFG_SENSOR;
    }
    if (battery_profile && !config->battery_fitted) return POWER_TEST_CFG_BATTERY;
    if (kind == POWER_TEST_KIND_LOAD_MATRIX &&
        (config->battery_fitted || config->usb_sensor != POWER_TEST_SENSOR_INA219)) {
        return config->battery_fitted ? POWER_TEST_CFG_BATTERY : POWER_TEST_CFG_USB_SENSOR;
    }
    if (config->safety_limit_h != 0u &&
        (!battery_profile || config->safety_limit_h > POWER_TEST_SAFETY_LIMIT_H_MAX)) {
        return POWER_TEST_CFG_SAFETY;
    }
    power_test_config_error_t error =
        validate_channel(config->current_sensor, config->shunt_uohm, config->shunt_offset_uv,
                         POWER_TEST_CFG_SENSOR, POWER_TEST_CFG_SHUNT, POWER_TEST_CFG_OFFSET);
    if (error != POWER_TEST_CFG_OK) return error;
    return validate_channel(config->usb_sensor, config->usb_shunt_uohm,
                            config->usb_shunt_offset_uv, POWER_TEST_CFG_USB_SENSOR,
                            POWER_TEST_CFG_USB_SHUNT, POWER_TEST_CFG_USB_OFFSET);
}

bool power_test_plan_is_sensor_check(const power_test_config_t *config)
{
    return config != (const power_test_config_t *)0 &&
           text_equals(config->profile, POWER_TEST_PROFILE_SENSOR_CHECK);
}

power_test_kind_t power_test_plan_kind(const char *profile)
{
    if (profile == (const char *)0) return POWER_TEST_KIND_UNKNOWN;
    if (text_equals(profile, POWER_TEST_PROFILE_USB_WORKLOAD)) return POWER_TEST_KIND_USB_WORKLOAD;
    if (text_equals(profile, POWER_TEST_PROFILE_LOAD_MATRIX)) return POWER_TEST_KIND_LOAD_MATRIX;
    if (text_equals(profile, POWER_TEST_PROFILE_C6_HEADROOM)) return POWER_TEST_KIND_C6_HEADROOM;
    if (text_equals(profile, POWER_TEST_PROFILE_SENSOR_CHECK)) return POWER_TEST_KIND_SENSOR_CHECK;
    if (text_equals(profile, POWER_TEST_PROFILE_CHARGE_FULL)) return POWER_TEST_KIND_CHARGE_FULL;
    if (text_equals(profile, POWER_TEST_PROFILE_BATTERY)) return POWER_TEST_KIND_BATTERY;
    return POWER_TEST_KIND_UNKNOWN;
}

uint32_t power_test_plan_safety_limit_s(const power_test_config_t *config)
{
    if (config == (const power_test_config_t *)0) return 0u;
    power_test_kind_t kind = power_test_plan_kind(config->profile);
    uint32_t hours = config->safety_limit_h;
    if (kind == POWER_TEST_KIND_BATTERY) {
        if (hours == 0u) hours = 24u;
    } else if (kind == POWER_TEST_KIND_CHARGE_FULL) {
        if (hours == 0u) hours = 30u;
    } else {
        return 0u;
    }
    return hours * 3600u;
}

power_test_recovery_t power_test_plan_classify_recovery(power_test_kind_t kind,
                                                        power_test_reset_t reset,
                                                        int32_t last_cell_mv)
{
    if (reset == POWER_TEST_RESET_FAULT) return POWER_TEST_RECOVERY_FAILURE;
    if (reset != POWER_TEST_RESET_POWER_LOSS) return POWER_TEST_RECOVERY_INTERRUPTED;
    if (kind == POWER_TEST_KIND_BATTERY && last_cell_mv > 0 &&
        last_cell_mv < POWER_TEST_LOW_VOLTAGE_MV) {
        return POWER_TEST_RECOVERY_DEPLETION;
    }
    return POWER_TEST_RECOVERY_AMBIGUOUS;
}

bool power_test_plan_sleep_ends_run(power_test_kind_t kind, bool unplugged,
                                    bool estimator_empty)
{
    return kind == POWER_TEST_KIND_BATTERY && unplugged && estimator_empty;
}

const char *power_test_plan_recovery_name(power_test_recovery_t recovery)
{
    switch (recovery) {
    case POWER_TEST_RECOVERY_DEPLETION: return "recovered_depletion";
    case POWER_TEST_RECOVERY_AMBIGUOUS: return "ambiguous_power_loss";
    case POWER_TEST_RECOVERY_FAILURE: return "failure";
    case POWER_TEST_RECOVERY_INTERRUPTED: return "interrupted";
    }
    return "unknown";
}

const char *power_test_plan_config_error_name(power_test_config_error_t error)
{
    switch (error) {
    case POWER_TEST_CFG_OK: return "ok";
    case POWER_TEST_CFG_SCHEMA: return "schema_version";
    case POWER_TEST_CFG_RUN_ID: return "run_id";
    case POWER_TEST_CFG_PROFILE: return "profile";
    case POWER_TEST_CFG_CYCLES: return "cycles";
    case POWER_TEST_CFG_SAMPLE: return "sample_interval_s";
    case POWER_TEST_CFG_SYNC: return "sync_interval_s";
    case POWER_TEST_CFG_BRIGHTNESS: return "brightness_percent";
    case POWER_TEST_CFG_WPM: return "send_wpm";
    case POWER_TEST_CFG_SENSOR: return "current_sensor";
    case POWER_TEST_CFG_SHUNT: return "shunt_uohm";
    case POWER_TEST_CFG_OFFSET: return "shunt_offset_uv";
    case POWER_TEST_CFG_USB_SENSOR: return "usb_sensor";
    case POWER_TEST_CFG_USB_SHUNT: return "usb_shunt_uohm";
    case POWER_TEST_CFG_USB_OFFSET: return "usb_shunt_offset_uv";
    case POWER_TEST_CFG_BATTERY: return "battery_fitted";
    case POWER_TEST_CFG_SAFETY: return "safety_limit_h";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// Keyer
// ---------------------------------------------------------------------------

static const char *pattern_for(char c)
{
    static const char *const LETTERS[26] = {
        ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---",
        "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-",
        "..-", "...-", ".--", "-..-", "-.--", "--..",
    };
    static const char *const DIGITS[10] = {
        "-----", ".----", "..---", "...--", "....-",
        ".....", "-....", "--...", "---..", "----.",
    };
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return LETTERS[c - 'A'];
    if (c >= '0' && c <= '9') return DIGITS[c - '0'];
    switch (c) {
    case '/': return "-..-.";
    case '?': return "..--..";
    case '.': return ".-.-.-";
    case ',': return "--..--";
    case '=': return "-...-";
    default: return (const char *)0;
    }
}

// Moves to the next keyable character. Returns the gap in units that precedes
// it: 3 between characters, 7 when one or more spaces intervene.
static uint32_t advance_character(power_test_keyer_t *keyer)
{
    bool saw_space = false;
    keyer->element = 0;
    keyer->pos++;
    // Bounded: each pass over the text either finds a keyable character or
    // proves there is none.
    for (int guard = 0; guard < 2; guard++) {
        while (keyer->text[keyer->pos] != '\0') {
            char c = keyer->text[keyer->pos];
            if (c == ' ') {
                saw_space = true;
            } else if (pattern_for(c) != (const char *)0) {
                return saw_space ? 7u : 3u;
            }
            keyer->pos++;
        }
        keyer->pos = 0;
        keyer->wrapped = true;
    }
    return saw_space ? 7u : 3u;
}

void power_test_keyer_init(power_test_keyer_t *keyer, const char *text)
{
    if (keyer == (power_test_keyer_t *)0) return;
    keyer->text = text != (const char *)0 ? text : "";
    keyer->pos = 0;
    keyer->element = 0;
    keyer->gap_pending = false;
    keyer->wrapped = false;
    while (keyer->text[keyer->pos] != '\0' &&
           pattern_for(keyer->text[keyer->pos]) == (const char *)0) {
        keyer->pos++;
    }
    if (keyer->text[keyer->pos] == '\0') keyer->pos = 0;
}

power_test_key_step_t power_test_keyer_next(power_test_keyer_t *keyer, uint32_t wpm)
{
    power_test_key_step_t step = { false, 0u };
    if (keyer == (power_test_keyer_t *)0 || wpm == 0u) return step;
    uint32_t unit_ms = 1200u / wpm;
    keyer->wrapped = false;
    const char *pattern = pattern_for(keyer->text[keyer->pos]);
    if (pattern == (const char *)0) {
        // No keyable character anywhere in the text: idle.
        step.duration_ms = 7u * unit_ms;
        return step;
    }
    if (keyer->gap_pending) {
        keyer->gap_pending = false;
        uint32_t units = 1u;
        if (pattern[keyer->element] == '\0') units = advance_character(keyer);
        step.duration_ms = units * unit_ms;
        return step;
    }
    step.down = true;
    step.duration_ms = (pattern[keyer->element] == '-' ? 3u : 1u) * unit_ms;
    keyer->element++;
    keyer->gap_pending = true;
    return step;
}

// ---------------------------------------------------------------------------
// Encoder hold
// ---------------------------------------------------------------------------

bool power_test_hold_update(power_test_hold_t *hold, bool pressed, uint32_t now_ms,
                            uint32_t hold_ms)
{
    if (hold == (power_test_hold_t *)0) return false;
    if (!pressed) {
        hold->pressed = false;
        hold->fired = false;
        return false;
    }
    if (!hold->pressed) {
        hold->pressed = true;
        hold->since_ms = now_ms;
        return false;
    }
    if (!hold->fired && now_ms - hold->since_ms >= hold_ms) {
        hold->fired = true;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// INA219 current channels (battery, TF-FR-017A; USB input, TF-FR-017B)
// ---------------------------------------------------------------------------

// Rounds half away from zero; den must be positive.
static int64_t div_round64(int64_t num, int64_t den)
{
    int64_t half = den / 2;
    return num >= 0 ? (num + half) / den : -((-num + half) / den);
}

static int32_t div_round(int64_t num, int64_t den)
{
    return (int32_t)div_round64(num, den);
}

int32_t power_test_current_ua(int32_t shunt_uv, int32_t offset_uv, uint32_t shunt_uohm)
{
    if (shunt_uohm == 0u) return 0;
    return div_round((int64_t)(shunt_uv - offset_uv) * 1000000, (int64_t)shunt_uohm);
}

int32_t power_test_power_uw(int32_t mv, int32_t ua)
{
    return (int32_t)div_round((int64_t)mv * ua, 1000);
}

bool power_test_ina219_decode(uint16_t shunt_reg, uint16_t bus_reg, int32_t offset_uv,
                              uint32_t shunt_uohm, power_test_ina219_reading_t *out)
{
    if (out == (power_test_ina219_reading_t *)0 || shunt_uohm == 0u) return false;
    // Shunt register: signed, 10 uV per step. Bus register: bits 15-3 in
    // 4 mV steps; bit 1 (conversion ready) and bit 0 (math overflow, which
    // concerns only the unused calibration/current/power registers) ignored.
    int32_t shunt_uv = (int32_t)(int16_t)shunt_reg * 10;
    int32_t bus_mv = (int32_t)(bus_reg >> 3) * 4;
    out->shunt_uv = shunt_uv;
    out->bus_mv = bus_mv;
    out->cell_mv = bus_mv + div_round(shunt_uv, 1000);
    out->current_ua = power_test_current_ua(shunt_uv, offset_uv, shunt_uohm);
    return true;
}

void power_test_meter_init(power_test_meter_t *meter)
{
    if (meter == (power_test_meter_t *)0) return;
    meter->has_last = false;
    meter->gap_pending = false;
    meter->last_ms = 0u;
    meter->last_ua = 0;
    meter->last_cell_mv = 0;
    meter->discharge_ua_ms = 0;
    meter->charge_ua_ms = 0;
    meter->discharge_nw_ms = 0;
    meter->charge_nw_ms = 0;
    meter->integrated_ms = 0u;
    meter->gap_ms = 0u;
    meter->max_gap_ms = 0u;
    meter->read_errors = 0u;
}

void power_test_meter_add(power_test_meter_t *meter, uint32_t now_ms,
                          const power_test_ina219_reading_t *reading)
{
    if (meter == (power_test_meter_t *)0) return;
    if (reading == (const power_test_ina219_reading_t *)0) {
        meter->read_errors++;
        meter->gap_pending = true;
        return;
    }
    if (meter->has_last) {
        uint32_t dt_ms = now_ms - meter->last_ms;
        if (meter->gap_pending) {
            meter->gap_ms += dt_ms;
            if (dt_ms > meter->max_gap_ms) meter->max_gap_ms = dt_ms;
        } else {
            int64_t mean_ua = ((int64_t)meter->last_ua + reading->current_ua) / 2;
            int64_t mean_mv = ((int64_t)meter->last_cell_mv + reading->cell_mv) / 2;
            int64_t charge = mean_ua * (int64_t)dt_ms;
            int64_t energy = charge * mean_mv;
            if (mean_ua >= 0) {
                meter->discharge_ua_ms += charge;
                meter->discharge_nw_ms += energy;
            } else {
                meter->charge_ua_ms -= charge;
                meter->charge_nw_ms -= energy;
            }
            meter->integrated_ms += dt_ms;
        }
    }
    meter->gap_pending = false;
    meter->has_last = true;
    meter->last_ms = now_ms;
    meter->last_ua = reading->current_ua;
    meter->last_cell_mv = reading->cell_mv;
}

void power_test_usb_meter_add(power_test_meter_t *meter, uint32_t now_ms,
                              const power_test_ina219_reading_t *reading)
{
    if (reading == (const power_test_ina219_reading_t *)0) {
        power_test_meter_add(meter, now_ms, reading);
        return;
    }
    power_test_ina219_reading_t board_side = *reading;
    board_side.cell_mv = reading->bus_mv;
    power_test_meter_add(meter, now_ms, &board_side);
}

int32_t power_test_charger_input_ua(int32_t zero_uw, int32_t gain_uw, int32_t gain_mv)
{
    if (gain_mv <= 0) return 0;
    return div_round(((int64_t)gain_uw - zero_uw) * 1000, gain_mv);
}

int64_t power_test_ua_ms_to_uah(int64_t ua_ms)
{
    return div_round64(ua_ms, 3600000);
}

int64_t power_test_nw_ms_to_uwh(int64_t nw_ms)
{
    return div_round64(nw_ms, 3600000000LL);
}

void power_test_stat_init(power_test_stat_t *stat)
{
    if (stat == (power_test_stat_t *)0) return;
    stat->count = 0u;
    stat->sum = 0;
    stat->min = 0;
    stat->max = 0;
}

void power_test_stat_add(power_test_stat_t *stat, int32_t value)
{
    if (stat == (power_test_stat_t *)0) return;
    if (stat->count == 0u || value < stat->min) stat->min = value;
    if (stat->count == 0u || value > stat->max) stat->max = value;
    stat->count++;
    stat->sum += value;
}

int32_t power_test_stat_mean(const power_test_stat_t *stat)
{
    if (stat == (const power_test_stat_t *)0 || stat->count == 0u) return 0;
    return div_round(stat->sum, (int64_t)stat->count);
}
