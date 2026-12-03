#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Keep ESP-IDF's retained RTC wall clock when valid, or seed it from the
// firmware build timestamp when backup time is unavailable or older.
// Call once, early in app_main, before any LVGL or UI init.
void board_rtc_init(void);

// True only after time was set by a trusted source (manual setting, future
// NTP) and that validity marker survived with the retained RTC domain.
bool board_rtc_time_is_valid(void);

// Mark the current system time as trusted after an external source such as NTP
// has successfully called settimeofday().
void board_rtc_mark_time_valid(void);

// Optional external RTC capability. Unsupported boards report false and
// ESP_ERR_NOT_SUPPORTED without probing an absent device.
bool board_rtc_external_present(void);
esp_err_t board_rtc_get_temperature(float *temperature_c);

// Read or update the retained wall clock in local 24-hour time.
// Setting time preserves the current local calendar date and resets seconds to zero.
esp_err_t board_rtc_get_local_time(uint8_t *hour, uint8_t *minute);
esp_err_t board_rtc_set_local_time(uint8_t hour, uint8_t minute);

#ifdef __cplusplus
}
#endif
