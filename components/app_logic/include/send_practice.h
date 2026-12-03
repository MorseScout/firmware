#pragma once

#include "esp_err.h"
#include "morse_input.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEND_PRACTICE_TEXT_CAPACITY 1024

typedef struct {
    bool active;
    size_t text_len;
    char text[SEND_PRACTICE_TEXT_CAPACITY];
    uint32_t character_count;
    uint32_t word_space_count;
    uint32_t unrecognized_count;
    uint32_t overflow_count;
    uint32_t last_event_ms;
} send_practice_snapshot_t;

esp_err_t send_practice_init(void);
esp_err_t send_practice_start(bool clear_text);
void send_practice_stop(void);
void send_practice_clear(void);
bool send_practice_active(void);
esp_err_t send_practice_get_snapshot(send_practice_snapshot_t *out_snapshot);
void send_practice_handle_morse_event(const morse_input_event_t *event);

#ifdef __cplusplus
}
#endif
