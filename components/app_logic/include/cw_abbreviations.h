#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t cw_abbreviations_init(void);
esp_err_t cw_abbreviations_format_speech(const char *input, bool explain,
                                         char *output, size_t capacity);

#ifdef __cplusplus
}
#endif
