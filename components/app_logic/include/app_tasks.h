#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "battery_estimator.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Copies the battery monitor's estimator state after its latest step. Returns
// false before the first step and on boards without the estimator (WaveShare).
bool app_tasks_battery_estimate_snapshot(battery_estimator_t *out);

// The start reconciliation record (SE-FR-020) as "key=value" text, for the
// power-test log. Returns false before the battery monitor has started it
// and on boards without the estimator.
bool app_tasks_battery_start_record(char *out, size_t size);

// No restart while empty (SE-FR-017). Call after the I2C bus starts and before
// display initialization. On Elecrow, on battery, after a brownout reset or a
// deep-sleep wake with a stored 0%, it enters deep sleep and does not return.
// Otherwise, and on other boards, it returns at once.
void app_tasks_battery_empty_start_check(void);

// Computer Link (#100): queue Vail's speed overlay (0 ends it) for the
// application action task, which serializes it with the speed buttons.
// Never blocks; false when the queue is full (the caller retries).
bool app_tasks_post_computer_link_speed(uint8_t wpm);

// Start the UI dispatch/action tasks as soon as the first frame is visible.
esp_err_t app_ui_tasks_start(void);

// Apply persisted settings and the initial physical potentiometer level before
// the startup melody begins.
esp_err_t app_tasks_prepare_startup_volume(void);

// Start all remaining application FreeRTOS tasks:
//   - ui_app_task    (UI event dispatch, priority 5)
//   - battery_monitor_task (ADC poll + battery event, priority 3)
//   - health_monitor_task  (heap watch + watchdog feed, priority 2)
esp_err_t app_tasks_start(void);

#ifdef __cplusplus
}
#endif
