#include "computer_link.h"
#include "send_practice.h"
#include "morse_audio.h"
#include "app_settings.h"
#include "esp_check.h"
#include "esp_log.h"
#include "ui_events.h"
#include "ui_palette.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>

static const char *TAG = "send_practice";

static SemaphoreHandle_t s_lock = NULL;
static send_practice_snapshot_t s_state = {0};

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        src = "";
    }

    size_t len = strnlen(src, dst_size - 1U);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool lock_state(TickType_t timeout)
{
    return s_lock != NULL && xSemaphoreTake(s_lock, timeout) == pdTRUE;
}

static void unlock_state(void)
{
    xSemaphoreGive(s_lock);
}

static void post_send_clear(void)
{
    ui_event_t event = {
        .type = UI_EVENT_SEND_TEXT_CLEAR,
    };
    (void)ui_event_post(&event);
}

static void post_send_text(const char *text)
{
    ui_event_t event = {
        .type = UI_EVENT_SEND_TEXT_APPEND,
    };

    copy_text(event.data.send_text.text,
              sizeof(event.data.send_text.text),
              text);
    (void)ui_event_post(&event);
}

static void post_send_status(void)
{
    ui_event_t event = {
        .type = UI_EVENT_SEND_STATUS,
    };

    if (lock_state(pdMS_TO_TICKS(20))) {
        app_settings_t settings;
        app_settings_get(&settings);
        event.data.send_status.running = s_state.active;
        event.data.send_status.wpm = settings.speed.char_wpm;
        event.data.send_status.advanced_controls_enabled =
            settings.advanced.advanced_controls;
        unlock_state();
    } else {
        event.data.send_status.running = false;
        event.data.send_status.wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
        event.data.send_status.advanced_controls_enabled = false;
    }

    (void)ui_event_post(&event);
}

esp_err_t send_practice_init(void)
{
    if (s_lock != NULL) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        ESP_LOGE(TAG, "failed to create state mutex");
        return ESP_ERR_NO_MEM;
    }

    send_practice_clear();
    return ESP_OK;
}

void send_practice_clear(void)
{
    if (!lock_state(pdMS_TO_TICKS(100))) {
        return;
    }

    bool active = s_state.active;
    memset(&s_state, 0, sizeof(s_state));
    s_state.active = active;
    s_state.text[0] = '\0';

    unlock_state();
    post_send_clear();
}

esp_err_t send_practice_start(bool clear_text)
{
    /* Interference/fading effects are explicit per-session opt-ins. */
    morse_audio_set_qsb(false, 50U);
    morse_audio_set_qrn(false, 50U);
    morse_audio_stop_qrm_session();
    esp_err_t qrm_ret = morse_audio_prepare_qrm_session();
    if (qrm_ret != ESP_OK) {
        ESP_LOGW(TAG, "QRM session preparation failed: %s",
                 esp_err_to_name(qrm_ret));
    }

    if (s_lock == NULL) {
        ESP_RETURN_ON_ERROR(send_practice_init(), TAG, "init failed");
    }

    if (!lock_state(pdMS_TO_TICKS(100))) {
        return ESP_ERR_TIMEOUT;
    }

    if (clear_text) {
        memset(&s_state, 0, sizeof(s_state));
        s_state.text[0] = '\0';
    }
    s_state.active = true;

    unlock_state();
    if (clear_text) {
        post_send_clear();
    }
    post_send_status();
    ESP_LOGI(TAG, "Send Practice active%s", clear_text ? " (cleared)" : "");
    return ESP_OK;
}

void send_practice_stop(void)
{
    /* Computer Link is scoped to Send Practice (D64): every exit, including
     * sleep, switches Keyboard and MIDI off. */
    computer_link_stop();

    /* Stop effects before the mode/router tears down or aborts shared audio. */
    morse_audio_set_qsb(false, 50U);
    morse_audio_set_qrn(false, 50U);
    morse_audio_stop_qrm_session();

    if (!lock_state(pdMS_TO_TICKS(100))) {
        return;
    }

    s_state.active = false;
    unlock_state();
    post_send_status();
    ESP_LOGI(TAG, "Send Practice stopped");
}

bool send_practice_active(void)
{
    bool active = false;
    if (lock_state(pdMS_TO_TICKS(20))) {
        active = s_state.active;
        unlock_state();
    }
    return active;
}

esp_err_t send_practice_get_snapshot(send_practice_snapshot_t *out_snapshot)
{
    if (out_snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_state(pdMS_TO_TICKS(100))) {
        return ESP_ERR_TIMEOUT;
    }

    *out_snapshot = s_state;
    unlock_state();
    return ESP_OK;
}

static void append_token_locked(const char *text, uint32_t event_ms)
{
    if (text == NULL || text[0] == '\0') {
        return;
    }

    size_t token_len = strnlen(text, SEND_PRACTICE_TEXT_CAPACITY);
    size_t available = (s_state.text_len < (SEND_PRACTICE_TEXT_CAPACITY - 1U)) ?
                       (SEND_PRACTICE_TEXT_CAPACITY - 1U - s_state.text_len) : 0U;

    if (token_len > available) {
        s_state.overflow_count++;
        return;
    }

    memcpy(&s_state.text[s_state.text_len], text, token_len);
    s_state.text_len += token_len;
    s_state.text[s_state.text_len] = '\0';
    s_state.last_event_ms = event_ms;
}

void send_practice_handle_morse_event(const morse_input_event_t *event)
{
    if (event == NULL) {
        return;
    }
    if (!lock_state(0)) {
        return;
    }

    if (!s_state.active) {
        unlock_state();
        return;
    }

    switch (event->type) {
    case MORSE_INPUT_EVENT_CHARACTER:
        append_token_locked(event->text, event->end_ms);
        post_send_text(event->text);
        s_state.character_count++;
        break;

    case MORSE_INPUT_EVENT_WORD_SPACE:
        append_token_locked(" ", event->end_ms);
        post_send_text(" ");
        s_state.word_space_count++;
        break;

    case MORSE_INPUT_EVENT_KEY_DOWN:
    case MORSE_INPUT_EVENT_KEY_UP:
        break;

    case MORSE_INPUT_EVENT_UNRECOGNIZED:
        append_token_locked("?", event->end_ms);
        {
            // Red marks a decode failure, so that a decoded literal "?" stays
            // distinguishable (UI-FR-054).
            char unknown[UI_PALETTE_MARKUP_SIZE + 2];
            ui_palette_markup(COLOR_ID_RED, unknown);
            strlcat(unknown, "?#", sizeof(unknown));
            post_send_text(unknown);
        }
        s_state.unrecognized_count++;
        break;

    default:
        break;
    }

    char snapshot_tail[17];
    size_t tail_len = s_state.text_len < (sizeof(snapshot_tail) - 1U) ?
                      s_state.text_len : (sizeof(snapshot_tail) - 1U);
    const char *tail_src = &s_state.text[s_state.text_len - tail_len];
    size_t text_len = s_state.text_len;
    copy_text(snapshot_tail, sizeof(snapshot_tail), tail_src);

    unlock_state();

    ESP_LOGD(TAG, "practice text +'%s' len=%u tail='%s'",
             event->text, (unsigned)text_len, snapshot_tail);
}
