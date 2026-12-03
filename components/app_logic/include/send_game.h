#pragma once

#include "esp_err.h"
#include "morse_input.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SEND_GAME_COPY_ONE = 0,
    SEND_GAME_COPY_TWO,
    SEND_GAME_COPY_WORD,
    SEND_GAME_COPY_CALL,
    SEND_GAME_COPY_ABBREVIATION,
    SEND_GAME_COPY_Q_CODE,
} send_game_mode_t;

typedef struct {
    send_game_mode_t mode;
    bool include_us;
    bool include_canada;
    bool include_international;
    uint8_t us_weight;
    uint8_t canada_weight;
    uint8_t international_weight;
    bool show_info;
} send_game_options_t;

// The router owns the game lifecycle and copies options at start. Morse events
// are delivered by the input task; this handler must not perform blocking UI or
// storage work on that path.
esp_err_t send_game_init(void);
esp_err_t send_game_start(const send_game_options_t *options);
void send_game_stop(void);
void send_game_handle_morse_event(const morse_input_event_t *event);
bool send_game_active(void);

#ifdef __cplusplus
}
#endif
