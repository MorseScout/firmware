#pragma once

#include "battery_estimator.h"
#include "board_support.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if MORSESCOUT_BATTERY_DIAGNOSTIC
esp_err_t battery_diagnostic_start(void);
void battery_diagnostic_record_battery(const board_battery_state_t *battery,
                                       const battery_estimator_t *estimator,
                                       uint8_t brightness, bool load_reduced,
                                       bool sleep_suppressed);
void battery_diagnostic_record_event(const char *event, const char *detail);
#else
static inline esp_err_t battery_diagnostic_start(void) { return ESP_OK; }
static inline void battery_diagnostic_record_battery(
    const board_battery_state_t *battery, const battery_estimator_t *estimator,
    uint8_t brightness, bool load_reduced, bool sleep_suppressed)
{
    (void)battery;
    (void)estimator;
    (void)brightness;
    (void)load_reduced;
    (void)sleep_suppressed;
}
static inline void battery_diagnostic_record_event(const char *event,
                                                    const char *detail)
{
    (void)event;
    (void)detail;
}
#endif

#ifdef __cplusplus
}
#endif
