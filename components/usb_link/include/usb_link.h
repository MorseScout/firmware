#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Computer Link (Elecrow builds; UI-FR-057A, ADR 0007, which supersedes ADR
// 0006 Decision 3). A composite HID keyboard + MIDI device on the J16
// high-speed OTG port, active only while Send Practice is open (D64). As on a
// Vail adapter, the keyboard sends the raw paddles, dit (or a straight key)
// as Left Ctrl and dah as Right Ctrl, so the computer runs its own keyer
// (ADR 0008); MIDI sends Morse Scout's keyed output as note 0 on channel 1.
// The implementation compiles to nothing in builds without
// MORSESCOUT_USB_LINK (legacy WaveShare).

// Output switches. Both are off at start-up and are not saved. The TinyUSB
// stack is installed while either is on and removed once both are off, so
// the device exists for the computer only while it is in use.
//  - keyboard: send dit as Left Ctrl and dah as Right Ctrl.
//  - midi: send the keyed output as MIDI note 0.
typedef struct {
    bool keyboard;
    bool midi;
} usb_link_outputs_t;

// Vail preferences (D61-D63), saved in NVS namespace "usb_link". They act
// only while MIDI is on; Vail alone never makes the device present.
//  - vail: follow Vail's CC0 "MIDI mode", which suppresses the keyboard.
//  - room_audio: play the Vail room (other stations' keying) on the device.
//  - local_sidetone: off mutes the device sidetone while MIDI and Vail are on.
//  - sets_speed / sets_pitch: apply Vail's speed (CC1) and transmit tone
//    (CC2) as session overlays; the saved settings are never changed.
typedef struct {
    bool vail;
    bool room_audio;
    bool local_sidetone;
    bool sets_speed;
    bool sets_pitch;
} usb_link_vail_prefs_t;

// What Computer Link changes outside USB. main registers the application's
// implementation before usb_link_start(). Every callback must return without
// blocking.
//  - room_tone and room_active run on the TinyUSB or usb_link task, with the
//    usb_link Vail lock held. They return false when the change could not be
//    queued; usb_link counts the drop and retries.
//  - speed_overlay, pitch_overlay and sidetone_muted run on the usb_link task.
//    0 ends an overlay and restores the device's own value. speed_overlay
//    returns false when it could not be queued; usb_link retries it.
typedef struct {
    bool (*room_tone)(bool on, uint16_t pitch_hz);
    bool (*room_active)(bool active);
    bool (*speed_overlay)(uint8_t wpm);
    void (*pitch_overlay)(uint16_t pitch_hz);
    void (*sidetone_muted)(bool muted);
    uint8_t speed_min_wpm; // the device speed range for Vail's CC1
    uint8_t speed_max_wpm;
} usb_link_effects_t;

typedef enum {
    USB_LINK_STATUS_OFF = 0,   // no output switch is on
    USB_LINK_STATUS_READY,     // a switch is on; no active host connection
    USB_LINK_STATUS_CONNECTED, // a switch is on; configured and not suspended
    USB_LINK_STATUS_ERROR,     // a switch is on; the USB stack failed to start
} usb_link_status_t;

// Copies the effects (or NULL for none). Call before usb_link_start().
void usb_link_set_effects(const usb_link_effects_t *effects);

// Loads the saved Vail preferences and starts the usb_link task. TinyUSB is
// installed later, on first enable. Call after NVS is initialized.
esp_err_t usb_link_start(void);

// morse_input key-output observer (morse_input_key_output_cb_t): MIDI.
void usb_link_key_output(bool down, void *arg);
// morse_input contacts observer (morse_input_contacts_cb_t): the keyboard.
// The bits equal MORSE_INPUT_CONTACT_DIT and MORSE_INPUT_CONTACT_DAH.
#define USB_LINK_CONTACT_DIT 0x01u
#define USB_LINK_CONTACT_DAH 0x02u
void usb_link_key_contacts(uint8_t contacts, void *arg);

// Thread-safe; callable from the UI and application tasks.
void usb_link_set_outputs(const usb_link_outputs_t *outputs);
usb_link_outputs_t usb_link_get_outputs(void);
// Applies the preferences and saves them when they changed.
void usb_link_set_vail_prefs(const usb_link_vail_prefs_t *prefs);
usb_link_vail_prefs_t usb_link_get_vail_prefs(void);
usb_link_status_t usb_link_get_status(void);

#ifdef __cplusplus
}
#endif
