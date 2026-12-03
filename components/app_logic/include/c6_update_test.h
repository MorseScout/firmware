#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef MORSESCOUT_C6_UPDATE_TEST_CONTROLS
bool c6_update_test_force_mismatch(void);
esp_err_t c6_update_test_transfer_result(uint8_t percent);
#else
static inline bool c6_update_test_force_mismatch(void) { return false; }
static inline esp_err_t c6_update_test_transfer_result(uint8_t percent)
{ (void)percent; return ESP_OK; }
#endif
