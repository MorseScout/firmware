#pragma once

// The single owner of the display backlight while the application runs
// (application-logic.md AL-FR-089I). Callers report the user's brightness and
// the battery, idle and safety conditions; the policy applies the lowest
// value that backlight_rules.h allows. Start-up ramps and deep-sleep
// preparation still drive the board directly, with the policy suspended.

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Creates the lock and the idle timer. Call once, early in start-up.
void backlight_policy_init(void);

// The user's saved or previewed brightness; always writes the backlight.
esp_err_t backlight_policy_set_user(uint8_t percent);

// The displayed battery charge and whether the device runs on the battery.
// Leaving the battery also ends the low-voltage limit.
void backlight_policy_set_battery(bool on_battery, bool percent_known, uint8_t percent);

// A brownout start or a recovered low-voltage recheck on battery.
void backlight_policy_set_low_voltage(bool low_voltage);

// The battery safety recheck turns the backlight off while it measures.
void backlight_policy_set_safety_off(bool off);

// Bench runs keep the requested brightness: no battery, idle or low-voltage
// limits while false.
void backlight_policy_set_automatic(bool automatic);

// A key or paddle event: wakes an idle-dimmed display at once.
void backlight_policy_note_key(void);

// Deep-sleep preparation owns the backlight while suspended.
void backlight_policy_suspend(bool suspended);

// The value the backlight shows now (the estimator's load model uses it).
uint8_t backlight_policy_effective(void);

// The start-up ramp target for a requested level, with the limits known
// before the settings load.
uint8_t backlight_policy_startup_percent(uint8_t requested);

#ifdef __cplusplus
}
#endif
