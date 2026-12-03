#pragma once

// Pure backlight rules (application-logic.md AL-FR-089I): the effective
// backlight is the user's brightness lowered by automatic limits. No ESP-IDF
// dependencies, so the host tests compile it directly.

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    // On battery, the displayed charge below which each cap applies, and
    // the cap. Battery-2026-12-01-a: at 100% the board browned out with
    // about 40% left; at 50% it ran to the end of the cell.
    BACKLIGHT_BATTERY_FIRST_BELOW = 60,
    BACKLIGHT_BATTERY_FIRST_CAP = 75,
    BACKLIGHT_BATTERY_SECOND_BELOW = 50,
    BACKLIGHT_BATTERY_SECOND_CAP = 60,
    // A cap ends when the charge reads this much above its threshold, so a
    // voltage-floor correction cannot make it flicker.
    BACKLIGHT_BATTERY_HYSTERESIS = 2,
    // Idle: no touch, no key and no running activity for this long.
    BACKLIGHT_IDLE_MS = 10 * 60 * 1000,
    BACKLIGHT_IDLE_CAP = 25,
    // After a brownout or a low-voltage recheck on battery, until USB.
    BACKLIGHT_LOW_VOLTAGE_CAP = 25,
    // A new dark theme lowers a brighter setting to this once.
    BACKLIGHT_DARK_THEME_MAX = 70,
};

typedef enum {
    BACKLIGHT_BATTERY_CAP_NONE = 0,
    BACKLIGHT_BATTERY_CAP_FIRST,   // below 60%: 75%
    BACKLIGHT_BATTERY_CAP_SECOND,  // below 50%: 60%
} backlight_battery_cap_t;

typedef struct {
    uint8_t user_percent;          // the saved brightness
    bool automatic;                // false: the user's value only (bench runs)
    backlight_battery_cap_t battery_cap;
    bool low_voltage;
    bool idle;
    bool safety_off;               // the battery safety recheck: backlight off
} backlight_rules_input_t;

// The next battery cap from the current one. Not on battery, or with no
// displayed charge yet, there is none.
backlight_battery_cap_t backlight_rules_battery_cap(backlight_battery_cap_t current,
                                                    bool on_battery, bool percent_known,
                                                    uint8_t percent);

uint8_t backlight_rules_effective(const backlight_rules_input_t *in);

// Idle when nothing plays or waits for the learner (no activity, or Send
// Practice with no keying) and neither touch nor key was used for 10 minutes.
bool backlight_rules_idle(bool activity_running, uint32_t touch_inactive_ms,
                          uint32_t key_inactive_ms);

// The brightness to save when the theme changes (UI-FR-226A).
uint8_t backlight_rules_for_theme_change(uint8_t brightness, bool was_light,
                                         bool now_light);

#ifdef __cplusplus
}
#endif
