#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <time.h>

esp_err_t board_ds3231_init(void);
bool board_ds3231_present(void);
esp_err_t board_ds3231_read_utc(struct tm *utc);
esp_err_t board_ds3231_write_utc(const struct tm *utc);
esp_err_t board_ds3231_get_temperature(float *temperature_c);
