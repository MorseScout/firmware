#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t encoder_input_start(void);
void encoder_input_set_monitor_only(bool monitor_only);

#ifdef __cplusplus
}
#endif
