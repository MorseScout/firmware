#pragma once

// Battery state-of-charge estimator (work/ideas/elecrow-battery-soc-estimator/
// estimator-spec.md). Board-neutral and free of ESP-IDF dependencies, so the
// host tests replay the bench logs through the same code the firmware runs.
//
// The estimate is a fraction of the charge from Full to empty (the brownout),
// in parts per billion. The displayed percentage is scaled so that 0% is the
// sleep point, 3.6% of that charge above empty (SE-FR-003).

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BATTERY_ESTIMATOR_FULL_PPB 1000000000LL
#define BATTERY_ESTIMATOR_DISPLAY_UNKNOWN 255u

// The caller steps the estimator at least this often (SE-FR-018). Voltage
// decisions use the median of each minute of readings.
#define BATTERY_ESTIMATOR_SAMPLE_MS 5000u
#define BATTERY_ESTIMATOR_WINDOW_CAPACITY 64u

// STC8 charge-state values (BS-FR-041).
enum {
    BATTERY_ESTIMATOR_STC8_IDLE = 0,
    BATTERY_ESTIMATOR_STC8_CHARGING = 1,
    BATTERY_ESTIMATOR_STC8_FULL = 2,
    BATTERY_ESTIMATOR_STC8_NOT_CHARGING = 3,
    BATTERY_ESTIMATOR_STC8_ERROR = 4,
};

typedef enum {
    BATTERY_ESTIMATOR_SOURCE_UNKNOWN = 0,
    BATTERY_ESTIMATOR_SOURCE_BATTERY,
    BATTERY_ESTIMATOR_SOURCE_CHARGING,
    BATTERY_ESTIMATOR_SOURCE_FULL,
} battery_estimator_source_t;

typedef enum {
    BATTERY_ESTIMATOR_LOW_NONE = 0,
    // On battery: displayed 10% or less, or the STC8 at or below 3600 mV for
    // five minutes (SE-FR-010). Low voltage warns; it does not lower the
    // estimate (SE-FR-005).
    BATTERY_ESTIMATOR_LOW_WARNING,
    // On battery: displayed 5% or less, or the STC8 at or below 3550 mV for
    // five minutes.
    BATTERY_ESTIMATOR_LOW_CRITICAL,
} battery_estimator_low_t;

typedef enum {
    BATTERY_ESTIMATOR_ANCHOR_NONE = 0,
    BATTERY_ESTIMATOR_ANCHOR_FULL,
    // No longer set: low voltage on battery no longer caps the estimate.
    BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_BOUND,
    // No longer set (the charging floor was removed after T8); kept so the
    // numbering and the "charging_bound" name in older logs stay valid.
    BATTERY_ESTIMATOR_ANCHOR_CHARGING_BOUND,
    BATTERY_ESTIMATOR_ANCHOR_STORED,
    BATTERY_ESTIMATOR_ANCHOR_FIRST_START,
    BATTERY_ESTIMATOR_ANCHOR_CHARGING_CEILING,
    // Sleep at empty: the estimate set to 0% (SE-FR-016).
    BATTERY_ESTIMATOR_ANCHOR_EMPTY,
    // On battery: raised to the charge the loaded voltage proves (SE-FR-005).
    BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_FLOOR,
    // On battery: lowered to the most charge the loaded voltage allows at the
    // modelled load (SE-FR-005).
    BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_CEILING,
    // At start after at least 30 minutes off or asleep: moved into the band
    // the rested voltage allows (SE-FR-020).
    BATTERY_ESTIMATOR_ANCHOR_REST,
} battery_estimator_anchor_t;

// Why the device is starting, for the start decision (SE-FR-017).
typedef enum {
    BATTERY_ESTIMATOR_BOOT_OTHER = 0,
    BATTERY_ESTIMATOR_BOOT_BROWNOUT,
    BATTERY_ESTIMATOR_BOOT_DEEP_SLEEP_WAKE,
} battery_estimator_boot_t;

typedef enum {
    BATTERY_ESTIMATOR_SAFETY_NONE = 0,
    BATTERY_ESTIMATOR_SAFETY_RECHECK,
    BATTERY_ESTIMATOR_SAFETY_SLEEP,
} battery_estimator_safety_t;

typedef enum {
    BATTERY_ESTIMATOR_SLEEP_NONE = 0,
    BATTERY_ESTIMATOR_SLEEP_EMPTY,
    BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE,
} battery_estimator_sleep_reason_t;

// Version 2 appends the save time and the sleep flag; a version 1 record
// (the first 24 bytes) restores without them.
#define BATTERY_ESTIMATOR_PERSIST_VERSION 2u
typedef struct {
    uint32_t version;
    int64_t estimate_ppb;
    uint8_t displayed;
    uint8_t anchor;
    uint8_t sleep_reason;
    bool low_start;
    bool cv;
    bool early_cv;
    bool full_seen;
    bool charge_profile_valid;
    // Version 2: UTC seconds when the record was written, 0 if the clock was
    // not valid; true when written on entry to deep sleep.
    int64_t saved_epoch_s;
    bool asleep;
} battery_estimator_persist_t;

// Start reconciliation input (SE-FR-020), from the caller's clock and the
// pre-display STC8 reading.
typedef struct {
    int64_t elapsed_s;      // since the restored record was written, < 0 unknown
    int64_t rest_s;         // time certainly off or asleep, < 0 unknown
    bool asleep;            // deep sleep, not power-off
    bool on_battery;        // STC8 Idle or Not charging at start
    uint32_t voltage_mv;    // pre-display STC8 reading on battery, 0 unknown
} battery_estimator_start_t;

typedef enum {
    BATTERY_ESTIMATOR_REST_NONE = 0,   // not rested, or no voltage
    BATTERY_ESTIMATOR_REST_AGREED,     // the estimate was inside the band
    BATTERY_ESTIMATOR_REST_RAISED,
    BATTERY_ESTIMATOR_REST_LOWERED,
} battery_estimator_rest_t;

typedef struct {
    int64_t before_ppb;
    int64_t drain_ppb;      // off or sleep drain subtracted
    int64_t rest_low_ppb;   // rested band, valid unless rest is NONE
    int64_t rest_high_ppb;
    battery_estimator_rest_t rest;
    int64_t after_ppb;
} battery_estimator_start_result_t;

typedef struct {
    uint32_t now_ms;             // monotonic milliseconds
    uint32_t stc8_mv;            // STC8 battery voltage
    uint8_t charge_state;        // BATTERY_ESTIMATOR_STC8_*
    uint8_t brightness_percent;  // display brightness setting
    bool wifi_on;                // Wi-Fi radio enabled
    // The caller has reduced controllable load for the safety recheck.
    bool load_reduced;
} battery_estimator_input_t;

typedef struct {
    // Public results, valid after every step.
    int64_t estimate_ppb;        // fraction of Full-to-empty charge
    uint8_t displayed;           // 0-100, or BATTERY_ESTIMATOR_DISPLAY_UNKNOWN
    battery_estimator_low_t low;
    battery_estimator_source_t source;
    battery_estimator_anchor_t anchor;  // last anchor applied
    uint32_t model_mw;           // modelled board power on battery (0 otherwise)
    uint32_t model_ma;           // modelled charge current (0 otherwise)
    uint8_t bound_percent;       // active displayed bound, or 255
    uint32_t median_mv;          // median STC8 voltage of the last whole minute, or 0
    uint32_t minute_low_mv;      // second-lowest reading of that minute (brownout guard)
    // Sleep at empty (SE-FR-016): set on battery at a displayed 0% or after
    // two minute medians at or below 3525 mV; cleared on USB.
    bool empty;
    // True on the step at which the caller requests deep sleep: when empty is
    // first set, then every 10 s while the device stays awake (a refused
    // sleep is retried).
    bool sleep_request_now;
    battery_estimator_safety_t safety_state;
    battery_estimator_sleep_reason_t sleep_reason;

    // Internal state.
    bool estimate_valid;
    bool have_time;
    uint32_t last_ms;
    uint32_t display_change_ms;
    // Readings of the current minute, from one power source.
    uint16_t window_mv[BATTERY_ESTIMATOR_WINDOW_CAPACITY];
    uint8_t window_count;
    bool window_open;
    uint32_t window_start_ms;
    battery_estimator_source_t window_source;
    uint32_t full_since_ms;
    bool full_timing;
    uint8_t below_minutes[3];    // consecutive minute medians at or below each bound
    uint8_t guard_minutes;       // consecutive minute lows at or below the empty bound
    uint8_t cv_minutes;          // consecutive minute medians at or above CV entry
    bool cv;
    bool low_start;              // this charge started at or below 10%
    bool early_cv;               // slow taper: low start and CV entry below 50%
    bool charge_profile_valid;   // profile state survives interrupted charging
    bool full_seen;              // Full anchored since init or restore
    bool sleep_request_pending;  // a sleep request was made while empty
    uint32_t sleep_request_at_ms;  // time of the last sleep request
    bool last_load_reduced;
    uint32_t floor_prev_mv;      // previous battery minute median, or 0
    uint32_t ceiling_prev_mv;    // previous battery minute median, or 0
    uint8_t last_brightness;     // model input of the latest step
    bool last_wifi_on;
    bool post_charge;            // charging or Full seen since start
    uint32_t battery_since_ms;   // start of the current battery period
} battery_estimator_t;

// Clears the estimator. Without a restore, the first value comes from the
// voltage tables after 60 s of readings (SE-FR-012, case 3).
void battery_estimator_init(battery_estimator_t *e);

// Starts from a stored estimate (SE-FR-011, SE-FR-012).
void battery_estimator_restore(battery_estimator_t *e, int64_t estimate_ppb);
bool battery_estimator_restore_persisted(battery_estimator_t *e,
                                         const battery_estimator_persist_t *stored);
void battery_estimator_export(const battery_estimator_t *e,
                              battery_estimator_persist_t *stored);

// Start with a stored 0% or "empty" that the pre-display voltage disproves
// (SE-FR-017): clears the empty state and raises the estimate to the
// voltage floor. Does nothing unless the floor displays at least 10%.
void battery_estimator_release_empty(battery_estimator_t *e, uint32_t voltage_mv);

// Start after a restore (SE-FR-020): subtracts the drain of the time off or
// asleep, then, after at least 30 minutes of rest on battery, moves the
// estimate into the band the rested voltage allows. The display was off, so
// it starts at the result. `result` may be NULL.
void battery_estimator_reconcile_start(battery_estimator_t *e,
                                       const battery_estimator_start_t *start,
                                       battery_estimator_start_result_t *result);

// Rested band for a pre-display STC8 reading (SE-FR-020), in ppb.
void battery_estimator_rest_band(uint32_t voltage_mv, int64_t *low_ppb, int64_t *high_ppb);

// Most charge the loaded STC8 minute median allows at the modelled board
// power (SE-FR-005), in ppb.
int64_t battery_estimator_ceiling_ppb(uint32_t voltage_mv, uint32_t model_mw);

// Advances the estimator by one STC8 reading, at least every
// BATTERY_ESTIMATOR_SAMPLE_MS.
void battery_estimator_step(battery_estimator_t *e, const battery_estimator_input_t *in);

// Displayed percentage for an estimate, and the lowest estimate that displays
// as the given percentage.
uint8_t battery_estimator_display_for(int64_t estimate_ppb);
int64_t battery_estimator_estimate_for(uint8_t displayed);

// Board power on battery used by the model (SE-FR-004).
uint32_t battery_estimator_power_mw(uint8_t brightness_percent, bool wifi_on);

// Start decision (SE-FR-017): true when the device, on battery, must go back
// to deep sleep before the display starts: after a brownout at the empty
// voltage, or with a stored estimate that displays 0% while the voltage
// floor stays below 10%. With USB connected (Charging or Full), an
// unreadable charge state, or a voltage that disproves the empty battery,
// the device starts normally.
bool battery_estimator_stay_asleep(battery_estimator_boot_t boot, bool stored_valid,
                                   int64_t stored_ppb, bool charge_state_known,
                                   uint8_t charge_state, uint32_t voltage_mv);

// Startup decision for a persisted sleep reason, on every start. Empty stays
// asleep on battery while the voltage floor stays below 10%; unsafe voltage
// stays asleep at or below the empty voltage.
bool battery_estimator_stay_asleep_reason(battery_estimator_boot_t boot,
                                          battery_estimator_sleep_reason_t reason,
                                          bool charge_state_known, uint8_t charge_state,
                                          uint32_t voltage_mv);

const char *battery_estimator_anchor_name(battery_estimator_anchor_t anchor);

#ifdef __cplusplus
}
#endif
