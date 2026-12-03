#include "ui.h"
#include "screens.h"
#include "images.h"
#include "actions.h"
#include "vars.h"
#include "ui_palette.h"

/*
 * Read the background color that EEZ/LVGL resolves for the button's
 * LV_STATE_DISABLED state.
 *
 * LVGL style getters resolve properties based on the object's current state.
 * Therefore, if the object is not currently disabled, temporarily add the
 * disabled state, read the resolved background color, then restore the
 * previous state.
 */
static lv_color_t get_button_disabled_bg_color(lv_obj_t *obj) {
    bool was_disabled = lv_obj_has_state(obj, LV_STATE_DISABLED);

    if (!was_disabled) {
        lv_obj_add_state(obj, LV_STATE_DISABLED);
    }

    lv_color_t disabled_bg_color = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);

    if (!was_disabled) {
        lv_obj_clear_state(obj, LV_STATE_DISABLED);
    }

    return disabled_bg_color;
}

/*
 * Remove the default LVGL/theme disabled recolor overlay from buttons.
 *
 * The LVGL default theme applies a grey-looking disabled effect using
 * recolor/color-filter opacity. This keeps the button fully opaque and allows
 * the disabled background color configured in EEZ Studio to appear as-is.
 */
static lv_obj_tree_walk_res_t fix_disabled_button_style_cb(lv_obj_t *obj, void *user_data) {
    LV_UNUSED(user_data);

#if LV_USE_BUTTON
    if (lv_obj_has_class(obj, &lv_button_class)) {
        /*
         * Capture the EEZ-configured disabled background color BEFORE applying
         * any local override. This preserves the color selected in EEZ Studio.
         */
        lv_color_t eez_disabled_bg_color = get_button_disabled_bg_color(obj);

        /*
         * Remove disabled-state grey overlay.
         */
        lv_obj_set_style_recolor_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_color_filter_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DISABLED);

        /*
         * Re-apply the EEZ-configured disabled background color, not a
         * hardcoded color.
         */
        lv_obj_set_style_bg_color(obj, eez_disabled_bg_color, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_opa(obj, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
    }
#endif

    return LV_OBJ_TREE_WALK_NEXT;
}

static void fix_disabled_button_styles(void) {
    lv_obj_t **object_ptrs = (lv_obj_t **)&objects;
    size_t object_count = sizeof(objects) / sizeof(lv_obj_t *);

    for (size_t i = 0; i < object_count; i++) {
        if (object_ptrs[i]) {
            lv_obj_tree_walk(object_ptrs[i], fix_disabled_button_style_cb, NULL);
        }
    }
}

#include <string.h>

static int16_t currentScreen = -1;

static lv_obj_t *getLvglObjectFromIndex(int32_t index) {
    if (index == -1) {
        return 0;
    }
    return ((lv_obj_t **)&objects)[index];
}

void loadScreen(enum ScreensEnum screenId) {
    currentScreen = screenId - 1;
    lv_obj_t *screen = getLvglObjectFromIndex(currentScreen);
    lv_screen_load(screen);
    //lv_scr_load_anim(screen, LV_SCR_LOAD_ANIM_FADE_IN, 200, 0, false);
}

void ui_init() {
    // lv_theme_default with the palette's yellow and blue as primary and secondary (UI-FR-223).
    lv_display_t *dispp = lv_display_get_default();
    lv_theme_t *theme = lv_theme_default_init(dispp, ui_palette_color(COLOR_ID_YELLOW), ui_palette_color(COLOR_ID_BLUE), false, LV_FONT_DEFAULT);
    lv_display_set_theme(dispp, theme);

    create_screen_scr_menu_main();

    fix_disabled_button_styles();

      loadScreen(SCREEN_ID_SCR_MENU_MAIN);

}

void ui_tick() {
    tick_screen(currentScreen);
}