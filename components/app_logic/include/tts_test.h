#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TTS_TEST_TEXT_MAX 2200U

esp_err_t tts_test_start(void);
void tts_test_stop(void);

#ifdef __cplusplus
}
#endif
