#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the one-shot melody/animation coordinator task. */
esp_err_t app_startup_start(bool enabled);

#ifdef __cplusplus
}
#endif
