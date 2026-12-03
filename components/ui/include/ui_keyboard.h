/**
 * @file ui_keyboard.h
 * @brief Runtime customization for individual keys in the application keyboard.
 *
 * EEZ Studio generates the LVGL keyboard object, but its keys are virtual
 * items inside an LVGL button matrix; they are not child button objects that
 * can be styled with lv_obj_set_style_*().  This module is the durable,
 * non-generated home for application-specific per-key drawing.
 *
 * All functions call LVGL APIs and therefore must run from the LVGL/UI task or
 * while the application's display lock is held.
 */

#pragma once

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Attach the application's per-key draw handler to an LVGL keyboard.
 *
 * Call once after the EEZ-generated keyboard has been created. Calling this
 * function repeatedly for the same object is harmless. The draw handler only
 * changes presentation; it does not consume input or alter READY, CANCEL, or
 * VALUE_CHANGED events.
 *
 * @param keyboard LVGL keyboard object, or NULL to do nothing.
 */
void ui_keyboard_style_init(lv_obj_t *keyboard);

/**
 * Enable or disable the amber background on the confirmation/checkmark key.
 *
 * The key is found by its semantic LVGL symbol (LV_SYMBOL_OK), not by button
 * index, because keyboard maps assign different indexes in different modes.
 * The keyboard is invalidated when the setting changes so the new appearance
 * is drawn immediately.
 *
 * This function initializes styling automatically if necessary.
 *
 * @param keyboard LVGL keyboard object, or NULL to do nothing.
 * @param enabled  true for the confirmation highlight in the named color
 *                 yellow; false to use the keyboard's normal theme/style.
 */
void ui_keyboard_set_confirm_highlight(lv_obj_t *keyboard, bool enabled);

#ifdef __cplusplus
}
#endif
