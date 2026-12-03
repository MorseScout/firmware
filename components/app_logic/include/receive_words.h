#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RECEIVE_WORDS_KEY_PADDLE = 0,
    RECEIVE_WORDS_KEY_BUG,
    RECEIVE_WORDS_KEY_STRAIGHT,
} receive_words_sender_key_t;

typedef enum {
    RECEIVE_WORDS_SKILL_EXPERT = 0,
    RECEIVE_WORDS_SKILL_AVERAGE,
    RECEIVE_WORDS_SKILL_NOVICE,
    RECEIVE_WORDS_SKILL_CHALLENGE,
} receive_words_sender_skill_t;

typedef struct {
    uint8_t list_index;
    receive_words_sender_key_t sender_key;
    receive_words_sender_skill_t sender_skill;
    uint8_t duration_minutes;
    uint8_t recognition_time_s;
    bool explain_abbreviations;
    bool say_before;
    bool say_after;
} receive_words_options_t;

typedef enum {
    RECEIVE_WORDS_NAV_RESTART = 1,
    RECEIVE_WORDS_NAV_PREVIOUS,
    RECEIVE_WORDS_NAV_NEXT,
} receive_words_navigation_t;

// Start/stop are activity-owned operations normally issued through app_router;
// the implementation owns its worker lifetime and copies options at start.
// WPM changes are serialized with playback and may be requested while active.
esp_err_t receive_words_init(void);
esp_err_t receive_words_start(const receive_words_options_t *options, bool clear_text);
void receive_words_stop(void);
void receive_words_set_paused(bool paused);
void receive_words_navigate(receive_words_navigation_t navigation);
void receive_words_set_say_before(bool enabled);
void receive_words_set_say_after(bool enabled);
bool receive_words_active(void);
uint8_t receive_words_get_wpm(void);
esp_err_t receive_words_set_wpm(uint8_t wpm);
esp_err_t receive_words_adjust_wpm(int delta);

#ifdef __cplusplus
}
#endif
