#pragma once

// Pure planning logic for the opt-in battery-calibration power test harness
// (work/ideas/elecrow-battery-soc-estimator/spec.md, increments 1, 2 and 3). No
// libc or ESP-IDF dependencies, so the host tests can compile it freestanding.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POWER_TEST_CODE_MAX 8        // printable ASCII characters (TF-FR-012)
#define POWER_TEST_RUN_ID_MAX 31
#define POWER_TEST_PROFILE_MAX 23
#define POWER_TEST_SCHEMA_VERSION 1u

typedef enum {
    POWER_TEST_ACT_IDLE = 0,
    POWER_TEST_ACT_RECEIVE_LETTERS,
    POWER_TEST_ACT_RECEIVE_WORDS,
    POWER_TEST_ACT_RECEIVE_BOOK,
    POWER_TEST_ACT_SEND,
    POWER_TEST_ACT_SETTINGS,
} power_test_activity_t;

typedef struct {
    const char *code;            // phase code shown on screen and logged
    power_test_activity_t activity;
    uint32_t duration_s;
    bool measured;               // false for the settle phase
} power_test_phase_t;

// Phase 0 is the settle phase; phases 1..7 form the 600-second cycle.
const power_test_phase_t *power_test_plan_settle(void);
size_t power_test_plan_cycle_phase_count(void);
const power_test_phase_t *power_test_plan_cycle_phase(size_t index); // 0-based
uint32_t power_test_plan_total_s(uint32_t cycles);

typedef struct {
    bool done;                   // elapsed time is past the last cycle
    uint32_t cycle;              // 0 during settle, then 1..cycles
    size_t phase_index;          // 0 = settle, 1..7 = cycle phase
    uint32_t phase_start_s;      // run-relative
    uint32_t phase_end_s;        // run-relative, exclusive
} power_test_position_t;

power_test_position_t power_test_plan_position(uint32_t elapsed_s, uint32_t cycles);
const power_test_phase_t *power_test_plan_phase_for(const power_test_position_t *position);

// One-second sampling within five seconds of a phase boundary (TF-FR-018);
// otherwise the configured normal interval.
uint32_t power_test_plan_sample_interval_s(uint32_t elapsed_s, uint32_t cycles,
                                           uint32_t normal_s);

#define POWER_TEST_PROFILE_USB_WORKLOAD "usb-workload"
#define POWER_TEST_PROFILE_LOAD_MATRIX "load-matrix"
#define POWER_TEST_PROFILE_C6_HEADROOM "c6-headroom"
#define POWER_TEST_PROFILE_SENSOR_CHECK "sensor-check"
#define POWER_TEST_PROFILE_CHARGE_FULL "charge-full"   // increment 3, section 4.3
#define POWER_TEST_PROFILE_BATTERY "battery"           // increment 2B, section 5

typedef enum {
    POWER_TEST_KIND_USB_WORKLOAD = 0,
    POWER_TEST_KIND_LOAD_MATRIX,
    POWER_TEST_KIND_C6_HEADROOM,
    POWER_TEST_KIND_SENSOR_CHECK,
    POWER_TEST_KIND_CHARGE_FULL,
    POWER_TEST_KIND_BATTERY,
    POWER_TEST_KIND_UNKNOWN,
} power_test_kind_t;

// Automated issue-79 matrix. Each configured cycle is one complete repeat:
// five brightness levels x Wi-Fi off/on x the canonical activity cycle.
#define POWER_TEST_MATRIX_BRIGHTNESS_COUNT 5u
#define POWER_TEST_MATRIX_WIFI_COUNT 2u
#define POWER_TEST_MATRIX_CONDITION_SETTLE_S 30u
uint8_t power_test_plan_matrix_brightness(size_t index);
bool power_test_plan_matrix_wifi_on(size_t index);
size_t power_test_plan_matrix_condition_count(void);

// Charge-to-full profile (section 4.3): settle, P01 CHG until the STC8
// reports Full, then P02 FULL for 30 minutes. P01's duration is the safety
// limit; the run's total time is also bounded by it.
size_t power_test_plan_charge_phase_count(void);
const power_test_phase_t *power_test_plan_charge_phase(size_t index);
#define POWER_TEST_CHARGE_SETTLE 0u
#define POWER_TEST_CHARGE_CHG 1u
#define POWER_TEST_CHARGE_FULL 2u
#define POWER_TEST_STC8_FULL 2u              // STC8 charge state "Full"
#define POWER_TEST_FULL_HOLD_MS 5000u        // Full must persist this long
#define POWER_TEST_CHARGING_UA 5000          // charge current (signed int) that counts as charging

// Battery run (section 5, TF-FR-009): P00 USB is a 60 s baseline on USB, then
// P00 USB waits on USB until the STC8 has reported Full for 5 s (at least
// 60 s, at most POWER_TEST_FULL_WAIT_S), because switching the board on can
// restart the charger. P00 UNPL then asks the operator to unplug, for at most
// POWER_TEST_UNPLUG_WAIT_S. Canonical cycles start at the detected unplug (or
// when P00 UNPL expires); the safety limit counts from the unplug.
const power_test_phase_t *power_test_plan_battery_window(size_t index); // 0 or 1
#define POWER_TEST_UNPLUG_USB_UA 20000         // USB input below 20 mA ...
#define POWER_TEST_DISCHARGE_UA 100000         // battery discharge above 100 mA ...
#define POWER_TEST_PLUG_USB_UA 50000           // USB input above 50 mA ...
#define POWER_TEST_TRANSITION_HOLD_MS 1000u    // ... for one second
#define POWER_TEST_FULL_WAIT_S 10800u        // P00 USB: at most 3 h for Full
#define POWER_TEST_UNPLUG_WAIT_S 7200u       // P00 UNPL: at most 2 h
#define POWER_TEST_BURST_S 120u                // 100 ms readings after the unplug
#define POWER_TEST_BURST_PREROLL 50u           // readings kept from before it (5 s)
#define POWER_TEST_FAST_SAMPLING_S 1800u       // 1 s samples after a power change
#define POWER_TEST_LOW_VOLTAGE_MV 3500         // cell below this: 10 s syncs
#define POWER_TEST_LOW_VOLTAGE_SYNC_S 10u
#define POWER_TEST_SAFETY_LIMIT_H_MAX 48u

power_test_kind_t power_test_plan_kind(const char *profile);

// Recovery of a run that ended without a summary (TF-FR-011).
typedef enum {
    POWER_TEST_RECOVERY_DEPLETION = 0,   // battery run, power loss, low last voltage
    POWER_TEST_RECOVERY_AMBIGUOUS,       // power loss without low-voltage evidence
    POWER_TEST_RECOVERY_FAILURE,         // panic, watchdog or brownout-free fault reset
    POWER_TEST_RECOVERY_INTERRUPTED,     // other resets (software, unknown)
} power_test_recovery_t;

typedef enum {
    POWER_TEST_RESET_POWER_LOSS = 0,     // power-on or brownout
    POWER_TEST_RESET_FAULT,              // panic, watchdog
    POWER_TEST_RESET_OTHER,
} power_test_reset_t;

// last_cell_mv <= 0 means unknown.
power_test_recovery_t power_test_plan_classify_recovery(power_test_kind_t kind,
                                                        power_test_reset_t reset,
                                                        int32_t last_cell_mv);
const char *power_test_plan_recovery_name(power_test_recovery_t recovery);

// A deep sleep during a run (TF-FR-010): the battery profile ends at the
// estimator's sleep at empty after the unplug (SE-FR-016) and records it as
// the end of the run. Any other sleep is left to recovery (TF-FR-011).
bool power_test_plan_sleep_ends_run(power_test_kind_t kind, bool unplugged,
                                    bool estimator_empty);

// Sensor check profile (spec section 4.4): offset with the cell disconnected,
// then a gain check while the cell charges. P02 CONN lasts until charge
// current is seen; its duration is the timeout.
size_t power_test_plan_sensor_check_phase_count(void);
const power_test_phase_t *power_test_plan_sensor_check_phase(size_t index);
#define POWER_TEST_SENSOR_CHECK_ZERO 1u    // index of P01 ZERO
#define POWER_TEST_SENSOR_CHECK_CONN 2u    // index of P02 CONN
#define POWER_TEST_SENSOR_CHECK_GAIN 4u    // index of P04 GAIN
#define POWER_TEST_CELL_CONNECTED_UA (-50000)   // charging below -50 mA ...
#define POWER_TEST_CELL_CONNECTED_MS 2000u      // ... for two seconds

typedef enum {
    POWER_TEST_SENSOR_NONE = 0,
    POWER_TEST_SENSOR_INA219,
} power_test_sensor_t;

#define POWER_TEST_SHUNT_UOHM_MIN 1000u
#define POWER_TEST_SHUNT_UOHM_MAX 1000000u
#define POWER_TEST_SHUNT_OFFSET_UV_MAX 500

typedef struct {
    uint32_t schema_version;
    char run_id[POWER_TEST_RUN_ID_MAX + 1];
    char profile[POWER_TEST_PROFILE_MAX + 1];
    uint32_t cycles;
    uint32_t seed;               // recorded in metadata
    uint32_t sample_interval_s;
    uint32_t sync_interval_s;
    uint32_t brightness_percent;
    uint32_t send_wpm;           // fixed injected sending speed (TF-FR-006)
    bool battery_fitted;         // increment 1 runs without a battery
    bool auto_brightness;        // product backlight limits during the run (default off)
    power_test_sensor_t current_sensor;   // TF-FR-017A
    uint32_t shunt_uohm;         // 0 = not given; required with the INA219
    int32_t shunt_offset_uv;     // subtracted from every shunt reading
    power_test_sensor_t usb_sensor;       // TF-FR-017B USB input channel
    uint32_t usb_shunt_uohm;     // 0 = not given; required with the USB INA219
    int32_t usb_shunt_offset_uv;
    uint32_t safety_limit_h;     // 0 = profile default (battery and charge-full only)
} power_test_config_t;

typedef enum {
    POWER_TEST_CFG_OK = 0,
    POWER_TEST_CFG_SCHEMA,
    POWER_TEST_CFG_RUN_ID,
    POWER_TEST_CFG_PROFILE,
    POWER_TEST_CFG_CYCLES,
    POWER_TEST_CFG_SAMPLE,
    POWER_TEST_CFG_SYNC,
    POWER_TEST_CFG_BRIGHTNESS,
    POWER_TEST_CFG_WPM,
    POWER_TEST_CFG_SENSOR,       // sensor-check without the INA219, or shunt fields without it
    POWER_TEST_CFG_SHUNT,
    POWER_TEST_CFG_OFFSET,
    POWER_TEST_CFG_USB_SENSOR,   // USB shunt fields without the USB INA219
    POWER_TEST_CFG_USB_SHUNT,
    POWER_TEST_CFG_USB_OFFSET,
    POWER_TEST_CFG_BATTERY,      // charge-full or battery without battery_fitted
    POWER_TEST_CFG_SAFETY,       // safety_limit_h out of range or on another profile
} power_test_config_error_t;

void power_test_plan_config_defaults(power_test_config_t *config);
power_test_config_error_t power_test_plan_validate(const power_test_config_t *config);
const char *power_test_plan_config_error_name(power_test_config_error_t error);
bool power_test_plan_is_sensor_check(const power_test_config_t *config);
// Safety limit in seconds: the configured value, or the profile default
// (battery 24 h, charge-full 30 h); 0 for profiles without one.
uint32_t power_test_plan_safety_limit_s(const power_test_config_t *config);

// Straight-key timing for the Send-phase injection: alternating key-down and
// key-up steps for `text`, repeating. Standard Morse timing: dit 1 unit, dah
// 3, element gap 1, character gap 3, word gap 7; unit = 1200 / wpm ms.
// Characters without a Morse pattern are skipped.
typedef struct {
    const char *text;
    size_t pos;
    size_t element;
    bool gap_pending;
    bool wrapped;                // set on the step that returned to the start
} power_test_keyer_t;

typedef struct {
    bool down;
    uint32_t duration_ms;
} power_test_key_step_t;

void power_test_keyer_init(power_test_keyer_t *keyer, const char *text);
power_test_key_step_t power_test_keyer_next(power_test_keyer_t *keyer, uint32_t wpm);

// Encoder-button cancellation gesture (TF-FR-022): returns true once when the
// button has been held continuously for hold_ms; release re-arms it.
typedef struct {
    bool pressed;
    bool fired;
    uint32_t since_ms;
} power_test_hold_t;

bool power_test_hold_update(power_test_hold_t *hold, bool pressed, uint32_t now_ms,
                            uint32_t hold_ms);

// INA219 battery current channel (TF-FR-017A). The module sits in the cell's
// positive lead, VIN+ to the cell and VIN- to the board's J3 VBAT pin, so a
// positive shunt voltage means the cell is discharging.
#define POWER_TEST_INA219_ADDRESS 0x40u
// PGA /8 (+/-320 mV), 16 V bus range, 12-bit conversions averaged over 128
// samples (68.1 ms) for shunt and bus, continuous shunt and bus mode.
#define POWER_TEST_INA219_CONFIG 0x1FFFu
#define POWER_TEST_INA219_DEFAULT_SHUNT_UOHM 100000u   // stock R100 (0.1 Ohm)
// Battery module on the bench from 2026-11-17: 0.01 Ohm shunt and the
// module's 30 uV input offset. Used outside a run (screen readout, serial
// lines); a run always uses its configuration.
#define POWER_TEST_INA219_BENCH_SHUNT_UOHM 10000u
#define POWER_TEST_INA219_BENCH_OFFSET_UV 30
// USB input channel (TF-FR-017B): a second module with A0 bridged sits in the
// VBUS line, VIN+ to the charger side and VIN- to the board, so positive
// current means charger to board. Same configuration register.
#define POWER_TEST_INA219_USB_ADDRESS 0x41u

typedef struct {
    int32_t shunt_uv;            // measured shunt voltage, 10 uV steps
    int32_t bus_mv;              // VIN- (board side) to GND, 4 mV steps
    int32_t cell_mv;             // VIN+ (cell) = bus + shunt
    int32_t current_ua;          // (shunt - offset) / shunt; positive = discharge
} power_test_ina219_reading_t;

// Decodes the raw shunt-voltage (0x01) and bus-voltage (0x02) registers.
// Returns false for a zero shunt resistance or a null output.
bool power_test_ina219_decode(uint16_t shunt_reg, uint16_t bus_reg, int32_t offset_uv,
                              uint32_t shunt_uohm, power_test_ina219_reading_t *out);

// Current in microamps for a shunt voltage, rounded; shunt_uohm must be > 0.
int32_t power_test_current_ua(int32_t shunt_uv, int32_t offset_uv, uint32_t shunt_uohm);

// Power in microwatts for a voltage and current, rounded half away from zero.
int32_t power_test_power_uw(int32_t mv, int32_t ua);

// Charge and energy meter (TF-FR-017A requirements 5 and 6). Readings arrive
// at the sampler poll; each interval between two successful readings is
// integrated with the trapezoid rule and booked as discharge or charge by the
// sign of its mean current. A failed read (reading == NULL) makes the whole
// interval up to the next successful read a gap, which is not integrated.
typedef struct {
    bool has_last;
    bool gap_pending;
    uint32_t last_ms;
    int32_t last_ua;
    int32_t last_cell_mv;
    int64_t discharge_ua_ms;     // microamp-milliseconds
    int64_t charge_ua_ms;
    int64_t discharge_nw_ms;     // nanowatt-milliseconds (uA x mV x ms)
    int64_t charge_nw_ms;
    uint32_t integrated_ms;
    uint32_t gap_ms;
    uint32_t max_gap_ms;
    uint32_t read_errors;
} power_test_meter_t;

void power_test_meter_init(power_test_meter_t *meter);
void power_test_meter_add(power_test_meter_t *meter, uint32_t now_ms,
                          const power_test_ina219_reading_t *reading);
// USB input channel (TF-FR-017B): integrates like power_test_meter_add, but
// energy is taken at the board side (bus_mv, VIN-) instead of VIN+. Positive
// current (charger to board) is booked as "discharge" (input), negative as
// "charge" (reverse).
void power_test_usb_meter_add(power_test_meter_t *meter, uint32_t now_ms,
                              const power_test_ina219_reading_t *reading);
// Charger input current for the sensor-check gain check (section 4.4):
// (P04 GAIN power - P01 ZERO power) / P04 GAIN voltage, in microamps,
// rounded. Returns 0 when gain_mv is not positive.
int32_t power_test_charger_input_ua(int32_t zero_uw, int32_t gain_uw, int32_t gain_mv);
int64_t power_test_ua_ms_to_uah(int64_t ua_ms);   // microamp-hours, rounded
int64_t power_test_nw_ms_to_uwh(int64_t nw_ms);   // microwatt-hours, rounded

// Count, sum, minimum and maximum of integer readings.
typedef struct {
    uint32_t count;
    int64_t sum;
    int32_t min;
    int32_t max;
} power_test_stat_t;

void power_test_stat_init(power_test_stat_t *stat);
void power_test_stat_add(power_test_stat_t *stat, int32_t value);
// Mean rounded half away from zero; 0 when empty.
int32_t power_test_stat_mean(const power_test_stat_t *stat);

#ifdef __cplusplus
}
#endif
