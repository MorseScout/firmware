#include "qso_game.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "board_rtc.h"
#include "morse_audio.h"
#include "nvs.h"
#include "qso_engine.h"
#include "ui_events.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>
#include <time.h>

static const char *TAG = "qso_game";

enum {
    QSO_GAME_TICK_MS = 10,
    QSO_GAME_TASK_STACK = 6144,
    QSO_GAME_TASK_PRIORITY = 5,
    QSO_GAME_INTERFERENCE = 50,     /* QG-74: the level a stopped session leaves */
    /* QG-91: a QSB level of 50% keeps the engine's drawn fading depth. */
    QSO_GAME_QSB_UNITY = 50,
    /* Covers a between-rounds chime (600 ms) that the task may be playing. */
    QSO_GAME_STOP_WAIT_MS = 1000,
};

/* QG-31: decoded during the game whatever the saved Prosigns setting says. */
#define QSO_GAME_PROSIGNS (APP_PROSIGN_BK | APP_PROSIGN_KN | APP_PROSIGN_SK | APP_PROSIGN_AR)

/*
 * s_lock serializes every engine call: the game task ticks it, the router
 * task feeds learner input and the activity worker presses the memory.
 */
static SemaphoreHandle_t s_lock;
static qso_engine_t *s_engine;
static TaskHandle_t s_task;
static atomic_bool s_running = false;
static atomic_bool s_task_exited = true;
static atomic_bool s_cue_pending = false;
static ui_qso_view_t s_posted_view;
static uint32_t s_posted_log_total;
static uint32_t s_settings_generation;

/*
 * QG-90..QG-93, under s_lock: the live state of the title-bar Pause and the
 * Wrench panel. While paused or while the panel is open the session is
 * frozen: the engine runs on its own clock, which stops, so callers'
 * patience, timeouts and rounds resume where they were. The log takes the
 * wall clock (utc_minutes), so the next entry has the current time.
 */
static qso_game_live_t s_live;
static bool s_frozen;
static uint32_t s_frozen_at_ms;      /* wall time the freeze began */
static uint32_t s_frozen_total_ms;   /* wall time spent frozen this session */
static bool s_qrm_prepared;
/* Each voice's configuration as the engine drew it, before the QSB level. */
static qso_voice_t s_voice_base[QSO_ENGINE_MAX_VOICES];
static bool s_voice_base_valid[QSO_ENGINE_MAX_VOICES];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The engine's clock: wall time less the time spent frozen. */
static uint32_t engine_now_ms(void)
{
    uint32_t now = s_frozen ? s_frozen_at_ms : now_ms();
    return now - s_frozen_total_ms;
}

/* QG-91: the QSB level scales the fading the engine drew for a station. */
static uint8_t qsb_depth(uint8_t drawn)
{
    if (!s_live.settings.qsb || s_live.muted) return 0U;
    uint32_t depth = (uint32_t)drawn * s_live.settings.qsb_level / QSO_GAME_QSB_UNITY;
    return (uint8_t)(depth > 100U ? 100U : depth);
}

static void configure_voice(uint8_t voice)
{
    if (voice >= QSO_ENGINE_MAX_VOICES || !s_voice_base_valid[voice]) return;
    const qso_voice_t *base = &s_voice_base[voice];
    const morse_audio_voice_config_t config = {
        .pitch_hz = base->pitch_hz,
        .level_permille = base->level_permille,
        .qsb_depth = qsb_depth(base->qsb_depth),
        .qsb_rate = base->qsb_rate,
        .tone_style = base->tone_style,
    };
    if (morse_audio_voice_configure(voice, &config) != ESP_OK) {
        ESP_LOGW(TAG, "voice %u configure dropped", (unsigned)voice);
    }
}

/* ------------------------------------------------------------ audio sink */

static void sink_begin(void *ctx, const qso_transmission_t *tx, const qso_voice_t *voice)
{
    (void)ctx;
    if (tx->voice < QSO_ENGINE_MAX_VOICES) {
        s_voice_base[tx->voice] = *voice;
        s_voice_base_valid[tx->voice] = true;
        configure_voice(tx->voice);
    }
    ESP_LOGI(TAG, "%s (%u WPM, %u Hz): %s", tx->callsign, (unsigned)tx->wpm,
             (unsigned)voice->pitch_hz, tx->keyed != NULL ? tx->keyed : tx->text);
}

static void sink_key(void *ctx, uint8_t voice, const qso_segment_t *segments, size_t count)
{
    (void)ctx;
    morse_audio_sequence_segment_t chunk[MORSE_AUDIO_VOICE_MAX_SEGMENTS];
    while (count > 0U) {
        size_t n = count < MORSE_AUDIO_VOICE_MAX_SEGMENTS ? count : MORSE_AUDIO_VOICE_MAX_SEGMENTS;
        for (size_t i = 0; i < n; ++i) {
            chunk[i].tone = segments[i].tone;
            chunk[i].duration_ms = segments[i].duration_ms;
        }
        if (morse_audio_voice_key(voice, chunk, n) != ESP_OK) {
            ESP_LOGW(TAG, "voice %u keying dropped", (unsigned)voice);
        }
        segments += n;
        count -= n;
    }
}

static void sink_silence(void *ctx)
{
    (void)ctx;
    (void)morse_audio_voices_silence();
}

/* D33: the engine asks for the between-rounds chime under s_lock; the game
 * task plays it after releasing the lock, because playback blocks. */
static void sink_cue(void *ctx)
{
    (void)ctx;
    atomic_store(&s_cue_pending, true);
}

static bool play_pending_cue(void)
{
    if (!atomic_exchange(&s_cue_pending, false) || !atomic_load(&s_running)) return false;
    esp_err_t err = morse_audio_play_next_cue();
    if (err != ESP_OK) ESP_LOGW(TAG, "next-activator chime failed (%s)", esp_err_to_name(err));
    return true;
}

static bool utc_minutes(void *ctx, uint16_t *out)
{
    (void)ctx;
    if (!board_rtc_time_is_valid()) return false;
    time_t now = time(NULL);
    struct tm utc;
    if (gmtime_r(&now, &utc) == NULL) return false;
    *out = (uint16_t)(utc.tm_hour * 60 + utc.tm_min);
    return true;
}

/* ------------------------------------------------------------------- UI */

static void copy_text(char *dst, size_t size, const char *src)
{
    size_t len = strnlen(src, size - 1U);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void post_view_locked(void)
{
    qso_engine_view_t view;
    qso_engine_get_view(s_engine, &view);
    ui_event_t event = { .type = UI_EVENT_QSO_VIEW };
    ui_qso_view_t *out = &event.data.qso_view;
    copy_text(out->title, sizeof(out->title), view.title);
    out->stage = (ui_qso_stage_t)view.stage;
    copy_text(out->message, sizeof(out->message), view.message);
    copy_text(out->keyer, sizeof(out->keyer), view.keyer);
    copy_text(out->sending, sizeof(out->sending), view.sending);
    out->score = view.score;
    out->activation_complete = view.activation_complete;
    out->ended = view.ended;

    /* New rows first, so the score and its row arrive together. */
    uint32_t added = view.log_total - s_posted_log_total;
    if (added > view.log_count) added = view.log_count;
    for (int i = (int)added - 1; i >= 0; --i) {
        qso_log_row_t row;
        if (!qso_engine_log_row(s_engine, (size_t)i, &row)) continue;
        ui_event_t row_event = { .type = UI_EVENT_QSO_LOG_ROW };
        ui_qso_log_row_t *r = &row_event.data.qso_log_row;
        qso_engine_format_time(&row, r->time);
        copy_text(r->callsign, sizeof(r->callsign), row.callsign);
        copy_text(r->rst_sent, sizeof(r->rst_sent), row.rst_sent);
        copy_text(r->rst_received, sizeof(r->rst_received), row.rst_received);
        copy_text(r->state, sizeof(r->state), row.state);
        qso_engine_format_comment(&row, r->comment);
        if (ui_event_post(&row_event) != ESP_OK) ESP_LOGW(TAG, "log row event dropped");
    }
    s_posted_log_total = view.log_total;

    if (memcmp(out, &s_posted_view, sizeof(*out)) == 0) return;
    if (ui_event_post(&event) == ESP_OK) s_posted_view = *out;
}

/* ------------------------------------------------------------------ task */

static void refresh_learner_speed_locked(void)
{
    uint32_t generation = app_settings_generation();
    if (generation == s_settings_generation) return;
    s_settings_generation = generation;
    app_settings_t settings;
    app_settings_get(&settings);
    qso_engine_set_learner_wpm(s_engine, settings.speed.char_wpm);
    (void)morse_audio_set_break_in(true, settings.speed.char_wpm);
}

static void qso_game_task(void *arg)
{
    (void)arg;
    TickType_t last_wake = xTaskGetTickCount();
    while (atomic_load(&s_running)) {
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (atomic_load(&s_running) && !s_frozen) {
                refresh_learner_speed_locked();
                qso_engine_tick(s_engine, engine_now_ms());
                post_view_locked();
            }
            xSemaphoreGive(s_lock);
        }
        /* After the blocking chime, tick on from now instead of catching up. */
        if (play_pending_cue()) last_wake = xTaskGetTickCount();
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(QSO_GAME_TICK_MS));
    }
    atomic_store(&s_task_exited, true);
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ lifecycle */

static void stop_audio(void)
{
    (void)morse_audio_voices_silence();
    (void)morse_audio_set_break_in(false, APP_SETTINGS_SPEED_DEFAULT_WPM);
    morse_audio_set_qrn(false, QSO_GAME_INTERFERENCE);
    morse_audio_stop_qrm_session();
    s_qrm_prepared = false;
    morse_input_set_prosign_override(0U);
    morse_input_set_error_signal_hold(false);
}

/* QG-90, QG-91: QRN and QRM play at their levels when on, unless muted or
 * paused. While the Wrench panel is open only Mute silences them, so a level
 * change is heard at once; opened over a pause, the panel starts muted (the
 * UI's choice) and Mute off lets the learner listen. */
static void apply_interference(void)
{
    bool audible = (!s_live.paused || s_live.settings_open) && !s_live.muted;
    const qso_game_settings_t *s = &s_live.settings;
    morse_audio_set_qrn(audible && s->qrn, s->qrn_level);
    if (audible && s->qrm && !s_qrm_prepared) {
        esp_err_t qrm = morse_audio_prepare_qrm_session();
        if (qrm != ESP_OK) ESP_LOGW(TAG, "QRM unavailable: %s", esp_err_to_name(qrm));
        else s_qrm_prepared = true;
    }
    if (s_qrm_prepared) morse_audio_set_qrm(audible && s->qrm, s->qrm_level);
}

/* Freezing ends a memory transmission in progress and releases the key (the
 * paddle cannot reach the frozen engine), so the engine never waits for them.
 * Stations stop keying at once and resume from the start of the word they
 * were sending (QG-90). */
static void set_frozen_locked(bool frozen)
{
    if (frozen == s_frozen) return;
    if (frozen) {
        uint32_t now = engine_now_ms();
        morse_input_memory_cancel();
        qso_engine_memory_finished(s_engine, false, now);
        /* A key-up during the freeze never reaches the engine. */
        qso_engine_learner_key(s_engine, false, false, now);
        qso_engine_pause(s_engine, now);
        s_frozen_at_ms = now_ms();
        s_frozen = true;
        post_view_locked();
    } else {
        s_frozen_total_ms += now_ms() - s_frozen_at_ms;
        s_frozen = false;
    }
}

esp_err_t qso_game_start(const qso_game_settings_t *settings)
{
    if (settings == NULL) return ESP_ERR_INVALID_ARG;
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) return ESP_ERR_NO_MEM;
    }
    if (s_engine == NULL) {
        /* The session and log live in PSRAM (spec section 4). */
        s_engine = heap_caps_calloc(1, qso_engine_size(), MALLOC_CAP_SPIRAM);
        if (s_engine == NULL) return ESP_ERR_NO_MEM;
    }
    if (!atomic_load(&s_task_exited)) return ESP_ERR_INVALID_STATE;

    app_settings_t app;
    app_settings_get(&app);
    qso_engine_config_t config = {
        .role = settings->role,
        .learner_wpm = app.speed.char_wpm,
        .min_wpm = settings->min_wpm,
        .max_wpm = settings->max_wpm,
        .active_callers = settings->active_callers,
        /* Every station draws its fading; the QSB switch and level apply it
         * (QG-91), so QSB can be turned on during the session. */
        .qsb = true,
        .sidetone_hz = app.sidetone.frequency_hz,
        .seed = esp_random(),
    };
    copy_text(config.learner_call, sizeof(config.learner_call), app.station.callsign);
    copy_text(config.learner_name, sizeof(config.learner_name), app.station.name);
    if (strlen(app.station.state) == QSO_STATE_LEN - 1U) {
        copy_text(config.learner_state, sizeof(config.learner_state), app.station.state);
    }

    const qso_audio_sink_t sink = { sink_begin, sink_key, sink_silence, sink_cue, NULL };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    qso_engine_init(s_engine, &config, &sink, utc_minutes, NULL, now_ms());
    memset(&s_posted_view, 0, sizeof(s_posted_view));
    s_posted_log_total = 0U;
    atomic_store(&s_cue_pending, false);
    s_settings_generation = app_settings_generation();
    /* A new session starts running, unmuted, with the panel closed. */
    memset(&s_live, 0, sizeof(s_live));
    s_live.settings = *settings;
    s_frozen = false;
    s_frozen_total_ms = 0U;
    memset(s_voice_base_valid, 0, sizeof(s_voice_base_valid));

    /* Interference, fading of the wanted tone and break-in are per session. */
    morse_audio_set_qsb(false, QSO_GAME_INTERFERENCE);
    morse_audio_stop_qrm_session();
    s_qrm_prepared = false;
    apply_interference();
    xSemaphoreGive(s_lock);
    (void)morse_audio_set_break_in(true, app.speed.char_wpm);
    morse_input_set_prosign_override(QSO_GAME_PROSIGNS);
    morse_input_set_error_signal_hold(true);

    atomic_store(&s_running, true);
    atomic_store(&s_task_exited, false);
    if (xTaskCreatePinnedToCore(qso_game_task, "qso_game", QSO_GAME_TASK_STACK, NULL,
                                QSO_GAME_TASK_PRIORITY, &s_task, APP_TASK_CORE_PRO) != pdPASS) {
        atomic_store(&s_running, false);
        atomic_store(&s_task_exited, true);
        stop_audio();
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "QSO Practice started (%s, %u-%u WPM, %u callers)",
             config.role == QSO_GAME_ROLE_ACTIVATOR ? "Activator" : "Hunter",
             (unsigned)config.min_wpm, (unsigned)config.max_wpm,
             (unsigned)config.active_callers);
    return ESP_OK;
}

void qso_game_stop(void)
{
    if (!atomic_exchange(&s_running, false)) return;
    morse_input_memory_cancel();
    for (int waited = 0; !atomic_load(&s_task_exited) && waited < QSO_GAME_STOP_WAIT_MS;
         waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    stop_audio();
    ESP_LOGI(TAG, "QSO Practice stopped");
}

/* ----------------------------------------------------------------- input */

void qso_game_handle_morse_event(const morse_input_event_t *event)
{
    if (event == NULL || !atomic_load(&s_running) || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(20)) != pdTRUE) return;
    if (s_frozen) {
        /* QG-90: the frozen session takes no input; sidetone still plays. */
        xSemaphoreGive(s_lock);
        return;
    }
    uint32_t now = engine_now_ms();
    bool memory = event->input_index == MORSE_INPUT_MEMORY_INDEX;
    switch (event->type) {
    case MORSE_INPUT_EVENT_CHARACTER:
        qso_engine_learner_text(s_engine, event->text, memory, now);
        break;
    case MORSE_INPUT_EVENT_WORD_SPACE:
        qso_engine_learner_text(s_engine, " ", memory, now);
        break;
    case MORSE_INPUT_EVENT_UNRECOGNIZED:
        if (qso_engine_is_error_signal(event->pattern)) qso_engine_learner_erase_word(s_engine, now);
        else qso_engine_learner_text(s_engine, "*", memory, now);
        break;
    case MORSE_INPUT_EVENT_KEY_DOWN:
    case MORSE_INPUT_EVENT_KEY_UP:
        qso_engine_learner_key(s_engine, event->type == MORSE_INPUT_EVENT_KEY_DOWN, memory, now);
        break;
    case MORSE_INPUT_EVENT_MEMORY_DONE:
    case MORSE_INPUT_EVENT_MEMORY_CANCELLED:
        qso_engine_memory_finished(s_engine, event->type == MORSE_INPUT_EVENT_MEMORY_DONE, now);
        break;
    default:
        break;
    }
    post_view_locked();
    xSemaphoreGive(s_lock);
}

void qso_game_memory_press(void)
{
    if (!atomic_load(&s_running) || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) return;
    if (s_frozen) {
        xSemaphoreGive(s_lock);
        return;
    }
    uint32_t now = engine_now_ms();
    qso_memory_action_t action = qso_engine_memory_press(s_engine, now);
    if (action.kind == QSO_MEMORY_SEND) {
        esp_err_t ret = morse_input_memory_send(action.text);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "memory keyer busy (%s)", esp_err_to_name(ret));
            qso_engine_memory_finished(s_engine, false, now);
        }
    } else if (action.kind == QSO_MEMORY_CANCEL) {
        morse_input_memory_cancel();
    }
    post_view_locked();
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------- live */

void qso_game_set_live(const qso_game_live_t *live)
{
    if (live == NULL || !atomic_load(&s_running) || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return;
    if (!atomic_load(&s_running)) {
        xSemaphoreGive(s_lock);
        return;
    }
    qso_game_live_t next = *live;
    next.settings.qrn_level = qso_game_settings_level(next.settings.qrn_level);
    next.settings.qrm_level = qso_game_settings_level(next.settings.qrm_level);
    next.settings.qsb_level = qso_game_settings_level(next.settings.qsb_level);
    qso_game_settings_set_active_callers(&next.settings, next.settings.active_callers);
    /* QG-92: Active Callers applies when the panel closes. */
    if (!next.settings_open && next.settings.active_callers != s_live.settings.active_callers) {
        qso_engine_set_active_callers(s_engine, next.settings.active_callers);
    } else if (next.settings_open) {
        next.settings.active_callers = s_live.settings.active_callers;
    }
    bool qsb_changed = next.settings.qsb != s_live.settings.qsb ||
                       next.settings.qsb_level != s_live.settings.qsb_level ||
                       next.muted != s_live.muted;
    s_live = next;
    set_frozen_locked(s_live.paused || s_live.settings_open);
    apply_interference();
    if (qsb_changed) {
        for (uint8_t v = 0; v < QSO_ENGINE_MAX_VOICES; ++v) configure_voice(v);
    }
    ESP_LOGI(TAG, "live: %s%s%s QRN %s %u%% QRM %s %u%% QSB %s %u%% callers %u",
             s_live.paused ? "paused " : "", s_live.settings_open ? "settings " : "",
             s_live.muted ? "muted " : "", s_live.settings.qrn ? "on" : "off",
             (unsigned)s_live.settings.qrn_level, s_live.settings.qrm ? "on" : "off",
             (unsigned)s_live.settings.qrm_level, s_live.settings.qsb ? "on" : "off",
             (unsigned)s_live.settings.qsb_level, (unsigned)s_live.settings.active_callers);
    xSemaphoreGive(s_lock);
}

/* ------------------------------------------------------------------ NVS */

static bool nvs_read_u8(void *ctx, const char *key, uint8_t *out)
{
    return nvs_get_u8(*(nvs_handle_t *)ctx, key, out) == ESP_OK;
}

static bool nvs_write_u8(void *ctx, const char *key, uint8_t value)
{
    return nvs_set_u8(*(nvs_handle_t *)ctx, key, value) == ESP_OK;
}

void qso_game_settings_load_nvs(qso_game_settings_t *out)
{
    if (out == NULL) return;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(QSO_GAME_SETTINGS_NAMESPACE, NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        if (ret != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "cannot load QSO Practice setup (%s)", esp_err_to_name(ret));
        }
        qso_game_settings_defaults(out);
        return;
    }
    qso_game_settings_load(out, nvs_read_u8, &handle);
    nvs_close(handle);
}

esp_err_t qso_game_settings_save_nvs(const qso_game_settings_t *settings)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(QSO_GAME_SETTINGS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) return ret;
    ret = qso_game_settings_save(settings, nvs_write_u8, &handle) ? nvs_commit(handle) : ESP_FAIL;
    nvs_close(handle);
    return ret;
}
