#include "battery_estimator.h"
#include <stddef.h>

// Constants from the bench runs T4 (battery-2026-11-18-b), T5
// (charge-2026-11-19-a), and T8 (charge-2026-11-22-a); see
// estimator-spec.md section 3.
enum {
    USABLE_ENERGY_MWH = 33450,       // Full to brownout (T4)
    CHARGE_CAPACITY_MAH = 8897,      // brownout to Full (T5)
    // Constant-current part: T5 measured 447 mA on a strong charger; the
    // model counts 4% less, so it undercounts rather than overcounts (Full or
    // the rested start corrects it). More than that breaks the +-5 point
    // accuracy of T5 and T8 (400 mA: -5.0 and -6.0). A weak source (193 mA on
    // a computer port) is held by the charging ceiling below (2026-12-01).
    T5_CC_MA = 447,
    CC_CHARGE_MA = 430,
    // Charging ceiling (SE-FR-007): the lowest plausible charge current and
    // the effective resistance between cell and STC8 reading (fitted on T4
    // and T5; research/elecrow-battery-soc-estimator-algorithms.md).
    CHARGE_MIN_MA = 150,
    PATH_MOHM = 300,
    CV_ENTRY_MV = 4100,              // STC8 while charging
    CV_ENTRY_MINUTES = 5,
    // Slow taper (T8): only for a charge that started from a trusted low
    // estimate and reached CV below half charge. Both limits and the scale
    // come from one run; T8 measured 76-78% of the T5 current, and 85% limits
    // the cost of a wrong choice (T5 on the slow taper: -6.9 points, not -9.6).
    LOW_START_PPB = 100000000,       // charge started at or below 10%
    EARLY_CV_ENTRY_PPB = 500000000,  // CV qualified below 50%
    EARLY_CV_TAPER_PERCENT = 85,
    LOW_VOLTAGE_MINUTES = 5,         // voltage bounds and voltage warnings
    MINUTE_MS = 60 * 1000,
    FULL_HOLD_MS = 5000,
    DISPLAY_STEP_MS = 60 * 1000,     // one displayed point per 60 s
    CHARGE_MAX_DISPLAYED = 99,       // until Full
    WARNING_DISPLAYED = 10,
    CRITICAL_DISPLAYED = 5,
    // Sleep at empty (SE-FR-016): the bound, at or below which each minute's
    // second-lowest reading (the brownout guard, SE-FR-021) must stay.
    EMPTY_MV = 3525,
    EMPTY_MINUTES = 2,
    SAFETY_RECOVER_MV = 3550,
    SLEEP_RETRY_MS = 10 * 1000,
    NO_BOUND = 255,
    // Voltage floor on battery (SE-FR-005). Loaded voltage never exceeds the
    // open-circuit voltage, so the T4 table read FLOOR_MARGIN_MV lower is a
    // lower bound on charge: the margin covers T4's own drop from the cell to
    // the STC8 (about 0.18 Ohm at 0.55 A on the T1b bench, 100 mV) and its
    // polarization. Just after charging the cell reads high, so the floor
    // waits FLOOR_HOLDOFF_MS after charging; it uses the lower of two medians.
    FLOOR_MARGIN_MV = 150,
    FLOOR_HOLDOFF_MS = 30 * 60 * 1000,
    // A stored 0% is released at start only when the floor shows at least
    // this much (about 3730 mV), so a truly empty cell that has recovered at
    // rest does not restart.
    RELEASE_DISPLAYED = 10,
    // Voltage ceiling on battery (SE-FR-005, 2026-12-01): T4 table read
    // CEILING_MARGIN_MV higher, plus the extra drop of a load above T4's
    // 2.04 W through CEILING_MOHM (cell and path near empty, generous).
    CEILING_MARGIN_MV = 80,
    CEILING_MOHM = 400,
    T4_MODEL_MW = 2040,
    // Rested start (SE-FR-020): after REST_MIN_S off or asleep the STC8 reads
    // close to the open-circuit voltage, about REST_SHIFT_MV above T4's loaded
    // reading at the same charge (m3-2026-11-30-a: 3900 mV at about 55%).
    // The band is +-REST_MARGIN_MV wide for hysteresis and calibration.
    REST_MIN_S = 30 * 60,
    REST_SHIFT_MV = 100,
    REST_MARGIN_MV = 60,
    // Drain while off and in deep sleep (m3-2026-11-30-a M1: 3.56 mA; C6
    // A/B 2026-11-29: 98.22 mA at 4.10 V). Longer gaps are capped.
    OFF_MW = 14,
    SLEEP_MW = 403,
    MAX_DRAIN_S = 400 * 24 * 3600,
};

// 0% is the sleep point, 3.6% of the Full-to-empty charge (SE-FR-003).
#define SLEEP_POINT_PPB 36000000LL
#define DISPLAY_SPAN_PPB (BATTERY_ESTIMATOR_FULL_PPB - SLEEP_POINT_PPB)

typedef struct {
    uint32_t mv;
    int32_t value;
} point_t;

// Low-voltage levels on battery: STC8 minute median, sustained for
// LOW_VOLTAGE_MINUTES. The first sets the warning, the others the critical
// state (SE-FR-010); the last, held EMPTY_MINUTES, also confirms empty. They
// no longer cap the estimate (finding F3).
static const point_t s_battery_bounds[3] = {
    { 3600, 12 },
    { 3550, 5 },
    { 3525, 1 },
};

// First start on battery: loaded STC8 mV -> remaining, per mille (T4).
static const point_t s_discharge_table[] = {
    { 3500, 36 },  { 3525, 48 },  { 3550, 88 },  { 3600, 153 }, { 3650, 247 },
    { 3700, 452 }, { 3750, 514 }, { 3800, 573 }, { 3850, 707 }, { 3900, 897 },
    { 3950, 959 }, { 4000, 995 }, { 4050, 1000 },
};

// While charging: STC8 mV -> charged, per mille (T5, constant-current part).
static const point_t s_charging_table[] = {
    { 3466, 2 },   { 3803, 50 },  { 3860, 99 },  { 3900, 148 }, { 3940, 198 },
    { 3972, 249 }, { 3986, 300 }, { 3999, 351 }, { 4026, 403 }, { 4067, 456 },
    { 4093, 511 },
};

// Constant-voltage part: charged per mille -> charge current, mA (T5).
static const point_t s_taper_table[] = {
    { 534, 480 }, { 561, 459 }, { 586, 438 }, { 611, 409 }, { 634, 398 },
    { 656, 396 }, { 679, 392 }, { 701, 391 }, { 723, 389 }, { 744, 387 },
    { 766, 383 }, { 788, 379 }, { 809, 375 }, { 830, 370 }, { 851, 361 },
    { 871, 352 }, { 891, 337 }, { 910, 317 }, { 928, 288 }, { 944, 254 },
    { 958, 213 }, { 970, 170 }, { 980, 129 }, { 987, 95 },  { 992, 66 },
    { 996, 48 },  { 1000, 40 },
};

// Board power on battery by brightness (SE-FR-004, 2026-12-01): the
// load-matrix run on USB (load-matrix-2026-11-29-a: 1233, 1709, 2204, 2735 and
// 3288 mW over the canonical workload) scaled by 2040/2204 to T4's measured
// battery power at 50%. Wi-Fi associated or not differed by under 20 mW.
static const point_t s_power_by_brightness[] = {
    { 0, 1141 }, { 25, 1582 }, { 50, 2040 }, { 75, 2532 }, { 100, 3043 },
};
#define WIFI_OFF_SAVING_MW 0

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int32_t interpolate(const point_t *table, unsigned count, uint32_t x)
{
    if (x <= table[0].mv) return table[0].value;
    for (unsigned i = 1; i < count; i++) {
        if (x <= table[i].mv) {
            int32_t x0 = (int32_t)table[i - 1].mv;
            int32_t x1 = (int32_t)table[i].mv;
            int32_t y0 = table[i - 1].value;
            int32_t y1 = table[i].value;
            return y0 + (int32_t)((int64_t)(y1 - y0) * ((int32_t)x - x0) / (x1 - x0));
        }
    }
    return table[count - 1].value;
}

uint8_t battery_estimator_display_for(int64_t estimate_ppb)
{
    if (estimate_ppb <= SLEEP_POINT_PPB) return 0;
    int64_t percent = ((estimate_ppb - SLEEP_POINT_PPB) * 100 + DISPLAY_SPAN_PPB / 2) /
                      DISPLAY_SPAN_PPB;
    return (uint8_t)(percent > 100 ? 100 : percent);
}

int64_t battery_estimator_estimate_for(uint8_t displayed)
{
    if (displayed > 100) displayed = 100;
    // Lowest estimate that still rounds to this percentage (the span is a
    // multiple of 200, so this is exact).
    int64_t ppb = SLEEP_POINT_PPB + (DISPLAY_SPAN_PPB * displayed) / 100;
    if (displayed > 0) ppb -= DISPLAY_SPAN_PPB / 200;
    return ppb;
}

uint32_t battery_estimator_power_mw(uint8_t brightness_percent, bool wifi_on)
{
    int32_t mw = interpolate(s_power_by_brightness, COUNT(s_power_by_brightness),
                             brightness_percent > 100 ? 100 : brightness_percent);
    if (!wifi_on) mw -= WIFI_OFF_SAVING_MW;
    return (uint32_t)mw;
}

const char *battery_estimator_anchor_name(battery_estimator_anchor_t anchor)
{
    switch (anchor) {
    case BATTERY_ESTIMATOR_ANCHOR_FULL: return "full";
    case BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_BOUND: return "voltage_bound";
    case BATTERY_ESTIMATOR_ANCHOR_CHARGING_BOUND: return "charging_bound";
    case BATTERY_ESTIMATOR_ANCHOR_STORED: return "stored";
    case BATTERY_ESTIMATOR_ANCHOR_FIRST_START: return "first_start";
    case BATTERY_ESTIMATOR_ANCHOR_CHARGING_CEILING: return "charging_ceiling";
    case BATTERY_ESTIMATOR_ANCHOR_EMPTY: return "empty";
    case BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_FLOOR: return "voltage_floor";
    case BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_CEILING: return "voltage_ceiling";
    case BATTERY_ESTIMATOR_ANCHOR_REST: return "rest";
    default: return "none";
    }
}

static battery_estimator_source_t source_for(uint8_t charge_state)
{
    switch (charge_state) {
    case BATTERY_ESTIMATOR_STC8_IDLE:
    case BATTERY_ESTIMATOR_STC8_NOT_CHARGING: return BATTERY_ESTIMATOR_SOURCE_BATTERY;
    case BATTERY_ESTIMATOR_STC8_CHARGING: return BATTERY_ESTIMATOR_SOURCE_CHARGING;
    case BATTERY_ESTIMATOR_STC8_FULL: return BATTERY_ESTIMATOR_SOURCE_FULL;
    default: return BATTERY_ESTIMATOR_SOURCE_UNKNOWN;
    }
}

// Lowest charge the loaded STC8 voltage proves (SE-FR-005).
static int64_t floor_ppb(uint32_t mv)
{
    uint32_t x = mv > FLOOR_MARGIN_MV ? mv - FLOOR_MARGIN_MV : 0;
    return (int64_t)interpolate(s_discharge_table, COUNT(s_discharge_table), x) * 1000000;
}

static int64_t table_ppb(int32_t mv)
{
    return (int64_t)interpolate(s_discharge_table, COUNT(s_discharge_table),
                                mv > 0 ? (uint32_t)mv : 0) * 1000000;
}

int64_t battery_estimator_ceiling_ppb(uint32_t voltage_mv, uint32_t model_mw)
{
    uint32_t extra_ma = model_mw > T4_MODEL_MW && voltage_mv > 0
                            ? (model_mw - T4_MODEL_MW) * 1000 / voltage_mv : 0;
    return table_ppb((int32_t)(voltage_mv + CEILING_MARGIN_MV +
                               extra_ma * CEILING_MOHM / 1000));
}

void battery_estimator_rest_band(uint32_t voltage_mv, int64_t *low_ppb, int64_t *high_ppb)
{
    int32_t center = (int32_t)voltage_mv - REST_SHIFT_MV;
    *low_ppb = table_ppb(center - REST_MARGIN_MV);
    *high_ppb = table_ppb(center + REST_MARGIN_MV);
}

// True while the voltage cannot disprove a stored empty battery.
static bool empty_plausible(uint32_t voltage_mv)
{
    return battery_estimator_display_for(floor_ppb(voltage_mv)) < RELEASE_DISPLAYED;
}

bool battery_estimator_stay_asleep(battery_estimator_boot_t boot, bool stored_valid,
                                   int64_t stored_ppb, bool charge_state_known,
                                   uint8_t charge_state, uint32_t voltage_mv)
{
    if (!charge_state_known || source_for(charge_state) != BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        return false;
    }
    // A normal battery power-up can be reported as a brownout while the rail
    // settles. Reset reason alone is not evidence of an empty battery.
    if (boot == BATTERY_ESTIMATOR_BOOT_BROWNOUT && voltage_mv <= EMPTY_MV) return true;
    // A stored 0% can be false (an interrupted charge, a brownout start):
    // it holds only while the voltage cannot disprove it.
    return stored_valid && battery_estimator_display_for(stored_ppb) == 0 &&
           empty_plausible(voltage_mv);
}

bool battery_estimator_stay_asleep_reason(battery_estimator_boot_t boot,
                                          battery_estimator_sleep_reason_t reason,
                                          bool charge_state_known, uint8_t charge_state,
                                          uint32_t voltage_mv)
{
    (void)boot;  // the stored reason applies to every start, from RTC or NVS
    if (!charge_state_known || source_for(charge_state) != BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        return false;
    }
    if (reason == BATTERY_ESTIMATOR_SLEEP_EMPTY) return empty_plausible(voltage_mv);
    return reason == BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE && voltage_mv <= EMPTY_MV;
}

static int64_t clamp_ppb(int64_t ppb)
{
    if (ppb < 0) return 0;
    if (ppb > BATTERY_ESTIMATOR_FULL_PPB) return BATTERY_ESTIMATOR_FULL_PPB;
    return ppb;
}

void battery_estimator_init(battery_estimator_t *e)
{
    *e = (battery_estimator_t){
        .displayed = BATTERY_ESTIMATOR_DISPLAY_UNKNOWN,
        .bound_percent = NO_BOUND,
    };
}

void battery_estimator_restore(battery_estimator_t *e, int64_t estimate_ppb)
{
    battery_estimator_init(e);
    e->estimate_ppb = clamp_ppb(estimate_ppb);
    e->estimate_valid = true;
    e->displayed = battery_estimator_display_for(e->estimate_ppb);
    e->anchor = BATTERY_ESTIMATOR_ANCHOR_STORED;
}

bool battery_estimator_restore_persisted(battery_estimator_t *e,
                                         const battery_estimator_persist_t *stored)
{
    if (stored == NULL ||
        (stored->version != 1u && stored->version != BATTERY_ESTIMATOR_PERSIST_VERSION) ||
        stored->displayed > 100 || stored->anchor > BATTERY_ESTIMATOR_ANCHOR_REST ||
        stored->sleep_reason > BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE) {
        return false;
    }
    battery_estimator_restore(e, stored->estimate_ppb);
    uint8_t derived = battery_estimator_display_for(e->estimate_ppb);
    if (stored->displayed + 1 < derived || stored->displayed > derived + 1) return false;
    e->displayed = stored->displayed;
    e->anchor = (battery_estimator_anchor_t)stored->anchor;
    e->sleep_reason = (battery_estimator_sleep_reason_t)stored->sleep_reason;
    // Startup revalidates an unsafe-voltage latch before display init. If it
    // elects to start, do not immediately reassert the old runtime request.
    e->safety_state = BATTERY_ESTIMATOR_SAFETY_NONE;
    e->empty = stored->sleep_reason == BATTERY_ESTIMATOR_SLEEP_EMPTY;
    e->low_start = stored->low_start;
    e->cv = stored->cv;
    e->early_cv = stored->early_cv;
    e->full_seen = stored->full_seen;
    e->charge_profile_valid = stored->charge_profile_valid;
    return true;
}

void battery_estimator_release_empty(battery_estimator_t *e, uint32_t voltage_mv)
{
    if (!e->estimate_valid || empty_plausible(voltage_mv)) return;
    e->empty = false;
    e->sleep_request_pending = false;
    if (e->sleep_reason == BATTERY_ESTIMATOR_SLEEP_EMPTY) {
        e->sleep_reason = BATTERY_ESTIMATOR_SLEEP_NONE;
    }
    int64_t floor = floor_ppb(voltage_mv);
    if (e->estimate_ppb < floor) {
        e->estimate_ppb = floor;
        e->anchor = BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_FLOOR;
    }
    // The display was off, so it starts at the corrected value; later
    // corrections while it is on move one point per minute.
    e->displayed = battery_estimator_display_for(e->estimate_ppb);
}

void battery_estimator_reconcile_start(battery_estimator_t *e,
                                       const battery_estimator_start_t *start,
                                       battery_estimator_start_result_t *result)
{
    battery_estimator_start_result_t r = { .before_ppb = e->estimate_ppb };
    if (e->estimate_valid && start != NULL && start->on_battery) {
        // With USB at start the time off may have been charging: nothing is
        // subtracted, and Full or the next rested start corrects it.
        if (start->elapsed_s > 0) {
            int64_t s = start->elapsed_s > MAX_DRAIN_S ? MAX_DRAIN_S : start->elapsed_s;
            int64_t mw = start->asleep ? SLEEP_MW : OFF_MW;
            // ppb = mW * s * 1e9 / (mWh * 3600) = mW * s * 1e7 / (mWh * 36)
            r.drain_ppb = mw * s * 10000000 / ((int64_t)USABLE_ENERGY_MWH * 36);
            // The drain never takes the estimate below what the voltage proves.
            int64_t bottom = 0;
            if (start->voltage_mv != 0) {
                int64_t proven = floor_ppb(start->voltage_mv);
                bottom = proven < e->estimate_ppb ? proven : e->estimate_ppb;
            }
            int64_t drained = e->estimate_ppb - r.drain_ppb;
            e->estimate_ppb = drained > bottom ? drained : bottom;
        }
        if (start->voltage_mv != 0 && start->rest_s >= REST_MIN_S) {
            battery_estimator_rest_band(start->voltage_mv, &r.rest_low_ppb, &r.rest_high_ppb);
            r.rest = BATTERY_ESTIMATOR_REST_AGREED;
            if (e->estimate_ppb < r.rest_low_ppb) {
                e->estimate_ppb = r.rest_low_ppb;
                r.rest = BATTERY_ESTIMATOR_REST_RAISED;
            } else if (e->estimate_ppb > r.rest_high_ppb) {
                e->estimate_ppb = r.rest_high_ppb;
                r.rest = BATTERY_ESTIMATOR_REST_LOWERED;
            }
            if (r.rest != BATTERY_ESTIMATOR_REST_AGREED) {
                e->anchor = BATTERY_ESTIMATOR_ANCHOR_REST;
            }
        }
        e->estimate_ppb = clamp_ppb(e->estimate_ppb);
        if (e->estimate_ppb != r.before_ppb) {
            // The display was off, so it starts at the corrected value.
            e->displayed = battery_estimator_display_for(e->estimate_ppb);
            if (e->displayed > 0 && e->empty) {
                e->empty = false;
                e->sleep_request_pending = false;
                if (e->sleep_reason == BATTERY_ESTIMATOR_SLEEP_EMPTY) {
                    e->sleep_reason = BATTERY_ESTIMATOR_SLEEP_NONE;
                }
            }
        }
    }
    r.after_ppb = e->estimate_ppb;
    if (result != NULL) *result = r;
}

void battery_estimator_export(const battery_estimator_t *e,
                              battery_estimator_persist_t *stored)
{
    *stored = (battery_estimator_persist_t){
        .version = BATTERY_ESTIMATOR_PERSIST_VERSION,
        .estimate_ppb = e->estimate_ppb,
        .displayed = e->displayed,
        .anchor = (uint8_t)e->anchor,
        .sleep_reason = (uint8_t)e->sleep_reason,
        .low_start = e->low_start,
        .cv = e->cv,
        .early_cv = e->early_cv,
        .full_seen = e->full_seen,
        .charge_profile_valid = e->charge_profile_valid,
    };
    // The caller adds the save time and the sleep flag.
}

// True once `active` has held for hold_ms; resets when it stops.
static bool held(bool active, uint32_t now, uint32_t *since, bool *timing, uint32_t hold_ms)
{
    if (!active) {
        *timing = false;
        return false;
    }
    if (!*timing) {
        *timing = true;
        *since = now;
    }
    return now - *since >= hold_ms;
}

static uint8_t saturating_increment(uint8_t value)
{
    return value == UINT8_MAX ? value : (uint8_t)(value + 1);
}

// Adds a reading to the current minute. Returns true, with the median and the
// second-lowest reading, when the minute is complete. A change of power source
// starts a new minute, so a minute never mixes charging and loaded voltages.
static bool window_add(battery_estimator_t *e, uint32_t now, uint32_t mv,
                       battery_estimator_source_t source, uint32_t *median,
                       uint32_t *low)
{
    if (source == BATTERY_ESTIMATOR_SOURCE_UNKNOWN) {
        e->window_open = false;
        return false;
    }
    if (!e->window_open || e->window_source != source) {
        e->window_open = true;
        e->window_source = source;
        e->window_start_ms = now;
        e->window_count = 0;
    }
    // Readings beyond the capacity (polling faster than about 1 s) are dropped.
    if (e->window_count < BATTERY_ESTIMATOR_WINDOW_CAPACITY) {
        e->window_mv[e->window_count++] = (uint16_t)(mv > UINT16_MAX ? UINT16_MAX : mv);
    }
    if (now - e->window_start_ms < MINUTE_MS) return false;

    uint16_t sorted[BATTERY_ESTIMATOR_WINDOW_CAPACITY];
    uint8_t n = e->window_count;
    for (uint8_t i = 0; i < n; i++) {
        uint16_t v = e->window_mv[i];
        uint8_t j = i;
        while (j > 0 && sorted[j - 1] > v) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = v;
    }
    *median = n % 2 ? sorted[n / 2] : ((uint32_t)sorted[n / 2 - 1] + sorted[n / 2]) / 2;
    // The second-lowest ignores one bad reading but keeps the load peaks
    // that brown the board out (SE-FR-021).
    *low = n > 1 ? sorted[1] : sorted[0];
    e->window_start_ms = now;
    e->window_count = 0;
    return true;
}

static void first_start(battery_estimator_t *e, uint32_t now, uint32_t mv,
                        battery_estimator_source_t source)
{
    int32_t per_mille;
    if (source == BATTERY_ESTIMATOR_SOURCE_FULL) {
        per_mille = 1000;
    } else if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING) {
        per_mille = interpolate(s_charging_table, COUNT(s_charging_table), mv);
    } else {
        per_mille = interpolate(s_discharge_table, COUNT(s_discharge_table), mv);
    }
    e->estimate_ppb = (int64_t)per_mille * 1000000;
    e->estimate_valid = true;
    e->displayed = battery_estimator_display_for(e->estimate_ppb);
    e->display_change_ms = now;
    e->anchor = BATTERY_ESTIMATOR_ANCHOR_FIRST_START;
}

// Raises the estimate to the charge the loaded voltage proves.
static void apply_voltage_floor(battery_estimator_t *e, uint32_t now, uint32_t mv)
{
    uint32_t lower = e->floor_prev_mv != 0 && e->floor_prev_mv < mv ? e->floor_prev_mv : mv;
    bool first = e->floor_prev_mv == 0;
    e->floor_prev_mv = mv;
    if (first) return;
    if (e->post_charge && now - e->battery_since_ms < FLOOR_HOLDOFF_MS) return;
    int64_t floor = floor_ppb(lower);
    if (e->estimate_ppb < floor) {
        e->estimate_ppb = floor;
        e->anchor = BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_FLOOR;
    }
}

// Lowers the estimate to the most charge the loaded voltage allows at the
// modelled load (SE-FR-005, 2026-12-01). Uses the higher of two minute
// medians; the margin grows with the load, so heavy use is not mistaken for
// a low battery (finding F3).
static void apply_voltage_ceiling(battery_estimator_t *e, uint32_t mv, uint32_t model_mw)
{
    uint32_t higher = e->ceiling_prev_mv > mv ? e->ceiling_prev_mv : mv;
    bool first = e->ceiling_prev_mv == 0;
    e->ceiling_prev_mv = mv;
    if (first) return;
    int64_t ceiling = battery_estimator_ceiling_ppb(higher, model_mw);
    if (e->estimate_ppb > ceiling) {
        e->estimate_ppb = ceiling;
        e->anchor = BATTERY_ESTIMATOR_ANCHOR_VOLTAGE_CEILING;
    }
}

static void discharge(battery_estimator_t *e, const battery_estimator_input_t *in, uint32_t dt)
{
    e->model_mw = battery_estimator_power_mw(in->brightness_percent, in->wifi_on);
    // ppb = mW * ms * 1e9 / (mWh * 3.6e6 ms/h) = mW * ms * 1000 / (mWh * 3.6)
    e->estimate_ppb -= (int64_t)e->model_mw * dt * 10000 / ((int64_t)USABLE_ENERGY_MWH * 36);
}

static void charge(battery_estimator_t *e, uint32_t dt)
{
    if (e->cv) {
        uint32_t per_mille = (uint32_t)(e->estimate_ppb / 1000000);
        e->model_ma = (uint32_t)interpolate(s_taper_table, COUNT(s_taper_table), per_mille);
        if (e->early_cv) {
            e->model_ma = e->model_ma * EARLY_CV_TAPER_PERCENT / 100;
        }
    } else {
        e->model_ma = CC_CHARGE_MA;
    }
    // ppb = mA * ms * 1e9 / (mAh * 3.6e6) = mA * ms * 10000 / (mAh * 36)
    e->estimate_ppb += (int64_t)e->model_ma * dt * 10000 / ((int64_t)CHARGE_CAPACITY_MAH * 36);
    int64_t cap = battery_estimator_estimate_for(CHARGE_MAX_DISPLAYED + 1) - 1;
    if (e->estimate_ppb > cap) e->estimate_ppb = cap;
    // A stored estimate can round to 100%; while Charging it shows at most 99%
    // until Full is reported (SE-FR-007, SE-FR-012). After a Full in this run
    // a charger restart keeps 100%: the display never falls while Charging.
    if (!e->full_seen && e->displayed != BATTERY_ESTIMATOR_DISPLAY_UNKNOWN &&
        e->displayed > CHARGE_MAX_DISPLAYED) {
        e->displayed = CHARGE_MAX_DISPLAYED;
    }
}

// Charging interval (SE-FR-007), in the constant-current part only. Voltage is
// deliberately one-sided: it can cap an implausibly high time-propagated
// estimate, but it cannot push SOC upward. The T8 charge run showed that the
// same STC8 voltage can differ by more than ten charge points between normal
// charges, so a voltage-derived floor creates false charge.
static void charging_interval(battery_estimator_t *e, uint32_t mv)
{
    uint32_t mv_at_cc = mv + (uint32_t)(T5_CC_MA - CHARGE_MIN_MA) * PATH_MOHM / 1000;
    if (mv_at_cc > s_charging_table[COUNT(s_charging_table) - 1].mv) return;  // beyond T5
    int64_t ceiling = (int64_t)interpolate(s_charging_table, COUNT(s_charging_table),
                                           mv_at_cc) * 1000000;
    if (e->estimate_ppb > ceiling) {
        e->estimate_ppb = ceiling;
        e->anchor = BATTERY_ESTIMATOR_ANCHOR_CHARGING_CEILING;
    }
}

// Sleep at empty (SE-FR-016): the estimate becomes 0% and stays there.
static void set_empty(battery_estimator_t *e, uint32_t now)
{
    if (e->empty) return;
    e->empty = true;
    if (e->estimate_ppb > SLEEP_POINT_PPB) e->estimate_ppb = SLEEP_POINT_PPB;
    if (e->displayed != 0) {
        e->displayed = 0;
        e->display_change_ms = now;
    }
    e->anchor = BATTERY_ESTIMATOR_ANCHOR_EMPTY;
    e->sleep_reason = BATTERY_ESTIMATOR_SLEEP_EMPTY;
}

// Voltage decisions, once per minute on the minute's median (SE-FR-018) and,
// for the empty bound, on its second-lowest reading (SE-FR-021).
static void minute(battery_estimator_t *e, uint32_t now, uint32_t mv, uint32_t low_mv,
                   battery_estimator_source_t source)
{
    e->median_mv = mv;
    e->minute_low_mv = low_mv;
    if (!e->estimate_valid) {
        first_start(e, now, mv, source);
        return;
    }
    if (source == BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        e->bound_percent = NO_BOUND;
        for (unsigned i = 0; i < COUNT(s_battery_bounds); i++) {
            e->below_minutes[i] =
                mv <= s_battery_bounds[i].mv ? saturating_increment(e->below_minutes[i]) : 0;
            if (e->below_minutes[i] >= LOW_VOLTAGE_MINUTES) {
                e->bound_percent = (uint8_t)s_battery_bounds[i].value;
            }
        }
        // Brownout guard (SE-FR-021): load peaks brown the board out while the
        // median still reads above the bound (battery-2026-12-01-a: median
        // 3535 mV, peaks 3511 mV, at 100% brightness).
        e->guard_minutes = low_mv <= EMPTY_MV ? saturating_increment(e->guard_minutes) : 0;
        apply_voltage_floor(e, now, mv);
        apply_voltage_ceiling(e, mv, battery_estimator_power_mw(e->last_brightness,
                                                                 e->last_wifi_on));
        bool high_conflict = e->displayed > CRITICAL_DISPLAYED &&
                             e->guard_minutes >= EMPTY_MINUTES;
        if (high_conflict && e->safety_state == BATTERY_ESTIMATOR_SAFETY_NONE) {
            e->safety_state = BATTERY_ESTIMATOR_SAFETY_RECHECK;
        }
        if (e->safety_state == BATTERY_ESTIMATOR_SAFETY_RECHECK && e->last_load_reduced) {
            if (mv >= SAFETY_RECOVER_MV) {
                e->safety_state = BATTERY_ESTIMATOR_SAFETY_NONE;
                for (unsigned i = 0; i < COUNT(s_battery_bounds); i++) e->below_minutes[i] = 0;
                e->guard_minutes = 0;
                e->bound_percent = NO_BOUND;
            } else if (mv <= EMPTY_MV) {
                e->safety_state = BATTERY_ESTIMATOR_SAFETY_SLEEP;
                e->sleep_reason = BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE;
            }
        }
        // Low voltage is an empty anchor only when it agrees with an already
        // critical estimate. A high estimate takes the separate safety path.
        if (e->guard_minutes >= EMPTY_MINUTES) {
            if (e->displayed <= CRITICAL_DISPLAYED) set_empty(e, now);
        }
    } else if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING) {
        e->cv_minutes = mv >= CV_ENTRY_MV ? saturating_increment(e->cv_minutes) : 0;
        if (!e->cv && e->cv_minutes >= CV_ENTRY_MINUTES) {
            e->cv = true;
            // A restored estimate can be several points low (finding F4), so
            // a mid-charge start never selects the slow taper.
            e->early_cv = e->low_start && e->estimate_ppb < EARLY_CV_ENTRY_PPB;
        }
        if (!e->cv && mv < CV_ENTRY_MV) charging_interval(e, mv);
    }
}

// Moves the displayed percentage toward the estimate: one point per 60 s.
// On battery it follows a voltage-floor correction upward as well; while
// charging it only rises (SE-FR-003, SE-FR-007).
static void follow(battery_estimator_t *e, uint32_t now, battery_estimator_source_t source)
{
    uint8_t target = battery_estimator_display_for(e->estimate_ppb);
    if (target == e->displayed || now - e->display_change_ms < DISPLAY_STEP_MS) return;
    if (source == BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        e->displayed = target < e->displayed ? e->displayed - 1 : e->displayed + 1;
        e->display_change_ms = now;
    } else if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING && target > e->displayed) {
        e->displayed++;
        e->display_change_ms = now;
    }
}

void battery_estimator_step(battery_estimator_t *e, const battery_estimator_input_t *in)
{
    battery_estimator_source_t source = source_for(in->charge_state);
    uint32_t dt = e->have_time ? in->now_ms - e->last_ms : 0;
    e->have_time = true;
    e->last_ms = in->now_ms;
    if (source == BATTERY_ESTIMATOR_SOURCE_BATTERY && e->source != source) {
        e->battery_since_ms = in->now_ms;
    }
    if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING || source == BATTERY_ESTIMATOR_SOURCE_FULL) {
        e->post_charge = true;
    }
    if (source != BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        e->floor_prev_mv = 0;
        e->ceiling_prev_mv = 0;
    }
    e->last_brightness = in->brightness_percent;
    e->last_wifi_on = in->wifi_on;
    if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING && e->source != source &&
        !e->charge_profile_valid) {
        e->low_start = e->estimate_valid && e->estimate_ppb <= LOW_START_PPB;
        e->early_cv = false;
        e->charge_profile_valid = true;
    }
    e->source = source;
    e->model_mw = 0;
    e->model_ma = 0;
    e->sleep_request_now = false;
    if (source == BATTERY_ESTIMATOR_SOURCE_CHARGING || source == BATTERY_ESTIMATOR_SOURCE_FULL) {
        e->empty = false;  // USB connected: the device stays awake
        e->safety_state = BATTERY_ESTIMATOR_SAFETY_NONE;
        e->sleep_reason = BATTERY_ESTIMATOR_SLEEP_NONE;
        e->sleep_request_pending = false;
    }

    if (source != BATTERY_ESTIMATOR_SOURCE_CHARGING) {
        e->cv = false;
        e->cv_minutes = 0;
    }
    if (source != BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        e->bound_percent = NO_BOUND;
        for (unsigned i = 0; i < COUNT(s_battery_bounds); i++) e->below_minutes[i] = 0;
        e->guard_minutes = 0;
    }

    // Full anchors 100% at once (SE-FR-008), with or without an estimate.
    if (held(source == BATTERY_ESTIMATOR_SOURCE_FULL, in->now_ms, &e->full_since_ms,
             &e->full_timing, FULL_HOLD_MS)) {
        e->estimate_ppb = BATTERY_ESTIMATOR_FULL_PPB;
        e->estimate_valid = true;
        e->full_seen = true;
        e->charge_profile_valid = false;
        e->displayed = 100;
        e->display_change_ms = in->now_ms;
        e->anchor = BATTERY_ESTIMATOR_ANCHOR_FULL;
    } else if (e->estimate_valid && source == BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        discharge(e, in, dt);
    } else if (e->estimate_valid && source == BATTERY_ESTIMATOR_SOURCE_CHARGING) {
        charge(e, dt);
    }
    // Full not yet held, or an STC8 error: hold the estimate.

    if (e->window_open && in->load_reduced != e->last_load_reduced) {
        e->window_open = false;
    }
    e->last_load_reduced = in->load_reduced;
    uint32_t median, low;
    if (window_add(e, in->now_ms, in->stc8_mv, source, &median, &low)) {
        minute(e, in->now_ms, median, low, source);
    }

    if (!e->estimate_valid) {
        e->low = BATTERY_ESTIMATOR_LOW_NONE;
        return;
    }
    e->estimate_ppb = clamp_ppb(e->estimate_ppb);
    follow(e, in->now_ms, source);
    if (source == BATTERY_ESTIMATOR_SOURCE_BATTERY && e->displayed == 0 &&
        battery_estimator_display_for(e->estimate_ppb) == 0) {
        set_empty(e, in->now_ms);
    }

    // Low state on battery: from the display, or directly from a sustained
    // low voltage, so an estimate that is too high still warns (SE-FR-010).
    if (source == BATTERY_ESTIMATOR_SOURCE_BATTERY ||
        source == BATTERY_ESTIMATOR_SOURCE_UNKNOWN) {
        bool critical = e->displayed <= CRITICAL_DISPLAYED ||
                        (e->bound_percent != NO_BOUND &&
                         e->bound_percent <= CRITICAL_DISPLAYED);
        bool warning = e->displayed <= WARNING_DISPLAYED || e->bound_percent != NO_BOUND;
        e->low = critical ? BATTERY_ESTIMATOR_LOW_CRITICAL
                 : warning ? BATTERY_ESTIMATOR_LOW_WARNING
                           : BATTERY_ESTIMATOR_LOW_NONE;
    } else {
        e->low = BATTERY_ESTIMATOR_LOW_NONE;
    }

    // Request sleep at once, then every 10 s until it happens (SE-FR-016).
    if ((e->empty || e->safety_state == BATTERY_ESTIMATOR_SAFETY_SLEEP) &&
        source == BATTERY_ESTIMATOR_SOURCE_BATTERY) {
        if (!e->sleep_request_pending || in->now_ms - e->sleep_request_at_ms >= SLEEP_RETRY_MS) {
            e->sleep_request_now = true;
            e->sleep_request_pending = true;
            e->sleep_request_at_ms = in->now_ms;
        }
    }
}
