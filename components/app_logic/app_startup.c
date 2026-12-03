#include "app_startup.h"

#include "app_task_config.h"
#include "board_support.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "morse_audio.h"
#include "startup_melody.h"
#include "ui_events.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static const char *TAG = "app_startup";

enum {
    STARTUP_TASK_STACK = 3072,
    STARTUP_TASK_PRIORITY = 3,
    STARTUP_PREROLL_MS = 220,
    STARTUP_GAP_MS = 55,
    STARTUP_TAIL_MS = 150,
    STARTUP_UI_POST_RETRIES = 20,
};

static void delay_ms(uint32_t duration_ms)
{
    TickType_t ticks = pdMS_TO_TICKS(duration_ms);
    vTaskDelay(ticks > 0 ? ticks : 1);
}

static void post_note_start(uint8_t note_index)
{
    const ui_event_t event = {
        .type = UI_EVENT_STARTUP_NOTE,
        .data.startup_note_index = note_index,
    };
    for (unsigned retry = 0; retry < STARTUP_UI_POST_RETRIES; retry++) {
        if (ui_event_post(&event) == ESP_OK) return;
        delay_ms(1);
    }
    ESP_LOGW(TAG, "startup UI note %u dropped", (unsigned)note_index);
}

static void play_or_delay(bool audio_available, bool tone, uint32_t duration_ms,
                          uint8_t note_index)
{
    if (!audio_available) {
        delay_ms(duration_ms);
        return;
    }

    esp_err_t ret = tone ? morse_audio_play_startup_note(note_index) :
                           morse_audio_play_silence_ms(duration_ms);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "startup %s failed (%s)", tone ? "note" : "silence",
                 esp_err_to_name(ret));
        /* Keep the visual cadence deterministic if audio becomes unavailable. */
        delay_ms(duration_ms);
    }
}

static void startup_task(void *arg)
{
    (void)arg;
    const bool audio_available = morse_audio_ready();

    ESP_LOGI(TAG, "startup melody: Soft Horizon Rising, E4 A4 C#5 B4 E5%s",
             audio_available ? "" : " (visual timing only)");
    delay_ms(STARTUP_PREROLL_MS);

    for (size_t i = 0; i < STARTUP_MELODY_NOTE_COUNT; i++) {
        post_note_start((uint8_t)i);
        play_or_delay(audio_available, true, s_startup_melody[i].duration_ms, (uint8_t)i);
        if (i + 1U < STARTUP_MELODY_NOTE_COUNT) {
            play_or_delay(audio_available, false, STARTUP_GAP_MS, 0);
        }
    }

    play_or_delay(audio_available, false, STARTUP_TAIL_MS, 0);
    ESP_LOGI(TAG, "startup melody complete");
    esp_err_t touch_ret = board_init_touch();
    if (touch_ret != ESP_OK) {
        ESP_LOGW(TAG, "Touch unavailable after startup animation (%s)",
                 esp_err_to_name(touch_ret));
    }
    vTaskDelete(NULL);
}

esp_err_t app_startup_start(bool enabled)
{
    if (!enabled) {
        return board_init_touch();
    }

    BaseType_t ret = xTaskCreatePinnedToCore(startup_task, "startup",
                                             STARTUP_TASK_STACK, NULL,
                                             STARTUP_TASK_PRIORITY, NULL,
                                             APP_TASK_CORE_APP);
    if (ret != pdPASS) {
        // Animation is optional; touch must not remain unavailable because its
        // coordinator task could not be allocated.
        (void)board_init_touch();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
