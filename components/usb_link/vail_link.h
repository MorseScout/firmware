#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Vail session logic for Computer Link (D61-D63, UI-FR-057A, AL-FR-184..189).
 *
 * Pure C with no RTOS dependency, so it runs on the host in tests. usb_link
 * feeds it the panel switches, the USB connection state, every MIDI packet
 * the computer sends and a millisecond clock, then reads the decisions back
 * with vail_link_state() and applies them. The caller serializes all calls.
 *
 * What it decides:
 *  - Vail mode: Vail's CC0 "MIDI mode" suppresses the keyboard (CC0 < 0x40).
 *  - Session overlays (D62): CC1 (dit = value x 2 ms) as a speed in WPM and
 *    CC2 (a MIDI note) as a sidetone pitch, each only while its switch is on.
 *    The overlay sequence numbers advance on every application, so a resend
 *    of the same value applies again (the last change wins).
 *  - Room audio (D63): Note On/Off from the computer, counted so overlapping
 *    stations merge into one tone; a tone held longer than 5 s is ended.
 *  - Local sidetone: muted while MIDI and Vail are on and the switch is off.
 */

#define VAIL_LINK_ROOM_TONE_MAX_MS 5000U
#define VAIL_LINK_PITCH_MIN_HZ 100U
#define VAIL_LINK_PITCH_MAX_HZ 2000U

typedef struct {
    bool midi;            // the MIDI output switch (Keyboard does not matter here)
    bool vail;            // Enable Vail (Requires MIDI)
    bool room_audio;      // play the Vail room
    bool local_sidetone;  // off mutes the sidetone while MIDI and Vail are on
    bool sets_speed;      // apply CC1
    bool sets_pitch;      // apply CC2
} vail_link_config_t;

typedef struct {
    bool suppress_ctrl;     // Vail is on and has announced MIDI mode
    bool sidetone_muted;
    uint8_t speed_wpm;      // 0 = no speed overlay
    uint32_t speed_seq;     // advances whenever speed_wpm is (re)applied
    uint16_t pitch_hz;      // 0 = no pitch overlay
    uint32_t pitch_seq;     // advances whenever pitch_hz is (re)applied
    bool room_active;       // Room audio is playing (semi break-in on)
    bool room_tone;         // a received tone sounds now
    uint16_t room_pitch_hz; // pitch of the current or last received tone
} vail_link_state_t;

typedef struct {
    vail_link_config_t config;
    uint8_t speed_min_wpm;
    uint8_t speed_max_wpm;
    bool connected;      // configured by the computer and not suspended
    bool midi_mode;      // CC0 < 0x40 on this connection
    uint8_t cc1;         // last CC1 on this connection, 0xFF = none
    uint8_t cc2;         // last CC2 on this connection, 0xFF = none
    uint8_t speed_wpm;
    uint32_t speed_seq;
    uint16_t pitch_hz;
    uint32_t pitch_seq;
    uint8_t open_notes;
    bool room_tone;
    uint16_t room_pitch_hz;
    uint32_t room_tone_start_ms;
} vail_link_t;

// All switches off, not connected. Speeds are limited to [min_wpm, max_wpm].
void vail_link_init(vail_link_t *link, uint8_t min_wpm, uint8_t max_wpm);

// Applies the panel switches. Switching an overlay on applies Vail's last
// value on this connection; switching it, Vail or MIDI off ends it.
void vail_link_configure(vail_link_t *link, const vail_link_config_t *config);

// A new connection (the computer configured the device): Vail announces its
// mode and settings again, so what the last connection said is forgotten.
void vail_link_connection_reset(vail_link_t *link);

// Configured and not suspended. Disconnect or suspend ends the overlays and
// silences the room. A resume reapplies Vail's last values on this
// connection; a new connection waits for Vail to send them again.
void vail_link_set_connected(vail_link_t *link, bool connected);

// One USB-MIDI event packet from the computer (cable 0).
void vail_link_midi(vail_link_t *link, const uint8_t packet[4], uint32_t now_ms);

// Ends a received tone held longer than VAIL_LINK_ROOM_TONE_MAX_MS.
void vail_link_tick(vail_link_t *link, uint32_t now_ms);

vail_link_state_t vail_link_state(const vail_link_t *link);

// Conversions (D62/D63), exposed for logging.
uint8_t vail_link_cc1_to_wpm(uint8_t value, uint8_t min_wpm, uint8_t max_wpm); // 0 for value 0
uint16_t vail_link_note_to_hz(uint8_t note); // A4 = 440 Hz, limited to 100..2000

#ifdef __cplusplus
}
#endif
