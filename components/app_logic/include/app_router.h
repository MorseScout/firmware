#pragma once

#include "esp_err.h"
#include "receive_words.h"
#include "receive_book.h"
#include "send_game.h"
#include "koch_game.h"
#include "qso_game_settings.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    APP_MODE_IDLE = 0,
    APP_MODE_SEND_PRACTICE,
    APP_MODE_SEND_GAME,
    APP_MODE_RECEIVE,
    APP_MODE_RECEIVE_WORDS,
    APP_MODE_RECEIVE_BOOK,
    APP_MODE_FIST_CHECK,
    APP_MODE_KOCH_GAME,
    APP_MODE_QSO_GAME,
} app_mode_t;

// Owns activity lifetime: at most one activity runs, and transitions stop the
// previous activity before publishing the new mode. Use this API rather than
// invoking activity start/stop functions directly.
esp_err_t app_router_start(void);
esp_err_t app_router_set_mode(app_mode_t mode);
esp_err_t app_router_resume_send_practice(void);
esp_err_t app_router_start_send_game(const send_game_options_t *options);
esp_err_t app_router_start_koch_game(const koch_game_options_t *options);
esp_err_t app_router_start_qso_game(const qso_game_settings_t *settings);
esp_err_t app_router_start_receive_words(const receive_words_options_t *options);
esp_err_t app_router_start_receive_book(
    const char *path, const ui_receive_book_layout_t *layout);
esp_err_t app_router_start_receive_book_last(
    const ui_receive_book_layout_t *layout);
app_mode_t app_router_get_mode(void);
const char *app_router_mode_name(app_mode_t mode);

#ifdef __cplusplus
}
#endif
