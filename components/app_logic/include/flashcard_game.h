#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FLASHCARD_SET_LETTERS = 0,
    FLASHCARD_SET_NUMBERS,
    FLASHCARD_SET_PUNCTUATION,
    FLASHCARD_SET_Q_CODES,
    FLASHCARD_SET_ABBREVIATIONS,
} flashcard_set_t;

typedef struct {
    flashcard_set_t set;
    uint16_t selection_mask;
} flashcard_game_options_t;

esp_err_t flashcard_game_start(const flashcard_game_options_t *options);
void flashcard_game_stop(void);
void flashcard_game_play_pause(void);
void flashcard_game_replay(void);
void flashcard_game_answer(uint8_t answer_index);
bool flashcard_game_active(void);

#ifdef __cplusplus
}
#endif
