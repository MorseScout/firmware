#pragma once

#include "esp_err.h"
#include "morse_input.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KOCH_GAME_LESSON_COUNT 15U
#define KOCH_GAME_DEFAULT_LESSONS UINT16_C(0x0001)
#define KOCH_GAME_VALID_LESSONS UINT16_C(0x7fff)

typedef struct {
    uint16_t lesson_mask;
} koch_game_options_t;

esp_err_t koch_game_init(void);
esp_err_t koch_game_start(const koch_game_options_t *options);
void koch_game_stop(void);
void koch_game_handle_morse_event(const morse_input_event_t *event);
bool koch_game_active(void);

#ifdef __cplusplus
}
#endif

