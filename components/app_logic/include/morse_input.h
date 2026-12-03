#pragma once

#include "esp_err.h"
#include "app_morse.h"
#include "app_settings.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MORSE_INPUT_EVENT_CHARACTER,
    MORSE_INPUT_EVENT_WORD_SPACE,
    MORSE_INPUT_EVENT_UNRECOGNIZED,
    MORSE_INPUT_EVENT_KEY_DOWN,
    MORSE_INPUT_EVENT_KEY_UP,
    // Memory keyer (QSO Practice): its transmission ended in full, or was
    // cancelled by morse_input_memory_cancel() or a key-down. Queued after
    // the memory's last decoded event, so consumers see them in order.
    MORSE_INPUT_EVENT_MEMORY_DONE,
    MORSE_INPUT_EVENT_MEMORY_CANCELLED,
} morse_input_event_type_t;

// input_index of events the memory keyer produced (no physical input).
#define MORSE_INPUT_MEMORY_INDEX 3U

typedef struct {
    morse_input_event_type_t type;
    char compare_char;
    char text[APP_MORSE_TOKEN_TEXT_LEN];
    char pattern[APP_MORSE_MAX_PATTERN_LEN + 1];
    uint32_t start_ms;              // monotonic key/decode time, milliseconds
    uint32_t end_ms;                // same time base; meaningful for durations
    uint64_t timestamp_us;          // monotonic sample/event timestamp
    uint8_t input_index;            // 0..2, or UINT8_MAX for no physical input
    app_settings_keyer_type_t key_type;
} morse_input_event_t;

// GPIO interrupts only wake the input task; they are not a lossless edge
// stream. The task resamples contacts, debounces them, and owns the deadline
// timer, so consumers receive effective filtered changes.
esp_err_t morse_input_start(void);
void morse_input_set_enabled(bool enabled);
// Enables key-to-sidetone monitoring without publishing decoder events or
// taking ownership of an activity's normal input-enable state. Intended for
// short-lived settings previews; disabling it always closes the audio gate.
void morse_input_set_sidetone_preview(bool enabled);
void morse_input_set_manual_only(bool manual_only);
void morse_input_set_monitor_only(bool monitor_only);
// Controls sidetone/capture while leaving the scanner task running. Calling
// this function also restarts decoder ownership and accepts a held contact
// when capture is enabled.
void morse_input_set_answer_capture(bool enabled);
// Restarts decoder ownership without changing whether capture is enabled.
// When accept_held is false, a contact already down at the restart boundary
// must be released and re-keyed before it can begin a new character.
void morse_input_restart_capture(bool accept_held);
// Decodes these prosigns whatever the saved Prosigns setting says, without
// changing it (QSO Practice, QG-31). 0 removes the override; the owning mode must
// clear it when it ends.
void morse_input_set_prosign_override(uint16_t enabled_mask);
// Keeps an all-dit run longer than a pattern as one unrecognized pattern of
// dits instead of restarting the character, so a long error signal stays an
// error signal (QSO Practice, QG-32). The owning mode must clear it when it ends.
void morse_input_set_error_signal_hold(bool enabled);
// Memory keyer (QSO Practice, QG-21): keys text (letters, digits, '?', '/' and
// spaces) at the saved character speed through the same sidetone gate and
// decoder as a key, with perfect timing. Events carry
// MORSE_INPUT_MEMORY_INDEX. A key-down on any input cancels it. Returns
// ESP_ERR_INVALID_STATE while a memory transmission is pending or running.
esp_err_t morse_input_memory_send(const char *text);
void morse_input_memory_cancel(void);
bool morse_input_memory_active(void);
// Queue overflow is intentional and is reported by morse_input_event_drop_count();
// consumers must tolerate missing intermediate events.
esp_err_t morse_input_read_event(morse_input_event_t *out_event, uint32_t timeout_ms);
uint32_t morse_input_event_drop_count(void);

#if MORSESCOUT_POWER_TEST
// Battery-calibration power test harness only (TF-FR-006). Arming forces a
// straight-key profile and `wpm` character speed on input 1 in the input
// task's local settings copy (never saved); set_key drives a virtual tip
// contact and is ignored unless armed. No GPIO is touched.
void morse_input_test_arm(bool armed, uint32_t wpm);
void morse_input_test_set_key(bool down);
#endif // MORSESCOUT_POWER_TEST

#if MORSESCOUT_USB_LINK
// Computer Link (Elecrow builds). Called from the morse_input task whenever the
// keyed output (the same on/off that drives the sidetone, before the sidetone
// mute decision) changes, and with false whenever the input runtime resets.
// It reports a level, not an edge stream, so a consumer that misses a call
// still converges on the current state. The callback must not block.
typedef void (*morse_input_key_output_cb_t)(bool down, void *arg);
void morse_input_set_key_output_observer(morse_input_key_output_cb_t cb, void *arg);
bool morse_input_key_output_down(void);

// Raw contacts of the input that owns the decoder, after debounce and the
// paddle contact-order swap, before the keyer (ADR 0008). A straight key or
// bug reports its single contact as DIT. Reported as a level with the same
// rules as the key-output observer: from the morse_input task, 0 whenever no
// input is active or the runtime resets. The callback must not block.
#define MORSE_INPUT_CONTACT_DIT 0x01u
#define MORSE_INPUT_CONTACT_DAH 0x02u
typedef void (*morse_input_contacts_cb_t)(uint8_t contacts, void *arg);
void morse_input_set_contacts_observer(morse_input_contacts_cb_t cb, void *arg);
#endif // MORSESCOUT_USB_LINK

#ifdef __cplusplus
}
#endif
