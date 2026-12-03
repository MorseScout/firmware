// Computer Link, application side (#100): the effects usb_link's Vail session
// has on the device, and the Send Practice scope (D64). See computer_link.h.

#include "computer_link.h"

#if MORSESCOUT_USB_LINK

#include <stdbool.h>

#include "app_router.h"
#include "app_settings.h"
#include "app_tasks.h"
#include "morse_audio.h"
#include "usb_link.h"

// The room plays on received-station voice 0; Computer Link is active only
// in Send Practice, which uses no other voice.
#define ROOM_VOICE 0U

// Owned by the usb_link task and TinyUSB task under usb_link's Vail lock.
static uint16_t s_room_voice_hz;

static bool room_tone(bool on, uint16_t pitch_hz)
{
    if (on && pitch_hz != s_room_voice_hz) {
        // D63: Vail's receive note, at sidetone level under Morse volume.
        const morse_audio_voice_config_t config = {
            .pitch_hz = pitch_hz,
            .level_permille = 1000U,
        };
        if (morse_audio_voice_configure(ROOM_VOICE, &config) != ESP_OK) {
            return false;
        }
        s_room_voice_hz = pitch_hz;
    }
    return morse_audio_voice_gate(ROOM_VOICE, on) == ESP_OK;
}

static bool room_active(bool active)
{
    if (active) {
        // Another activity (QSO Practice) may have configured this voice:
        // configure it again on the first tone.
        s_room_voice_hz = 0U;
    }
    // Semi break-in (D26, D63): the room is muted from the operator's
    // key-down until 7 dits after the last key-up.
    app_settings_t settings;
    app_settings_get(&settings);
    return morse_audio_set_break_in(active, settings.speed.char_wpm) == ESP_OK;
}

static bool speed_overlay(uint8_t wpm)
{
    // usb_link's task carries key edges; the settings lock may wait for a
    // flash write, so the application action task applies the speed.
    return app_tasks_post_computer_link_speed(wpm);
}

static void pitch_overlay(uint16_t pitch_hz)
{
    morse_audio_set_frequency_overlay(pitch_hz);
}

static void sidetone_muted(bool muted)
{
    morse_audio_set_sidetone_muted(muted);
}

void computer_link_register_effects(void)
{
    const usb_link_effects_t effects = {
        .room_tone = room_tone,
        .room_active = room_active,
        .speed_overlay = speed_overlay,
        .pitch_overlay = pitch_overlay,
        .sidetone_muted = sidetone_muted,
        .speed_min_wpm = APP_SETTINGS_SPEED_MIN_WPM,
        .speed_max_wpm = APP_SETTINGS_SPEED_MAX_WPM,
    };
    usb_link_set_effects(&effects);
}

void computer_link_stop(void)
{
    const usb_link_outputs_t off = {0};
    usb_link_set_outputs(&off);
    // usb_link ends the overlay too, but through the action queue; restore
    // the speed now so a screen opened next never sees Vail's speed.
    computer_link_apply_speed(0U);
}

void computer_link_apply_speed(uint8_t wpm)
{
    if (wpm != 0U && app_router_get_mode() != APP_MODE_SEND_PRACTICE) {
        return; // a late resend after Send Practice ended (D64)
    }
    // app_settings keeps the operator's speed, saves only it and restores it
    // when the overlay ends, unless the operator changed the speed meanwhile.
    (void)app_settings_set_speed_overlay(wpm);
}

#else // MORSESCOUT_USB_LINK

void computer_link_register_effects(void)
{
}

void computer_link_stop(void)
{
}

void computer_link_apply_speed(uint8_t wpm)
{
    (void)wpm;
}

#endif // MORSESCOUT_USB_LINK
