#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Online Room spike (ticket 13): a Vail repeater client over Wi-Fi, without a
 * computer. Development builds only (`tools\board-build.ps1 -Board elecrow
 * -OnlineRoom`); every other build compiles these to no-ops.
 *
 * While Send Practice is open the device holds the Wi-Fi radio, connects to
 * the configured repeater room, sends its keyed output as Vail tones and
 * plays the room on received-station voice 1. With loopback on (the default)
 * it also plays its own echo from the server, so one device measures the
 * round trip. Results are written to the log only; there is no UI.
 */

// Starts the session task. Call once after morse_audio and wifi_manager.
esp_err_t online_room_start(void);

// Key-output observer (morse_input_key_output_cb_t). Called from the
// morse_input task; never blocks.
void online_room_key_output(bool down, void *arg);

#ifdef __cplusplus
}
#endif
