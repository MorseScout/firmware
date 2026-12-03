#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * QSO Practice Setup and Wrench values (work/ideas/online-qso/spec.md QG-2,
 * QG-3, QG-91). The defaults of the on/off values and levels are the initial
 * states of their EEZ widgets (tests/test_qso_game_settings.py checks them).
 * Lives in the ui component, like station_profile, so the Setup screen and
 * the app_logic NVS store share one set of rules.
 *
 * Pure rules shared by the Setup screen and its NVS namespace: defaults,
 * ranges, MIN <= MAX coupling and validated load/save through injected u8
 * accessors, so the rules compile on the host.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define QSO_GAME_SETTINGS_NAMESPACE "qso_game"
#define QSO_GAME_SPEED_MIN_WPM 12U
#define QSO_GAME_SPEED_MAX_WPM 40U
#define QSO_GAME_CALLERS_MIN 1U
#define QSO_GAME_CALLERS_MAX 8U
#define QSO_GAME_LEVEL_MAX 100U

typedef enum {
    QSO_GAME_TYPE_POTA = 0,
    QSO_GAME_TYPE_COUNT,
} qso_game_type_t;

/* The Setup role, also the QSO engine's role (qso_engine_config_t). */
typedef enum {
    QSO_GAME_ROLE_HUNTER = 0,
    QSO_GAME_ROLE_ACTIVATOR = 1,
} qso_game_role_t;

typedef struct {
    qso_game_type_t qso_type;
    qso_game_role_t role;
    uint8_t min_wpm;
    uint8_t max_wpm;
    /* On/off: the Setup switches and the Wrench checkboxes (QG-2, QG-91). */
    bool qrn;
    bool qrm;
    bool qsb;
    uint8_t active_callers;
    /* QG-91: the Wrench levels, 0-100%, independent of Send Practice. */
    uint8_t qrn_level;
    uint8_t qrm_level;
    uint8_t qsb_level;
} qso_game_settings_t;

typedef bool (*qso_game_settings_read_u8_fn)(void *ctx, const char *key, uint8_t *out);
typedef bool (*qso_game_settings_write_u8_fn)(void *ctx, const char *key, uint8_t value);

void qso_game_settings_defaults(qso_game_settings_t *settings);

/* Clamp to 12-40 WPM; moving one past the other moves the other with it. */
void qso_game_settings_set_min_wpm(qso_game_settings_t *settings, int wpm);
void qso_game_settings_set_max_wpm(qso_game_settings_t *settings, int wpm);

/* Clamp to 1-8. */
void qso_game_settings_set_active_callers(qso_game_settings_t *settings, int callers);

/* Clamp to 0-100. */
uint8_t qso_game_settings_level(int level);

/* Starts from the defaults and takes every stored value that is readable and
 * in range; a stored MIN above MAX raises MAX. */
void qso_game_settings_load(qso_game_settings_t *settings,
                            qso_game_settings_read_u8_fn read, void *ctx);

/* Writes every value; false on the first failed write. */
bool qso_game_settings_save(const qso_game_settings_t *settings,
                            qso_game_settings_write_u8_fn write, void *ctx);

#ifdef __cplusplus
}
#endif
