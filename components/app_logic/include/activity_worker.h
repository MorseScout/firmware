#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*activity_worker_fn_t)(void *arg);

/**
 * Schedule one mutually exclusive activity; success means handed off, not done.
 * Task context only, with starts/stops serialized by the application action
 * task. The callback runs on APP_TASK_CORE_APP and must eventually return after
 * its activity-specific stop request. arg is borrowed, never copied or freed
 * here; keep it valid until the callback returns (wait_idle acknowledges this).
 * idle_timeout is in FreeRTOS ticks and is used separately for the idle wait
 * and mutex acquisition, so it is not a single end-to-end time budget.
 */
esp_err_t activity_worker_start(activity_worker_fn_t function, void *arg,
                                TickType_t idle_timeout);

/** Wait before replacing worker-owned startup arguments. Activity starts
 * and stops are serialized by the application action task. */
esp_err_t activity_worker_wait_idle(TickType_t timeout);

#ifdef __cplusplus
}
#endif
