#pragma once

// Opt-in battery-calibration power test harness (test builds only).
// work/ideas/elecrow-battery-soc-estimator/spec.md, increment 1.

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#if MORSESCOUT_POWER_TEST
// Starts the harness task. It does nothing unless
// /sdcard/test-bench/power-test.json is present (TF-FR-002).
esp_err_t power_test_start(void);

// Called by the sleep path once deep sleep is certain, just before it starts.
// Makes the run's buffered records durable; a battery run that sleeps at
// empty ends here with its own summary (TF-FR-010). Does nothing without a
// running test.
void power_test_before_deep_sleep(void);
#endif // MORSESCOUT_POWER_TEST

#ifdef __cplusplus
}
#endif
