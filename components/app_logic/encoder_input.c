#include "encoder_input.h"
#include "app_task_config.h"
#include "board_support.h"
#include "diagnostic_service.h"
#include "system_config.h"
#include "ui_events.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "encoder_input";

enum {
    ENCODER_TASK_STACK = 3072,
    ENCODER_TASK_PRIORITY = 4,
    ENCODER_POLL_MS = 2,
    ENCODER_STEPS_PER_DETENT = 4,
    ENCODER_BUTTON_DEBOUNCE_US = 25000,
    ENCODER_BUTTON_LONG_US = 750000,
};

typedef struct {
    bool initialized;
    uint8_t last_ab;
    int8_t step_accum;
    bool raw_button;
    bool stable_button;
    uint32_t button_change_us;
    uint32_t button_down_us;
} encoder_state_t;

static TaskHandle_t s_encoder_task = NULL;
static uint32_t s_drop_count = 0;
static atomic_bool s_monitor_only;
static atomic_bool s_reset_requested;
static system_config_encoder_tuning_t s_tuning = {
    ENCODER_POLL_MS,
    ENCODER_STEPS_PER_DETENT,
    ENCODER_BUTTON_DEBOUNCE_US / 1000,
    ENCODER_BUTTON_LONG_US / 1000,
    false,
};

static uint32_t now_us32(void)
{
    return (uint32_t)esp_timer_get_time();
}

static uint8_t encoder_ab_from_sample(const board_morse_input_state_t *sample)
{
    // The poller samples a Gray-code level, not individual interrupt edges;
    // detent decoding must therefore not assume lossless edge capture.
    uint8_t ab = 0;
    if (sample->encoder_a_active) {
        ab |= 0x01U;
    }
    if (sample->encoder_b_active) {
        ab |= 0x02U;
    }
    return ab;
}

static void post_encoder_event(int8_t delta, ui_encoder_button_t button)
{
    if (delta == 0 && button == UI_ENCODER_BUTTON_NONE) {
        return;
    }

    ui_event_t event = {
        .type = UI_EVENT_ENCODER,
        .data = {
            .encoder = {
                .delta = delta,
                .button = button,
            },
        },
    };
    if (ui_event_post(&event) != ESP_OK) {
        s_drop_count++;
        diagnostic_counter_add(DIAGNOSTIC_COUNTER_ENCODER_UI_DROPS, 1U);
    }
}

static int8_t transition_delta(uint8_t old_ab, uint8_t new_ab)
{
    static const int8_t table[16] = {
         0,  1, -1,  0,
        -1,  0,  0,  1,
         1,  0,  0, -1,
         0, -1,  1,  0,
    };
    return table[((old_ab & 0x03U) << 2U) | (new_ab & 0x03U)];
}

static void service_rotation(encoder_state_t *state,
                             const board_morse_input_state_t *sample,
                             uint32_t now_us)
{
    uint8_t ab = encoder_ab_from_sample(sample);
    if (!state->initialized) {
        state->last_ab = ab;
        return;
    }
    if (ab == state->last_ab) {
        return;
    }

    uint8_t old_ab = state->last_ab;
    int8_t delta = transition_delta(old_ab, ab);
    if (s_tuning.reverse_direction) {
        delta = (int8_t)-delta;
    }
    state->last_ab = ab;
    /* A changed AB pair with no legal quadrature step means a skipped/invalid
     * transition. Discard the partial detent instead of combining uncertain
     * movement with later edges and emitting a phantom UI adjustment. */
    if (delta == 0) {
        state->step_accum = 0;
        diagnostic_encoder_transition(old_ab, ab, delta, 0, 0, now_us);
        return;
    }

    state->step_accum += delta;
    int8_t detent = 0;
    if (state->step_accum >= s_tuning.steps_per_detent) {
        state->step_accum = 0;
        detent = 1;
        if (!atomic_load_explicit(&s_monitor_only, memory_order_acquire))
            post_encoder_event(1, UI_ENCODER_BUTTON_NONE);
    } else if (state->step_accum <= -s_tuning.steps_per_detent) {
        state->step_accum = 0;
        detent = -1;
        if (!atomic_load_explicit(&s_monitor_only, memory_order_acquire))
            post_encoder_event(-1, UI_ENCODER_BUTTON_NONE);
    }
    diagnostic_encoder_transition(old_ab, ab, delta, state->step_accum,
                                  detent, now_us);
}

static void service_button(encoder_state_t *state,
                           const board_morse_input_state_t *sample,
                           uint32_t now_us)
{
    bool raw = sample->encoder_sw_active;
    if (raw != state->raw_button) {
        state->raw_button = raw;
        state->button_change_us = now_us;
    }

    if (raw == state->stable_button ||
        (now_us - state->button_change_us) <
            (uint32_t)s_tuning.button_debounce_ms * 1000U) {
        return;
    }

    state->stable_button = raw;
    if (state->stable_button) {
        state->button_down_us = now_us;
        diagnostic_encoder_button(DIAGNOSTIC_ENCODER_BUTTON_PRESS, 0, now_us);
    } else if (state->button_down_us != 0U) {
        uint32_t held_us = now_us - state->button_down_us;
        state->button_down_us = 0;
        diagnostic_encoder_button(
            held_us >= (uint32_t)s_tuning.long_press_ms * 1000U ?
                DIAGNOSTIC_ENCODER_BUTTON_LONG :
                DIAGNOSTIC_ENCODER_BUTTON_SHORT,
            held_us, now_us);
        if (!atomic_load_explicit(&s_monitor_only, memory_order_acquire))
            post_encoder_event(0,
                           held_us >= (uint32_t)s_tuning.long_press_ms * 1000U ?
                           UI_ENCODER_BUTTON_LONG :
                           UI_ENCODER_BUTTON_SHORT);
    }
}

static void encoder_task(void *arg)
{
    (void)arg;

    encoder_state_t state = {0};
    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        if (atomic_exchange_explicit(&s_reset_requested, false,
                                     memory_order_acq_rel)) {
            memset(&state, 0, sizeof(state));
        }
        board_morse_input_state_t sample = {0};
        esp_err_t ret = board_morse_inputs_read(&sample);
        if (ret == ESP_OK) {
            uint32_t now_us = now_us32();
            diagnostic_connectivity_encoder_sample(sample.encoder_a_active,
                                                   sample.encoder_b_active,
                                                   sample.encoder_sw_active);
            if (!state.initialized) {
                state.initialized = true;
                state.last_ab = encoder_ab_from_sample(&sample);
                state.raw_button = sample.encoder_sw_active;
                state.stable_button = sample.encoder_sw_active;
                state.button_change_us = now_us;
                if (state.stable_button) {
                    state.button_down_us = now_us;
                }
                ESP_LOGI(TAG, "Encoder monitor ready (A=%d B=%d SW=%d)",
                         (int)sample.encoder_a_active,
                         (int)sample.encoder_b_active,
                         (int)sample.encoder_sw_active);
            }

            service_rotation(&state, &sample, now_us);
            service_button(&state, &sample, now_us);
        } else {
            ESP_LOGW(TAG, "encoder input read failed (%s)", esp_err_to_name(ret));
            vTaskDelay(pdMS_TO_TICKS(100));
            last_wake = xTaskGetTickCount();
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(s_tuning.poll_ms));
    }
}

void encoder_input_set_monitor_only(bool monitor_only)
{
    atomic_store_explicit(&s_monitor_only, monitor_only, memory_order_release);
    atomic_store_explicit(&s_reset_requested, true, memory_order_release);
}

esp_err_t encoder_input_start(void)
{
    if (s_encoder_task != NULL) {
        return ESP_OK;
    }

    const system_config_t *config = system_config_get();
    if (config != NULL) {
        s_tuning = config->input_tuning.encoder;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_encoder source=%s poll_ms=%d steps_per_detent=%d reverse=%s button_debounce_ms=%d long_press_ms=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_ENCODER) ?
                 "spiflash" : "compiled",
             s_tuning.poll_ms, s_tuning.steps_per_detent,
             s_tuning.reverse_direction ? "true" : "false",
             s_tuning.button_debounce_ms, s_tuning.long_press_ms);

    BaseType_t ok = xTaskCreatePinnedToCore(encoder_task, "encoder_input",
                                            ENCODER_TASK_STACK, NULL,
                                            ENCODER_TASK_PRIORITY,
                                            &s_encoder_task,
                                            APP_TASK_CORE_PRO);
    if (ok != pdPASS) {
        s_encoder_task = NULL;
        ESP_LOGE(TAG, "failed to create encoder_input task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Encoder input task started on core %d", APP_TASK_CORE_PRO);
    return ESP_OK;
}
