#include "ui_color_theme.h"

#include <stddef.h>

#include "images.h"
#include "styles.h"

/*
 * Light color theme: icons that EEZ styles draw for dark backgrounds, and
 * their dark variants (UI-FR-224). The generated style getters create each
 * style once and return the same one afterwards, so a bitmap set here before
 * the first screen exists reaches every widget that uses the style. The
 * generated change_color_theme() re-applies colors only and keeps these.
 */
typedef struct {
    lv_style_t *(*style)(void);
    const lv_img_dsc_t *dark_theme_src;
    const lv_img_dsc_t *light_theme_src;
} style_bitmap_t;

static const style_bitmap_t LIGHT_STYLE_BITMAPS[] = {
    /* Title-bar back button. */
    { get_style_stl_button_back_MAIN_DEFAULT, &img_icon_back, &img_icon_back_dark },
    /* Numeric controls. Pressed keeps the 48 px arrow, as the down arrow
     * already does. */
    { get_style_stl_button_up_numeric_MAIN_DEFAULT, &img_icon_arrow_up_light_48x48, &img_icon_arrow_up_dark_48x48 },
    { get_style_stl_button_up_numeric_MAIN_PRESSED, &img_icon_arrow_up_light_48x48, &img_icon_arrow_up_dark_48x48 },
    { get_style_stl_button_down_numeric_MAIN_DEFAULT, &img_icon_arrow_down_light_48x48, &img_icon_arrow_down_dark_48x48 },
};

bool ui_color_theme_is_light(void)
{
    return active_theme_index == THEME_ID_LIGHT;
}

void ui_color_theme_apply_style_bitmaps(void)
{
    for (size_t i = 0; i < sizeof(LIGHT_STYLE_BITMAPS) / sizeof(LIGHT_STYLE_BITMAPS[0]); i++) {
        lv_style_set_bg_image_src(LIGHT_STYLE_BITMAPS[i].style(),
                                  ui_color_theme_is_light()
                                      ? LIGHT_STYLE_BITMAPS[i].light_theme_src
                                      : LIGHT_STYLE_BITMAPS[i].dark_theme_src);
    }
}

static void set_arrow(lv_obj_t *button, const lv_img_dsc_t *src)
{
    if (button != NULL) {
        lv_obj_set_style_bg_image_src(button, src, LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

void ui_color_theme_apply_time_arrows(lv_obj_t *up, lv_obj_t *down)
{
    if (!ui_color_theme_is_light()) {
        return;
    }
    set_arrow(up, &img_icon_arrow_up_dark_48x48);
    set_arrow(down, &img_icon_arrow_down_dark_48x48);
}

void ui_color_theme_apply_screen_bitmaps(enum ScreensEnum screen_id)
{
    if (!ui_color_theme_is_light()) {
        return;
    }
    if (screen_id == SCREEN_ID_SCR_SETTINGS_TIME) {
        /* pnl_manual_time_sync arrows are local styles, not a named style. */
        ui_color_theme_apply_time_arrows(objects.btn_manual_time_sync_hours_up,
                                         objects.btn_manual_time_sync_hours_down);
        ui_color_theme_apply_time_arrows(objects.btn_manual_time_sync_minutes_up,
                                         objects.btn_manual_time_sync_minutes_down);
    }
}
