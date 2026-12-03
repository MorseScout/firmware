/**
 * @file ui_keyboard.c
 * @brief Per-key drawing for the EEZ-generated LVGL keyboard.
 *
 * Why a draw callback is required
 * -------------------------------
 * lv_keyboard is implemented as an lv_buttonmatrix. Its visible keys are
 * virtual button-matrix items, so there is no lv_obj_t for the checkmark key.
 * LVGL's supported customization point is LV_EVENT_DRAW_TASK_ADDED on
 * LV_PART_ITEMS. The callback below changes only the fill descriptor for the
 * confirmation key and leaves the keyboard's maps and event behavior intact.
 *
 * Generated-code boundary
 * -----------------------
 * Do not move this logic into screens.c or other EEZ-generated output. EEZ may
 * replace those files on every UI export. ui_keyboard.c is compiled alongside
 * the generated files but remains application-owned and safe to extend with
 * future per-key background, text, or image drawing.
 */

#include "ui_keyboard.h"
#include "ui_palette.h"

#include <string.h>

typedef struct {
    lv_obj_t *keyboard;
    bool confirm_highlighted;
} ui_keyboard_style_state_t;

/*
 * Only one keyboard is visible at a time (Wi-Fi Security or Personalization),
 * so one presentation state is enough: the screen that shows its keyboard
 * calls ui_keyboard_set_confirm_highlight(), which moves this state to it.
 * Keeping the state here avoids changing LVGL object user data or allocating
 * memory.
 */
static ui_keyboard_style_state_t s_style_state;

static void keyboard_draw_task_added_cb(lv_event_t *event)
{
    ui_keyboard_style_state_t *state = lv_event_get_user_data(event);
    lv_obj_t *keyboard = lv_event_get_target_obj(event);
    if (state == NULL || keyboard == NULL || keyboard != state->keyboard ||
        !state->confirm_highlighted) {
        return;
    }

    lv_draw_task_t *draw_task = lv_event_get_draw_task(event);
    if (draw_task == NULL) {
        return;
    }

    /*
     * A key produces multiple draw tasks (fill, border, label, and possibly
     * shadow). id1 is the button-matrix item index for each of those tasks.
     */
    lv_draw_dsc_base_t *base_dsc =
        (lv_draw_dsc_base_t *)lv_draw_task_get_draw_dsc(draw_task);
    if (base_dsc == NULL || base_dsc->part != LV_PART_ITEMS) {
        return;
    }

    /*
     * Button indexes change when the keyboard switches maps. Matching the
     * standard OK symbol keeps the highlight attached to the confirmation key
     * in lowercase, uppercase, special-character, and numeric modes.
     */
    const char *button_text =
        lv_keyboard_get_button_text(keyboard, base_dsc->id1);
    if (button_text == NULL || strcmp(button_text, LV_SYMBOL_OK) != 0) {
        return;
    }

    /* Only fill draw tasks expose a fill descriptor; other tasks return NULL. */
    lv_draw_fill_dsc_t *fill_dsc = lv_draw_task_get_fill_dsc(draw_task);
    if (fill_dsc != NULL) {
        fill_dsc->color = ui_palette_color(COLOR_ID_YELLOW);
    }
}

static void keyboard_deleted_cb(lv_event_t *event)
{
    ui_keyboard_style_state_t *state = lv_event_get_user_data(event);
    if (state != NULL && state->keyboard == lv_event_get_target_obj(event)) {
        state->keyboard = NULL;
        state->confirm_highlighted = false;
    }
}

void ui_keyboard_style_init(lv_obj_t *keyboard)
{
    if (keyboard == NULL || s_style_state.keyboard == keyboard) {
        return;
    }

    /*
     * Wi-Fi Security and Settings -> Personalization each own a keyboard and
     * take this single state in turn, so detach from the previously managed
     * one. Screens are torn down at runtime (for example on a color-theme
     * change); the delete callback clears the state then, so a deleted
     * keyboard is never dereferenced here.
     */
    if (s_style_state.keyboard != NULL) {
        lv_obj_remove_event_cb_with_user_data(s_style_state.keyboard,
                                              keyboard_draw_task_added_cb,
                                              &s_style_state);
        lv_obj_remove_event_cb_with_user_data(s_style_state.keyboard,
                                              keyboard_deleted_cb,
                                              &s_style_state);
    }

    s_style_state.keyboard = keyboard;
    s_style_state.confirm_highlighted = false;

    lv_obj_add_event_cb(keyboard, keyboard_draw_task_added_cb,
                        LV_EVENT_DRAW_TASK_ADDED, &s_style_state);
    lv_obj_add_event_cb(keyboard, keyboard_deleted_cb, LV_EVENT_DELETE,
                        &s_style_state);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_SEND_DRAW_TASK_EVENTS);
}

void ui_keyboard_set_confirm_highlight(lv_obj_t *keyboard, bool enabled)
{
    if (keyboard == NULL) {
        return;
    }

    ui_keyboard_style_init(keyboard);
    if (s_style_state.confirm_highlighted == enabled) {
        return;
    }

    s_style_state.confirm_highlighted = enabled;
    lv_obj_invalidate(keyboard);
}
