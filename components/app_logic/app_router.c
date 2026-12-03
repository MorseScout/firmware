#include "app_router.h"
#include "app_task_config.h"
#include "app_settings.h"
#include "backlight_policy.h"
#include "fist_check.h"
#include "koch_game.h"
#include "morse_input.h"
#include "qso_game.h"
#include "receive_letters.h"
#include "receive_words.h"
#include "receive_book.h"
#include "send_game.h"
#include "send_practice.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include <stdint.h>

static const char *TAG = "app_router";

/*
 * The router task consumes decoded input; the UI action task changes modes.
 * s_mode_lock protects only the enum snapshot, not the whole stop/start
 * transaction. Keep transition callers serialized. A transition publishes
 * IDLE before stopping the old activity and publishes its target only after
 * startup succeeds; failures therefore leave no advertised running mode.
 * Consumers can already hold an old snapshot, so activity handlers must also
 * tolerate events arriving while their activity is stopping.
 */
static TaskHandle_t s_router_task = NULL;
static portMUX_TYPE s_mode_lock = portMUX_INITIALIZER_UNLOCKED;
static app_mode_t s_mode = APP_MODE_IDLE;

static void mode_set_locked(app_mode_t mode)
{
    taskENTER_CRITICAL(&s_mode_lock);
    s_mode = mode;
    taskEXIT_CRITICAL(&s_mode_lock);
}

app_mode_t app_router_get_mode(void)
{
    app_mode_t mode;

    taskENTER_CRITICAL(&s_mode_lock);
    mode = s_mode;
    taskEXIT_CRITICAL(&s_mode_lock);

    return mode;
}

const char *app_router_mode_name(app_mode_t mode)
{
    switch (mode) {
    case APP_MODE_SEND_PRACTICE:
        return "send_practice";
    case APP_MODE_SEND_GAME:
        return "send_game";
    case APP_MODE_RECEIVE:
        return "receive_letters";
    case APP_MODE_RECEIVE_WORDS:
        return "receive_words";
    case APP_MODE_RECEIVE_BOOK:
        return "receive_book";
    case APP_MODE_FIST_CHECK:
        return "fist_check";
    case APP_MODE_KOCH_GAME:
        return "koch_game";
    case APP_MODE_QSO_GAME:
        return "qso_game";
    case APP_MODE_IDLE:
    default:
        return "idle";
    }
}

esp_err_t app_router_set_mode(app_mode_t mode)
{
    if (mode < APP_MODE_IDLE || mode > APP_MODE_QSO_GAME) {
        return ESP_ERR_INVALID_ARG;
    }

    if (mode == APP_MODE_SEND_GAME || mode == APP_MODE_RECEIVE_WORDS ||
        mode == APP_MODE_RECEIVE_BOOK || mode == APP_MODE_KOCH_GAME ||
        mode == APP_MODE_QSO_GAME) {
        return ESP_ERR_INVALID_ARG;
    }

    app_mode_t old_mode = app_router_get_mode();
    if (old_mode == mode &&
        (mode != APP_MODE_RECEIVE || receive_letters_active())) {
        return ESP_OK;
    }

    // From this point the old activity is no longer a valid routing target.
    // A failed start must leave Idle, so selecting the old mode can restart it.
    mode_set_locked(APP_MODE_IDLE);

    if (old_mode == APP_MODE_SEND_PRACTICE) {
        send_practice_stop();
    } else if (old_mode == APP_MODE_SEND_GAME) {
        send_game_stop();
    } else if (old_mode == APP_MODE_RECEIVE) {
        receive_letters_stop();
    } else if (old_mode == APP_MODE_RECEIVE_WORDS) {
        receive_words_stop();
    } else if (old_mode == APP_MODE_RECEIVE_BOOK) {
        receive_book_stop();
    } else if (old_mode == APP_MODE_FIST_CHECK) {
        fist_check_stop();
    } else if (old_mode == APP_MODE_KOCH_GAME) {
        koch_game_stop();
    } else if (old_mode == APP_MODE_QSO_GAME) {
        qso_game_stop();
    }

    morse_input_set_enabled(false);
    morse_input_set_manual_only(mode == APP_MODE_FIST_CHECK);

    if (mode == APP_MODE_SEND_PRACTICE) {
        ESP_RETURN_ON_ERROR(send_practice_start(true), TAG, "send practice start failed");
        morse_input_set_answer_capture(true);
        morse_input_set_enabled(true);
    } else if (mode == APP_MODE_RECEIVE) {
        ESP_RETURN_ON_ERROR(receive_letters_start(true), TAG, "receive letters start failed");
    } else if (mode == APP_MODE_FIST_CHECK) {
        ESP_RETURN_ON_ERROR(fist_check_start(), TAG, "timing check start failed");
        morse_input_set_answer_capture(true);
        morse_input_set_enabled(true);
    }

    mode_set_locked(mode);

    ESP_LOGI(TAG, "mode changed: %s -> %s",
             app_router_mode_name(old_mode), app_router_mode_name(mode));
    return ESP_OK;
}

esp_err_t app_router_resume_send_practice(void)
{
    app_mode_t old_mode = app_router_get_mode();
    if (old_mode != APP_MODE_IDLE) return ESP_ERR_INVALID_STATE;

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(send_practice_start(false), TAG,
                        "send practice resume failed");
    morse_input_set_answer_capture(true);
    morse_input_set_enabled(true);
    mode_set_locked(APP_MODE_SEND_PRACTICE);
    ESP_LOGI(TAG, "mode changed: idle -> send_practice (retained text)");
    return ESP_OK;
}

esp_err_t app_router_start_send_game(const send_game_options_t *options)
{
    if (options == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    app_mode_t old_mode = app_router_get_mode();

    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) {
        send_practice_stop();
    } else if (old_mode == APP_MODE_SEND_GAME) {
        send_game_stop();
    } else if (old_mode == APP_MODE_RECEIVE) {
        receive_letters_stop();
    } else if (old_mode == APP_MODE_RECEIVE_WORDS) {
        receive_words_stop();
    } else if (old_mode == APP_MODE_RECEIVE_BOOK) {
        receive_book_stop();
    } else if (old_mode == APP_MODE_FIST_CHECK) {
        fist_check_stop();
    } else if (old_mode == APP_MODE_KOCH_GAME) {
        koch_game_stop();
    } else if (old_mode == APP_MODE_QSO_GAME) {
        qso_game_stop();
    }

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(send_game_start(options), TAG, "send game start failed");
    morse_input_set_answer_capture(true);
    morse_input_set_enabled(true);
    mode_set_locked(APP_MODE_SEND_GAME);

    ESP_LOGI(TAG, "mode changed: %s -> %s",
             app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_SEND_GAME));
    return ESP_OK;
}

esp_err_t app_router_start_koch_game(const koch_game_options_t *options)
{
    if (options == NULL) return ESP_ERR_INVALID_ARG;
    app_mode_t old_mode = app_router_get_mode();
    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) send_practice_stop();
    else if (old_mode == APP_MODE_SEND_GAME) send_game_stop();
    else if (old_mode == APP_MODE_RECEIVE) receive_letters_stop();
    else if (old_mode == APP_MODE_RECEIVE_WORDS) receive_words_stop();
    else if (old_mode == APP_MODE_RECEIVE_BOOK) receive_book_stop();
    else if (old_mode == APP_MODE_FIST_CHECK) fist_check_stop();
    else if (old_mode == APP_MODE_KOCH_GAME) koch_game_stop();
    else if (old_mode == APP_MODE_QSO_GAME) qso_game_stop();

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(koch_game_start(options), TAG, "Koch game start failed");
    morse_input_set_enabled(true);
    mode_set_locked(APP_MODE_KOCH_GAME);
    ESP_LOGI(TAG, "mode changed: %s -> %s", app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_KOCH_GAME));
    return ESP_OK;
}

esp_err_t app_router_start_qso_game(const qso_game_settings_t *settings)
{
    if (settings == NULL) return ESP_ERR_INVALID_ARG;
    app_mode_t old_mode = app_router_get_mode();
    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) send_practice_stop();
    else if (old_mode == APP_MODE_SEND_GAME) send_game_stop();
    else if (old_mode == APP_MODE_RECEIVE) receive_letters_stop();
    else if (old_mode == APP_MODE_RECEIVE_WORDS) receive_words_stop();
    else if (old_mode == APP_MODE_RECEIVE_BOOK) receive_book_stop();
    else if (old_mode == APP_MODE_FIST_CHECK) fist_check_stop();
    else if (old_mode == APP_MODE_KOCH_GAME) koch_game_stop();
    else if (old_mode == APP_MODE_QSO_GAME) qso_game_stop();

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(qso_game_start(settings), TAG, "QSO game start failed");
    morse_input_set_answer_capture(true);
    morse_input_set_enabled(true);
    mode_set_locked(APP_MODE_QSO_GAME);
    ESP_LOGI(TAG, "mode changed: %s -> %s", app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_QSO_GAME));
    return ESP_OK;
}

esp_err_t app_router_start_receive_words(const receive_words_options_t *options)
{
    if (options == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    app_mode_t old_mode = app_router_get_mode();

    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) {
        send_practice_stop();
    } else if (old_mode == APP_MODE_SEND_GAME) {
        send_game_stop();
    } else if (old_mode == APP_MODE_RECEIVE) {
        receive_letters_stop();
    } else if (old_mode == APP_MODE_RECEIVE_WORDS) {
        receive_words_stop();
    } else if (old_mode == APP_MODE_RECEIVE_BOOK) {
        receive_book_stop();
    } else if (old_mode == APP_MODE_FIST_CHECK) {
        fist_check_stop();
    } else if (old_mode == APP_MODE_KOCH_GAME) {
        koch_game_stop();
    } else if (old_mode == APP_MODE_QSO_GAME) {
        qso_game_stop();
    }

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(receive_words_start(options, true), TAG, "receive words start failed");
    mode_set_locked(APP_MODE_RECEIVE_WORDS);

    ESP_LOGI(TAG, "mode changed: %s -> %s",
             app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_RECEIVE_WORDS));
    return ESP_OK;
}

esp_err_t app_router_start_receive_book(
    const char *path, const ui_receive_book_layout_t *layout)
{
    if (path == NULL || path[0] == '\0') return ESP_ERR_INVALID_ARG;
    app_mode_t old_mode = app_router_get_mode();
    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) send_practice_stop();
    else if (old_mode == APP_MODE_SEND_GAME) send_game_stop();
    else if (old_mode == APP_MODE_RECEIVE) receive_letters_stop();
    else if (old_mode == APP_MODE_RECEIVE_WORDS) receive_words_stop();
    else if (old_mode == APP_MODE_RECEIVE_BOOK) receive_book_stop();
    else if (old_mode == APP_MODE_FIST_CHECK) fist_check_stop();
    else if (old_mode == APP_MODE_KOCH_GAME) koch_game_stop();
    else if (old_mode == APP_MODE_QSO_GAME) qso_game_stop();

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(receive_book_open(path, layout), TAG,
                        "receive book open failed");
    mode_set_locked(APP_MODE_RECEIVE_BOOK);
    ESP_LOGI(TAG, "mode changed: %s -> %s", app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_RECEIVE_BOOK));
    return ESP_OK;
}

esp_err_t app_router_start_receive_book_last(
    const ui_receive_book_layout_t *layout)
{
    app_mode_t old_mode = app_router_get_mode();
    mode_set_locked(APP_MODE_IDLE);
    if (old_mode == APP_MODE_SEND_PRACTICE) send_practice_stop();
    else if (old_mode == APP_MODE_SEND_GAME) send_game_stop();
    else if (old_mode == APP_MODE_RECEIVE) receive_letters_stop();
    else if (old_mode == APP_MODE_RECEIVE_WORDS) receive_words_stop();
    else if (old_mode == APP_MODE_RECEIVE_BOOK) receive_book_stop();
    else if (old_mode == APP_MODE_FIST_CHECK) fist_check_stop();
    else if (old_mode == APP_MODE_KOCH_GAME) koch_game_stop();
    else if (old_mode == APP_MODE_QSO_GAME) qso_game_stop();

    morse_input_set_enabled(false);
    morse_input_set_manual_only(false);
    ESP_RETURN_ON_ERROR(receive_book_reopen_last(layout), TAG,
                        "receive book reopen failed");
    mode_set_locked(APP_MODE_RECEIVE_BOOK);
    ESP_LOGI(TAG, "mode changed: %s -> %s", app_router_mode_name(old_mode),
             app_router_mode_name(APP_MODE_RECEIVE_BOOK));
    return ESP_OK;
}

static void route_morse_event(const morse_input_event_t *event)
{
    // Keying is activity: it wakes an idle-dimmed display (AL-FR-089I).
    backlight_policy_note_key();
    app_mode_t mode = app_router_get_mode();
    bool key_transition =
        event->type == MORSE_INPUT_EVENT_KEY_DOWN ||
        event->type == MORSE_INPUT_EVENT_KEY_UP;

    // The memory keyer reports only to the QSO Practice, its sole user.
    if (event->type == MORSE_INPUT_EVENT_MEMORY_DONE ||
        event->type == MORSE_INPUT_EVENT_MEMORY_CANCELLED) {
        if (mode == APP_MODE_QSO_GAME) qso_game_handle_morse_event(event);
        return;
    }

    // Raw edges feed Timing Check, Koch and the QSO Practice (over timing).
    // Other Send modes consume completed decoder events only.
    if (key_transition) {
        if (mode == APP_MODE_QSO_GAME) {
            qso_game_handle_morse_event(event);
        } else if (mode == APP_MODE_FIST_CHECK) {
            fist_check_handle_morse_event(event);
        } else if (mode == APP_MODE_KOCH_GAME) {
            koch_game_handle_morse_event(event);
        }
        return;
    }

    switch (mode) {
    case APP_MODE_SEND_PRACTICE:
        send_practice_handle_morse_event(event);
        break;

    case APP_MODE_SEND_GAME:
        send_game_handle_morse_event(event);
        break;

    case APP_MODE_RECEIVE:
        ESP_LOGD(TAG, "receive mode ignored keyed event: text='%s' pattern='%s'",
                 event->text, event->pattern);
        break;

    case APP_MODE_RECEIVE_WORDS:
        ESP_LOGD(TAG, "receive words mode ignored keyed event: text='%s' pattern='%s'",
                 event->text, event->pattern);
        break;
    case APP_MODE_RECEIVE_BOOK:
        break;

    case APP_MODE_FIST_CHECK:
        // Completed decoder events are intentionally ignored; Timing Check
        // evaluates its own segment capture from the raw transition stream.
        break;

    case APP_MODE_KOCH_GAME:
        koch_game_handle_morse_event(event);
        break;

    case APP_MODE_QSO_GAME:
        qso_game_handle_morse_event(event);
        break;

    case APP_MODE_IDLE:
    default:
        ESP_LOGI(TAG, "idle Morse event: type=%d text='%s' pattern='%s'",
                 (int)event->type, event->text, event->pattern);
        break;
    }
}

static void app_router_task(void *arg)
{
    morse_input_event_t event = {0};

    for (;;) {
        esp_err_t ret = morse_input_read_event(&event, UINT32_MAX);
        if (ret == ESP_OK) {
            route_morse_event(&event);
        } else if (ret != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "morse input event read failed (%s)", esp_err_to_name(ret));
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

esp_err_t app_router_start(void)
{
    if (s_router_task != NULL) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(send_practice_init(), TAG, "send practice init failed");
    ESP_RETURN_ON_ERROR(koch_game_init(), TAG, "Koch game init failed");
    morse_input_set_enabled(false);

    BaseType_t ok = xTaskCreatePinnedToCore(app_router_task, "app_router", 4096,
                                            NULL, 4, &s_router_task,
                                            APP_TASK_CORE_PRO);
    if (ok != pdPASS) {
        s_router_task = NULL;
        ESP_LOGE(TAG, "failed to create app_router task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Application router started on core %d", APP_TASK_CORE_PRO);
    return ESP_OK;
}
