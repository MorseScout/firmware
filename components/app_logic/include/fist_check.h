#pragma once

#include "esp_err.h"
#include "morse_input.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t fist_check_init(void);
esp_err_t fist_check_start(void);
void fist_check_stop(void);
esp_err_t fist_check_set_target(char target);
esp_err_t fist_check_set_wpm(uint8_t wpm);
esp_err_t fist_check_play_target(void);
esp_err_t fist_check_play_received(void);
void fist_check_handle_morse_event(const morse_input_event_t *event);

#ifdef __cplusplus
}
#endif
