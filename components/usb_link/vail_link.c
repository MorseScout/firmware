// Vail session logic for Computer Link: see vail_link.h. Issue #100;
// ADR 0007 (docs/adr/0007-computer-link-vail-group-and-send-practice-scope.md).

#include "vail_link.h"

#include <math.h>
#include <string.h>

#define VAIL_LINK_NONE 0xFFU

void vail_link_init(vail_link_t *link, uint8_t min_wpm, uint8_t max_wpm)
{
    memset(link, 0, sizeof(*link));
    link->speed_min_wpm = min_wpm;
    link->speed_max_wpm = max_wpm;
    link->cc1 = VAIL_LINK_NONE;
    link->cc2 = VAIL_LINK_NONE;
}

static bool vail_on(const vail_link_t *link)
{
    return link->config.midi && link->config.vail;
}

static bool speed_allowed(const vail_link_t *link)
{
    return vail_on(link) && link->config.sets_speed && link->connected;
}

static bool pitch_allowed(const vail_link_t *link)
{
    return vail_on(link) && link->config.sets_pitch && link->connected;
}

// Applies Vail's last CC1 or ends the overlay, as the switches now allow.
static void update_speed(vail_link_t *link, bool resend)
{
    uint8_t wpm = 0U;
    if (speed_allowed(link) && link->cc1 != VAIL_LINK_NONE) {
        wpm = vail_link_cc1_to_wpm(link->cc1, link->speed_min_wpm, link->speed_max_wpm);
    }
    if (wpm != 0U && (resend || link->speed_wpm == 0U)) {
        link->speed_seq++;
    }
    link->speed_wpm = wpm;
}

static void update_pitch(vail_link_t *link, bool resend)
{
    uint16_t hz = 0U;
    if (pitch_allowed(link) && link->cc2 != VAIL_LINK_NONE) {
        hz = vail_link_note_to_hz(link->cc2);
    }
    if (hz != 0U && (resend || link->pitch_hz == 0U)) {
        link->pitch_seq++;
    }
    link->pitch_hz = hz;
}

static bool room_allowed(const vail_link_t *link)
{
    return vail_on(link) && link->config.room_audio && link->connected;
}

static void room_silence(vail_link_t *link)
{
    link->open_notes = 0U;
    link->room_tone = false;
}

static void update_all(vail_link_t *link)
{
    update_speed(link, false);
    update_pitch(link, false);
    if (!room_allowed(link)) {
        room_silence(link);
    }
}

static void handle_note(vail_link_t *link, bool on, uint8_t note, uint32_t now_ms)
{
    if (!room_allowed(link)) {
        return;
    }
    // Every other station's keying, mono: the first open note starts the
    // tone at its pitch and the last close ends it.
    if (on) {
        if (link->open_notes < UINT8_MAX) {
            link->open_notes++;
        }
        if (!link->room_tone) {
            link->room_tone = true;
            link->room_pitch_hz = vail_link_note_to_hz(note);
            link->room_tone_start_ms = now_ms;
        }
    } else if (link->open_notes > 0U) {
        // A Note Off with nothing open (a duplicate) is ignored.
        link->open_notes--;
        if (link->open_notes == 0U) {
            link->room_tone = false;
        }
    }
}

void vail_link_configure(vail_link_t *link, const vail_link_config_t *config)
{
    link->config = *config;
    update_all(link);
}

void vail_link_connection_reset(vail_link_t *link)
{
    link->midi_mode = false;
    link->cc1 = VAIL_LINK_NONE;
    link->cc2 = VAIL_LINK_NONE;
    update_all(link);
}

void vail_link_set_connected(vail_link_t *link, bool connected)
{
    link->connected = connected;
    update_all(link);
}

static void handle_control_change(vail_link_t *link, uint8_t controller, uint8_t value)
{
    switch (controller) {
    case 0:
        link->midi_mode = value < 0x40U;
        break;
    case 1:
        link->cc1 = value;
        update_speed(link, true);
        break;
    case 2:
        link->cc2 = value;
        update_pitch(link, true);
        break;
    default:
        // CC3 paddle swap, CC4 radio mode, CC5 buzzer and CC6 reset are
        // never honored (D62).
        break;
    }
}

void vail_link_midi(vail_link_t *link, const uint8_t packet[4], uint32_t now_ms)
{
    const uint8_t cin = packet[0] & 0x0FU;
    const uint8_t status = packet[1] & 0xF0U;
    const uint8_t data1 = packet[2] & 0x7FU;
    const uint8_t data2 = packet[3] & 0x7FU;
    if (cin == 0x0BU && status == 0xB0U) {
        handle_control_change(link, data1, data2);
    } else if (cin == 0x09U && status == 0x90U) {
        // Note On with velocity 0 is a Note Off.
        handle_note(link, data2 != 0U, data1, now_ms);
    } else if (cin == 0x08U && status == 0x80U) {
        handle_note(link, false, data1, now_ms);
    }
    // Program Change (Vail's keyer type) is logged by usb_link, not applied.
}

void vail_link_tick(vail_link_t *link, uint32_t now_ms)
{
    // A Note Off that never arrives must not hold the room tone.
    if (link->room_tone &&
        (uint32_t)(now_ms - link->room_tone_start_ms) > VAIL_LINK_ROOM_TONE_MAX_MS) {
        room_silence(link);
    }
}

vail_link_state_t vail_link_state(const vail_link_t *link)
{
    return (vail_link_state_t){
        .suppress_ctrl = vail_on(link) && link->midi_mode,
        .sidetone_muted = vail_on(link) && !link->config.local_sidetone,
        .speed_wpm = link->speed_wpm,
        .speed_seq = link->speed_seq,
        .pitch_hz = link->pitch_hz,
        .pitch_seq = link->pitch_seq,
        .room_active = room_allowed(link),
        .room_tone = link->room_tone,
        .room_pitch_hz = link->room_pitch_hz,
    };
}

uint8_t vail_link_cc1_to_wpm(uint8_t value, uint8_t min_wpm, uint8_t max_wpm)
{
    if (value == 0U) {
        return 0U;
    }
    // dit = 2 x value ms, and PARIS gives WPM = 1200 / dit = 600 / value.
    unsigned wpm = (600U + value / 2U) / value;
    if (wpm < min_wpm) {
        wpm = min_wpm;
    } else if (wpm > max_wpm) {
        wpm = max_wpm;
    }
    return (uint8_t)wpm;
}
uint16_t vail_link_note_to_hz(uint8_t note)
{
    double hz = 440.0 * pow(2.0, ((double)note - 69.0) / 12.0);
    if (hz < (double)VAIL_LINK_PITCH_MIN_HZ) {
        return VAIL_LINK_PITCH_MIN_HZ;
    }
    if (hz > (double)VAIL_LINK_PITCH_MAX_HZ) {
        return VAIL_LINK_PITCH_MAX_HZ;
    }
    return (uint16_t)lround(hz);
}
