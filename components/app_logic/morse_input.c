#include "morse_input.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "board_support.h"
#include "board_pins.h"
#include "diagnostic_service.h"
#include "system_config.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "morse_input";

_Static_assert(APP_SETTINGS_KEY_INPUT_COUNT == BOARD_MORSE_INPUT_COUNT,
               "settings and board key-input counts must match");

enum {
    MORSE_INPUT_EVENT_QUEUE_LEN = 64,
    MORSE_INPUT_TASK_STACK = 4096,
    MORSE_INPUT_TASK_PRIORITY = configMAX_PRIORITIES - 1,
    MORSE_INPUT_POLL_MS = 1,
    MORSE_INPUT_CONTACT_DEBOUNCE_MS = 3,
    MORSE_INPUT_ARM_NEUTRAL_US = 20000,
    MORSE_INPUT_NONE = 0xff,
};

typedef enum {
    PADDLE_STATE_IDLE = 0,
    PADDLE_STATE_ELEMENT_ON,
    PADDLE_STATE_ELEMENT_GAP,
} paddle_state_t;

typedef struct {
    char pattern[APP_MORSE_MAX_PATTERN_LEN + 1];
    uint8_t pattern_len;
    uint32_t char_start_us;
    uint32_t manual_down_us;
    uint32_t manual_gap_before_current_us;
    uint32_t last_element_end_us;
    bool manual_down;
    bool word_space_committed;
    uint8_t source_input;
    app_settings_keyer_type_t source_key_type;
} morse_decoder_state_t;

typedef struct {
    paddle_state_t state;
    char current_element;
    char last_element;
    uint32_t state_until_us;
    bool dit_memory;
    bool dah_memory;
    bool last_dit_active;
    bool last_dah_active;
} paddle_runtime_t;

typedef struct {
    bool raw_dit_active;
    bool raw_dah_active;
    bool stable_dit_active;
    bool stable_dah_active;
    uint32_t dit_change_us;
    uint32_t dah_change_us;
    uint32_t debounce_us;
    bool initialized;
} input_filter_t;

typedef struct {
    bool dit_active;
    bool dah_active;
} logical_input_state_t;

// GPIO ISRs are wake-up hints only. Timing, debounce, ownership, and deadline
// decisions remain in the input task so ISR latency cannot define decoding.

static DRAM_ATTR TaskHandle_t s_input_task = NULL;
static esp_timer_handle_t s_deadline_timer = NULL;
static QueueHandle_t s_event_queue = NULL;
static atomic_uint s_event_drop_count = 0;
static atomic_bool s_input_enabled = false;
static atomic_bool s_sidetone_preview = false;
static atomic_bool s_manual_only = false;
static atomic_bool s_answer_capture = true;
static atomic_bool s_capture_restart_requested = false;
static atomic_bool s_capture_restart_accept_held = true;
static atomic_bool s_monitor_only = false;
static atomic_bool s_reset_requested = true;
#if MORSESCOUT_POWER_TEST
// Battery-calibration power test harness (TF-FR-006). Test builds only. The
// harness drives a virtual straight-key contact on input 1's tip; it is OR-ed
// into the sampled levels, so debounce, sidetone, decoding and consumers run
// exactly as for a real key. No GPIO is configured or driven.
static atomic_bool s_test_armed = false;
static atomic_bool s_test_key_down = false;
static atomic_uint s_test_wpm = 15U;
#endif // MORSESCOUT_POWER_TEST

#if MORSESCOUT_USB_LINK
// Computer Link (Elecrow): keyed-output observer. Registered once by another
// task; s_key_output_down is written only by the input task.
static _Atomic(morse_input_key_output_cb_t) s_key_output_cb = NULL;
static void *volatile s_key_output_cb_arg = NULL;
static atomic_bool s_key_output_down = false;
// Raw-contacts observer (ADR 0008); s_contacts is written only by the input task.
static _Atomic(morse_input_contacts_cb_t) s_contacts_cb = NULL;
static void *volatile s_contacts_cb_arg = NULL;
static uint8_t s_contacts = 0U;
#endif // MORSESCOUT_USB_LINK

// QSO Practice decoder override (QG-31): prosign bits decoded regardless of the
// saved Prosigns setting. Written by the owning mode, read by this task.
static atomic_uint s_prosign_override = 0U;
// QSO Practice (QG-32): a run of dits past the pattern length stays one error
// signal. Written by the owning mode, read by this task.
static atomic_bool s_error_signal_hold = false;

// Memory keyer (QSO Practice, QG-21). Another task hands over a request through
// the atomics; s_memory itself belongs to the input task.
#define MORSE_INPUT_MEMORY_TEXT_LEN 64U
static char s_memory_request_text[MORSE_INPUT_MEMORY_TEXT_LEN];
static atomic_bool s_memory_request_pending = false;
static atomic_bool s_memory_cancel_requested = false;
static atomic_bool s_memory_running = false;

typedef enum {
    MEMORY_IDLE = 0,
    MEMORY_TONE,
    MEMORY_GAP,
} memory_phase_t;

typedef struct {
    char text[MORSE_INPUT_MEMORY_TEXT_LEN];
    size_t pos;                 // next character of text
    const char *pattern;        // character being keyed, NULL between characters
    size_t element;             // next element of pattern
    memory_phase_t phase;
    uint32_t until_us;
} memory_keyer_t;

static memory_keyer_t s_memory;

static morse_decoder_state_t s_decoder = {
    .word_space_committed = true,
    .source_input = MORSE_INPUT_NONE,
    .source_key_type = APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED,
};
static paddle_runtime_t s_paddle = {
    .state = PADDLE_STATE_IDLE,
    .current_element = '.',
    .last_element = '-',
};
static logical_input_state_t s_input_state = {0};
static input_filter_t s_input_filters[APP_SETTINGS_KEY_INPUT_COUNT];
static logical_input_state_t s_filtered_inputs[APP_SETTINGS_KEY_INPUT_COUNT];
static bool s_input_armed[APP_SETTINGS_KEY_INPUT_COUNT];
static uint32_t s_input_neutral_since_us[APP_SETTINGS_KEY_INPUT_COUNT];
static uint8_t s_active_input = MORSE_INPUT_NONE;
static app_key_input_settings_t s_active_profile;
static system_config_morse_tuning_t s_tuning = {
    MORSE_INPUT_POLL_MS,
    MORSE_INPUT_CONTACT_DEBOUNCE_MS,
    MORSE_INPUT_ARM_NEUTRAL_US / 1000,
};

static uint32_t now_us32(void)
{
    return (uint32_t)esp_timer_get_time();
}

/* An edge is a wakeup hint, not a captured/timestamped key event. The input
 * task resamples GPIOs, debounces and advances the decoder. Keep the ISR free
 * of decoding, logging and PSRAM access; notifications can coalesce edges. */
static void IRAM_ATTR morse_gpio_isr(void *arg)
{
    (void)arg;
    TaskHandle_t task = s_input_task;
    if (task == NULL) {
        return;
    }

    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(task, &higher_priority_task_woken);
    if (higher_priority_task_woken) {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t enable_morse_gpio_interrupts(void)
{
    const system_config_hardware_t *hardware = system_config_get_hardware();
    if (hardware == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }

    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        const gpio_num_t gpios[] = {
            (gpio_num_t)hardware->key_inputs[i].tip_gpio,
            (gpio_num_t)hardware->key_inputs[i].ring_gpio,
        };
        for (size_t contact = 0; contact < 2U; ++contact) {
            ret = gpio_set_intr_type(gpios[contact], GPIO_INTR_ANYEDGE);
            if (ret != ESP_OK) {
                return ret;
            }
            ret = gpio_isr_handler_add(gpios[contact], morse_gpio_isr, NULL);
            if (ret != ESP_OK) {
                return ret;
            }
        }
    }
    return ESP_OK;
}

static uint32_t dit_us_for_settings(const app_settings_t *settings)
{
    uint32_t wpm = settings != NULL ? settings->speed.char_wpm :
                   APP_SETTINGS_SPEED_DEFAULT_WPM;
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM || wpm > APP_SETTINGS_SPEED_MAX_WPM) {
        wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    }
    return 1200000UL / wpm;
}

static uint32_t contact_debounce_us(const app_key_input_settings_t *profile)
{
    uint32_t debounce_ms = (uint32_t)s_tuning.contact_debounce_ms;
    if (profile != NULL && profile->key_type == APP_SETTINGS_KEYER_TYPE_BUG) {
        uint32_t bug_ms = profile->bug_tweaks_enabled ?
                          profile->bug_leading_dit_debounce_ms :
                          APP_SETTINGS_KEYER_BUG_DEBOUNCE_DEFAULT_MS;
        // One filter, not two consecutive stability windows. Preserve the
        // configured bug rejection interval and the common contact minimum.
        if (bug_ms > debounce_ms) debounce_ms = bug_ms;
    }
    return debounce_ms * 1000UL;
}

static bool debounce_contact(bool raw,
                             bool *last_raw,
                             bool *stable,
                             uint32_t *change_us,
                             uint32_t now_us,
                             uint32_t debounce_us)
{
    if (raw != *last_raw) {
        *last_raw = raw;
        *change_us = now_us;
    }

    if (raw != *stable && (now_us - *change_us) >= debounce_us) {
        *stable = raw;
    }

    return *stable;
}

static void update_input_filter(size_t index,
                                const board_morse_key_input_state_t *raw,
                                uint32_t now_us,
                                const app_key_input_settings_t *profile)
{
    if (raw == NULL || index >= APP_SETTINGS_KEY_INPUT_COUNT) {
        return;
    }

    input_filter_t *filter = &s_input_filters[index];
    filter->debounce_us = contact_debounce_us(profile);
    bool raw_dit = raw->tip_active;
    bool raw_dah = raw->ring_active;
    if (profile != NULL &&
        profile->key_type == APP_SETTINGS_KEYER_TYPE_PADDLE &&
        profile->contact_order == APP_SETTINGS_KEYER_TIP_IS_DAH) {
        raw_dit = raw->ring_active;
        raw_dah = raw->tip_active;
    }
    if (profile == NULL || profile->key_type == APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED) {
        raw_dit = false;
        raw_dah = false;
    } else if (profile->key_type == APP_SETTINGS_KEYER_TYPE_STRAIGHT ||
               profile->key_type == APP_SETTINGS_KEYER_TYPE_BUG) {
        // Straight keys and bugs are both single-contact manual keys. A mono
        // plug uses tip; ring must not participate in keying or arbitration.
        raw_dah = false;
    }

    if (!filter->initialized) {
        filter->raw_dit_active = raw_dit;
        filter->raw_dah_active = raw_dah;
        filter->stable_dit_active = raw_dit;
        filter->stable_dah_active = raw_dah;
        filter->dit_change_us = now_us;
        filter->dah_change_us = now_us;
        filter->initialized = true;
    }

    s_filtered_inputs[index].dit_active =
        debounce_contact(raw_dit,
                         &filter->raw_dit_active,
                         &filter->stable_dit_active,
                         &filter->dit_change_us,
                         now_us, filter->debounce_us);
    s_filtered_inputs[index].dah_active =
        debounce_contact(raw_dah,
                         &filter->raw_dah_active,
                         &filter->stable_dah_active,
                         &filter->dah_change_us,
                         now_us, filter->debounce_us);
}

static void copy_cstr(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    if (src == NULL) {
        src = "";
    }

    size_t len = strnlen(src, dst_size - 1U);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void queue_event(const morse_input_event_t *event)
{
    if (s_event_queue == NULL || event == NULL) {
        return;
    }

    // Settings preview needs the normal debounce/keyer/audio path, but it is
    // not an activity and must not leak decoded characters to the router.
    if (atomic_load_explicit(&s_sidetone_preview, memory_order_acquire) &&
        !atomic_load_explicit(&s_input_enabled, memory_order_acquire)) {
        return;
    }

    if (xQueueSend(s_event_queue, event, 0) != pdTRUE) {
        atomic_fetch_add_explicit(&s_event_drop_count, 1U, memory_order_relaxed);
        diagnostic_counter_add(DIAGNOSTIC_COUNTER_MORSE_EVENT_DROPS, 1U);
    }
}

static uint64_t expand_timestamp_us(uint32_t timestamp_us32)
{
    uint64_t current_us = (uint64_t)esp_timer_get_time();
    uint64_t candidate = (current_us & ~UINT64_C(0xffffffff)) | timestamp_us32;
    if (candidate > current_us &&
        candidate - current_us > UINT64_C(0x80000000)) {
        candidate -= UINT64_C(0x100000000);
    }
    return candidate;
}

static void queue_key_transition(bool down, uint32_t timestamp_us)
{
    // Timing Check replays these durations. Pass the filtered transition time
    // used for the sidetone gate, not the earlier raw contact-edge time.
    morse_input_event_t event = {
        .type = down ? MORSE_INPUT_EVENT_KEY_DOWN : MORSE_INPUT_EVENT_KEY_UP,
        .timestamp_us = expand_timestamp_us(timestamp_us),
        .input_index = s_active_input,
        .key_type = s_active_profile.key_type,
    };
    queue_event(&event);
}

static void reset_pattern(void)
{
    s_decoder.pattern_len = 0;
    s_decoder.pattern[0] = '\0';
    s_decoder.char_start_us = 0;
}

static void memory_clear(void)
{
    // A mode change or reset drops the memory silently: no consumer remains.
    memset(&s_memory, 0, sizeof(s_memory));
    atomic_store_explicit(&s_memory_request_pending, false, memory_order_release);
    atomic_store_explicit(&s_memory_cancel_requested, false, memory_order_release);
    atomic_store_explicit(&s_memory_running, false, memory_order_release);
}

// Keyed output for Computer Link: the key state before the sidetone
// mute decision. Input task only. A no-op without MORSESCOUT_USB_LINK.
static void publish_key_output(bool down)
{
#if MORSESCOUT_USB_LINK
    if (atomic_exchange_explicit(&s_key_output_down, down, memory_order_acq_rel) == down) {
        return;
    }
    morse_input_key_output_cb_t cb =
        atomic_load_explicit(&s_key_output_cb, memory_order_acquire);
    if (cb != NULL) {
        cb(down, s_key_output_cb_arg);
    }
#else
    (void)down;
#endif // MORSESCOUT_USB_LINK
}

// Raw contacts for Computer Link's keyboard output (ADR 0008). Input task only.
static void publish_contacts(uint8_t contacts)
{
#if MORSESCOUT_USB_LINK
    if (contacts == s_contacts) {
        return;
    }
    s_contacts = contacts;
    morse_input_contacts_cb_t cb =
        atomic_load_explicit(&s_contacts_cb, memory_order_acquire);
    if (cb != NULL) {
        cb(contacts, s_contacts_cb_arg);
    }
#else
    (void)contacts;
#endif // MORSESCOUT_USB_LINK
}

// The active input's debounced contacts; straight keys and bugs already have
// dah forced off by update_input_filter(), so their contact reports as dit.
static void publish_active_contacts(void)
{
    uint8_t contacts = 0U;
    if (s_active_input < APP_SETTINGS_KEY_INPUT_COUNT) {
        const logical_input_state_t *in = &s_filtered_inputs[s_active_input];
        contacts = (uint8_t)((in->dit_active ? MORSE_INPUT_CONTACT_DIT : 0U) |
                             (in->dah_active ? MORSE_INPUT_CONTACT_DAH : 0U));
    }
    publish_contacts(contacts);
}

static void reset_runtime(void)
{
    publish_key_output(false);
    publish_contacts(0U);
    memory_clear();
    if (s_active_input != MORSE_INPUT_NONE) {
        diagnostic_morse_ownership(s_active_input, MORSE_INPUT_NONE, now_us32());
    }
    morse_audio_set_gate(false);
    reset_pattern();
    s_decoder.manual_down_us = 0;
    s_decoder.manual_gap_before_current_us = 0;
    s_decoder.last_element_end_us = 0;
    s_decoder.manual_down = false;
    s_decoder.word_space_committed = true;
    s_decoder.source_input = MORSE_INPUT_NONE;
    s_decoder.source_key_type = APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED;

    s_paddle.state = PADDLE_STATE_IDLE;
    s_paddle.current_element = '.';
    s_paddle.last_element = '-';
    s_paddle.state_until_us = 0;
    s_paddle.dit_memory = false;
    s_paddle.dah_memory = false;
    s_paddle.last_dit_active = false;
    s_paddle.last_dah_active = false;
    memset(s_input_filters, 0, sizeof(s_input_filters));
    memset(s_filtered_inputs, 0, sizeof(s_filtered_inputs));
    memset(s_input_armed, 0, sizeof(s_input_armed));
    memset(s_input_neutral_since_us, 0, sizeof(s_input_neutral_since_us));
    memset(&s_input_state, 0, sizeof(s_input_state));
    s_active_input = MORSE_INPUT_NONE;
    memset(&s_active_profile, 0, sizeof(s_active_profile));
}

static void restart_capture_runtime(void)
{
    publish_key_output(false);
    publish_contacts(0U);
    memory_clear();
    if (s_active_input != MORSE_INPUT_NONE) {
        diagnostic_morse_ownership(s_active_input, MORSE_INPUT_NONE, now_us32());
    }
    morse_audio_set_gate(false);
    reset_pattern();
    s_decoder.manual_down_us = 0;
    s_decoder.manual_gap_before_current_us = 0;
    s_decoder.last_element_end_us = 0;
    s_decoder.manual_down = false;
    s_decoder.word_space_committed = true;
    s_decoder.source_input = MORSE_INPUT_NONE;
    s_decoder.source_key_type = APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED;
    memset(&s_input_state, 0, sizeof(s_input_state));
    memset(&s_active_profile, 0, sizeof(s_active_profile));
    memset(&s_paddle, 0, sizeof(s_paddle));
    s_paddle.state = PADDLE_STATE_IDLE;
    s_paddle.last_element = '-';
    s_active_input = MORSE_INPUT_NONE;
}

static void set_input_gate(bool on)
{
    publish_key_output(on);
    morse_audio_set_gate(on &&
        (atomic_load_explicit(&s_answer_capture, memory_order_acquire) ||
         atomic_load_explicit(&s_sidetone_preview, memory_order_acquire)));
}

static void begin_character_source(void)
{
    if (s_decoder.pattern_len == 0U) {
        s_decoder.source_input = s_active_input;
        s_decoder.source_key_type = s_active_profile.key_type;
    }
}

static void release_active_input(void)
{
    uint8_t previous_input = s_active_input;
    s_active_input = MORSE_INPUT_NONE;
    if (previous_input != MORSE_INPUT_NONE) {
        diagnostic_morse_ownership(previous_input, MORSE_INPUT_NONE, now_us32());
    }
    memset(&s_input_state, 0, sizeof(s_input_state));
    memset(&s_active_profile, 0, sizeof(s_active_profile));
    s_decoder.manual_down = false;
    memset(&s_paddle, 0, sizeof(s_paddle));
    s_paddle.state = PADDLE_STATE_IDLE;
}

static void drop_last_element(void)
{
    if (s_decoder.pattern_len == 0U) {
        return;
    }

    s_decoder.pattern_len--;
    s_decoder.pattern[s_decoder.pattern_len] = '\0';
}

static void append_element(char element)
{
    if (s_decoder.pattern_len >= APP_MORSE_MAX_PATTERN_LEN) {
        if (element == '.' && strspn(s_decoder.pattern, ".") == s_decoder.pattern_len &&
            atomic_load_explicit(&s_error_signal_hold, memory_order_acquire)) {
            s_decoder.word_space_committed = false;
            return;
        }
        ESP_LOGD(TAG, "discarding overlong keyed pattern '%s'", s_decoder.pattern);
        reset_pattern();
        s_decoder.char_start_us = s_decoder.last_element_end_us;
    }

    s_decoder.pattern[s_decoder.pattern_len++] = element;
    s_decoder.pattern[s_decoder.pattern_len] = '\0';
    s_decoder.word_space_committed = false;
    diagnostic_morse_boundary(DIAGNOSTIC_MORSE_BOUNDARY_ELEMENT, element,
                              s_decoder.pattern_len, now_us32());
}

static void commit_character(const app_settings_t *settings)
{
    if (s_decoder.pattern_len == 0U) {
        return;
    }

    app_morse_decode_result_t decoded = {0};
    morse_input_event_t event = {
        .type = MORSE_INPUT_EVENT_UNRECOGNIZED,
        .compare_char = '\0',
        .start_ms = s_decoder.char_start_us / 1000UL,
        .end_ms = s_decoder.last_element_end_us / 1000UL,
        .input_index = s_decoder.source_input,
        .key_type = s_decoder.source_key_type,
    };
    copy_cstr(event.pattern, sizeof(event.pattern), s_decoder.pattern);

    app_prosigns_settings_t prosigns = {
        .enabled_mask = APP_PROSIGN_ALL,
    };
    if (settings != NULL) prosigns = settings->prosigns;
    prosigns.enabled_mask |= (uint16_t)atomic_load_explicit(&s_prosign_override,
                                                            memory_order_acquire);
    if (app_morse_decode_pattern(s_decoder.pattern, &prosigns, &decoded)) {
        event.type = MORSE_INPUT_EVENT_CHARACTER;
        event.compare_char = decoded.compare_char;
        copy_cstr(event.text, sizeof(event.text), decoded.text);
    } else {
        copy_cstr(event.text, sizeof(event.text), "?");
    }

    queue_event(&event);
    diagnostic_morse_boundary(DIAGNOSTIC_MORSE_BOUNDARY_CHARACTER,
                              event.compare_char, s_decoder.pattern_len,
                              now_us32());
    ESP_LOGD(TAG, "decoded pattern '%s' -> '%s'", event.pattern, event.text);
    reset_pattern();
    release_active_input();
}

static void maybe_commit_character(uint32_t now_us, const app_settings_t *settings)
{
    if (s_decoder.pattern_len == 0U || s_decoder.last_element_end_us == 0U) {
        return;
    }

    const uint32_t dit_us = dit_us_for_settings(settings);
    if ((now_us - s_decoder.last_element_end_us) >= (3UL * dit_us)) {
        commit_character(settings);
    }
}

static void maybe_commit_word_space(uint32_t now_us, const app_settings_t *settings)
{
    if (s_decoder.last_element_end_us == 0U ||
        s_decoder.pattern_len != 0U ||
        s_decoder.word_space_committed) {
        return;
    }

    const uint32_t dit_us = dit_us_for_settings(settings);
    if ((now_us - s_decoder.last_element_end_us) >= (7UL * dit_us)) {
        morse_input_event_t event = {
            .type = MORSE_INPUT_EVENT_WORD_SPACE,
            .compare_char = ' ',
            .start_ms = s_decoder.last_element_end_us / 1000UL,
            .end_ms = s_decoder.last_element_end_us / 1000UL,
            .input_index = s_decoder.source_input,
            .key_type = s_decoder.source_key_type,
        };
        copy_cstr(event.text, sizeof(event.text), " ");
        queue_event(&event);
        diagnostic_morse_boundary(DIAGNOSTIC_MORSE_BOUNDARY_WORD, ' ', 0,
                                  now_us);
        s_decoder.word_space_committed = true;
    }
}

static uint32_t manual_trailing_debounce_us(app_settings_keyer_type_t key_type,
                                            const app_key_input_settings_t *keyer)
{
    if (key_type != APP_SETTINGS_KEYER_TYPE_BUG ||
        keyer == NULL ||
        !keyer->bug_tweaks_enabled) {
        return 0;
    }

    return (uint32_t)keyer->bug_trailing_dit_debounce_ms * 1000UL;
}

static void append_manual_element(char element,
                                  app_settings_keyer_type_t key_type,
                                  const app_key_input_settings_t *keyer)
{
    uint32_t trailing_us = manual_trailing_debounce_us(key_type, keyer);
    if (trailing_us > 0U &&
        element == '-' &&
        s_decoder.pattern_len > 0U &&
        s_decoder.pattern[s_decoder.pattern_len - 1U] == '.' &&
        s_decoder.manual_gap_before_current_us <= trailing_us) {
        drop_last_element();
    }

    append_element(element);
}

static void service_manual_key(uint32_t now_us,
                               const app_settings_t *settings,
                               const app_key_input_settings_t *profile)
{
    bool down = s_input_state.dit_active || s_input_state.dah_active;

    if (down && !s_decoder.manual_down) {
        begin_character_source();
        s_decoder.manual_down = true;
        s_decoder.manual_down_us = now_us;
        if (s_decoder.pattern_len == 0U) {
            s_decoder.char_start_us = now_us;
        }
        s_decoder.manual_gap_before_current_us =
            s_decoder.last_element_end_us != 0U ?
            now_us - s_decoder.last_element_end_us : UINT32_MAX;
        queue_key_transition(true, now_us);
        set_input_gate(true);
    } else if (!down && s_decoder.manual_down) {
        s_decoder.manual_down = false;
        queue_key_transition(false, now_us);
        set_input_gate(false);

        uint32_t down_time_us = now_us - s_decoder.manual_down_us;
        char element = down_time_us > (2UL * dit_us_for_settings(settings)) ? '-' : '.';
        append_manual_element(element, profile->key_type, profile);
        s_decoder.last_element_end_us = now_us;
    }

    if (!down) {
        maybe_commit_character(now_us, settings);
        maybe_commit_word_space(now_us, settings);
    }
}

static void sample_paddles_for_current_element(const app_key_input_settings_t *profile)
{
    bool dit = s_input_state.dit_active;
    bool dah = s_input_state.dah_active;
    bool mode_b = profile->keyer_mode == APP_SETTINGS_KEYER_MODE_IAMBIC_B;
    // An element includes its following one-dit space. Curtis A remembers
    // a NEW opposite contact closure; Accu-keyer B remembers a held level.
    // Do not latch the same paddle: releasing a repeat must not add a repeat.
    if (s_paddle.state != PADDLE_STATE_IDLE) {
        if (s_paddle.current_element == '-' && dit &&
            (mode_b || !s_paddle.last_dit_active)) {
            s_paddle.dit_memory = true;
        }
        if (s_paddle.current_element == '.' && dah &&
            (mode_b || !s_paddle.last_dah_active)) {
            s_paddle.dah_memory = true;
        }
    }
    s_paddle.last_dit_active = dit;
    s_paddle.last_dah_active = dah;
}

static char select_initial_paddle_element(void)
{
    bool dit = s_input_state.dit_active;
    bool dah = s_input_state.dah_active;

    if (dit && !dah) {
        return '.';
    }
    if (dah && !dit) {
        return '-';
    }
    if (dit && dah) {
        return '.';
    }
    return 0;
}

static char opposite_element(char element)
{
    return element == '.' ? '-' : '.';
}

static char choose_next_paddle_element(void)
{
    bool dit = s_input_state.dit_active;
    bool dah = s_input_state.dah_active;
    char opposite = opposite_element(s_paddle.last_element);
    // A remembered opposite tap takes precedence even when the original
    // paddle remains held. Consume that memory when its element starts.
    if ((opposite == '.' && (dit || s_paddle.dit_memory)) ||
        (opposite == '-' && (dah || s_paddle.dah_memory))) {
        return opposite;
    }
    if (dit) return '.';
    if (dah) return '-';
    return 0;
}

static void start_paddle_element(char element,
                                 uint32_t now_us,
                                 const app_settings_t *settings,
                                 const app_key_input_settings_t *profile)
{
    if (s_decoder.pattern_len == 0U) {
        begin_character_source();
        s_decoder.char_start_us = now_us;
    }

    s_paddle.current_element = element;
    if (element == '.') s_paddle.dit_memory = false;
    else s_paddle.dah_memory = false;

    uint32_t duration_us = element == '-' ?
                           3UL * dit_us_for_settings(settings) :
                           dit_us_for_settings(settings);
    s_paddle.state_until_us = now_us + duration_us;
    s_paddle.state = PADDLE_STATE_ELEMENT_ON;
    sample_paddles_for_current_element(profile);
    set_input_gate(true);
}

static void finish_paddle_element(uint32_t now_us,
                                  const app_settings_t *settings)
{
    set_input_gate(false);
    append_element(s_paddle.current_element);
    s_paddle.last_element = s_paddle.current_element;
    s_decoder.last_element_end_us = now_us;

    s_paddle.state_until_us = now_us + dit_us_for_settings(settings);
    s_paddle.state = PADDLE_STATE_ELEMENT_GAP;
}

/* Compare modulo-32-bit microsecond timestamps across counter wrap. Signed
 * subtraction assumes deadlines are less than half the counter range away;
 * do not replace this with a direct now_us >= target_us comparison. */
static bool time_reached(uint32_t now_us, uint32_t target_us)
{
    return (int32_t)(now_us - target_us) >= 0;
}

static void service_paddle(uint32_t now_us,
                           const app_settings_t *settings,
                           const app_key_input_settings_t *profile)
{
    sample_paddles_for_current_element(profile);

    // One physical transition per service. A late gate-off must still be
    // followed by a full gap; replaying missed deadlines can erase the gap
    // before the audio task has a chance to render it.
    switch (s_paddle.state) {
    case PADDLE_STATE_IDLE:
    {
        maybe_commit_character(now_us, settings);
        char next = select_initial_paddle_element();
        if (next != 0) {
            start_paddle_element(next, now_us, settings, profile);
        } else {
            maybe_commit_word_space(now_us, settings);
        }
        break;
    }
    case PADDLE_STATE_ELEMENT_ON:
        if (time_reached(now_us, s_paddle.state_until_us)) {
            finish_paddle_element(now_us, settings);
        }
        break;
    case PADDLE_STATE_ELEMENT_GAP:
        if (time_reached(now_us, s_paddle.state_until_us)) {
            char next = choose_next_paddle_element();
            if (next != 0) {
                start_paddle_element(next, now_us, settings, profile);
            } else {
                s_paddle.state = PADDLE_STATE_IDLE;
            }
        }
        break;
    }
}

static bool profile_is_eligible(const app_key_input_settings_t *profile, bool manual_only)
{
    if (profile == NULL || profile->key_type == APP_SETTINGS_KEYER_TYPE_NOT_CONNECTED) {
        return false;
    }
    return !manual_only || profile->key_type == APP_SETTINGS_KEYER_TYPE_STRAIGHT ||
           profile->key_type == APP_SETTINGS_KEYER_TYPE_BUG;
}

static void update_input_arming(size_t index,
                                const board_morse_key_input_state_t *raw,
                                const app_key_input_settings_t *profile,
                                uint32_t now_us)
{
    // Only a paddle uses both stereo contacts. Straight keys and bugs key on
    // tip alone, so ring activity must not prevent their input from arming.
    bool active = raw->tip_active;
    if (profile != NULL && profile->key_type == APP_SETTINGS_KEYER_TYPE_PADDLE) {
        active = active || raw->ring_active;
    }

    if (!active) {
        if (s_input_neutral_since_us[index] == 0U) {
            s_input_neutral_since_us[index] = now_us;
        } else if ((now_us - s_input_neutral_since_us[index]) >=
                   (uint32_t)s_tuning.neutral_arm_ms * 1000UL) {
            s_input_armed[index] = true;
        }
    } else if ((s_active_input != MORSE_INPUT_NONE && s_active_input != index) ||
               !s_input_armed[index]) {
        if (s_active_input != MORSE_INPUT_NONE && s_active_input != index) {
            s_input_armed[index] = false;
        }
        s_input_neutral_since_us[index] = 0U;
    }
}

static bool claim_active_input(const app_settings_t *settings, bool manual_only,
                               bool accept_held)
{
    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
        const app_key_input_settings_t *profile = &settings->keyer.inputs[i];
        if ((!s_input_armed[i] && !accept_held) ||
            !profile_is_eligible(profile, manual_only) ||
            (!s_filtered_inputs[i].dit_active && !s_filtered_inputs[i].dah_active)) {
            continue;
        }
        s_active_input = (uint8_t)i;
        diagnostic_morse_ownership(MORSE_INPUT_NONE, s_active_input, now_us32());
        s_active_profile = *profile;
        s_input_state = s_filtered_inputs[i];
        s_input_armed[i] = false;
        s_input_neutral_since_us[i] = 0U;
        ESP_LOGD(TAG, "Input %u claimed (%s)", (unsigned)(i + 1U),
                 app_settings_keyer_type_label(profile->key_type));
        return true;
    }
    return false;
}

static void queue_memory_event(morse_input_event_type_t type, uint32_t now_us)
{
    morse_input_event_t event = {
        .type = type,
        .start_ms = now_us / 1000UL,
        .end_ms = now_us / 1000UL,
        .timestamp_us = expand_timestamp_us(now_us),
        .input_index = MORSE_INPUT_MEMORY_INDEX,
        .key_type = APP_SETTINGS_KEYER_TYPE_STRAIGHT,
    };
    queue_event(&event);
}

static void queue_memory_key(bool down, uint32_t now_us)
{
    morse_input_event_t event = {
        .type = down ? MORSE_INPUT_EVENT_KEY_DOWN : MORSE_INPUT_EVENT_KEY_UP,
        .timestamp_us = expand_timestamp_us(now_us),
        .input_index = MORSE_INPUT_MEMORY_INDEX,
        .key_type = APP_SETTINGS_KEYER_TYPE_STRAIGHT,
    };
    queue_event(&event);
}

static void memory_stop(bool cancelled, uint32_t now_us)
{
    if (s_memory.phase == MEMORY_TONE) {
        set_input_gate(false);
        queue_memory_key(false, now_us);
    }
    if (cancelled) {
        // The partial character was never completed: it decodes to nothing.
        reset_pattern();
    }
    memset(&s_memory, 0, sizeof(s_memory));
    queue_memory_event(cancelled ? MORSE_INPUT_EVENT_MEMORY_CANCELLED :
                                   MORSE_INPUT_EVENT_MEMORY_DONE, now_us);
    atomic_store_explicit(&s_memory_running, false, memory_order_release);
}

static bool any_contact_active(const app_settings_t *settings, bool manual_only)
{
    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
        if (profile_is_eligible(&settings->keyer.inputs[i], manual_only) &&
            (s_filtered_inputs[i].dit_active || s_filtered_inputs[i].dah_active)) {
            return true;
        }
    }
    return false;
}

static const char *memory_next_character(void)
{
    while (s_memory.text[s_memory.pos] != '\0') {
        // A prosign such as <BK> is one character (QSO Practice TU memory, D36).
        size_t consumed = 1U;
        const char *pattern = app_morse_encode_token(&s_memory.text[s_memory.pos], &consumed);
        if (s_memory.text[s_memory.pos] != ' ' && pattern != NULL) {
            // The caller steps past the token's last character.
            s_memory.pos += consumed - 1U;
            return pattern;
        }
        s_memory.pos++;
    }
    return NULL;
}

// Gap after an element: within a character, between characters, after a
// word, or the final word space before DONE.
static uint32_t memory_gap_units(void)
{
    if (s_memory.pattern[s_memory.element] != '\0') return 1U;
    char next = s_memory.text[s_memory.pos];
    // The closing "E E" is closer than a word gap (QSO Practice D34).
    if (app_morse_is_closing_gap(s_memory.text, s_memory.pos)) return APP_MORSE_CLOSING_GAP_UNITS;
    return (next == '\0' || next == ' ') ? 7U : 3U;
}

// Returns true while the memory keyer owns the decoder.
static bool memory_service(uint32_t now_us, const app_settings_t *settings,
                           bool manual_only)
{
    if (atomic_exchange_explicit(&s_memory_cancel_requested, false,
                                 memory_order_acq_rel)) {
        if (s_memory.phase != MEMORY_IDLE ||
            atomic_exchange_explicit(&s_memory_request_pending, false,
                                     memory_order_acq_rel)) {
            memory_stop(true, now_us);
        }
        return false;
    }
    if (s_memory.phase == MEMORY_IDLE) {
        if (!atomic_load_explicit(&s_memory_request_pending, memory_order_acquire)) {
            return false;
        }
        memset(&s_memory, 0, sizeof(s_memory));
        memcpy(s_memory.text, s_memory_request_text, sizeof(s_memory.text));
        s_memory.text[sizeof(s_memory.text) - 1U] = '\0';
        atomic_store_explicit(&s_memory_request_pending, false, memory_order_release);
        s_memory.phase = MEMORY_GAP;
        s_memory.until_us = now_us;
    }
    // Any key-down cancels the memory, as on a radio (QG-21).
    if (any_contact_active(settings, manual_only)) {
        memory_stop(true, now_us);
        return false;
    }
    if (!time_reached(now_us, s_memory.until_us)) return true;

    const uint32_t dit_us = dit_us_for_settings(settings);
    if (s_memory.phase == MEMORY_TONE) {
        set_input_gate(false);
        queue_memory_key(false, now_us);
        append_element(s_memory.pattern[s_memory.element++]);
        s_decoder.last_element_end_us = now_us;
        uint32_t units = memory_gap_units();
        if (s_memory.pattern[s_memory.element] == '\0') s_memory.pattern = NULL;
        s_memory.phase = MEMORY_GAP;
        s_memory.until_us = now_us + units * dit_us;
        return true;
    }

    maybe_commit_character(now_us, settings);
    maybe_commit_word_space(now_us, settings);
    if (s_memory.pattern == NULL) {
        s_memory.pattern = memory_next_character();
        s_memory.element = 0U;
        if (s_memory.pattern == NULL) {
            memory_stop(false, now_us);
            return false;
        }
        s_memory.pos++;
    }
    if (s_decoder.pattern_len == 0U) {
        s_decoder.char_start_us = now_us;
        s_decoder.source_input = MORSE_INPUT_MEMORY_INDEX;
        s_decoder.source_key_type = APP_SETTINGS_KEYER_TYPE_STRAIGHT;
    }
    char element = s_memory.pattern[s_memory.element];
    s_memory.phase = MEMORY_TONE;
    s_memory.until_us = now_us + (element == '-' ? 3U : 1U) * dit_us;
    set_input_gate(true);
    queue_memory_key(true, now_us);
    return true;
}

static void morse_deadline_callback(void *arg)
{
    (void)arg;
    // ESP_TIMER_TASK dispatch: keep this callback independent of keyer state.
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
}

static uint32_t earlier_deadline_delay(uint32_t delay_us, uint32_t deadline_us,
                                      uint32_t now_us)
{
    int32_t remaining = (int32_t)(deadline_us - now_us);
    uint32_t candidate = remaining > 0 ? (uint32_t)remaining : 1U;
    return candidate < delay_us ? candidate : delay_us;
}

static uint32_t input_deadline_delay_us(uint32_t now_us)
{
    uint32_t delay_us = (uint32_t)s_tuning.fallback_poll_ms * 1000UL;
    if (s_paddle.state != PADDLE_STATE_IDLE) {
        delay_us = earlier_deadline_delay(delay_us, s_paddle.state_until_us, now_us);
    }
    for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; ++i) {
        const input_filter_t *filter = &s_input_filters[i];
        if (!filter->initialized) continue;
        if (filter->raw_dit_active != filter->stable_dit_active) {
            delay_us = earlier_deadline_delay(delay_us,
                filter->dit_change_us + filter->debounce_us, now_us);
        }
        if (filter->raw_dah_active != filter->stable_dah_active) {
            delay_us = earlier_deadline_delay(delay_us,
                filter->dah_change_us + filter->debounce_us, now_us);
        }
    }
    return delay_us;
}

static void wait_for_input(void)
{
    uint32_t now_us = now_us32();
    uint32_t delay_us = input_deadline_delay_us(now_us);
    if (s_memory.phase != MEMORY_IDLE) {
        // The memory keyer's next element edge is a deadline as well.
        delay_us = earlier_deadline_delay(delay_us, s_memory.until_us, now_us);
    }
    // A one-shot deadline avoids the tick-phase rounding of the fallback poll.
    // GPIO notifications can interrupt this wait; cancel the obsolete timer.
    esp_err_t ret = esp_timer_start_once(s_deadline_timer, delay_us);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "deadline timer unavailable (%s); polling", esp_err_to_name(ret));
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s_tuning.fallback_poll_ms));
    (void)esp_timer_stop(s_deadline_timer); // Already expired is also normal.
}

static void morse_input_task(void *arg)
{
    (void)arg;

    bool was_enabled = false;
    bool accept_held = false;
    app_settings_t settings = {0};
    uint32_t settings_generation = UINT32_MAX;

    for (;;) {
        /* Only this task resets decoder/paddle state. Other tasks request the
         * reset atomically instead of modifying an in-progress key element. */
        if (atomic_exchange_explicit(&s_reset_requested, false,
                                     memory_order_acq_rel)) {
            reset_runtime();
            was_enabled = false;
        }
        if (atomic_exchange_explicit(&s_capture_restart_requested, false,
                                     memory_order_acq_rel)) {
            restart_capture_runtime();
            accept_held = atomic_load_explicit(&s_capture_restart_accept_held,
                                               memory_order_acquire);
        }

        bool monitor_only = atomic_load_explicit(&s_monitor_only, memory_order_acquire);
        bool enabled = atomic_load_explicit(&s_input_enabled, memory_order_acquire) ||
                       atomic_load_explicit(&s_sidetone_preview, memory_order_acquire) ||
                       monitor_only;
        if (!enabled) {
            if (was_enabled) {
                reset_runtime();
                was_enabled = false;
            }
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            continue;
        }

        if (!was_enabled) {
            reset_runtime();
            was_enabled = true;
        }

        board_morse_input_state_t raw_input_state = {0};
        esp_err_t ret = board_morse_inputs_read(&raw_input_state);
        if (ret == ESP_OK) {
            uint32_t generation = app_settings_generation();
            if (generation != settings_generation) {
                uint32_t generation_after;
                do {
                    generation = app_settings_generation();
                    app_settings_get(&settings);
                    generation_after = app_settings_generation();
                } while (generation != generation_after);
                settings_generation = generation_after;
            }
#if MORSESCOUT_POWER_TEST
            if (atomic_load_explicit(&s_test_armed, memory_order_acquire)) {
                // Local copy only; nothing is saved. Force a reload of the real
                // settings once the harness disarms.
                settings.keyer.inputs[0].key_type = APP_SETTINGS_KEYER_TYPE_STRAIGHT;
                settings.speed.char_wpm =
                    (uint8_t)atomic_load_explicit(&s_test_wpm, memory_order_acquire);
                settings_generation = UINT32_MAX;
                if (atomic_load_explicit(&s_test_key_down, memory_order_acquire)) {
                    raw_input_state.key_inputs[0].tip_active = true;
                }
            }
#endif // MORSESCOUT_POWER_TEST
            uint32_t now_us = now_us32();
            bool manual_only = atomic_load_explicit(&s_manual_only, memory_order_acquire);
            for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
                const app_key_input_settings_t *profile =
                    s_active_input == i ? &s_active_profile : &settings.keyer.inputs[i];
                update_input_filter(i, &raw_input_state.key_inputs[i], now_us, profile);
                update_input_arming(i, &raw_input_state.key_inputs[i], profile,
                                    now_us);
            }

            if (diagnostic_feature_enabled(DIAGNOSTIC_FEATURE_MORSE_CAPTURE)) {
                uint16_t raw_mask = 0U;
                for (size_t i = 0; i < APP_SETTINGS_KEY_INPUT_COUNT; i++) {
                    if (raw_input_state.key_inputs[i].tip_active) {
                        raw_mask |= (uint16_t)(1U << (i * 2U));
                    }
                    if (raw_input_state.key_inputs[i].ring_active) {
                        raw_mask |= (uint16_t)(1U << (i * 2U + 1U));
                    }
                }
                diagnostic_morse_sample(raw_mask, now_us);
            }

            if (monitor_only) {
                reset_runtime();
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s_tuning.fallback_poll_ms));
                continue;
            }

            if (s_active_input == MORSE_INPUT_NONE &&
                memory_service(now_us, &settings, manual_only)) {
                publish_active_contacts();
                wait_for_input();
                continue;
            }

            if (s_active_input == MORSE_INPUT_NONE) {
                maybe_commit_word_space(now_us, &settings);
                if (claim_active_input(&settings, manual_only, accept_held)) {
                    accept_held = false;
                }
            }

            if (s_active_input != MORSE_INPUT_NONE) {
                s_input_state = s_filtered_inputs[s_active_input];
                if (s_active_profile.key_type == APP_SETTINGS_KEYER_TYPE_PADDLE) {
                    service_paddle(now_us, &settings, &s_active_profile);
                } else {
                    service_manual_key(now_us, &settings, &s_active_profile);
                }
            }
        } else {
            ESP_LOGW(TAG, "Morse input read failed (%s)", esp_err_to_name(ret));
            reset_runtime();
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        publish_active_contacts();
        wait_for_input();
    }
}

esp_err_t morse_input_start(void)
{
    if (s_input_task != NULL) {
        return ESP_OK;
    }

    const system_config_t *config = system_config_get();
    if (config != NULL) {
        s_tuning = config->input_tuning.morse;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_morse source=%s fallback_poll_ms=%d contact_debounce_ms=%d neutral_arm_ms=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_MORSE) ?
                 "spiflash" : "compiled",
             s_tuning.fallback_poll_ms, s_tuning.contact_debounce_ms,
             s_tuning.neutral_arm_ms);

    if (s_event_queue == NULL) {
        s_event_queue = xQueueCreate(MORSE_INPUT_EVENT_QUEUE_LEN, sizeof(morse_input_event_t));
        if (s_event_queue == NULL) {
            ESP_LOGE(TAG, "failed to create Morse input event queue");
            return ESP_ERR_NO_MEM;
        }
    }

    const esp_timer_create_args_t timer_args = {
        .callback = morse_deadline_callback,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "morse_deadline",
    };
    esp_err_t timer_ret = esp_timer_create(&timer_args, &s_deadline_timer);
    if (timer_ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to create Morse deadline timer (%s)", esp_err_to_name(timer_ret));
        return timer_ret;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(morse_input_task, "morse_input",
                                            MORSE_INPUT_TASK_STACK, NULL,
                                            MORSE_INPUT_TASK_PRIORITY,
                                            &s_input_task,
                                            APP_TASK_CORE_APP);
    if (ok != pdPASS) {
        s_input_task = NULL;
        (void)esp_timer_delete(s_deadline_timer);
        s_deadline_timer = NULL;
        ESP_LOGE(TAG, "failed to create morse_input task");
        return ESP_ERR_NO_MEM;
    }

    esp_err_t interrupt_ret = enable_morse_gpio_interrupts();
    if (interrupt_ret != ESP_OK) {
        ESP_LOGW(TAG, "GPIO edge wakeup unavailable (%s); using 1 ms polling",
                 esp_err_to_name(interrupt_ret));
    }

    ESP_LOGI(TAG, "Morse three-input task started on core %d priority %d",
             APP_TASK_CORE_APP, MORSE_INPUT_TASK_PRIORITY);
    return ESP_OK;
}

void morse_input_set_manual_only(bool manual_only)
{
    atomic_store_explicit(&s_manual_only, manual_only, memory_order_release);
}

#if MORSESCOUT_POWER_TEST
void morse_input_test_arm(bool armed, uint32_t wpm)
{
    atomic_store_explicit(&s_test_key_down, false, memory_order_release);
    atomic_store_explicit(&s_test_wpm, wpm, memory_order_release);
    atomic_store_explicit(&s_test_armed, armed, memory_order_release);
    // Re-claim the input so the forced straight-key profile (or the real one
    // after disarming) takes effect from a clean decoder state.
    atomic_store_explicit(&s_reset_requested, true, memory_order_release);
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
}

void morse_input_test_set_key(bool down)
{
    if (!atomic_load_explicit(&s_test_armed, memory_order_acquire)) return;
    atomic_store_explicit(&s_test_key_down, down, memory_order_release);
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
}
#endif // MORSESCOUT_POWER_TEST

#if MORSESCOUT_USB_LINK
void morse_input_set_key_output_observer(morse_input_key_output_cb_t cb, void *arg)
{
    atomic_store_explicit(&s_key_output_cb, NULL, memory_order_release);
    s_key_output_cb_arg = arg;
    atomic_store_explicit(&s_key_output_cb, cb, memory_order_release);
}

bool morse_input_key_output_down(void)
{
    return atomic_load_explicit(&s_key_output_down, memory_order_acquire);
}

void morse_input_set_contacts_observer(morse_input_contacts_cb_t cb, void *arg)
{
    atomic_store_explicit(&s_contacts_cb, NULL, memory_order_release);
    s_contacts_cb_arg = arg;
    atomic_store_explicit(&s_contacts_cb, cb, memory_order_release);
}
#endif // MORSESCOUT_USB_LINK

void morse_input_set_prosign_override(uint16_t enabled_mask)
{
    atomic_store_explicit(&s_prosign_override, enabled_mask, memory_order_release);
}

void morse_input_set_error_signal_hold(bool enabled)
{
    atomic_store_explicit(&s_error_signal_hold, enabled, memory_order_release);
}

esp_err_t morse_input_memory_send(const char *text)
{
    if (text == NULL || text[0] == '\0') return ESP_ERR_INVALID_ARG;
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(&s_memory_running, &expected, true,
                                                 memory_order_acq_rel,
                                                 memory_order_acquire)) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t len = strnlen(text, MORSE_INPUT_MEMORY_TEXT_LEN - 1U);
    memcpy(s_memory_request_text, text, len);
    s_memory_request_text[len] = '\0';
    atomic_store_explicit(&s_memory_cancel_requested, false, memory_order_release);
    atomic_store_explicit(&s_memory_request_pending, true, memory_order_release);
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
    return ESP_OK;
}

void morse_input_memory_cancel(void)
{
    if (!atomic_load_explicit(&s_memory_running, memory_order_acquire)) return;
    atomic_store_explicit(&s_memory_cancel_requested, true, memory_order_release);
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
}

bool morse_input_memory_active(void)
{
    return atomic_load_explicit(&s_memory_running, memory_order_acquire);
}

void morse_input_set_monitor_only(bool monitor_only)
{
    atomic_store_explicit(&s_monitor_only, monitor_only, memory_order_release);
    atomic_store_explicit(&s_reset_requested, true, memory_order_release);
    morse_audio_set_gate(false);
    if (s_input_task != NULL) xTaskNotifyGive(s_input_task);
}

void morse_input_set_answer_capture(bool enabled)
{
    atomic_store_explicit(&s_answer_capture, enabled, memory_order_release);
    atomic_store_explicit(&s_capture_restart_accept_held, enabled,
                          memory_order_release);
    atomic_store_explicit(&s_capture_restart_requested, true,
                          memory_order_release);
    if (!enabled) {
        morse_audio_set_gate(false);
    }
    if (s_input_task != NULL) {
        xTaskNotifyGive(s_input_task);
    }
}

void morse_input_restart_capture(bool accept_held)
{
    atomic_store_explicit(&s_capture_restart_accept_held, accept_held,
                          memory_order_release);
    atomic_store_explicit(&s_capture_restart_requested, true,
                          memory_order_release);
    if (s_input_task != NULL) {
        xTaskNotifyGive(s_input_task);
    }
}

void morse_input_set_enabled(bool enabled)
{
    if (!enabled) {
        // The router may disable and re-enable input before this 1 ms task gets
        // scheduled. Keep an explicit reset request so that a character or
        // ownership state can never leak across activity modes.
        atomic_store_explicit(&s_reset_requested, true, memory_order_release);
    }
    atomic_store_explicit(&s_input_enabled, enabled, memory_order_release);
    if (!enabled) {
        morse_audio_set_gate(false);
    } else if (s_input_task != NULL) {
        xTaskNotifyGive(s_input_task);
    }
}

void morse_input_set_sidetone_preview(bool enabled)
{
    atomic_store_explicit(&s_sidetone_preview, enabled, memory_order_release);
    atomic_store_explicit(&s_reset_requested, true, memory_order_release);
    if (!enabled) {
        morse_audio_set_gate(false);
    }
    if (s_input_task != NULL) {
        xTaskNotifyGive(s_input_task);
    }
}

esp_err_t morse_input_read_event(morse_input_event_t *out_event, uint32_t timeout_ms)
{
    if (out_event == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_event_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    TickType_t timeout_ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    if (xQueueReceive(s_event_queue, out_event, timeout_ticks) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}

uint32_t morse_input_event_drop_count(void)
{
    return atomic_load_explicit(&s_event_drop_count, memory_order_relaxed);
}
