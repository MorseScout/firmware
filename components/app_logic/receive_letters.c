#include "receive_letters.h"
#include "activity_worker.h"
#include "app_task_config.h"
#include "app_morse.h"
#include "app_settings.h"
#include "morse_audio.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "receive_letters";

enum {
    RECEIVE_LETTERS_GROUP_LEN = 5,
    RECEIVE_LETTERS_HISTORY_GROUPS = 32,
    RECEIVE_LETTERS_PAUSE_POLL_MS = 10,
};

static SemaphoreHandle_t s_lock = NULL;
/* Bit 0 is active; upper bits change on every start/stop. A worker retains
 * the full token so a rapid stop/start cannot make old work look current just
 * because active became true again. Compare generations after blocking audio
 * and pause waits before publishing more output. */
static atomic_uint s_session_state = 0;
static atomic_bool s_paused = false;
static atomic_uint s_previous_group_requests = 0;
static bool s_clear_on_next_start = true;
static bool s_settings_loaded = false;
static uint8_t s_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;

static bool lock_state(TickType_t timeout)
{
    return s_lock != NULL && xSemaphoreTake(s_lock, timeout) == pdTRUE;
}

static bool session_state_is_active(uint32_t state)
{
    return (state & 1U) != 0U;
}

static uint32_t load_session_state(void)
{
    return atomic_load_explicit(&s_session_state, memory_order_acquire);
}

static uint32_t set_session_active(bool active)
{
    uint32_t old_state = load_session_state();
    uint32_t new_state;

    do {
        new_state = ((old_state & ~1U) + 2U) | (active ? 1U : 0U);
    } while (!atomic_compare_exchange_weak_explicit(&s_session_state,
                                                    &old_state,
                                                    new_state,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire));

    return new_state;
}

static uint8_t clamp_wpm(uint8_t wpm)
{
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM) {
        return APP_SETTINGS_SPEED_MIN_WPM;
    }
    if (wpm > APP_SETTINGS_SPEED_MAX_WPM) {
        return APP_SETTINGS_SPEED_MAX_WPM;
    }
    return wpm;
}

static bool is_active_locked(void)
{
    return session_state_is_active(load_session_state());
}

static uint32_t current_generation(void)
{
    return load_session_state();
}

static bool active_for_generation(uint32_t generation)
{
    return current_generation() == generation && session_state_is_active(generation);
}

static bool is_paused(void)
{
    return atomic_load_explicit(&s_paused, memory_order_acquire);
}

static bool wait_while_paused(uint32_t generation)
{
    while (active_for_generation(generation) && is_paused()) {
        morse_audio_set_gate(false);
        vTaskDelay(pdMS_TO_TICKS(RECEIVE_LETTERS_PAUSE_POLL_MS));
    }

    return active_for_generation(generation);
}

static uint8_t current_wpm(void)
{
    uint8_t wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;

    if (lock_state(pdMS_TO_TICKS(20))) {
        wpm = s_wpm;
        xSemaphoreGive(s_lock);
    }

    return wpm;
}

static app_speed_settings_t current_speed_settings(void)
{
    app_settings_t settings;
    app_settings_get(&settings);
    settings.speed.char_wpm = clamp_wpm(current_wpm());
    app_settings_normalize(&settings);
    return settings.speed;
}

static uint32_t farnsworth_spacing_unit_ms(const app_speed_settings_t *speed,
                                           uint32_t element_ms)
{
    if (speed == NULL ||
        speed->farnsworth_wpm >= speed->char_wpm ||
        speed->farnsworth_wpm == 0U ||
        speed->char_wpm == 0U) {
        return element_ms;
    }

    // Legacy Morse Tutor approximation: keep elements at char_wpm while
    // expanding character/word gaps to the effective Farnsworth speed.
    int32_t spacing =
        (3158 / (int32_t)speed->farnsworth_wpm) -
        (1958 / (int32_t)speed->char_wpm);

    if (spacing < (int32_t)element_ms) {
        spacing = (int32_t)element_ms;
    }
    return (uint32_t)spacing;
}

static esp_err_t persist_current_wpm(uint8_t wpm)
{
    app_settings_t settings;
    app_settings_get(&settings);

    settings.speed.char_wpm = clamp_wpm(wpm);
    if (settings.speed.farnsworth_wpm > settings.speed.char_wpm) {
        settings.speed.farnsworth_wpm = settings.speed.char_wpm;
    }

    return app_settings_apply(&settings, true);
}

static void post_receive_clear(void)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_TEXT_CLEAR,
    };
    (void)ui_event_post(&event);
}

static void post_receive_text(const char *text)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_TEXT_APPEND,
    };

    if (text == NULL) {
        text = "";
    }

    strncpy(event.data.receive_text.text, text, sizeof(event.data.receive_text.text) - 1U);
    event.data.receive_text.text[sizeof(event.data.receive_text.text) - 1U] = '\0';
    (void)ui_event_post(&event);
}

static void post_receive_status(void)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_STATUS,
    };

    if (lock_state(pdMS_TO_TICKS(20))) {
        event.data.receive_status.running =
            is_active_locked();
        event.data.receive_status.wpm = s_wpm;
        xSemaphoreGive(s_lock);
    } else {
        event.data.receive_status.running = false;
        event.data.receive_status.wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    }

    (void)ui_event_post(&event);
}

static bool play_audio_delay(bool tone, uint32_t delay_ms, uint32_t generation)
{
    if (!wait_while_paused(generation)) {
        morse_audio_set_gate(false);
        return false;
    }

    if (!active_for_generation(generation)) {
        morse_audio_set_gate(false);
        return false;
    }

    esp_err_t ret = tone ? morse_audio_play_tone_ms(delay_ms) :
                           morse_audio_play_silence_ms(delay_ms);
    if (ret != ESP_OK) {
        if (active_for_generation(generation)) {
            // Stop only this session: an abort from a completed mode change
            // must not invalidate its replacement.
            uint32_t expected = generation;
            uint32_t inactive = (generation & ~1U) + 2U;
            if (atomic_compare_exchange_strong_explicit(
                    &s_session_state, &expected, inactive,
                    memory_order_acq_rel, memory_order_acquire)) {
                morse_audio_set_gate(false);
                post_receive_status();
                ESP_LOGW(TAG, "Receive Letters stopped after audio failure (%s)",
                         esp_err_to_name(ret));
            }
        }
        return false;
    }

    return active_for_generation(generation);
}

static bool play_pattern(const char *pattern, uint32_t dit_ms, uint32_t generation)
{
    if (pattern == NULL || pattern[0] == '\0') {
        return false;
    }

    for (size_t i = 0; pattern[i] != '\0'; i++) {
        uint32_t units = pattern[i] == '-' ? 3U : 1U;

        if (!play_audio_delay(true, units * dit_ms, generation)) {
            return false;
        }

        if (pattern[i + 1U] != '\0' &&
            !play_audio_delay(false, dit_ms, generation)) {
            return false;
        }
    }

    return true;
}

static char next_letter(void)
{
    return (char)('A' + (esp_random() % 26U));
}

static void receive_letters_task(void *arg)
{
    (void)arg;
    uint32_t worker_generation = current_generation();
    char history[RECEIVE_LETTERS_HISTORY_GROUPS][RECEIVE_LETTERS_GROUP_LEN + 1U];
    uint32_t first_sequence = 0;
    uint32_t latest_sequence = 0;
    uint32_t play_sequence = 0;
    size_t history_count = 0;

    while (active_for_generation(worker_generation)) {
        uint32_t generation = current_generation();
        bool clear_text = false;
        if (lock_state(pdMS_TO_TICKS(20))) {
            clear_text = s_clear_on_next_start;
            s_clear_on_next_start = false;
            xSemaphoreGive(s_lock);
        }

        if (clear_text) {
            post_receive_clear();
        }

        unsigned previous_requests = atomic_exchange_explicit(
            &s_previous_group_requests, 0U, memory_order_acq_rel);
        bool generated_group = false;

        if (history_count == 0U) {
            latest_sequence = 0U;
            play_sequence = 0U;
            generated_group = true;
        } else if (previous_requests > 0U) {
            uint32_t available = play_sequence - first_sequence;
            uint32_t steps = previous_requests < available ?
                                 previous_requests : available;
            play_sequence -= steps;
        } else if (play_sequence < latest_sequence) {
            play_sequence++;
        } else {
            latest_sequence++;
            play_sequence = latest_sequence;
            generated_group = true;
        }

        char *group = history[play_sequence % RECEIVE_LETTERS_HISTORY_GROUPS];
        if (generated_group) {
            for (size_t i = 0; i < RECEIVE_LETTERS_GROUP_LEN; i++) {
                group[i] = next_letter();
            }
            group[RECEIVE_LETTERS_GROUP_LEN] = '\0';
            if (history_count < RECEIVE_LETTERS_HISTORY_GROUPS) {
                history_count++;
            } else {
                first_sequence++;
            }
        }

        app_speed_settings_t speed = current_speed_settings();
        uint32_t dit_ms = app_settings_dit_ms(&speed);
        uint32_t spacing_ms = farnsworth_spacing_unit_ms(&speed, dit_ms);
        uint32_t word_gap_ms =
            (7U + (7U * (uint32_t)speed.extra_word_spaces)) * spacing_ms;
        uint32_t char_gap_ms = 3U * spacing_ms;

        if (!active_for_generation(generation)) {
            continue;
        }

        ESP_LOGD(TAG, "%s group %lu: %s at %u WPM",
                 generated_group ? "send" : "replay",
                 (unsigned long)play_sequence, group,
                 (unsigned)current_wpm());

        for (size_t i = 0; i < RECEIVE_LETTERS_GROUP_LEN; i++) {
            char text[2] = { group[i], '\0' };
            const char *pattern = app_morse_encode_char(group[i]);
            if (generated_group) {
                post_receive_text(text);
            }
            if (!play_pattern(pattern, dit_ms, generation)) {
                break;
            }
            if (i + 1U < RECEIVE_LETTERS_GROUP_LEN) {
                if (!play_audio_delay(false, char_gap_ms, generation)) {
                    break;
                }
            } else {
                if (generated_group) {
                    post_receive_text(" ");
                }
                (void)play_audio_delay(false, word_gap_ms, generation);
            }
        }
    }
}

esp_err_t receive_letters_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            ESP_LOGE(TAG, "failed to create receive_letters mutex");
            return ESP_ERR_NO_MEM;
        }
    }

    if (!s_settings_loaded) {
        app_settings_t settings;
        app_settings_get(&settings);

        if (lock_state(pdMS_TO_TICKS(50))) {
            s_wpm = clamp_wpm(settings.speed.char_wpm);
            s_settings_loaded = true;
            xSemaphoreGive(s_lock);
        }
    }

    return ESP_OK;
}

esp_err_t receive_letters_start(bool clear_text)
{
    ESP_RETURN_ON_ERROR(receive_letters_init(), TAG, "receive letters init failed");

    uint8_t start_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    if (lock_state(pdMS_TO_TICKS(50))) {
        app_settings_t settings;
        app_settings_get(&settings);
        s_wpm = clamp_wpm(settings.speed.char_wpm);
        start_wpm = s_wpm;
        s_clear_on_next_start = clear_text;
        xSemaphoreGive(s_lock);
    } else {
        return ESP_ERR_TIMEOUT;
    }

    atomic_store_explicit(&s_paused, false, memory_order_release);
    atomic_store_explicit(&s_previous_group_requests, 0U, memory_order_release);
    (void)set_session_active(true);
    post_receive_status();
    esp_err_t worker_ret = activity_worker_start(
        receive_letters_task, NULL, pdMS_TO_TICKS(2000));
    if (worker_ret != ESP_OK) {
        (void)set_session_active(false);
        return worker_ret;
    }
    ESP_LOGI(TAG, "Receive Letters started: global=%u WPM active=%u WPM",
             (unsigned)start_wpm, (unsigned)current_wpm());
    return ESP_OK;
}

void receive_letters_stop(void)
{
    (void)set_session_active(false);
    atomic_store_explicit(&s_paused, false, memory_order_release);
    (void)morse_audio_abort();
    morse_audio_set_gate(false);
    post_receive_status();
    ESP_LOGI(TAG, "Receive Letters stopped");
}

void receive_letters_set_paused(bool paused)
{
    atomic_store_explicit(&s_paused, paused, memory_order_release);
    if (paused) {
        morse_audio_set_gate(false);
    }
}

void receive_letters_previous_group(void)
{
    if (session_state_is_active(load_session_state())) {
        atomic_fetch_add_explicit(&s_previous_group_requests, 1U,
                                  memory_order_acq_rel);
    }
}

bool receive_letters_active(void)
{
    return is_active_locked();
}

uint8_t receive_letters_get_wpm(void)
{
    return current_wpm();
}

esp_err_t receive_letters_set_wpm(uint8_t wpm)
{
    wpm = clamp_wpm(wpm);

    if (!lock_state(pdMS_TO_TICKS(50))) {
        return ESP_ERR_TIMEOUT;
    }

    s_wpm = wpm;
    xSemaphoreGive(s_lock);

    post_receive_status();
    ESP_LOGI(TAG, "Receive Letters speed set to %u WPM", (unsigned)wpm);
    return ESP_OK;
}

esp_err_t receive_letters_adjust_wpm(int delta)
{
    uint8_t next_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;

    if (!lock_state(pdMS_TO_TICKS(50))) {
        return ESP_ERR_TIMEOUT;
    }

    int adjusted = (int)s_wpm + delta;
    if (adjusted < APP_SETTINGS_SPEED_MIN_WPM) {
        adjusted = APP_SETTINGS_SPEED_MIN_WPM;
    } else if (adjusted > APP_SETTINGS_SPEED_MAX_WPM) {
        adjusted = APP_SETTINGS_SPEED_MAX_WPM;
    }

    s_wpm = (uint8_t)adjusted;
    next_wpm = s_wpm;
    xSemaphoreGive(s_lock);

    esp_err_t persist_ret = persist_current_wpm(next_wpm);
    if (persist_ret != ESP_OK) {
        ESP_LOGW(TAG, "Receive Letters speed persistence failed (%s)",
                 esp_err_to_name(persist_ret));
    }

    post_receive_status();
    ESP_LOGI(TAG, "Receive Letters speed adjusted to %u WPM", (unsigned)next_wpm);
    return persist_ret;
}
