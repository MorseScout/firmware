#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Development-only audio mixer load test (#87). Plays an overlapping 4-voice
 * pattern with QRN, QRM, semi break-in and keyed sidetone for 10 minutes and
 * logs the renderer's per-2 ms-block render time and the playback underruns
 * under the "mixer_load" tag. Returns ESP_ERR_NOT_SUPPORTED unless built with
 * CONFIG_APP_DEVELOPMENT_SELF_TESTS; the caller checks the runtime gates.
 */
esp_err_t mixer_load_test_start(void);

#ifdef __cplusplus
}
#endif
