#include "backlight_rules.h"

#include <stddef.h>

backlight_battery_cap_t backlight_rules_battery_cap(backlight_battery_cap_t current,
                                                    bool on_battery, bool percent_known,
                                                    uint8_t percent)
{
    if (!on_battery) return BACKLIGHT_BATTERY_CAP_NONE;
    if (!percent_known) return current;
    if (percent < BACKLIGHT_BATTERY_SECOND_BELOW) return BACKLIGHT_BATTERY_CAP_SECOND;
    if (percent < BACKLIGHT_BATTERY_FIRST_BELOW) {
        // Leave the lower cap only clearly above its threshold.
        if (current == BACKLIGHT_BATTERY_CAP_SECOND &&
            percent < BACKLIGHT_BATTERY_SECOND_BELOW + BACKLIGHT_BATTERY_HYSTERESIS) {
            return BACKLIGHT_BATTERY_CAP_SECOND;
        }
        return BACKLIGHT_BATTERY_CAP_FIRST;
    }
    if (current != BACKLIGHT_BATTERY_CAP_NONE &&
        percent < BACKLIGHT_BATTERY_FIRST_BELOW + BACKLIGHT_BATTERY_HYSTERESIS) {
        return BACKLIGHT_BATTERY_CAP_FIRST;
    }
    return BACKLIGHT_BATTERY_CAP_NONE;
}

static uint8_t lower(uint8_t value, uint8_t cap)
{
    return value < cap ? value : cap;
}

uint8_t backlight_rules_effective(const backlight_rules_input_t *in)
{
    if (in == NULL) return 0;
    if (in->safety_off) return 0;
    uint8_t value = in->user_percent > 100 ? 100 : in->user_percent;
    if (!in->automatic) return value;
    if (in->battery_cap == BACKLIGHT_BATTERY_CAP_FIRST) {
        value = lower(value, BACKLIGHT_BATTERY_FIRST_CAP);
    } else if (in->battery_cap == BACKLIGHT_BATTERY_CAP_SECOND) {
        value = lower(value, BACKLIGHT_BATTERY_SECOND_CAP);
    }
    if (in->low_voltage) value = lower(value, BACKLIGHT_LOW_VOLTAGE_CAP);
    if (in->idle) value = lower(value, BACKLIGHT_IDLE_CAP);
    return value;
}

bool backlight_rules_idle(bool activity_running, uint32_t touch_inactive_ms,
                          uint32_t key_inactive_ms)
{
    return !activity_running && touch_inactive_ms >= BACKLIGHT_IDLE_MS &&
           key_inactive_ms >= BACKLIGHT_IDLE_MS;
}

uint8_t backlight_rules_for_theme_change(uint8_t brightness, bool was_light,
                                         bool now_light)
{
    if (was_light && !now_light && brightness > BACKLIGHT_DARK_THEME_MAX) {
        return BACKLIGHT_DARK_THEME_MAX;
    }
    return brightness;
}
