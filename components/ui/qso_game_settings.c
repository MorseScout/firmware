#include "qso_game_settings.h"
#include <stddef.h>

static uint8_t clamp(int value, unsigned low, unsigned high)
{
    if (value < (int)low) return (uint8_t)low;
    if (value > (int)high) return (uint8_t)high;
    return (uint8_t)value;
}

void qso_game_settings_defaults(qso_game_settings_t *s)
{
    if (s == NULL) return;
    s->qso_type = QSO_GAME_TYPE_POTA;
    s->role = QSO_GAME_ROLE_HUNTER;
    s->min_wpm = 18U;
    s->max_wpm = 24U;
    /* As EEZ creates swt_qrn/qrm/qsb_qso_game_setup and the Wrench sliders. */
    s->qrn = true;
    s->qrm = false;
    s->qsb = false;
    s->active_callers = 3U;
    s->qrn_level = 50U;
    s->qrm_level = 50U;
    s->qsb_level = 50U;
}

uint8_t qso_game_settings_level(int level)
{
    return clamp(level, 0U, QSO_GAME_LEVEL_MAX);
}

void qso_game_settings_set_min_wpm(qso_game_settings_t *s, int wpm)
{
    if (s == NULL) return;
    s->min_wpm = clamp(wpm, QSO_GAME_SPEED_MIN_WPM, QSO_GAME_SPEED_MAX_WPM);
    if (s->max_wpm < s->min_wpm) s->max_wpm = s->min_wpm;
}

void qso_game_settings_set_max_wpm(qso_game_settings_t *s, int wpm)
{
    if (s == NULL) return;
    s->max_wpm = clamp(wpm, QSO_GAME_SPEED_MIN_WPM, QSO_GAME_SPEED_MAX_WPM);
    if (s->min_wpm > s->max_wpm) s->min_wpm = s->max_wpm;
}

void qso_game_settings_set_active_callers(qso_game_settings_t *s, int callers)
{
    if (s == NULL) return;
    s->active_callers = clamp(callers, QSO_GAME_CALLERS_MIN, QSO_GAME_CALLERS_MAX);
}

static bool read_in_range(qso_game_settings_read_u8_fn read, void *ctx, const char *key,
                          unsigned low, unsigned high, uint8_t *out)
{
    uint8_t value = 0U;
    if (read == NULL || !read(ctx, key, &value) || value < low || value > high) return false;
    *out = value;
    return true;
}

void qso_game_settings_load(qso_game_settings_t *s, qso_game_settings_read_u8_fn read,
                            void *ctx)
{
    if (s == NULL) return;
    qso_game_settings_defaults(s);
    uint8_t value = 0U;
    if (read_in_range(read, ctx, "type", 0U, QSO_GAME_TYPE_COUNT - 1U, &value)) {
        s->qso_type = (qso_game_type_t)value;
    }
    if (read_in_range(read, ctx, "role", 0U, 1U, &value)) s->role = (qso_game_role_t)value;
    if (read_in_range(read, ctx, "min", QSO_GAME_SPEED_MIN_WPM, QSO_GAME_SPEED_MAX_WPM, &value)) {
        s->min_wpm = value;
    }
    if (read_in_range(read, ctx, "max", QSO_GAME_SPEED_MIN_WPM, QSO_GAME_SPEED_MAX_WPM, &value)) {
        s->max_wpm = value;
    }
    if (read_in_range(read, ctx, "qrn", 0U, 1U, &value)) s->qrn = value != 0U;
    if (read_in_range(read, ctx, "qrm", 0U, 1U, &value)) s->qrm = value != 0U;
    if (read_in_range(read, ctx, "qsb", 0U, 1U, &value)) s->qsb = value != 0U;
    if (read_in_range(read, ctx, "callers", QSO_GAME_CALLERS_MIN, QSO_GAME_CALLERS_MAX, &value)) {
        s->active_callers = value;
    }
    if (read_in_range(read, ctx, "qrn_lvl", 0U, QSO_GAME_LEVEL_MAX, &value)) s->qrn_level = value;
    if (read_in_range(read, ctx, "qrm_lvl", 0U, QSO_GAME_LEVEL_MAX, &value)) s->qrm_level = value;
    if (read_in_range(read, ctx, "qsb_lvl", 0U, QSO_GAME_LEVEL_MAX, &value)) s->qsb_level = value;
    if (s->max_wpm < s->min_wpm) s->max_wpm = s->min_wpm;
}

bool qso_game_settings_save(const qso_game_settings_t *s, qso_game_settings_write_u8_fn write,
                            void *ctx)
{
    if (s == NULL || write == NULL) return false;
    return write(ctx, "type", (uint8_t)s->qso_type) &&
           write(ctx, "role", (uint8_t)s->role) &&
           write(ctx, "min", s->min_wpm) &&
           write(ctx, "max", s->max_wpm) &&
           write(ctx, "qrn", s->qrn ? 1U : 0U) &&
           write(ctx, "qrm", s->qrm ? 1U : 0U) &&
           write(ctx, "qsb", s->qsb ? 1U : 0U) &&
           write(ctx, "callers", s->active_callers) &&
           write(ctx, "qrn_lvl", s->qrn_level) &&
           write(ctx, "qrm_lvl", s->qrm_level) &&
           write(ctx, "qsb_lvl", s->qsb_level);
}
