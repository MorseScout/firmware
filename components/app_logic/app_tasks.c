#include "app_tasks.h"
#include "app_callsigns.h"
#include "app_adv_presets.h"
#include "app_router.h"
#include "app_settings.h"
#include "app_settings_ui.h"
#include "app_volume_calibration.h"
#include "app_task_config.h"
#include "backlight_policy.h"
#include "battery_estimator.h"
#include "battery_diagnostic.h"
#include "board_rtc.h"
#include "board_support.h"
#include "encoder_input.h"
#include "fist_check.h"
#include "flashcard_game.h"
#include "morse_audio.h"
#include "startup_melody.h"
#include "morse_input.h"
#include "qso_game.h"
#include "computer_link.h"
#include "receive_letters.h"
#include "receive_words.h"
#include "receive_book.h"
#include "send_game.h"
#include "ui_app.h"
#include "ui_events.h"
#include "ui_resume.h"
#include "wifi_manager.h"
#include "wifi_credentials.h"
#include "time_sync.h"
#include "tts_test.h"
#include "sanotts_engine.h"
#include "c6_ota.h"
#include "diagnostic_service.h"
#include "system_config.h"
#if MORSESCOUT_POWER_TEST
#include "power_test.h"
#endif // MORSESCOUT_POWER_TEST
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "app_tasks";
static bool s_startup_volume_prepared;

_Static_assert(sizeof(ui_app_action_event_t) <= 1024U,
               "UI action payload is too large for the action task stack");

enum {
    UI_ACTION_QUEUE_LEN = 32,
    // Settings save paths can reach NVS, RTC, SNTP, and the comparatively
    // large Wi-Fi command API from this task. Hardware stack protection caught
    // the former 4 KiB allocation being exhausted on Manual -> Automatic.
    // The power-test build also writes the run's last sample, SD sync and
    // summary from the sleep path (enter_deep_sleep).
#if MORSESCOUT_POWER_TEST
    UI_ACTION_TASK_STACK = 10240,
#else
    UI_ACTION_TASK_STACK = 6144,
#endif // MORSESCOUT_POWER_TEST
    UI_ACTION_TASK_PRIORITY = 4,
    VOLUME_MONITOR_TASK_STACK = 3072,
    VOLUME_MONITOR_TASK_PRIORITY = 2,
    VOLUME_MONITOR_INTERVAL_MS = 50,
    VOLUME_MONITOR_DEADBAND_PERCENT = 1,
    VOLUME_MONITOR_ENDPOINT_DEADBAND_PERCENT = 4,
    SLEEP_BUTTON_TASK_STACK = 3072,
    SLEEP_BUTTON_TASK_PRIORITY = 3,
    SLEEP_BUTTON_POLL_MS = 10,
    SLEEP_BUTTON_DEBOUNCE_MS = 40,
    HEALTH_MONITOR_INTERVAL_MS = 5000,
    HEAP_CRITICAL_SAMPLES_REQUIRED = 1,
    BATTERY_TREND_BUCKET_MS = 30000,
    BATTERY_TREND_HISTORY_COUNT = 6,
    BATTERY_CHARGE_BASELINE_RISE_MV = 12,
    BATTERY_CHARGE_STRONG_RISE_MV = 30,
    BATTERY_CHARGE_WINDOW_BUCKETS = 3,
    BATTERY_CHARGE_WINDOW_RISE_MV = 8,
    BATTERY_CHARGE_CONFIRM_WINDOWS = 2,
    // Observed rest-noise plateau for a full pack on this board's divider/ADC
    // calibration is ~4121-4127 mV (2026-08-13 log, charger attached, idle) -
    // well under the old 4150 mV guess, which never fired. Set with margin
    // below that plateau so the rule still requires a genuinely near-full cell.
    BATTERY_FULL_STEADY_MV = 4100,
    BATTERY_FULL_STEADY_BUCKETS = 4,
    BATTERY_FULL_STEADY_SAG_MV = 10,
    BATTERY_DISCHARGE_FALL_MV = 40,
    BATTERY_UNPLUG_STEP_MV = 40,
    BATTERY_LOW_CLEAR_HYSTERESIS_MV = 50,
    // The STC8 estimate is voltage-derived and moves abruptly when charger
    // voltage or system load changes. State of charge cannot physically jump,
    // so limit the value exposed to the UI at each monitoring sample.
    BATTERY_UI_MAX_STEP_PERCENT = 1,
    // Keep sampling/detection fast without flooding the UI or log with
    // unchanged telemetry.
    BATTERY_UI_REFRESH_MS = 30000,
    BATTERY_LOG_INTERVAL_MS = 60000,
    CONNECTIVITY_TASK_STACK = 4096,
    CONNECTIVITY_TASK_PRIORITY = 3,
    CONNECTIVITY_STOP_POLL_MS = 25,
    CONNECTIVITY_SNAPSHOT_POLL_MS = 100,
    TTS_PRELOAD_TASK_STACK = 4096,
    TTS_PRELOAD_TASK_PRIORITY = 2,
};

/*
 * Two directions, two queues: ui_app callbacks enqueue user actions here;
 * application workers publish display snapshots through ui_event_post().
 * The action task may wait for activity shutdown or storage/network work,
 * while ui_app_task consumes snapshots under the display lock. Keep blocking
 * service calls out of LVGL callbacks so drawing and touch remain responsive.
 * Queue items copy their structs; any future pointer payload still needs an
 * explicit ownership/lifetime contract across the asynchronous handoff.
 */
static QueueHandle_t s_ui_action_queue = NULL;
static TaskHandle_t s_ui_action_task_handle = NULL;
static TaskHandle_t s_ui_event_task_handle = NULL;
static TaskHandle_t s_connectivity_task_handle = NULL;
static atomic_bool s_tts_preload_active;
static void enqueue_ui_action(const ui_app_action_event_t *event, void *ctx);
static void enter_deep_sleep(void);

static void tts_preload_task(void *arg)
{
    (void)arg;
    esp_err_t ret = sanotts_engine_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "TTS preload failed (%s); Receive Words will continue Morse-only",
                 esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "TTS voice preload complete");
    }
    atomic_store_explicit(&s_tts_preload_active, false, memory_order_release);
    vTaskDelete(NULL);
}

bool app_tasks_post_computer_link_speed(uint8_t wpm)
{
    const ui_app_action_event_t event = {
        .action = UI_APP_ACTION_COMPUTER_LINK_SPEED,
        .data.computer_link_wpm = wpm,
    };
    return s_ui_action_queue != NULL &&
           xQueueSend(s_ui_action_queue, &event, 0) == pdTRUE;
}

static void start_tts_preload(void)
{
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(
            &s_tts_preload_active, &expected, true,
            memory_order_acq_rel, memory_order_acquire)) return;
    TaskHandle_t task = NULL;
    if (xTaskCreatePinnedToCore(tts_preload_task, "tts_preload",
                                TTS_PRELOAD_TASK_STACK, NULL,
                                TTS_PRELOAD_TASK_PRIORITY, &task,
                                APP_TASK_CORE_APP) != pdPASS) {
        atomic_store_explicit(&s_tts_preload_active, false, memory_order_release);
        ESP_LOGW(TAG, "Unable to start TTS preload task");
        return;
    }
}

static void wait_for_tts_preload(void)
{
    while (atomic_load_explicit(&s_tts_preload_active, memory_order_acquire)) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

_Static_assert(UI_CONNECTIVITY_DIGITAL_COUNT == DIAGNOSTIC_CONNECTIVITY_DIGITAL_COUNT,
               "UI and diagnostic connectivity row counts must match");

static void post_connectivity_snapshot(void)
{
    diagnostic_connectivity_snapshot_t source;
    diagnostic_connectivity_get_snapshot(&source);
    ui_event_t event = { .type = UI_EVENT_CONNECTIVITY_SNAPSHOT };
    ui_connectivity_snapshot_t *target = &event.data.connectivity;
    target->state = (uint8_t)source.state;
    target->stop_reason = (uint8_t)source.stop_reason;
    target->session = source.session;
    target->remaining_ms = source.remaining_ms;
    for (unsigned i = 0; i < UI_CONNECTIVITY_DIGITAL_COUNT; i++) {
        target->digital[i].initial_active = source.digital[i].initial_active;
        target->digital[i].current_active = source.digital[i].current_active;
        target->digital[i].seen_active = source.digital[i].seen_active;
        target->digital[i].seen_inactive = source.digital[i].seen_inactive;
        target->digital[i].passed = source.digital[i].passed;
        target->digital[i].transitions = source.digital[i].transitions;
    }
    target->encoder_cw = source.encoder_cw;
    target->encoder_ccw = source.encoder_ccw;
    target->encoder_button_current = source.encoder_button_current;
    target->encoder_button_initial = source.encoder_button_initial;
    target->encoder_button_seen_pressed = source.encoder_button_seen_pressed;
    target->encoder_button_seen_released = source.encoder_button_seen_released;
    target->encoder_long_seen = source.encoder_long_seen;
    target->encoder_passed = source.encoder_passed;
    target->potentiometer_current = source.potentiometer_current;
    target->potentiometer_min = source.potentiometer_min;
    target->potentiometer_max = source.potentiometer_max;
    target->potentiometer_raw = source.potentiometer_raw;
    target->potentiometer_millivolts = source.potentiometer_millivolts;
    target->potentiometer_sampled = source.potentiometer_sampled;
    target->potentiometer_passed = source.potentiometer_passed;
    target->all_required_passed = source.all_required_passed;
    target->all_neutral = source.all_neutral;
    (void)ui_event_post(&event);
}

static void connectivity_task(void *arg)
{
    (void)arg;
    bool finalize_queued = false;
    for (;;) {
        diagnostic_connectivity_snapshot_t snapshot;
        diagnostic_connectivity_get_snapshot(&snapshot);
        if (snapshot.state == DIAGNOSTIC_CONNECTIVITY_ACTIVE) {
            finalize_queued = false;
            if (snapshot.remaining_ms == 0U) {
                ui_app_action_event_t action = {
                    .action = UI_APP_ACTION_CONNECTIVITY_STOP,
                    .data.connectivity_stop_reason = DIAGNOSTIC_CONNECTIVITY_STOP_TIMEOUT,
                };
                enqueue_ui_action(&action, NULL);
            }
            post_connectivity_snapshot();
        } else if (snapshot.state == DIAGNOSTIC_CONNECTIVITY_STOPPING) {
            post_connectivity_snapshot();
            if (snapshot.all_neutral && !finalize_queued) {
                finalize_queued = true;
                ui_app_action_event_t action = {
                    .action = UI_APP_ACTION_CONNECTIVITY_FINALIZE,
                };
                enqueue_ui_action(&action, NULL);
            }
        } else {
            break;
        }
        uint32_t interval = snapshot.state == DIAGNOSTIC_CONNECTIVITY_STOPPING ?
            CONNECTIVITY_STOP_POLL_MS : CONNECTIVITY_SNAPSHOT_POLL_MS;
        vTaskDelay(pdMS_TO_TICKS(interval));
    }

    s_connectivity_task_handle = NULL;
    vTaskDelete(NULL);
}

static esp_err_t start_connectivity_task(void)
{
    if (s_connectivity_task_handle != NULL) {
        return ESP_OK;
    }

    BaseType_t created = xTaskCreatePinnedToCore(
        connectivity_task, "connectivity", CONNECTIVITY_TASK_STACK, NULL,
        CONNECTIVITY_TASK_PRIORITY, &s_connectivity_task_handle,
        APP_TASK_CORE_PRO);
    if (created != pdPASS) {
        s_connectivity_task_handle = NULL;
        ESP_LOGE(TAG, "Failed to create connectivity task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void post_send_status(void)
{
    app_settings_t settings;
    app_settings_get(&settings);

    ui_event_t event = {
        .type = UI_EVENT_SEND_STATUS,
        .data = {
            .send_status = {
                .wpm = settings.speed.char_wpm,
                .running = app_router_get_mode() == APP_MODE_SEND_PRACTICE,
                .advanced_controls_enabled =
                    settings.advanced.advanced_controls,
            },
        },
    };
    (void)ui_event_post(&event);
}

static void qso_setup_from_ui(const ui_qso_setup_t *in, qso_game_settings_t *out)
{
    // The UI copy passes the same range rules as a stored value (QG-2).
    qso_game_settings_defaults(out);
    out->qso_type = (unsigned)in->qso_type < QSO_GAME_TYPE_COUNT ? in->qso_type :
                    QSO_GAME_TYPE_POTA;
    out->role = in->role == QSO_GAME_ROLE_ACTIVATOR ? QSO_GAME_ROLE_ACTIVATOR :
                QSO_GAME_ROLE_HUNTER;
    qso_game_settings_set_max_wpm(out, in->max_wpm);
    qso_game_settings_set_min_wpm(out, in->min_wpm);
    out->qrn = in->qrn;
    out->qrm = in->qrm;
    out->qsb = in->qsb;
    qso_game_settings_set_active_callers(out, in->active_callers);
    out->qrn_level = qso_game_settings_level(in->qrn_level);
    out->qrm_level = qso_game_settings_level(in->qrm_level);
    out->qsb_level = qso_game_settings_level(in->qsb_level);
}

static void save_qso_setup(const qso_game_settings_t *settings)
{
    // NVS work stays on this worker, never in an LVGL callback (AL-FR-017).
    esp_err_t ret = qso_game_settings_save_nvs(settings);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "QSO Practice setup save failed (%s)", esp_err_to_name(ret));
    }
}

static void post_diagnostics_result(bool saved, bool cancelled)
{
    ui_event_t event = {
        .type = UI_EVENT_SETTINGS_RESULT,
        .data.settings_result = {
            .saved = saved,
            .cancelled = cancelled,
        },
    };
    (void)ui_event_post(&event);
}

static void post_receive_status_from_settings(void)
{
    app_settings_t settings;
    app_settings_get(&settings);

    app_mode_t mode = app_router_get_mode();
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_STATUS,
        .data = {
            .receive_status = {
                .wpm = settings.speed.char_wpm,
                .running = mode == APP_MODE_RECEIVE ||
                           mode == APP_MODE_RECEIVE_WORDS ||
                           mode == APP_MODE_RECEIVE_BOOK,
            },
        },
    };
    (void)ui_event_post(&event);
}

static void post_clock_update_from_settings(void)
{
    app_settings_t settings;
    app_settings_get(&settings);

    ui_event_t event = {
        .type = UI_EVENT_CLOCK_UPDATE,
        .data = {
            .time_display = settings.device.time_display,
        },
    };
    (void)ui_event_post(&event);
}

static esp_err_t toggle_time_display(void)
{
    app_settings_t settings;
    app_settings_get(&settings);
    settings.device.time_display =
        settings.device.time_display == APP_SETTINGS_TIME_DISPLAY_UTC ?
        APP_SETTINGS_TIME_DISPLAY_LOCAL : APP_SETTINGS_TIME_DISPLAY_UTC;

    esp_err_t ret = app_settings_apply(&settings, true);
    post_clock_update_from_settings();
    app_settings_ui_post_prosign_display_mode();
    return ret;
}

static esp_err_t adjust_send_wpm(int delta)
{
    app_settings_t settings;
    app_settings_get(&settings);

    int adjusted = (int)settings.speed.char_wpm + delta;
    if (adjusted < APP_SETTINGS_SPEED_MIN_WPM) {
        adjusted = APP_SETTINGS_SPEED_MIN_WPM;
    } else if (adjusted > APP_SETTINGS_SPEED_MAX_WPM) {
        adjusted = APP_SETTINGS_SPEED_MAX_WPM;
    }

    settings.speed.char_wpm = (uint8_t)adjusted;
    settings.speed.farnsworth_wpm = settings.speed.char_wpm;

    esp_err_t ret = app_settings_apply(&settings, true);
    if (ret == ESP_OK && app_router_get_mode() == APP_MODE_FIST_CHECK) {
        (void)fist_check_set_wpm(settings.speed.char_wpm);
    }
    post_send_status();
    return ret;
}

static esp_err_t adjust_receive_wpm(int delta)
{
    app_settings_t settings;
    app_settings_get(&settings);

    int adjusted = (int)settings.speed.char_wpm + delta;
    if (adjusted < APP_SETTINGS_SPEED_MIN_WPM) {
        adjusted = APP_SETTINGS_SPEED_MIN_WPM;
    } else if (adjusted > APP_SETTINGS_SPEED_MAX_WPM) {
        adjusted = APP_SETTINGS_SPEED_MAX_WPM;
    }

    settings.speed.char_wpm = (uint8_t)adjusted;
    settings.speed.farnsworth_wpm = settings.speed.char_wpm;

    esp_err_t ret = app_settings_apply(&settings, true);
    if (ret == ESP_OK) {
        (void)receive_letters_set_wpm(settings.speed.char_wpm);
        (void)receive_words_set_wpm(settings.speed.char_wpm);
    }
    return ret;
}

static void handle_ui_action(const ui_app_action_event_t *event, void *ctx)
{
    (void)ctx;

    if (event == NULL) {
        return;
    }

    if (diagnostic_connectivity_is_exclusive() &&
        event->action != UI_APP_ACTION_CONNECTIVITY_STOP &&
        event->action != UI_APP_ACTION_CONNECTIVITY_FINALIZE &&
        event->action != UI_APP_ACTION_DIAGNOSTICS_ACCEPT &&
        event->action != UI_APP_ACTION_DIAGNOSTICS_SPEAKER &&
        event->action != UI_APP_ACTION_C6_COMMAND &&
        event->action != UI_APP_ACTION_DIAGNOSTICS_CANCEL) {
        ESP_LOGW(TAG, "action %d suppressed during connectivity test",
                 (int)event->action);
        return;
    }

    switch (event->action) {
    case UI_APP_ACTION_C6_COMMAND: {
        diagnostic_connectivity_request_stop(DIAGNOSTIC_CONNECTIVITY_STOP_USER);
        morse_audio_set_gate(false);
        esp_err_t ret = wifi_manager_c6_command(event->data.c6.command, event->data.c6.usb_confirmed);
        if (ret != ESP_OK) {
            ui_event_t failure = {.type = UI_EVENT_C6_UPDATE};
            failure.data.c6_update.phase = UI_C6_FAILED;
            failure.data.c6_update.issue = true;
            snprintf(failure.data.c6_update.message, sizeof(failure.data.c6_update.message),
                     "Could not queue C6 action (%s). Please retry.", esp_err_to_name(ret));
            (void)ui_event_post(&failure);
        }
        break;
    }
    case UI_APP_ACTION_SLEEP:
        if (c6_update_busy()) { ESP_LOGW(TAG, "Sleep deferred during C6 update"); break; }
        enter_deep_sleep();
        break;
    case UI_APP_ACTION_CONNECTIVITY_START: {
        if (!diagnostic_connectivity_available()) {
            ESP_LOGW(TAG, "connectivity test is not available");
            break;
        }
        (void)app_router_set_mode(APP_MODE_IDLE);
        morse_input_set_enabled(false);
        morse_audio_set_gate(false);
        (void)morse_audio_abort();
        morse_input_set_monitor_only(true);
        encoder_input_set_monitor_only(true);
        esp_err_t start_ret = diagnostic_connectivity_start();
        if (start_ret != ESP_OK) {
            morse_input_set_monitor_only(false);
            encoder_input_set_monitor_only(false);
            ESP_LOGW(TAG, "failed to start connectivity test");
            post_connectivity_snapshot();
        } else {
            esp_err_t task_ret = start_connectivity_task();
            if (task_ret != ESP_OK) {
                diagnostic_connectivity_request_stop(
                    DIAGNOSTIC_CONNECTIVITY_STOP_USER);
                diagnostic_connectivity_finish();
                morse_input_set_monitor_only(false);
                encoder_input_set_monitor_only(false);
                morse_audio_set_gate(false);
            }
            post_connectivity_snapshot();
        }
        break;
    }

    case UI_APP_ACTION_DIAGNOSTICS_ACCEPT: {
        esp_err_t ret = app_volume_calibration_commit(
            event->data.pot_calibration.minimum_raw,
            event->data.pot_calibration.maximum_raw);
        post_diagnostics_result(ret == ESP_OK, false);
        diagnostic_connectivity_request_stop(DIAGNOSTIC_CONNECTIVITY_STOP_USER);
        morse_audio_set_gate(false);
        break;
    }

    case UI_APP_ACTION_DIAGNOSTICS_SPEAKER:
        for (uint8_t i = 0; i < STARTUP_MELODY_NOTE_COUNT; i++) {
            esp_err_t ret = morse_audio_play_startup_note(i);
            if (ret != ESP_OK) {
                ESP_LOGW(TAG, "Speaker test failed (%s)", esp_err_to_name(ret));
                break;
            }
            if (i + 1U < STARTUP_MELODY_NOTE_COUNT)
                (void)morse_audio_play_silence_ms(55);
        }
        break;

    case UI_APP_ACTION_DIAGNOSTICS_CANCEL:
        post_diagnostics_result(false, true);
        diagnostic_connectivity_request_stop(DIAGNOSTIC_CONNECTIVITY_STOP_USER);
        morse_audio_set_gate(false);
        break;

    case UI_APP_ACTION_TTS_TEST_START:
        post_receive_status_from_settings();
        if (tts_test_start() != ESP_OK) {
            ESP_LOGW(TAG, "failed to start TTS test");
        }
        break;

    case UI_APP_ACTION_TTS_TEST_STOP:
        tts_test_stop();
        break;

    case UI_APP_ACTION_TTS_PRELOAD:
        start_tts_preload();
        break;

    case UI_APP_ACTION_CONNECTIVITY_STOP:
        diagnostic_connectivity_request_stop(
            event->data.connectivity_stop_reason ==
                    DIAGNOSTIC_CONNECTIVITY_STOP_TIMEOUT ?
                DIAGNOSTIC_CONNECTIVITY_STOP_TIMEOUT :
                DIAGNOSTIC_CONNECTIVITY_STOP_USER);
        morse_audio_set_gate(false);
        break;

    case UI_APP_ACTION_CONNECTIVITY_FINALIZE:
        diagnostic_connectivity_finish();
        morse_input_set_monitor_only(false);
        encoder_input_set_monitor_only(false);
        morse_audio_set_gate(false);
        post_connectivity_snapshot();
        break;

    case UI_APP_ACTION_SEND_PRACTICE_START:
        (void)app_adv_presets_clear_override();
        esp_err_t send_start_ret = event->data.send_practice_preserve_text ?
            app_router_resume_send_practice() :
            app_router_set_mode(APP_MODE_SEND_PRACTICE);
        if (send_start_ret != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter send practice mode");
        }
        (void)app_adv_presets_post_model();
        post_send_status();
        break;

    case UI_APP_ACTION_SEND_STOP:
    {
        if (app_adv_presets_clear_override() != ESP_OK) {
            ESP_LOGW(TAG, "failed to restore sidetone after preset override");
        }
        app_mode_t mode = app_router_get_mode();
        if (mode == APP_MODE_SEND_PRACTICE || mode == APP_MODE_SEND_GAME ||
            mode == APP_MODE_FIST_CHECK) {
            (void)app_router_set_mode(APP_MODE_IDLE);
        }
        post_send_status();
        break;
    }

    case UI_APP_ACTION_SEND_PRESET_SELECT:
        if (app_adv_presets_apply(event->data.send_preset_id) != ESP_OK) {
            ESP_LOGW(TAG, "failed to apply advanced preset %u",
                     (unsigned)event->data.send_preset_id);
        }
        break;

    case UI_APP_ACTION_SEND_PRESET_CLEAR:
        if (app_adv_presets_clear_override() != ESP_OK) {
            ESP_LOGW(TAG, "failed to clear advanced preset override");
        }
        break;

    case UI_APP_ACTION_SEND_QSB_UPDATE:
        if (app_router_get_mode() == APP_MODE_SEND_PRACTICE) {
            morse_audio_set_qsb(event->data.send_qsb.enabled,
                                event->data.send_qsb.intensity);
        } else {
            /* A delayed UI event must never leak fading into another mode. */
            morse_audio_set_qsb(false, event->data.send_qsb.intensity);
        }
        break;

    case UI_APP_ACTION_SEND_QRN_UPDATE:
        if (app_router_get_mode() == APP_MODE_SEND_PRACTICE) {
            morse_audio_set_qrn(event->data.send_qrn.enabled,
                                event->data.send_qrn.intensity);
        } else {
            /* A delayed UI event must never leak noise into another mode. */
            morse_audio_set_qrn(false, event->data.send_qrn.intensity);
        }
        break;

    case UI_APP_ACTION_SEND_QRM_UPDATE:
        if (app_router_get_mode() == APP_MODE_SEND_PRACTICE) {
            morse_audio_set_qrm(event->data.send_qrm.enabled,
                                event->data.send_qrm.intensity);
        } else {
            /* A delayed UI event must never leak QRM into another mode. */
            morse_audio_set_qrm(false, event->data.send_qrm.intensity);
        }
        break;

    case UI_APP_ACTION_SEND_SPEED_UP:
        if (adjust_send_wpm(1) != ESP_OK) {
            ESP_LOGW(TAG, "failed to increase send speed");
        }
        break;

    case UI_APP_ACTION_SEND_SPEED_DOWN:
        if (adjust_send_wpm(-1) != ESP_OK) {
            ESP_LOGW(TAG, "failed to decrease send speed");
        }
        break;

    case UI_APP_ACTION_SEND_GAME_START:
    {
        if (event->data.send_game.mode == UI_SEND_GAME_COPY_CALL) {
            const app_copy_call_settings_t settings = {
                .include_us = event->data.send_game.include_us,
                .include_canada = event->data.send_game.include_canada,
                .include_international = event->data.send_game.include_international,
                .show_country = event->data.send_game.show_info,
                .advanced_options = event->data.send_game.advanced_options,
                .us_weight = event->data.send_game.us_weight,
                .canada_weight = event->data.send_game.canada_weight,
                .international_weight = event->data.send_game.international_weight,
                .remembered_weight = {
                    event->data.send_game.remembered_weight[0],
                    event->data.send_game.remembered_weight[1],
                    event->data.send_game.remembered_weight[2],
                },
                .locked_origin = event->data.send_game.locked_origin,
            };
            esp_err_t save_ret = app_settings_set_copy_call(&settings);
            if (save_ret != ESP_OK) {
                ESP_LOGW(TAG, "Copy Call setup commit failed (%s)",
                         esp_err_to_name(save_ret));
                break;
            } else {
                ESP_LOGI(TAG, "Copy Call setup committed before game start");
            }
        }
        send_game_options_t options = {
            .mode = (send_game_mode_t)event->data.send_game.mode,
            .include_us = event->data.send_game.include_us,
            .include_canada = event->data.send_game.include_canada,
            .include_international = event->data.send_game.include_international,
            .us_weight = event->data.send_game.us_weight,
            .canada_weight = event->data.send_game.canada_weight,
            .international_weight = event->data.send_game.international_weight,
            .show_info = event->data.send_game.show_info,
        };
        if (app_router_start_send_game(&options) != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter send game mode");
        }
        post_send_status();
        break;
    }

    case UI_APP_ACTION_KOCH_GAME_START:
    {
        koch_game_options_t options = {
            .lesson_mask = event->data.koch_game.lesson_mask,
        };
        wait_for_tts_preload();
        if (app_router_start_koch_game(&options) != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter Koch game mode");
        }
        post_send_status();
        break;
    }

    case UI_APP_ACTION_FLASHCARD_GAME_START:
    {
        (void)app_router_set_mode(APP_MODE_IDLE);
        flashcard_game_options_t options = {
            .set = (flashcard_set_t)event->data.flashcard_game.set,
            .selection_mask = event->data.flashcard_game.selection_mask,
        };
        if (flashcard_game_start(&options) != ESP_OK) {
            ESP_LOGW(TAG, "failed to start flashcard game");
        }
        break;
    }
    case UI_APP_ACTION_FLASHCARD_GAME_STOP:
        flashcard_game_stop();
        break;
    case UI_APP_ACTION_FLASHCARD_PLAY_PAUSE:
        flashcard_game_play_pause();
        break;
    case UI_APP_ACTION_FLASHCARD_REPLAY:
        flashcard_game_replay();
        break;
    case UI_APP_ACTION_FLASHCARD_ANSWER:
        flashcard_game_answer(event->data.flashcard_answer);
        break;

    case UI_APP_ACTION_FIST_CHECK_START:
        if (app_router_set_mode(APP_MODE_FIST_CHECK) != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter timing check mode");
        }
        post_send_status();
        break;

    case UI_APP_ACTION_FIST_CHECK_SET_TARGET:
        if (fist_check_set_target(event->data.fist_check_target) != ESP_OK) {
            ESP_LOGW(TAG, "failed to set timing check target");
        }
        break;

    case UI_APP_ACTION_FIST_CHECK_PLAY_TARGET:
        if (fist_check_play_target() != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue timing check target playback");
        }
        break;

    case UI_APP_ACTION_FIST_CHECK_PLAY_RECEIVED:
        if (fist_check_play_received() != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue timing check received playback");
        }
        break;

    case UI_APP_ACTION_RECEIVE_LETTERS_START:
        if (app_router_set_mode(APP_MODE_RECEIVE) != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter receive mode");
        }
        post_receive_status_from_settings();
        break;

    case UI_APP_ACTION_RECEIVE_LETTERS_PREVIOUS_GROUP:
        receive_letters_previous_group();
        break;

    case UI_APP_ACTION_RECEIVE_WORDS_START:
    {
        receive_words_options_t options = {
            .list_index = event->data.receive_words.list_index,
            .sender_key = (receive_words_sender_key_t)event->data.receive_words.sender_key,
            .sender_skill = (receive_words_sender_skill_t)event->data.receive_words.sender_skill,
            .duration_minutes = event->data.receive_words.duration_minutes,
            .recognition_time_s = event->data.receive_words.recognition_time_s,
            .explain_abbreviations =
                event->data.receive_words.explain_abbreviations,
            .say_before = false,
            .say_after = true,
        };
        if (options.say_before || options.say_after) wait_for_tts_preload();
        if (app_router_start_receive_words(&options) != ESP_OK) {
            ESP_LOGW(TAG, "failed to enter receive words mode");
        }
        post_receive_status_from_settings();
        break;
    }

    case UI_APP_ACTION_RECEIVE_STOP:
    {
        app_mode_t mode = app_router_get_mode();
        if (mode == APP_MODE_RECEIVE || mode == APP_MODE_RECEIVE_WORDS ||
            mode == APP_MODE_RECEIVE_BOOK || mode == APP_MODE_KOCH_GAME) {
            (void)app_router_set_mode(APP_MODE_IDLE);
        }
        post_receive_status_from_settings();
        break;
    }

    case UI_APP_ACTION_RECEIVE_PAUSE:
    {
        app_mode_t mode = app_router_get_mode();
        if (mode == APP_MODE_RECEIVE_WORDS) {
            receive_words_set_paused(true);
        } else if (mode == APP_MODE_RECEIVE) {
            receive_letters_set_paused(true);
        }
        break;
    }

    case UI_APP_ACTION_RECEIVE_RESUME:
    {
        app_mode_t mode = app_router_get_mode();
        if (mode == APP_MODE_RECEIVE_WORDS) {
            receive_words_set_paused(false);
        } else if (mode == APP_MODE_RECEIVE) {
            receive_letters_set_paused(false);
        }
        break;
    }

    case UI_APP_ACTION_RECEIVE_WORDS_RESTART:
        receive_words_navigate(RECEIVE_WORDS_NAV_RESTART);
        break;

    case UI_APP_ACTION_RECEIVE_WORDS_PREVIOUS:
        receive_words_navigate(RECEIVE_WORDS_NAV_PREVIOUS);
        break;

    case UI_APP_ACTION_RECEIVE_WORDS_NEXT:
        receive_words_navigate(RECEIVE_WORDS_NAV_NEXT);
        break;

    case UI_APP_ACTION_RECEIVE_WORDS_SAY_BEFORE:
        receive_words_set_say_before(event->data.receive_words.say_before);
        break;

    case UI_APP_ACTION_RECEIVE_WORDS_SAY_AFTER:
        receive_words_set_say_after(event->data.receive_words.say_after);
        break;

    case UI_APP_ACTION_RECEIVE_SPEED_UP:
        if (adjust_receive_wpm(1) != ESP_OK) {
            ESP_LOGW(TAG, "failed to increase receive speed");
        }
        post_receive_status_from_settings();
        break;

    case UI_APP_ACTION_RECEIVE_SPEED_DOWN:
        if (adjust_receive_wpm(-1) != ESP_OK) {
            ESP_LOGW(TAG, "failed to decrease receive speed");
        }
        post_receive_status_from_settings();
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_OPEN:
        if (app_router_start_receive_book(event->data.receive_book.path,
                                          &event->data.receive_book.layout) != ESP_OK) {
            ESP_LOGW(TAG, "failed to open receive book");
        }
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_REOPEN_LAST:
        if (app_router_start_receive_book_last(
                &event->data.receive_book.layout) != ESP_OK) {
            ESP_LOGW(TAG, "failed to reopen last receive book");
        }
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_STOP:
        if (app_router_get_mode() == APP_MODE_RECEIVE_BOOK) {
            (void)app_router_set_mode(APP_MODE_IDLE);
        } else {
            receive_book_stop();
        }
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_PLAY:
        if (app_router_get_mode() == APP_MODE_RECEIVE_BOOK) {
            receive_book_set_playing(true);
        }
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_PAUSE:
        receive_book_set_playing(false);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_PAGE_DELTA:
        receive_book_seek_page_delta(event->data.receive_book.value);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_PEEK_PAGE_DELTA:
        receive_book_peek_page_delta(event->data.receive_book.value);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_WORD_DELTA:
        receive_book_seek_word_delta(event->data.receive_book.value);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_SEEK_PAGE:
        receive_book_seek_page((uint32_t)event->data.receive_book.value);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_PEEK_LINE:
        receive_book_peek_line((uint32_t)event->data.receive_book.value);
        break;

    case UI_APP_ACTION_RECEIVE_BOOK_CHECKPOINT:
        receive_book_checkpoint();
        break;

    case UI_APP_ACTION_SETTINGS_OPEN:
    case UI_APP_ACTION_SETTINGS_SAVE:
    case UI_APP_ACTION_SETTINGS_CANCEL:
    case UI_APP_ACTION_SETTINGS_NUMERIC_UP:
    case UI_APP_ACTION_SETTINGS_NUMERIC_DOWN:
    case UI_APP_ACTION_SETTINGS_VALUE_CHANGED:
    case UI_APP_ACTION_SETTINGS_SLIDER_CHANGED:
        app_settings_ui_handle_action(event);
        break;

    case UI_APP_ACTION_PERSONALIZATION_OPEN:
    {
        // The screen's working copy starts from the stored values (#82).
        ui_event_t model = { .type = UI_EVENT_PERSONALIZATION_MODEL };
        (void)app_settings_get_station(&model.data.station);
        (void)ui_event_post(&model);
        break;
    }

    case UI_APP_ACTION_PERSONALIZATION_SAVE:
    {
        // NVS work stays on this worker, never in an LVGL callback (AL-FR-017).
        esp_err_t ret = app_settings_set_station(&event->data.station);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "station details save failed (%s)", esp_err_to_name(ret));
        }
        ui_event_t result = {
            .type = UI_EVENT_SETTINGS_RESULT,
            .data.settings_result = { .saved = ret == ESP_OK },
        };
        (void)ui_event_post(&result);
        break;
    }

    case UI_APP_ACTION_QSO_SETUP_OPEN:
    {
        qso_game_settings_t settings;
        qso_game_settings_load_nvs(&settings);
        ui_event_t model = { .type = UI_EVENT_QSO_SETUP_MODEL };
        model.data.qso_setup = settings;
        (void)ui_event_post(&model);
        post_send_status();
        break;
    }

    case UI_APP_ACTION_QSO_SETUP_SAVE:
    {
        qso_game_settings_t settings;
        qso_setup_from_ui(&event->data.qso_setup, &settings);
        save_qso_setup(&settings);
        break;
    }

    case UI_APP_ACTION_QSO_GAME_START:
    {
        // QG-3: START! saves; QG-5: start is never blocked by missing details.
        qso_game_settings_t settings;
        qso_setup_from_ui(&event->data.qso_setup, &settings);
        save_qso_setup(&settings);
        if (app_router_start_qso_game(&settings) != ESP_OK) {
            ESP_LOGW(TAG, "failed to start the QSO Practice");
        }
        post_send_status();
        break;
    }

    case UI_APP_ACTION_QSO_GAME_STOP:
        if (app_router_get_mode() == APP_MODE_QSO_GAME) {
            (void)app_router_set_mode(APP_MODE_IDLE);
        }
        break;

    case UI_APP_ACTION_QSO_MEMORY_PRESS:
        if (app_router_get_mode() == APP_MODE_QSO_GAME) qso_game_memory_press();
        break;

    case UI_APP_ACTION_COMPUTER_LINK_SPEED:
        computer_link_apply_speed(event->data.computer_link_wpm);
        post_send_status();
        break;

    case UI_APP_ACTION_QSO_LIVE:
    {
        // QG-90..QG-93: the session follows the live state; closing the
        // Wrench panel saves its values with the Setup values (QG-3).
        qso_game_live_t live = {
            .paused = event->data.qso_live.paused,
            .settings_open = event->data.qso_live.settings_open,
            .muted = event->data.qso_live.muted,
        };
        qso_setup_from_ui(&event->data.qso_live.settings, &live.settings);
        if (app_router_get_mode() == APP_MODE_QSO_GAME) qso_game_set_live(&live);
        if (event->data.qso_live.save) save_qso_setup(&live.settings);
        break;
    }

    case UI_APP_ACTION_WIFI_OPEN:
    case UI_APP_ACTION_WIFI_REFRESH:
        if (wifi_manager_refresh() != ESP_OK) {
            ESP_LOGW(TAG, "failed to refresh Wi-Fi scan model");
        }
        break;

    case UI_APP_ACTION_WIFI_SET_ENABLED:
        if (wifi_manager_set_enabled(event->data.wifi_enabled) != ESP_OK) {
            ESP_LOGW(TAG, "failed to set Wi-Fi enabled=%d",
                     event->data.wifi_enabled ? 1 : 0);
        }
        break;

    case UI_APP_ACTION_WIFI_CONNECT:
        // Never log the payload: it carries the network password.
        if (wifi_manager_connect(event->data.wifi_connect.ssid,
                                 event->data.wifi_connect.password,
                                 event->data.wifi_connect.auto_connect) !=
            ESP_OK) {
            ESP_LOGW(TAG, "failed to queue Wi-Fi connect request");
        }
        break;

    case UI_APP_ACTION_WIFI_CONNECT_PEAP: {
        // Never log the payload: identity is privacy-sensitive and the
        // password is secret (AL-FR-152).
        wifi_peap_request_t req = {
            .wpa3 = event->data.wifi_connect_peap.security ==
                    UI_WIFI_SEC_WPA3_ENTERPRISE,
            .ca_mode = event->data.wifi_connect_peap.ca_mode,
            .auto_connect = event->data.wifi_connect_peap.auto_connect,
        };
        strlcpy(req.ssid, event->data.wifi_connect_peap.ssid,
                sizeof(req.ssid));
        strlcpy(req.identity, event->data.wifi_connect_peap.identity,
                sizeof(req.identity));
        strlcpy(req.password, event->data.wifi_connect_peap.password,
                sizeof(req.password));
        strlcpy(req.ca_path, event->data.wifi_connect_peap.ca_path,
                sizeof(req.ca_path));
        if (wifi_manager_connect_peap(&req) != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue PEAP connect request");
        }
        memset(&req, 0, sizeof(req));
        break;
    }

    case UI_APP_ACTION_WIFI_CONNECT_TLS: {
        // Never log the payload: the outer identity is privacy-sensitive
        // (AL-FR-152). There is no password on this path — the private key was
        // decrypted at import and lives in the encrypted identity store.
        wifi_tls_request_t req = {
            .wpa3 = event->data.wifi_connect_tls.security ==
                    UI_WIFI_SEC_WPA3_ENTERPRISE,
            .ca_mode = event->data.wifi_connect_tls.ca_mode,
            .auto_connect = event->data.wifi_connect_tls.auto_connect,
        };
        strlcpy(req.ssid, event->data.wifi_connect_tls.ssid, sizeof(req.ssid));
        strlcpy(req.identity, event->data.wifi_connect_tls.identity,
                sizeof(req.identity));
        strlcpy(req.ca_path, event->data.wifi_connect_tls.ca_path,
                sizeof(req.ca_path));
        esp_err_t tls_ret = wifi_manager_connect_tls(&req);
        if (tls_ret != ESP_OK) {
            // Name the actual reason: "failed to queue" is only true for
            // ESP_FAIL (queue full). ESP_ERR_NOT_FOUND means no certificate is
            // stored for this network, and ESP_ERR_INVALID_ARG means the
            // request itself was malformed — three very different problems that
            // must not all read as a transient queueing hiccup.
            ESP_LOGW(TAG, "EAP-TLS connect request rejected (%s)",
                     esp_err_to_name(tls_ret));
        }
        memset(&req, 0, sizeof(req));
        break;
    }

    case UI_APP_ACTION_WIFI_PFX_IMPORT:
        // The PFX password is secret and must never be logged (S5-FR-019/021).
        {
            esp_err_t pfx_ret = wifi_manager_import_pfx(
                event->data.wifi_pfx_import.path,
                event->data.wifi_pfx_import.password,
                event->data.wifi_pfx_import.ssid);
            if (pfx_ret != ESP_OK) {
                ESP_LOGW(TAG, "certificate import request rejected (%s)",
                         esp_err_to_name(pfx_ret));
            }
        }
        break;

    case UI_APP_ACTION_WIFI_CERT_ACCEPT:
        if (wifi_manager_cert_accept() != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue certificate accept");
        }
        break;

    case UI_APP_ACTION_WIFI_CERT_REJECT:
        if (wifi_manager_cert_reject() != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue certificate reject");
        }
        break;

    case UI_APP_ACTION_WIFI_CA_VALIDATE:
        if (wifi_manager_validate_ca(event->data.wifi_ca_validate.path) !=
            ESP_OK) {
            ESP_LOGW(TAG, "failed to queue CA validation");
        }
        break;

    case UI_APP_ACTION_WIFI_CONNECT_SAVED:
        if (wifi_manager_connect_saved(event->data.wifi_connect.ssid) !=
            ESP_OK) {
            ESP_LOGW(TAG, "failed to queue saved-network connect");
        }
        break;

    case UI_APP_ACTION_WIFI_FORGET:
        if (wifi_manager_forget(event->data.wifi_connect.ssid) != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue network forget");
        }
        break;

    case UI_APP_ACTION_WIFI_DETAILS_OPEN:
        wifi_manager_set_details_visible(true);
        if (wifi_manager_request_details() != ESP_OK) {
            ESP_LOGW(TAG, "failed to queue details request");
        }
        break;

    case UI_APP_ACTION_WIFI_DETAILS_CLOSE:
        wifi_manager_set_details_visible(false);
        break;

    case UI_APP_ACTION_WIFI_SET_AUTO:
        // Per-profile auto-reconnect toggle; quick NVS write, no worker
        // round-trip needed.
        if (wifi_credentials_set_auto_connect(
                event->data.wifi_connect.ssid,
                event->data.wifi_connect.auto_connect) != ESP_OK) {
            ESP_LOGW(TAG, "failed to update auto-reconnect setting");
        }
        break;

    case UI_APP_ACTION_TIME_DISPLAY_TOGGLE:
        if (toggle_time_display() != ESP_OK) {
            ESP_LOGW(TAG, "failed to toggle time display");
        }
        break;

    default:
        ESP_LOGW(TAG, "unhandled UI action %d", (int)event->action);
        break;
    }
}

static void app_ui_action_task(void *arg)
{
    (void)arg;
    ui_app_action_event_t event;

    for (;;) {
        if (xQueueReceive(s_ui_action_queue, &event, portMAX_DELAY) == pdTRUE) {
            handle_ui_action(&event, NULL);
            // Some payloads carry secrets (UI_APP_ACTION_WIFI_CONNECT);
            // do not leave them behind in stack memory.
            memset(&event, 0, sizeof(event));
        }
    }
}

static void enqueue_ui_action(const ui_app_action_event_t *event, void *ctx)
{
    (void)ctx;

    if (event == NULL || s_ui_action_queue == NULL) {
        ESP_LOGW(TAG, "UI action dropped before action queue was ready");
        return;
    }

    /* The UI navigates immediately after its Back callback returns. Stop Koch
     * here so its generation is invalidated and queued audio is aborted before
     * the old screen disappears; the queued action still refreshes UI state. */
    if (event->action == UI_APP_ACTION_RECEIVE_STOP &&
        app_router_get_mode() == APP_MODE_KOCH_GAME) {
        esp_err_t ret = app_router_set_mode(APP_MODE_IDLE);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "failed to stop Koch game before navigation (%s)",
                     esp_err_to_name(ret));
        }
    }

    if (xQueueSend(s_ui_action_queue, event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "UI action queue full - action %d dropped", (int)event->action);
    }
}

// Battery monitor
// Polls ADC every CONFIG_BATTERY_MONITOR_INTERVAL_MS and posts UI_EVENT_BATTERY_UPDATE.
// Posts UI_EVENT_LOW_BATTERY if voltage drops below CONFIG_BATTERY_LOW_THRESHOLD_MV.
// On Elecrow the displayed percentage and the low state come from the battery
// estimator instead (estimator-spec.md); the voltage threshold is not used,
// and the STC8 is read at least every BATTERY_ESTIMATOR_SAMPLE_MS so the
// estimator can take a median of each minute (SE-FR-018).

#if CONFIG_APP_BOARD_ELECROW
#define BATTERY_ESTIMATE_RTC_MAGIC 0x32534542u  // "BES2", persist version 2
#define BATTERY_ESTIMATE_NVS_NAMESPACE "bat_est"
#define BATTERY_ESTIMATE_NVS_KEY "ppb"
#define BATTERY_ESTIMATE_NVS_STATE_KEY "state"
// A version 1 record is the first 24 bytes of the version 2 layout.
#define BATTERY_ESTIMATE_V1_BYTES 24u
// NVS is also rewritten at this interval, so the save time of a power-off
// is at most this old (SE-FR-020); RTC memory follows every step.
#define BATTERY_ESTIMATE_NVS_REFRESH_MS (10u * 60u * 1000u)
#define BATTERY_ESTIMATE_RTC_STALE_S 60

// The estimate survives deep sleep in RTC memory (SE-FR-011) and power-off in
// NVS (SE-FR-012), with its save time; the start reconciliation subtracts the
// drain of the time off or asleep (SE-FR-020).
typedef struct {
    uint32_t magic;
    battery_estimator_persist_t state;
} battery_estimate_rtc_t;

static RTC_DATA_ATTR battery_estimate_rtc_t s_battery_estimate_rtc;
static portMUX_TYPE s_battery_estimate_rtc_lock = portMUX_INITIALIZER_UNLOCKED;
// Set on entry to deep sleep: the monitor no longer overwrites the record.
static volatile bool s_battery_estimate_sleeping;

// STC8 voltage read by the start check before the display, on battery, or 0.
static uint32_t s_battery_start_mv;

typedef enum {
    BATTERY_RESTORED_NONE = 0,
    BATTERY_RESTORED_RTC,
    BATTERY_RESTORED_NVS,
    BATTERY_RESTORED_LEGACY,
} battery_restored_t;

static const char *battery_restored_name(battery_restored_t source)
{
    switch (source) {
    case BATTERY_RESTORED_RTC: return "rtc";
    case BATTERY_RESTORED_NVS: return "nvs";
    case BATTERY_RESTORED_LEGACY: return "legacy";
    default: return "none";
    }
}

static const char *battery_rest_name(battery_estimator_rest_t rest)
{
    switch (rest) {
    case BATTERY_ESTIMATOR_REST_AGREED: return "agreed";
    case BATTERY_ESTIMATOR_REST_RAISED: return "raised";
    case BATTERY_ESTIMATOR_REST_LOWERED: return "lowered";
    default: return "none";
    }
}

// The start record (SE-FR-020 item 6), kept for the power-test log.
static char s_battery_start_record[256];
static volatile bool s_battery_start_record_valid;

static int64_t battery_estimate_now_epoch(void)
{
    return board_rtc_time_is_valid() ? (int64_t)time(NULL) : 0;
}

static bool battery_estimate_load_nvs_state(battery_estimator_persist_t *state)
{
    *state = (battery_estimator_persist_t){0};
    nvs_handle_t handle;
    if (nvs_open(BATTERY_ESTIMATE_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;
    size_t state_size = sizeof(*state);
    esp_err_t ret = nvs_get_blob(handle, BATTERY_ESTIMATE_NVS_STATE_KEY, state, &state_size);
    nvs_close(handle);
    return ret == ESP_OK &&
           (state_size == sizeof(*state) || state_size == BATTERY_ESTIMATE_V1_BYTES);
}

static bool battery_estimate_save_nvs_state(const battery_estimator_persist_t *state)
{
    nvs_handle_t handle;
    if (nvs_open(BATTERY_ESTIMATE_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_blob(handle, BATTERY_ESTIMATE_NVS_STATE_KEY, state, sizeof(*state)) ==
                  ESP_OK &&
              nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

static battery_restored_t battery_estimate_restore_stored(battery_estimator_t *estimator,
                                                          battery_estimator_persist_t *record)
{
    *record = (battery_estimator_persist_t){0};
    if (esp_reset_reason() == ESP_RST_DEEPSLEEP &&
        s_battery_estimate_rtc.magic == BATTERY_ESTIMATE_RTC_MAGIC) {
        if (battery_estimator_restore_persisted(estimator, &s_battery_estimate_rtc.state)) {
            *record = s_battery_estimate_rtc.state;
            ESP_LOGI(TAG, "Battery estimate restored after deep sleep: %ld per mille",
                     (long)(s_battery_estimate_rtc.state.estimate_ppb / 1000000));
            return BATTERY_RESTORED_RTC;
        }
        ESP_LOGW(TAG, "Ignoring incompatible retained battery-estimator state");
    }
    battery_estimator_persist_t state;
    if (battery_estimate_load_nvs_state(&state) &&
        battery_estimator_restore_persisted(estimator, &state)) {
        *record = state;
        ESP_LOGI(TAG, "Battery estimator state restored from NVS: %ld per mille reason=%u",
                 (long)(state.estimate_ppb / 1000000), (unsigned)state.sleep_reason);
        return BATTERY_RESTORED_NVS;
    }
    nvs_handle_t handle;
    int64_t stored = 0;
    if (nvs_open(BATTERY_ESTIMATE_NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        esp_err_t ret = nvs_get_i64(handle, BATTERY_ESTIMATE_NVS_KEY, &stored);
        nvs_close(handle);
        if (ret == ESP_OK) {
            battery_estimator_restore(estimator, stored);
            ESP_LOGI(TAG, "Battery estimate restored from NVS: %ld per mille",
                     (long)(stored / 1000000));
            return BATTERY_RESTORED_LEGACY;
        }
    }
    return BATTERY_RESTORED_NONE;
}

static void battery_estimate_start(battery_estimator_t *estimator)
{
    battery_estimator_init(estimator);
    battery_estimator_persist_t record;
    battery_restored_t restored = battery_estimate_restore_stored(estimator, &record);
    if (restored == BATTERY_RESTORED_NONE) {
        ESP_LOGI(TAG, "No stored battery estimate; first value from voltage after 60 s");
        snprintf(s_battery_start_record, sizeof(s_battery_start_record),
                 "source=none stc8_mv=%lu", (unsigned long)s_battery_start_mv);
        s_battery_start_record_valid = true;
        return;
    }
    // SE-FR-020: the drain of the time off or asleep, then the rested band.
    // The save time is at most one step old in RTC memory or after a sleep
    // entry, at most the NVS refresh interval after a power-off.
    battery_estimator_start_t start = {
        .elapsed_s = -1,
        .rest_s = -1,
        .asleep = record.asleep,
        .on_battery = s_battery_start_mv != 0,
        .voltage_mv = s_battery_start_mv,
    };
    int64_t now = battery_estimate_now_epoch();
    if (now > 0 && record.saved_epoch_s > 0 && now >= record.saved_epoch_s) {
        start.elapsed_s = now - record.saved_epoch_s;
        int64_t stale_s = restored == BATTERY_RESTORED_NVS && !record.asleep
                              ? BATTERY_ESTIMATE_NVS_REFRESH_MS / 1000
                              : BATTERY_ESTIMATE_RTC_STALE_S;
        start.rest_s = start.elapsed_s - stale_s;
    }
    battery_estimator_start_result_t result;
    battery_estimator_reconcile_start(estimator, &start, &result);
    snprintf(s_battery_start_record, sizeof(s_battery_start_record),
             "source=%s elapsed_s=%lld rest_s=%lld asleep=%d stc8_mv=%lu before_pm=%ld "
             "drain_pm=%ld band_pm=%ld-%ld rest=%s after_pm=%ld displayed=%u",
             battery_restored_name(restored), (long long)start.elapsed_s,
             (long long)start.rest_s, start.asleep ? 1 : 0,
             (unsigned long)s_battery_start_mv, (long)(result.before_ppb / 1000000),
             (long)(result.drain_ppb / 1000000), (long)(result.rest_low_ppb / 1000000),
             (long)(result.rest_high_ppb / 1000000), battery_rest_name(result.rest),
             (long)(result.after_ppb / 1000000), (unsigned)estimator->displayed);
    s_battery_start_record_valid = true;
    ESP_LOGI(TAG, "fmt=1 event=battery_start %s", s_battery_start_record);
    // The start check let the device start although the stored state says
    // empty: the voltage disproved it (SE-FR-017, findings F1/F2).
    if (s_battery_start_mv != 0 &&
        (estimator->empty || estimator->displayed == 0)) {
        long before = (long)(estimator->estimate_ppb / 1000000);
        battery_estimator_release_empty(estimator, s_battery_start_mv);
        ESP_LOGW(TAG, "fmt=1 event=battery_empty_released stc8_mv=%lu from_per_mille=%ld "
                      "to_per_mille=%ld displayed=%u",
                 (unsigned long)s_battery_start_mv, before,
                 (long)(estimator->estimate_ppb / 1000000), (unsigned)estimator->displayed);
    }
}

// RTC memory follows every step; NVS when the displayed percentage changes
// and every 10 minutes for the save time (about 250 writes per day at most).
static void battery_estimate_store(const battery_estimator_t *estimator,
                                   battery_estimator_persist_t *last_stored,
                                   uint32_t *last_nvs_ms)
{
    if (!estimator->estimate_valid || s_battery_estimate_sleeping) return;
    battery_estimator_persist_t state;
    battery_estimator_export(estimator, &state);
    state.saved_epoch_s = battery_estimate_now_epoch();
    state.asleep = false;
    portENTER_CRITICAL(&s_battery_estimate_rtc_lock);
    s_battery_estimate_rtc.magic = BATTERY_ESTIMATE_RTC_MAGIC;
    s_battery_estimate_rtc.state = state;
    portEXIT_CRITICAL(&s_battery_estimate_rtc_lock);
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    bool refresh = now_ms - *last_nvs_ms >= BATTERY_ESTIMATE_NVS_REFRESH_MS;
    if (!refresh && state.displayed == last_stored->displayed &&
        state.sleep_reason == last_stored->sleep_reason &&
        state.low_start == last_stored->low_start && state.cv == last_stored->cv &&
        state.early_cv == last_stored->early_cv && state.full_seen == last_stored->full_seen &&
        state.charge_profile_valid == last_stored->charge_profile_valid) return;
    if (battery_estimate_save_nvs_state(&state)) {
        *last_stored = state;
        *last_nvs_ms = now_ms;
    }
}

bool app_tasks_battery_start_record(char *out, size_t size)
{
    if (!s_battery_start_record_valid || out == NULL || size == 0) return false;
    snprintf(out, size, "%s", s_battery_start_record);
    return true;
}

// Deep sleep is certain: mark the latest record as asleep with its time, in
// RTC memory and NVS, so a wake or a later power-on counts the sleep drain
// (SE-FR-020).
static void battery_estimate_before_sleep(void)
{
    s_battery_estimate_sleeping = true;
    portENTER_CRITICAL(&s_battery_estimate_rtc_lock);
    bool valid = s_battery_estimate_rtc.magic == BATTERY_ESTIMATE_RTC_MAGIC;
    battery_estimator_persist_t state = s_battery_estimate_rtc.state;
    portEXIT_CRITICAL(&s_battery_estimate_rtc_lock);
    if (!valid || state.version != BATTERY_ESTIMATOR_PERSIST_VERSION) return;
    state.saved_epoch_s = battery_estimate_now_epoch();
    state.asleep = true;
    portENTER_CRITICAL(&s_battery_estimate_rtc_lock);
    s_battery_estimate_rtc.state = state;
    portEXIT_CRITICAL(&s_battery_estimate_rtc_lock);
    if (!battery_estimate_save_nvs_state(&state)) {
        ESP_LOGW(TAG, "Battery estimate sleep record not saved to NVS");
    }
}

// Latest estimator state for the power-test sample log.
static portMUX_TYPE s_battery_estimate_snapshot_lock = portMUX_INITIALIZER_UNLOCKED;
static battery_estimator_t s_battery_estimate_snapshot;
static bool s_battery_estimate_snapshot_valid;

static void battery_estimate_publish_snapshot(const battery_estimator_t *estimator)
{
    portENTER_CRITICAL(&s_battery_estimate_snapshot_lock);
    s_battery_estimate_snapshot = *estimator;
    s_battery_estimate_snapshot_valid = true;
    portEXIT_CRITICAL(&s_battery_estimate_snapshot_lock);
}

bool app_tasks_battery_estimate_snapshot(battery_estimator_t *out)
{
    portENTER_CRITICAL(&s_battery_estimate_snapshot_lock);
    bool valid = s_battery_estimate_snapshot_valid;
    if (valid) *out = s_battery_estimate_snapshot;
    portEXIT_CRITICAL(&s_battery_estimate_snapshot_lock);
    return valid;
}

// A start after a brownout at or below this battery reading is dimmed
// (SE-FR-021). In battery-2026-12-01-a the cell read 3609-3629 mV under load
// when the board browned out; a full battery reads above 4000 mV.
#define BATTERY_LOW_VOLTAGE_START_MV 3700u

// The backlight actually shown, after the automatic limits (AL-FR-089I):
// the estimator's load model follows what the panel draws.
static uint8_t battery_estimate_brightness(void)
{
    return backlight_policy_effective();
}

void app_tasks_battery_empty_start_check(void)
{
#if MORSESCOUT_BATTERY_DIAGNOSTIC
    // The diagnostic must reach SD-card mounting even if retained estimator
    // state would normally send the device back to sleep before display init.
    ESP_LOGW(TAG, "Battery diagnostic: early automatic sleep suppressed");
    return;
#endif
    esp_reset_reason_t reason = esp_reset_reason();
    battery_estimator_boot_t boot =
        reason == ESP_RST_BROWNOUT ? BATTERY_ESTIMATOR_BOOT_BROWNOUT
        : reason == ESP_RST_DEEPSLEEP ? BATTERY_ESTIMATOR_BOOT_DEEP_SLEEP_WAKE
                                      : BATTERY_ESTIMATOR_BOOT_OTHER;
    // The state the estimator will restore: RTC memory after deep sleep,
    // otherwise NVS. The decision applies to every start, so a power-on
    // cannot light the display only to sleep at a stored 0% at once.
    battery_estimator_persist_t state = {0};
    bool have_state = false;
    if (reason == ESP_RST_DEEPSLEEP && s_battery_estimate_rtc.magic == BATTERY_ESTIMATE_RTC_MAGIC) {
        state = s_battery_estimate_rtc.state;
        have_state = true;
    } else {
        have_state = battery_estimate_load_nvs_state(&state);
    }
    bool stored = have_state &&
                  (state.version == 1u || state.version == BATTERY_ESTIMATOR_PERSIST_VERSION) &&
                  state.displayed <= 100;
    int64_t stored_ppb = state.estimate_ppb;
    battery_estimator_sleep_reason_t stored_reason =
        have_state ? (battery_estimator_sleep_reason_t)state.sleep_reason
                   : BATTERY_ESTIMATOR_SLEEP_NONE;
    board_battery_state_t bat = {0};
    bool known = false;
    if (board_init_battery_adc() == ESP_OK) {
        for (int attempt = 0; attempt < 3 && !known; attempt++) {
            known = board_battery_get_state(&bat) == ESP_OK;
            if (!known) vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    // Only a battery voltage can disprove a stored empty: a charging voltage
    // reads above the cell's open-circuit voltage.
    if (known && ((uint8_t)bat.charge_state == BATTERY_ESTIMATOR_STC8_IDLE ||
                  (uint8_t)bat.charge_state == BATTERY_ESTIMATOR_STC8_NOT_CHARGING)) {
        s_battery_start_mv = bat.voltage_mv;
    }
    if (!battery_estimator_stay_asleep(boot, stored, stored_ppb, known,
                                       (uint8_t)bat.charge_state, bat.voltage_mv) &&
        !battery_estimator_stay_asleep_reason(boot, stored_reason, known,
                                              (uint8_t)bat.charge_state, bat.voltage_mv)) {
        // Do not restart into the brownout (SE-FR-021): after a brownout, or
        // a wake from a low-voltage sleep, a battery that reads low starts
        // with the backlight limited until USB. A healthy power-up can also
        // report a brownout, so a high reading starts normally.
        bool on_battery = known && s_battery_start_mv != 0;
        bool after_low_voltage =
            reason == ESP_RST_BROWNOUT ||
            stored_reason == BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE;
        bool dimmed = on_battery && after_low_voltage &&
                      bat.voltage_mv <= BATTERY_LOW_VOLTAGE_START_MV;
        if (dimmed) backlight_policy_set_low_voltage(true);
        ESP_LOGI(TAG, "fmt=1 event=battery_empty_start reset=%d stc8=%s charge_state=%u "
                      "stc8_mv=%lu decision=%s", (int)reason, known ? "ok" : "unread",
                 (unsigned)bat.charge_state, (unsigned long)bat.voltage_mv,
                 dimmed ? "start_dimmed" : "start");
        return;
    }
    ESP_LOGW(TAG, "fmt=1 event=battery_empty_start reset=%d stc8_mv=%lu charge_state=%u "
                  "decision=sleep (battery empty; connect USB to start)",
             (int)reason, (unsigned long)bat.voltage_mv, (unsigned)bat.charge_state);
    // Carry the stored state into RTC memory, so the next wake decides from
    // it again. Never write 0% or "empty" here: a brownout says nothing about
    // the charge (finding F1). Without a stored reason, record unsafe
    // voltage, which the next start revalidates against the voltage.
    if (!have_state) {
        state = (battery_estimator_persist_t){
            .version = BATTERY_ESTIMATOR_PERSIST_VERSION,
            // Not restorable: the estimator then starts from NVS or voltage.
            .displayed = BATTERY_ESTIMATOR_DISPLAY_UNKNOWN,
        };
    }
    if (state.sleep_reason == BATTERY_ESTIMATOR_SLEEP_NONE) {
        state.sleep_reason = BATTERY_ESTIMATOR_SLEEP_UNSAFE_VOLTAGE;
    }
    // Keep the save time: from there the next start counts the drain, now
    // at the deep-sleep rate (SE-FR-020).
    state.version = BATTERY_ESTIMATOR_PERSIST_VERSION;
    state.asleep = true;
    s_battery_estimate_rtc.magic = BATTERY_ESTIMATE_RTC_MAGIC;
    s_battery_estimate_rtc.state = state;
    esp_err_t ret = board_deep_sleep_before_display();
    ESP_LOGE(TAG, "Empty-battery deep sleep failed (%s); starting normally",
             esp_err_to_name(ret));
}
#else
bool app_tasks_battery_estimate_snapshot(battery_estimator_t *out)
{
    (void)out;
    return false;
}

bool app_tasks_battery_start_record(char *out, size_t size)
{
    (void)out;
    (void)size;
    return false;
}

static void battery_estimate_before_sleep(void)
{
}

void app_tasks_battery_empty_start_check(void)
{
}
#endif

typedef enum {
    BATTERY_VERDICT_UNKNOWN = 0,
    BATTERY_VERDICT_CHARGING = 1,
    BATTERY_VERDICT_NOT_CHARGING = 2,
} battery_verdict_t;

// Preserve only the voltage baseline across deep sleep. Charging state is
// deliberately re-established from fresh samples after every wake because USB
// may have been connected or removed while the firmware was not running.
static RTC_DATA_ATTR uint16_t s_battery_baseline_min_rtc;

typedef struct {
    uint32_t bucket_sum_mv;
    uint16_t bucket_samples;
    TickType_t bucket_started_at;
    uint16_t bucket_history_mv[BATTERY_TREND_HISTORY_COUNT];
    uint8_t history_count;
    uint8_t history_next;
    // Lowest averaged bucket since power-on, reset at each not-charging
    // verdict so a rise must accumulate anew from the unplug point.
    uint16_t baseline_min_mv;
    battery_verdict_t verdict;
    uint8_t charge_confirm_windows;
} battery_trend_t;

static void battery_trend_set_baseline(battery_trend_t *trend, uint16_t baseline_mv)
{
    trend->baseline_min_mv = baseline_mv;
    s_battery_baseline_min_rtc = baseline_mv;
}

// history_next points one past the newest entry; age 0 = newest bucket.
static int32_t battery_trend_buckets_ago(const battery_trend_t *trend, uint8_t age)
{
    uint8_t index = (uint8_t)((trend->history_next +
                               BATTERY_TREND_HISTORY_COUNT - 1U - age) %
                              BATTERY_TREND_HISTORY_COUNT);
    return trend->bucket_history_mv[index];
}

static void battery_trend_set_verdict(battery_trend_t *trend,
                                      battery_verdict_t verdict,
                                      const char *reason)
{
    if (trend->verdict != verdict) {
        const char *verdict_name = "UNKNOWN";
        if (verdict == BATTERY_VERDICT_CHARGING) {
            verdict_name = "LIKELY CHARGING";
        } else if (verdict == BATTERY_VERDICT_NOT_CHARGING) {
            verdict_name = "NOT CHARGING";
        }
        ESP_LOGI(TAG, "Battery charging heuristic: %s (%s)",
                 verdict_name, reason);
    }
    trend->verdict = verdict;
}

// Voltage-only charging heuristic for the title-bar icon; occasional
// misclassification is acceptable. Rules, in priority order per bucket:
//  - fast drop between adjacent buckets -> unplugged (load moved to boost path)
//  - sustained decline below recent maximum -> discharging (checked before the
//    rise rules so a stale baseline cannot pin the verdict at charging)
//  - strong cumulative rise above the running-minimum baseline -> charging
//    with no slope requirement; catches plug-in steps split across samples
//    and the slow CC ramp of a device that booted with the charger attached
//    (this heuristic runs only where charger status is unknown, i.e. the
//    WaveShare board, where plug/unplug usually reboots the board, so
//    boot-on-charger is the normal post-plug state and must be detectable
//    without a step; Elecrow keeps running across plug/unplug and uses the
//    STC8 charge state instead)
//  - two consecutive rising windows above the baseline -> likely charging;
//    individual buckets may dip because the loaded ADC reading is noisy, so
//    only the cumulative window rise is required
//  - near-full and flat while still unknown -> on external power since boot;
//    a discharging cell sags under the display load, a charger in CV holds
//    it (unknown-gated so it cannot flap against the event-driven rules)
// Deliberately bucket-averaged only: an earlier version also compared raw,
// unaveraged consecutive poll samples for an "instant step" (+-50 mV over one
// 2 s poll). A field trace at rest on this board's divider (charger attached,
// idle) showed single-poll deltas of 30-40+ mV routinely and occasionally
// >=50 mV purely from ADC/ripple noise, which flipped the verdict to
// NOT_CHARGING and reseeded the baseline from that same noisy sample - setting
// up a spurious CHARGING latch a few buckets later when the reading merely
// returned to its normal band. The 30 s bucket average stayed within a 6 mV
// band over several minutes in the same trace, so all detection now runs on
// bucket data only; this costs up to one bucket (~30 s) of latency but removes
// that false-trigger path entirely.
// A not-charging verdict resets the baseline to the current bucket so the
// next charge detection must accumulate a fresh rise. A confirmed charging
// verdict remains latched until a voltage drop indicates discharge/unplug; it
// is not retained across boot or deep sleep.
static bool battery_trend_update(battery_trend_t *trend, uint32_t voltage_mv)
{
    TickType_t now = xTaskGetTickCount();

    if (trend->bucket_samples == 0U) {
        trend->bucket_started_at = now;
    }

    trend->bucket_sum_mv += voltage_mv;
    trend->bucket_samples++;
    if ((now - trend->bucket_started_at) <
        pdMS_TO_TICKS(BATTERY_TREND_BUCKET_MS)) {
        return trend->verdict == BATTERY_VERDICT_CHARGING;
    }

    uint16_t bucket_average =
        (uint16_t)(trend->bucket_sum_mv / trend->bucket_samples);
    trend->bucket_sum_mv = 0;
    trend->bucket_samples = 0;
    trend->bucket_started_at = now;

    trend->bucket_history_mv[trend->history_next] = bucket_average;
    trend->history_next =
        (uint8_t)((trend->history_next + 1U) % BATTERY_TREND_HISTORY_COUNT);
    if (trend->history_count < BATTERY_TREND_HISTORY_COUNT) {
        trend->history_count++;
    }

    if (trend->baseline_min_mv == 0U ||
        bucket_average < trend->baseline_min_mv) {
        battery_trend_set_baseline(trend, bucket_average);
    }

    if (trend->history_count < 2U) {
        return trend->verdict == BATTERY_VERDICT_CHARGING;
    }

    int32_t newest = bucket_average;
    int32_t previous_bucket = battery_trend_buckets_ago(trend, 1);
    int32_t older_min = INT32_MAX;
    int32_t older_max = INT32_MIN;
    for (uint8_t age = 1; age < trend->history_count; age++) {
        int32_t value = battery_trend_buckets_ago(trend, age);
        if (value < older_min) {
            older_min = value;
        }
        if (value > older_max) {
            older_max = value;
        }
    }

    if (previous_bucket - newest >= BATTERY_UNPLUG_STEP_MV) {
        battery_trend_set_verdict(trend, BATTERY_VERDICT_NOT_CHARGING,
                                  "fast drop");
        battery_trend_set_baseline(trend, bucket_average);
        trend->charge_confirm_windows = 0;
    } else if (older_max - newest >= BATTERY_DISCHARGE_FALL_MV) {
        battery_trend_set_verdict(trend, BATTERY_VERDICT_NOT_CHARGING,
                                  "sustained decline");
        battery_trend_set_baseline(trend, bucket_average);
        trend->charge_confirm_windows = 0;
    } else if (newest - (int32_t)trend->baseline_min_mv >=
               BATTERY_CHARGE_STRONG_RISE_MV) {
        battery_trend_set_verdict(trend, BATTERY_VERDICT_CHARGING,
                                  "rise above baseline");
        trend->charge_confirm_windows = BATTERY_CHARGE_CONFIRM_WINDOWS;
    } else {
        bool rising_window = false;
        if (trend->history_count >= BATTERY_CHARGE_WINDOW_BUCKETS &&
            newest - (int32_t)trend->baseline_min_mv >=
                BATTERY_CHARGE_BASELINE_RISE_MV) {
            int32_t window_start = battery_trend_buckets_ago(
                trend, BATTERY_CHARGE_WINDOW_BUCKETS - 1U);
            rising_window =
                newest - window_start >= BATTERY_CHARGE_WINDOW_RISE_MV;
        }

        if (rising_window) {
            if (trend->charge_confirm_windows < BATTERY_CHARGE_CONFIRM_WINDOWS) {
                trend->charge_confirm_windows++;
            }
            if (trend->charge_confirm_windows >= BATTERY_CHARGE_CONFIRM_WINDOWS) {
                battery_trend_set_verdict(trend, BATTERY_VERDICT_CHARGING,
                                          "confirmed voltage rise");
            }
        } else {
            if (trend->verdict != BATTERY_VERDICT_CHARGING) {
                trend->charge_confirm_windows = 0;
            }
            if (trend->verdict == BATTERY_VERDICT_UNKNOWN &&
                trend->history_count >= BATTERY_FULL_STEADY_BUCKETS) {
                bool steady_full = true;
                for (uint8_t age = 0; age < BATTERY_FULL_STEADY_BUCKETS; age++) {
                    if (battery_trend_buckets_ago(trend, age) <
                        BATTERY_FULL_STEADY_MV) {
                        steady_full = false;
                        break;
                    }
                }
                int32_t steady_start = battery_trend_buckets_ago(
                    trend, BATTERY_FULL_STEADY_BUCKETS - 1U);
                if (steady_full &&
                    steady_start - newest <= BATTERY_FULL_STEADY_SAG_MV) {
                    battery_trend_set_verdict(trend, BATTERY_VERDICT_CHARGING,
                                              "steady near-full");
                    trend->charge_confirm_windows =
                        BATTERY_CHARGE_CONFIRM_WINDOWS;
                }
            }
        }
    }

    ESP_LOGI(TAG,
             "Battery trend: %ld mV now, min %ld / max %ld over prior %u buckets, "
             "baseline %u mV, verdict=%d",
             (long)newest, (long)older_min, (long)older_max,
             (unsigned)(trend->history_count - 1U),
             (unsigned)trend->baseline_min_mv, (int)trend->verdict);
    return trend->verdict == BATTERY_VERDICT_CHARGING;
}

static void battery_monitor_task(void *arg)
{
    (void)arg;
    system_config_battery_t tuning = { CONFIG_BATTERY_MONITOR_INTERVAL_MS,
                                       CONFIG_BATTERY_LOW_THRESHOLD_MV,
                                       BATTERY_LOW_CLEAR_HYSTERESIS_MV };
    const system_config_t *config = system_config_get();
    if (config != NULL) {
        tuning = config->operational.battery;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_battery source=%s poll_ms=%d low_threshold_mv=%d low_clear_hysteresis_mv=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_BATTERY) ?
                 "spiflash" : "compiled",
             tuning.poll_ms, tuning.low_threshold_mv,
             tuning.low_clear_hysteresis_mv);

    board_battery_state_t bat = {0};
    battery_trend_t trend = {0};
    bool low_warned = false;
    bool displayed_percent_valid = false;
    uint8_t displayed_percent = 0;
    bool last_likely_charging = false;
    bool last_low_battery = false;
    bool critical_battery = false;
    bool last_critical_battery = false;
    bool last_ui_state_valid = false;
    TickType_t last_ui_update = 0;
    TickType_t last_battery_log = 0;
    uint32_t consecutive_read_failures = 0;

    // Carry the baseline across deep sleep so a charger connected while asleep
    // can register as a rise. The verdict always starts unknown after wake.
    trend.baseline_min_mv = s_battery_baseline_min_rtc;
    uint32_t poll_ms = (uint32_t)tuning.poll_ms;

#if CONFIG_APP_BOARD_ELECROW
    // The estimator's thresholds come from the measured voltage curve; the
    // configured voltage threshold cannot be reached on this board (D4).
    if (poll_ms > BATTERY_ESTIMATOR_SAMPLE_MS) poll_ms = BATTERY_ESTIMATOR_SAMPLE_MS;
    ESP_LOGI(TAG, "fmt=1 event=battery_estimator board=elecrow poll_ms=%lu "
                  "low_threshold_mv=ignored low_clear_hysteresis_mv=ignored",
             (unsigned long)poll_ms);
    battery_estimator_t estimator;
    battery_estimate_start(&estimator);
    battery_estimator_persist_t last_stored = { .displayed = estimator.displayed };
    if (estimator.estimate_valid) battery_estimator_export(&estimator, &last_stored);
    // The first step after start writes NVS, so a power-off saves the
    // reconciled estimate and the new time.
    uint32_t last_nvs_ms = (uint32_t)(esp_timer_get_time() / 1000) -
                           BATTERY_ESTIMATE_NVS_REFRESH_MS;
    battery_estimator_anchor_t last_anchor = estimator.anchor;
    bool safety_load_reduced = false;
#endif

    for (;;) {
        esp_err_t ret = board_battery_get_state_with_threshold(
            &bat, (uint32_t)tuning.low_threshold_mv);
        if (ret == ESP_OK) {
            if (consecutive_read_failures > 0U) {
                ESP_LOGI(TAG, "Battery telemetry recovered after %lu failed reads",
                         (unsigned long)consecutive_read_failures);
                consecutive_read_failures = 0;
            }
            bool likely_charging =
                bat.charger_status_known
                    ? bat.charge_state == BOARD_BATTERY_CHARGE_CHARGING
                    : battery_trend_update(&trend, bat.voltage_mv);
#if CONFIG_APP_BOARD_ELECROW
            battery_estimator_input_t estimator_input = {
                .now_ms = (uint32_t)(esp_timer_get_time() / 1000),
                .stc8_mv = bat.voltage_mv,
                .charge_state = (uint8_t)bat.charge_state,
                .brightness_percent = battery_estimate_brightness(),
                .wifi_on = wifi_manager_is_enabled(),
                .load_reduced = safety_load_reduced,
            };
            battery_estimator_step(&estimator, &estimator_input);
            bool diagnostic_sleep_suppressed = false;
            if (estimator.safety_state == BATTERY_ESTIMATOR_SAFETY_RECHECK &&
                !safety_load_reduced) {
                backlight_policy_set_safety_off(true);
                esp_err_t wifi_ret = wifi_manager_prepare_sleep();
                if (wifi_ret != ESP_OK) {
                    ESP_LOGW(TAG, "Battery safety recheck could not quiesce Wi-Fi (%s)",
                             esp_err_to_name(wifi_ret));
                }
                safety_load_reduced = true;
                ESP_LOGW(TAG, "fmt=1 event=battery_telemetry_conflict action=reduce_load");
            } else if (safety_load_reduced &&
                       estimator.safety_state == BATTERY_ESTIMATOR_SAFETY_NONE) {
                // The voltage recovered without the load: come back dimmed
                // until USB, so the same load does not brown out (SE-FR-021).
                backlight_policy_set_low_voltage(true);
                backlight_policy_set_safety_off(false);
                wifi_manager_resume_after_sleep();
                safety_load_reduced = false;
                ESP_LOGI(TAG, "fmt=1 event=battery_telemetry_conflict action=recovered");
            }
            battery_estimate_store(&estimator, &last_stored, &last_nvs_ms);
            battery_estimate_publish_snapshot(&estimator);
            // Battery brightness limits from the displayed charge (AL-FR-089I).
            backlight_policy_set_battery(
                estimator.source == BATTERY_ESTIMATOR_SOURCE_BATTERY,
                estimator.displayed != BATTERY_ESTIMATOR_DISPLAY_UNKNOWN,
                estimator.displayed);
            // Until the first estimate exists the indicator keeps its unknown
            // state (SE-FR-012).
            if (estimator.displayed != BATTERY_ESTIMATOR_DISPLAY_UNKNOWN) {
                displayed_percent = estimator.displayed;
                displayed_percent_valid = true;
            }
            bat.low_battery = displayed_percent_valid &&
                              estimator.low != BATTERY_ESTIMATOR_LOW_NONE;
            critical_battery = displayed_percent_valid &&
                               estimator.low == BATTERY_ESTIMATOR_LOW_CRITICAL;
            bool low_cleared = !bat.low_battery;
            // Sleep at empty through the normal sleep path, retried every
            // 10 s by the estimator while the device stays awake (SE-FR-016).
            if (estimator.sleep_request_now) {
#if MORSESCOUT_BATTERY_DIAGNOSTIC
                diagnostic_sleep_suppressed = true;
                ESP_LOGW(TAG, "fmt=1 event=battery_sleep_suppressed stc8_mv=%lu "
                              "median_mv=%lu displayed=%u reason=%u safety=%u",
                         (unsigned long)bat.voltage_mv,
                         (unsigned long)estimator.median_mv,
                         (unsigned)estimator.displayed,
                         (unsigned)estimator.sleep_reason,
                         (unsigned)estimator.safety_state);
                battery_diagnostic_record_event("battery_sleep_suppressed",
                                                "automatic sleep request blocked");
                // A safety recheck deliberately removed the display and C6
                // load. Restore normal operation after recording its verdict;
                // otherwise the diagnostic would reproduce only a black screen.
                if (safety_load_reduced) {
                    backlight_policy_set_safety_off(false);
                    wifi_manager_resume_after_sleep();
                    safety_load_reduced = false;
                }
#else
                ESP_LOGW(TAG, "fmt=1 event=battery_sleep stc8_mv=%lu median_mv=%lu "
                              "displayed=%u reason=%u action=sleep",
                         (unsigned long)bat.voltage_mv, (unsigned long)estimator.median_mv,
                         (unsigned)estimator.displayed, (unsigned)estimator.sleep_reason);
                ui_app_action_event_t action = { .action = UI_APP_ACTION_SLEEP };
                enqueue_ui_action(&action, NULL);
#endif
            }
            battery_diagnostic_record_battery(
                &bat, &estimator, estimator_input.brightness_percent,
                safety_load_reduced, diagnostic_sleep_suppressed);
#else
            bool low_cleared = !bat.low_battery &&
                               bat.voltage_mv >= (uint32_t)(tuning.low_threshold_mv +
                                                            tuning.low_clear_hysteresis_mv);
            if (bat.charger_status_known &&
                bat.charge_state == BOARD_BATTERY_CHARGE_FULL) {
                // The STC8 reports charge completion independently of its
                // voltage-derived percentage estimate. Reflect that definitive
                // state immediately instead of leaving a full battery at 95%.
                displayed_percent = 100U;
                displayed_percent_valid = true;
            } else if (!displayed_percent_valid) {
                displayed_percent = bat.estimated_percent;
                displayed_percent_valid = true;
            } else if (bat.estimated_percent > displayed_percent) {
                uint8_t difference = bat.estimated_percent - displayed_percent;
                displayed_percent += difference > BATTERY_UI_MAX_STEP_PERCENT
                                         ? BATTERY_UI_MAX_STEP_PERCENT
                                         : difference;
            } else if (bat.estimated_percent < displayed_percent) {
                uint8_t difference = displayed_percent - bat.estimated_percent;
                displayed_percent -= difference > BATTERY_UI_MAX_STEP_PERCENT
                                         ? BATTERY_UI_MAX_STEP_PERCENT
                                         : difference;
            }
#endif
            TickType_t now = xTaskGetTickCount();
            bool charging_changed = !last_ui_state_valid ||
                                    likely_charging != last_likely_charging;
            bool low_changed = !last_ui_state_valid ||
                               bat.low_battery != last_low_battery ||
                               critical_battery != last_critical_battery;
            bool ui_refresh_due = !last_ui_state_valid ||
                                  (now - last_ui_update) >=
                                      pdMS_TO_TICKS(BATTERY_UI_REFRESH_MS);

            // State transitions are published immediately; unchanged battery
            // telemetry is coalesced to a periodic refresh.
            if (displayed_percent_valid &&
                (charging_changed || low_changed || ui_refresh_due)) {
                ui_event_t evt = {
                    .type = UI_EVENT_BATTERY_UPDATE,
                    .data = {
                        .battery = {
                            .voltage_mv = bat.voltage_mv,
                            .estimated_percent = displayed_percent,
                            .low_battery = bat.low_battery,
                            .critical_battery = critical_battery,
                            .likely_charging = likely_charging,
                        },
                    },
                };
                ui_event_post(&evt);
                last_ui_update = now;
                last_likely_charging = likely_charging;
                last_low_battery = bat.low_battery;
                last_critical_battery = critical_battery;
                last_ui_state_valid = true;
            }

            if (bat.low_battery && !low_warned) {
                ui_event_t low_evt = { .type = UI_EVENT_LOW_BATTERY };
                ui_event_post(&low_evt);
                ESP_LOGW(TAG, "LOW BATTERY: %lu mV (~%u%%)",
                         bat.voltage_mv, bat.estimated_percent);
                low_warned = true;
            } else if (low_cleared) {
                low_warned = false;
            }

#if CONFIG_APP_BOARD_ELECROW
            // SE-FR-014: estimate, model input and the last anchor, logged once
            // a minute and whenever the power source or the anchor changes.
            bool anchor_changed = estimator.anchor != last_anchor;
            if (charging_changed || low_changed || anchor_changed || last_battery_log == 0 ||
                (now - last_battery_log) >= pdMS_TO_TICKS(BATTERY_LOG_INTERVAL_MS)) {
                char bound[8] = "none";
                if (estimator.bound_percent <= 100U) {
                    snprintf(bound, sizeof(bound), "%u%%", (unsigned)estimator.bound_percent);
                }
                // No median until a whole minute from one power source.
                char median[16] = "none";
                if (estimator.median_mv != 0U) {
                    snprintf(median, sizeof(median), "%lu",
                             (unsigned long)estimator.median_mv);
                }
                ESP_LOGI(TAG,
                         "Battery: %lu mV median_mv=%s raw=%u%% displayed=%u%% est_permille=%ld "
                         "charge_state=%u model_mw=%lu model_ma=%lu cv_profile=%s "
                         "anchor=%s bound=%s low=%d %s",
                         bat.voltage_mv, median,
                         bat.estimated_percent,
                         (unsigned)estimator.displayed,
                         (long)(estimator.estimate_ppb / 1000000),
                         (unsigned)bat.charge_state, (unsigned long)estimator.model_mw,
                         (unsigned long)estimator.model_ma,
                         !estimator.cv ? "cc" : estimator.early_cv ? "early" : "normal",
                         battery_estimator_anchor_name(estimator.anchor), bound,
                         (int)estimator.low, likely_charging ? "[CHARGING]" : "");
                last_battery_log = now;
                last_anchor = estimator.anchor;
            }
#else
            if (charging_changed || low_changed || last_battery_log == 0 ||
                (now - last_battery_log) >= pdMS_TO_TICKS(BATTERY_LOG_INTERVAL_MS)) {
                ESP_LOGI(TAG, "Battery: %lu mV raw=%u%% displayed=%u%% charge_state=%u %s%s",
                         bat.voltage_mv, bat.estimated_percent, displayed_percent,
                         (unsigned)bat.charge_state,
                         bat.low_battery ? "[LOW]" : "",
                         likely_charging ? "[CHARGING]" : "");
                last_battery_log = now;
            }
#endif
        } else if (ret == ESP_ERR_NOT_SUPPORTED) {
            ESP_LOGW(TAG, "Battery telemetry is not available on this board port");
            vTaskDelete(NULL);
            return;
        } else {
            consecutive_read_failures++;
            if (consecutive_read_failures == 1U ||
                (consecutive_read_failures % 30U) == 0U) {
                ESP_LOGW(TAG,
                         "Battery read failed (%s), consecutive_failures=%lu; "
                         "retaining last valid UI value",
                         esp_err_to_name(ret),
                         (unsigned long)consecutive_read_failures);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(poll_ms));
    }
}

static uint8_t calibrate_volume_pot_percent(uint8_t raw_percent,
                                            int endpoint_deadband_percent)
{
    if (raw_percent <= endpoint_deadband_percent) {
        return 0;
    }
    if (raw_percent >= 100U - endpoint_deadband_percent) {
        return 100;
    }

    uint32_t span = 100U - 2U * (uint32_t)endpoint_deadband_percent;
    uint32_t adjusted = (uint32_t)raw_percent -
                        (uint32_t)endpoint_deadband_percent;
    return (uint8_t)((adjusted * 100U + span / 2U) / span);
}

static void post_device_volume_update(uint8_t volume)
{
    ui_event_t evt = {
        .type = UI_EVENT_DEVICE_VOLUME_UPDATE,
        .data = {
            .device_volume = volume,
        },
    };
    (void)ui_event_post(&evt);
}

static esp_err_t apply_device_volume_from_pot(uint8_t volume)
{
    esp_err_t ret = app_settings_set_device_volume_runtime(volume);
    if (ret == ESP_OK) {
        post_device_volume_update(volume);
    }
    return ret;
}

esp_err_t app_tasks_prepare_startup_volume(void)
{
    esp_err_t settings_ret = app_settings_init();
    if (settings_ret != ESP_OK) {
        ESP_LOGW(TAG, "Application settings init failed (%s); continuing with defaults",
                 esp_err_to_name(settings_ret));
    }

    esp_err_t calibration_ret = app_volume_calibration_init();
    if (calibration_ret != ESP_OK) {
        ESP_LOGW(TAG, "Potentiometer calibration unavailable (%s); using configured mapping",
                 esp_err_to_name(calibration_ret));
    }
    s_startup_volume_prepared = true;

    esp_err_t ret = board_init_volume_pot_adc();
    if (ret != ESP_OK) return ret;

    bool pot_present = false;
    ret = board_volume_pot_detect(&pot_present);
    if (ret != ESP_OK || !pot_present) {
        return ret == ESP_OK ? ESP_ERR_NOT_FOUND : ret;
    }

    system_config_volume_tuning_t tuning = {
        8, VOLUME_MONITOR_INTERVAL_MS, VOLUME_MONITOR_DEADBAND_PERCENT,
        VOLUME_MONITOR_ENDPOINT_DEADBAND_PERCENT, 0, 3300,
    };
    const system_config_t *config = system_config_get();
    if (config != NULL) tuning = config->input_tuning.volume;

    board_volume_pot_sample_t sample = {0};
    ret = board_volume_pot_read_sample_configured(
        &sample, (uint8_t)tuning.samples_per_reading,
        (uint16_t)tuning.minimum_mv, (uint16_t)tuning.maximum_mv);
    if (ret != ESP_OK) return ret;

    uint8_t percent = sample.percent;
    (void)app_volume_calibration_map_raw(sample.raw, &percent);
    uint8_t applied = calibrate_volume_pot_percent(
        percent, tuning.endpoint_deadband_percent);
    ret = apply_device_volume_from_pot(applied);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Startup volume potentiometer: raw %u%% -> %u%%",
                 percent, applied);
    }
    return ret;
}

// Volume potentiometer monitor
// GPIO49 (Elecrow J7 pin 18) is ADC2-CH0. The task maps the pot to codec output volume
// through runtime settings; it does not persist changes to NVS.

static void volume_monitor_task(void *arg)
{
    (void)arg;
    system_config_volume_tuning_t tuning = {
        8, VOLUME_MONITOR_INTERVAL_MS, VOLUME_MONITOR_DEADBAND_PERCENT,
        VOLUME_MONITOR_ENDPOINT_DEADBAND_PERCENT, 0, 3300,
    };
    const system_config_t *config = system_config_get();
    if (config != NULL) {
        tuning = config->input_tuning.volume;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_volume source=%s samples=%d poll_ms=%d deadband_pct=%d endpoint_deadband_pct=%d minimum_mv=%d maximum_mv=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_VOLUME) ?
                 "spiflash" : "compiled",
             tuning.samples_per_reading, tuning.poll_ms,
             tuning.deadband_percent, tuning.endpoint_deadband_percent,
             tuning.minimum_mv, tuning.maximum_mv);

    esp_err_t ret = board_init_volume_pot_adc();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Volume potentiometer ADC unavailable (%s); volume pot disabled",
                 esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }

    bool pot_present = false;
    ret = board_volume_pot_detect(&pot_present);
    if (ret != ESP_OK || !pot_present) {
        ESP_LOGI(TAG, "No usable volume potentiometer; using Device volume%s",
                 ret == ESP_OK ? "" : " (presence probe failed)");
        vTaskDelete(NULL);
        return;
    }

    board_volume_pot_sample_t pot_sample = {0};
    ret = board_volume_pot_read_sample_configured(
        &pot_sample, (uint8_t)tuning.samples_per_reading,
        (uint16_t)tuning.minimum_mv, (uint16_t)tuning.maximum_mv);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Initial volume potentiometer read failed (%s); volume pot disabled",
                 esp_err_to_name(ret));
        vTaskDelete(NULL);
        return;
    }
    uint8_t percent = pot_sample.percent;
    (void)app_volume_calibration_map_raw(pot_sample.raw, &percent);

    uint8_t last_applied = calibrate_volume_pot_percent(
        percent, tuning.endpoint_deadband_percent);
    ret = apply_device_volume_from_pot(last_applied);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Initial volume potentiometer apply failed (%s)",
                 esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "Volume potentiometer active: raw %u%% -> %u%%",
                 percent, last_applied);
    }
    diagnostic_potentiometer_sample(&(diagnostic_pot_sample_t) {
        .raw = pot_sample.raw,
        .millivolts = pot_sample.millivolts,
        .raw_percent = percent,
        .filtered_percent = last_applied,
        .applied_percent = last_applied,
        .calibrated = pot_sample.calibrated,
        .applied = ret == ESP_OK,
    }, (uint32_t)esp_timer_get_time());

    uint32_t read_fail_count = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(tuning.poll_ms));

        ret = board_volume_pot_read_sample_configured(
            &pot_sample, (uint8_t)tuning.samples_per_reading,
            (uint16_t)tuning.minimum_mv, (uint16_t)tuning.maximum_mv);
        if (ret != ESP_OK) {
            diagnostic_potentiometer_read_failed();
            read_fail_count++;
            if ((read_fail_count % 20U) == 1U) {
                ESP_LOGW(TAG, "Volume potentiometer read failed (%s)",
                         esp_err_to_name(ret));
            }
            continue;
        }
        read_fail_count = 0;
        percent = pot_sample.percent;
        (void)app_volume_calibration_map_raw(pot_sample.raw, &percent);

        /* Spatial filtering is performed within each ADC sample batch. Do not
         * add temporal smoothing here: it makes the volume continue moving
         * after the user has stopped turning the potentiometer. */
        uint8_t smoothed = calibrate_volume_pot_percent(
            percent, tuning.endpoint_deadband_percent);
        bool should_apply = !diagnostic_connectivity_is_exclusive() &&
            abs((int)smoothed - (int)last_applied) >= tuning.deadband_percent;
        bool applied = false;
        if (should_apply) {
            ret = apply_device_volume_from_pot(smoothed);
            if (ret == ESP_OK) {
                last_applied = smoothed;
                applied = true;
                ESP_LOGI(TAG, "Volume potentiometer: raw %u%% -> %u%%",
                         percent, last_applied);
            } else {
                ESP_LOGW(TAG, "Volume potentiometer apply failed (%s)",
                         esp_err_to_name(ret));
            }
        }
        diagnostic_potentiometer_sample(&(diagnostic_pot_sample_t) {
            .raw = pot_sample.raw,
            .millivolts = pot_sample.millivolts,
            .raw_percent = percent,
            .filtered_percent = smoothed,
            .applied_percent = last_applied,
            .calibrated = pot_sample.calibrated,
            .applied = applied,
        }, (uint32_t)esp_timer_get_time());
    }
}

// Health / watchdog monitor
// Periodically logs heap state and triggers a preventive reboot if internal
// heap drops below CONFIG_HEAP_CRITICAL_THRESHOLD_KB.

static void health_monitor_task(void *arg)
{
    (void)arg;
    system_config_heap_t tuning = {
        HEALTH_MONITOR_INTERVAL_MS, CONFIG_HEAP_WARN_THRESHOLD_KB,
        CONFIG_HEAP_CRITICAL_THRESHOLD_KB, HEAP_CRITICAL_SAMPLES_REQUIRED,
    };
    const system_config_t *config = system_config_get();
    if (config != NULL) {
        tuning = config->operational.heap;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_heap source=%s poll_ms=%d warning_kb=%d critical_kb=%d critical_samples=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_HEAP) ?
                 "spiflash" : "compiled",
             tuning.poll_ms, tuning.warning_threshold_kb,
             tuning.critical_threshold_kb, tuning.critical_samples_required);
    uint32_t critical_samples = 0;

    for (;;) {
        size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        size_t internal_min  =
            heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
        size_t spiram_free   = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

        diagnostic_health_sample((uint32_t)internal_free,
                                 (uint32_t)internal_min,
                                 (uint32_t)spiram_free);

        // min = low-water mark since boot: catches transient dips between
        // log lines that the instantaneous value misses.
        ESP_LOGI(TAG, "Health: internal heap %zu KB free (min %zu KB), "
                 "PSRAM %zu KB free",
                 internal_free / 1024, internal_min / 1024,
                 spiram_free / 1024);

        if (internal_free < ((size_t)tuning.critical_threshold_kb * 1024U)) {
            if (critical_samples < UINT32_MAX) {
                critical_samples++;
            }
            if (critical_samples >= (uint32_t)tuning.critical_samples_required) {
                ESP_LOGE(TAG,
                         "CRITICAL: internal heap %zu KB < threshold %d KB for %lu sample(s) - rebooting",
                         internal_free / 1024, tuning.critical_threshold_kb,
                         (unsigned long)critical_samples);
                vTaskDelay(pdMS_TO_TICKS(500)); // allow log flush
                esp_restart();
            }
        } else if (internal_free < ((size_t)tuning.warning_threshold_kb * 1024U)) {
            critical_samples = 0;
            ESP_LOGW(TAG, "WARNING: internal heap %zu KB approaching threshold %d KB",
                     internal_free / 1024, tuning.warning_threshold_kb);
        } else {
            critical_samples = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(tuning.poll_ms));
    }
}

static void enter_deep_sleep(void)
{
    esp_err_t resume_ret = ui_resume_capture_before_sleep();
    if (resume_ret != ESP_OK) {
        ESP_LOGW(TAG, "UI resume checkpoint unavailable (%s); wake will use main menu",
                 esp_err_to_name(resume_ret));
    }

    esp_err_t ret = board_configure_deep_sleep_wakeup();
    if (ret != ESP_OK) {
        ui_resume_discard("wake_configuration");
        ESP_LOGE(TAG, "Deep-sleep wake configuration failed (%s)",
                 esp_err_to_name(ret));
        return;
    }

    ESP_LOGI(TAG, "Preparing for deep sleep");
    ret = wifi_manager_prepare_sleep();
    if (ret != ESP_OK) {
        ui_resume_discard("wifi_prepare");
        ESP_LOGW(TAG, "Sleep cancelled: Wi-Fi worker not quiescent (%s)",
                 esp_err_to_name(ret));
        return;
    }

    // Complete fallible display preparation before stopping the activity or
    // muting audio. A partial LEDC/GPIO failure can then be rolled back while
    // the current activity, input ownership, and codec state remain intact.
    backlight_policy_suspend(true);
    ret = board_prepare_display_for_deep_sleep();
    if (ret != ESP_OK) {
        ui_resume_discard("display_prepare");
        esp_err_t restore = board_restore_display_after_sleep_failure(
            backlight_policy_effective());
        backlight_policy_suspend(false);
        wifi_manager_resume_after_sleep();
        ESP_LOGE(TAG, "Sleep cancelled: display preparation failed (%s), restore=%s",
                 esp_err_to_name(ret), esp_err_to_name(restore));
        return;
    }

    // The amplifier gate is an HP pad too. Make its inactive sleep state the
    // final fallible preparation while activity/audio ownership is still
    // intact, so a retention failure can leave the device fully awake.
    ret = board_audio_set_amplifier_enabled(false);
    if (ret == ESP_OK) {
        ret = board_audio_retain_disabled_for_deep_sleep();
    }
    if (ret != ESP_OK) {
        ui_resume_discard("amplifier_prepare");
        (void)board_audio_set_amplifier_enabled(true);
        esp_err_t restore = board_restore_display_after_sleep_failure(
            backlight_policy_effective());
        backlight_policy_suspend(false);
        wifi_manager_resume_after_sleep();
        ESP_LOGE(TAG, "Sleep cancelled: amplifier preparation failed (%s), restore=%s",
                 esp_err_to_name(ret), esp_err_to_name(restore));
        return;
    }

    (void)app_router_set_mode(APP_MODE_IDLE);
    morse_input_set_enabled(false);
    morse_audio_set_gate(false);
    (void)morse_audio_abort();
    (void)board_audio_set_volume(0);

#if MORSESCOUT_POWER_TEST
    // Sleep is now certain: make the test run's records durable, and end a
    // battery run that sleeps at empty (TF-FR-010).
    power_test_before_deep_sleep();
#endif // MORSESCOUT_POWER_TEST

    ESP_LOGI(TAG, "Entering deep sleep; press P3 GPIO2 button to wake");
    vTaskDelay(pdMS_TO_TICKS(100));
    battery_estimate_before_sleep();
    esp_deep_sleep_start();
}

static void sleep_button_task(void *arg)
{
    (void)arg;
    system_config_sleep_tuning_t tuning = {
        SLEEP_BUTTON_POLL_MS, SLEEP_BUTTON_DEBOUNCE_MS,
    };
    const system_config_t *config = system_config_get();
    if (config != NULL) {
        tuning = config->input_tuning.sleep_wake;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_sleep source=%s poll_ms=%d debounce_ms=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_SLEEP) ?
                 "spiflash" : "compiled",
             tuning.poll_ms, tuning.debounce_ms);

    bool armed = false;
    bool accepted_press = false;
    uint32_t stable_ms = 0;
    for (;;) {
        bool pressed = board_sleep_wake_button_pressed();
        if (diagnostic_connectivity_is_exclusive()) {
            diagnostic_connectivity_sleep_sample(pressed);
            // Connectivity ownership invalidates every partial functional
            // debounce. A clean release is required after the test exits.
            armed = false;
            accepted_press = false;
            stable_ms = 0;
        } else if (!armed) {
            stable_ms = !pressed ? stable_ms + (uint32_t)tuning.poll_ms : 0U;
            if (stable_ms >= (uint32_t)tuning.debounce_ms) {
                armed = true;
                stable_ms = 0;
                ESP_LOGI(TAG, "P3 GPIO2 sleep button armed");
            }
        } else if (!accepted_press) {
            stable_ms = pressed ? stable_ms + (uint32_t)tuning.poll_ms : 0U;
            if (stable_ms >= (uint32_t)tuning.debounce_ms) {
                accepted_press = true;
                stable_ms = 0;
                ESP_LOGI(TAG, "Sleep button pressed; release to enter deep sleep");
                battery_diagnostic_record_event("sleep_button_pressed",
                                                "debounced press accepted");
            }
        } else {
            stable_ms = !pressed ? stable_ms + (uint32_t)tuning.poll_ms : 0U;
            if (stable_ms >= (uint32_t)tuning.debounce_ms) {
                if (!diagnostic_connectivity_is_exclusive()) {
                    battery_diagnostic_record_event("sleep_button_request",
                                                    "debounced release accepted");
                    ui_app_action_event_t action = { .action = UI_APP_ACTION_SLEEP };
                    enqueue_ui_action(&action, NULL);
                }
                armed = false;
                accepted_press = false;
                stable_ms = 0;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(tuning.poll_ms));
    }
}

// Task launchers

esp_err_t app_ui_tasks_start(void)
{
    if (s_ui_action_queue != NULL && s_ui_action_task_handle != NULL &&
        s_ui_event_task_handle != NULL) {
        return ESP_OK;
    }

    s_ui_action_queue = xQueueCreateWithCaps(UI_ACTION_QUEUE_LEN,
                                             sizeof(ui_app_action_event_t),
                                             MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT);
    if (s_ui_action_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create UI action queue");
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ret = xTaskCreatePinnedToCore(
        app_ui_action_task, "ui_action", UI_ACTION_TASK_STACK, NULL,
        UI_ACTION_TASK_PRIORITY, &s_ui_action_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        vQueueDeleteWithCaps(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return ESP_FAIL;
    }

    if (!board_display_lock(1000)) {
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDeleteWithCaps(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t handler_ret = ui_app_set_action_handler(enqueue_ui_action, NULL);
    board_display_unlock();
    if (handler_ret != ESP_OK) {
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDeleteWithCaps(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return handler_ret;
    }

    ret = xTaskCreatePinnedToCore(ui_app_task, "ui_task", 8192, NULL, 5,
                                  &s_ui_event_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDeleteWithCaps(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Early UI tasks started on core %d", APP_TASK_CORE_PRO);
    return ESP_OK;
}

esp_err_t app_tasks_start(void)
{
    esp_err_t battery_diag_ret = battery_diagnostic_start();
    if (battery_diag_ret != ESP_OK) {
        ESP_LOGE(TAG, "Battery diagnostic journal unavailable (%s)",
                 esp_err_to_name(battery_diag_ret));
    }
    BaseType_t ret;
    TaskHandle_t ui_task_handle = s_ui_event_task_handle;
    TaskHandle_t bat_task_handle = NULL;
    TaskHandle_t vol_task_handle = NULL;
    TaskHandle_t sleep_task_handle = NULL;

    if (!s_startup_volume_prepared) {
        esp_err_t volume_ret = app_tasks_prepare_startup_volume();
        if (volume_ret != ESP_OK && volume_ret != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "Startup volume preparation failed (%s)",
                     esp_err_to_name(volume_ret));
        }
    }

    esp_err_t adv_presets_ret = app_adv_presets_init();
    if (adv_presets_ret != ESP_OK) {
        ESP_LOGW(TAG, "Advanced preset init failed (%s); buttons disabled",
                 esp_err_to_name(adv_presets_ret));
    }

    // Applies the persisted timezone before the first clock render and arms
    // NTP for when Wi-Fi comes up (AL-FR-151).
    esp_err_t time_ret = time_sync_init();
    if (time_ret != ESP_OK) {
        ESP_LOGW(TAG, "Time sync init failed (%s)", esp_err_to_name(time_ret));
    }

    esp_err_t callsigns_ret = app_callsigns_init();
    if (callsigns_ret != ESP_OK) {
        ESP_LOGW(TAG, "Callsign generator init failed (%s); Copy Call may use limited data",
                 esp_err_to_name(callsigns_ret));
    }

    esp_err_t morse_audio_ret = morse_audio_start();
    if (morse_audio_ret != ESP_OK) {
        ESP_LOGW(TAG, "Morse audio task not started (%s)", esp_err_to_name(morse_audio_ret));
    }

    esp_err_t morse_input_ret = morse_input_start();
    if (morse_input_ret != ESP_OK) {
        ESP_LOGW(TAG, "Morse input task not started (%s)", esp_err_to_name(morse_input_ret));
    } else {
        esp_err_t router_ret = app_router_start();
        if (router_ret != ESP_OK) {
            ESP_LOGW(TAG, "Application router not started (%s)", esp_err_to_name(router_ret));
        }
    }

    esp_err_t encoder_ret = encoder_input_start();
    if (encoder_ret != ESP_OK) {
        ESP_LOGW(TAG, "Encoder input task not started (%s)", esp_err_to_name(encoder_ret));
    }

    esp_err_t wifi_ret = wifi_manager_init();
    if (wifi_ret != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi manager init failed (%s)", esp_err_to_name(wifi_ret));
    }

    esp_err_t c6_ret = ESP_OK;
#if !CONFIG_APP_BOARD_ELECROW
    c6_ret = c6_ota_check_and_start();
#endif
    if (c6_ret != ESP_OK) {
        ESP_LOGW(TAG, "C6 co-processor OTA check failed (%s)", esp_err_to_name(c6_ret));
    }

    if (c6_ota_update_started()) {
        // A C6 update owns the ESP-Hosted transport this boot: a concurrent
        // esp_wifi_init() races esp_hosted_connect_to_slave() on the shared
        // SDMMC slot init and the hosted driver restarts the host (boot
        // loop). The OTA restarts the host on success, so Wi-Fi restore
        // simply waits for the next (image-free) boot.
        ESP_LOGW(TAG, "Wi-Fi restore deferred: C6 co-processor update in "
                 "progress");
    } else {
#if CONFIG_APP_BOARD_ELECROW
        // Serialized before Wi-Fi restoration. The UI is already running;
        // descriptor/legacy RPC timeouts never block its first frame.
        if (wifi_manager_check_c6_firmware() != ESP_OK) {
            ESP_LOGW(TAG, "Could not queue startup C6 identity check");
        }
#endif
    }

    if (!c6_ota_update_started() && wifi_credentials_get_enabled()) {
        ESP_LOGI(TAG, "Restoring Wi-Fi enabled state from NVS");
        if (wifi_manager_set_enabled(true) != ESP_OK) {
            ESP_LOGW(TAG, "Failed to restore Wi-Fi enabled state");
        }
    }

    if (s_ui_action_queue != NULL && s_ui_action_task_handle != NULL &&
        s_ui_event_task_handle != NULL) {
        goto ui_tasks_ready;
    }

    // PSRAM-backed: credential payloads and the Receive Book font-layout
    // snapshot make each item several hundred bytes; no ISR touches this queue.
    s_ui_action_queue = xQueueCreateWithCaps(UI_ACTION_QUEUE_LEN,
                                             sizeof(ui_app_action_event_t),
                                             MALLOC_CAP_SPIRAM |
                                             MALLOC_CAP_8BIT);
    if (s_ui_action_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create UI action queue");
        return ESP_ERR_NO_MEM;
    }

    ret = xTaskCreatePinnedToCore(app_ui_action_task, "ui_action", UI_ACTION_TASK_STACK,
                                  NULL, UI_ACTION_TASK_PRIORITY,
                                  &s_ui_action_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create ui_action task");
        vQueueDeleteWithCaps(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return ESP_FAIL;
    }

    if (board_display_lock(1000)) {
        esp_err_t ui_action_ret = ui_app_set_action_handler(enqueue_ui_action, NULL);
        board_display_unlock();
        if (ui_action_ret != ESP_OK) {
            ESP_LOGW(TAG, "UI action handlers not installed (%s)",
                     esp_err_to_name(ui_action_ret));
        }
    } else {
        ESP_LOGW(TAG, "UI action handlers not installed (LVGL lock timeout)");
    }
    // UI event dispatch task: higher priority so LVGL updates are not delayed
    ret = xTaskCreatePinnedToCore(ui_app_task, "ui_task", 8192, NULL, 5,
                                  &ui_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create ui_task (OOM? stack too large?)");
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDelete(s_ui_action_queue);
        s_ui_action_queue = NULL;
        return ESP_FAIL;
    }

ui_tasks_ready:
    ;
    post_send_status();
    (void)app_adv_presets_post_model();
    post_receive_status_from_settings();
    post_clock_update_from_settings();

    // Battery monitor: low priority, wakes on interval
    ret = xTaskCreatePinnedToCore(battery_monitor_task, "bat_mon", 4096, NULL, 3,
                                  &bat_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create bat_mon task");
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDelete(s_ui_action_queue);
        s_ui_action_queue = NULL;
        vTaskDelete(ui_task_handle);
        if (s_connectivity_task_handle != NULL) {
            vTaskDelete(s_connectivity_task_handle);
            s_connectivity_task_handle = NULL;
        }
        return ESP_FAIL;
    }

    // Volume potentiometer monitor: low priority, wakes on interval
    ret = xTaskCreatePinnedToCore(volume_monitor_task, "vol_mon",
                                  VOLUME_MONITOR_TASK_STACK, NULL,
                                  VOLUME_MONITOR_TASK_PRIORITY,
                                  &vol_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create vol_mon task");
        vTaskDelete(bat_task_handle);
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDelete(s_ui_action_queue);
        s_ui_action_queue = NULL;
        vTaskDelete(ui_task_handle);
        if (s_connectivity_task_handle != NULL) {
            vTaskDelete(s_connectivity_task_handle);
            s_connectivity_task_handle = NULL;
        }
        return ESP_FAIL;
    }

    ret = xTaskCreatePinnedToCore(sleep_button_task, "sleep_btn",
                                  SLEEP_BUTTON_TASK_STACK, NULL,
                                  SLEEP_BUTTON_TASK_PRIORITY,
                                  &sleep_task_handle, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create sleep_btn task");
        vTaskDelete(vol_task_handle);
        vTaskDelete(bat_task_handle);
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDelete(s_ui_action_queue);
        s_ui_action_queue = NULL;
        vTaskDelete(ui_task_handle);
        if (s_connectivity_task_handle != NULL) {
            vTaskDelete(s_connectivity_task_handle);
            s_connectivity_task_handle = NULL;
        }
        return ESP_FAIL;
    }

    // Health/watchdog monitor: lowest priority, periodic check
    ret = xTaskCreatePinnedToCore(health_monitor_task, "health_mon", 3072,
                                  NULL, 2, NULL, APP_TASK_CORE_PRO);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create health_mon task");
        vTaskDelete(sleep_task_handle);
        vTaskDelete(vol_task_handle);
        vTaskDelete(bat_task_handle);
        vTaskDelete(s_ui_action_task_handle);
        s_ui_action_task_handle = NULL;
        vQueueDelete(s_ui_action_queue);
        s_ui_action_queue = NULL;
        vTaskDelete(ui_task_handle);
        if (s_connectivity_task_handle != NULL) {
            vTaskDelete(s_connectivity_task_handle);
            s_connectivity_task_handle = NULL;
        }
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Application tasks started: ui_task p5, ui_action p4, encoder p4, bat_mon p3, sleep_btn p3, vol_mon p2, health_mon p2 on core %d",
             APP_TASK_CORE_PRO);
    return ESP_OK;
}
