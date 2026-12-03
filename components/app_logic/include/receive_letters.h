#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t receive_letters_init(void);
esp_err_t receive_letters_start(bool clear_text);
void receive_letters_stop(void);
void receive_letters_set_paused(bool paused);
void receive_letters_previous_group(void);
bool receive_letters_active(void);
uint8_t receive_letters_get_wpm(void);
esp_err_t receive_letters_set_wpm(uint8_t wpm);
esp_err_t receive_letters_adjust_wpm(int delta);

#ifdef __cplusplus
}
#endif
