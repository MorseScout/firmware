#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The application side of Computer Link (Elecrow, #100, D61-D64): what
 * usb_link's Vail session changes on the device. Compiles to no-ops in builds
 * without MORSESCOUT_USB_LINK (legacy WaveShare).
 */

// Registers the effects with usb_link. Call before usb_link_start().
void computer_link_register_effects(void);

// Send Practice ended, by any exit including sleep (D64): Keyboard and MIDI
// switch off, so Vail mode, the overlays and room audio end and the device
// leaves the USB bus. The saved Vail preferences are kept. Application action
// task only (send_practice_stop()).
void computer_link_stop(void);

// Application action task only: applies Vail's speed overlay (0 ends it and
// restores the operator's speed unless they changed it meanwhile).
void computer_link_apply_speed(uint8_t wpm);

#ifdef __cplusplus
}
#endif
