#pragma once

#include "esp_err.h"
#include "morse_input.h"
#include "qso_game_settings.h"
#include <stdbool.h>

/*
 * QSO Practice activity (work/ideas/online-qso/spec.md): the firmware owner of
 * one qso_engine session. It feeds the engine with decoded learner input and
 * time, plays simulated stations through the morse_audio voices, enables
 * QRN/QRM, semi break-in and the game's prosign override, drives the memory
 * keyer and posts the Game screen view and new log rows to the UI.
 * Start and stop go through app_router.
 */

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t qso_game_start(const qso_game_settings_t *settings);
void qso_game_stop(void);
void qso_game_handle_morse_event(const morse_input_event_t *event);

/* The memory keyer button (QG-20..QG-22). */
void qso_game_memory_press(void);

/* QG-90..QG-93: the title-bar Pause and the Wrench panel during a session.
 * Paused or with the panel open the session is frozen (its stations, timers
 * and input stop; the log keeps the wall clock). QRN and QRM stop while
 * paused or muted but keep playing at their live levels while the panel is
 * open. Active Callers applies when the panel closes. */
typedef struct {
    bool paused;                  /* the Pause control shows Play */
    bool settings_open;           /* the Wrench panel is open */
    bool muted;                   /* btn_mute_qso_game: QRN, QRM and QSB off */
    qso_game_settings_t settings; /* on/off, levels and Active Callers */
} qso_game_live_t;

void qso_game_set_live(const qso_game_live_t *live);

/* Setup values in NVS namespace QSO_GAME_SETTINGS_NAMESPACE (QG-3). Call from
 * a worker task, never from an LVGL callback. */
void qso_game_settings_load_nvs(qso_game_settings_t *out);
esp_err_t qso_game_settings_save_nvs(const qso_game_settings_t *settings);

#ifdef __cplusplus
}
#endif
