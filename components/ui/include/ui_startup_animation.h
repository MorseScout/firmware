#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called with the LVGL display lock held after EEZ creates the main screen. */
void ui_startup_animation_prepare(bool enabled);

/* Called by the UI event consumer with the LVGL display lock held. */
void ui_startup_animation_on_note_start(uint8_t note_index);
bool ui_startup_animation_pending(void);

#ifdef __cplusplus
}
#endif
