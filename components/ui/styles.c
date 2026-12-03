#include "styles.h"
#include "images.h"
#include "fonts.h"

#include "ui.h"
#include "screens.h"

//
// Style: stl_button
//

void init_style_stl_button_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_MAIN_DISABLED(lv_style_t *style) {
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_up
//

void init_style_stl_button_up_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_light);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_up_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_up_MAIN_FOCUSED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_dark);
};

lv_style_t *get_style_stl_button_up_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_up_MAIN_PRESSED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_light);
};

lv_style_t *get_style_stl_button_up_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_up_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_up_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_up(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_up_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_up_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_up_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_up_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_up(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_up_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_up_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_up_numeric
//

void init_style_stl_button_up_numeric_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_up_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_light_48x48);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_up_numeric_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_numeric_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_up_numeric_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_FOCUSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_dark);
};

lv_style_t *get_style_stl_button_up_numeric_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_numeric_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_up_numeric_MAIN_PRESSED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_PRESSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_light);
};

lv_style_t *get_style_stl_button_up_numeric_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_numeric_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_up_numeric_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_up_numeric_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_numeric_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_up_numeric(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_up_numeric_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_up_numeric_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_up_numeric_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_up_numeric_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_up_numeric(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_up_numeric_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_up_numeric_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_numeric_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_numeric_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_up_scroll
//

void init_style_stl_button_up_scroll_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_up_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_dark);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_up_scroll_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_scroll_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_up_scroll_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_FOCUSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_dark);
};

lv_style_t *get_style_stl_button_up_scroll_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_scroll_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_up_scroll_MAIN_PRESSED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_PRESSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_light);
};

lv_style_t *get_style_stl_button_up_scroll_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_scroll_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_up_scroll_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_up_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_up_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_up_scroll_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_up_scroll_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_up_scroll(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_up_scroll_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_up_scroll_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_up_scroll_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_up_scroll_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_up_scroll(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_up_scroll_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_up_scroll_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_scroll_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_up_scroll_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_down
//

void init_style_stl_button_down_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_light);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_down_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_down_MAIN_FOCUSED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_dark);
};

lv_style_t *get_style_stl_button_down_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_down_MAIN_PRESSED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_button_down_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_down_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_down_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_down(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_down_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_down_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_down_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_down_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_down(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_down_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_down_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_down_numeric
//

void init_style_stl_button_down_numeric_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_down_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_light_48x48);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_down_numeric_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_numeric_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_down_numeric_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_FOCUSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_dark);
};

lv_style_t *get_style_stl_button_down_numeric_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_numeric_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_down_numeric_MAIN_PRESSED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_PRESSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_button_down_numeric_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_numeric_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_down_numeric_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_down_numeric_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_numeric_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_down_numeric(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_down_numeric_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_down_numeric_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_down_numeric_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_down_numeric_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_down_numeric(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_down_numeric_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_down_numeric_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_numeric_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_numeric_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_down_scroll
//

void init_style_stl_button_down_scroll_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_down_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_dark);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_down_scroll_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_scroll_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_down_scroll_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_FOCUSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_dark);
};

lv_style_t *get_style_stl_button_down_scroll_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_scroll_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_button_down_scroll_MAIN_PRESSED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_PRESSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_opa(style, 255);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_button_down_scroll_MAIN_PRESSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_scroll_MAIN_PRESSED(style);
    }
    return style;
};

void init_style_stl_button_down_scroll_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_down_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_bg_image_src(style, &img_icon_arrow_down_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_down_scroll_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_down_scroll_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_down_scroll(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_down_scroll_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_down_scroll_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_button_down_scroll_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_add_style(obj, get_style_stl_button_down_scroll_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_down_scroll(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_down_scroll_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_down_scroll_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_scroll_MAIN_PRESSED(), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_remove_style(obj, get_style_stl_button_down_scroll_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_icon
//

void init_style_stl_button_icon_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_MAIN_DEFAULT(style);
    
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_icon_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_icon_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_icon_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_icon_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_icon_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_icon(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_icon_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_icon_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_icon(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_icon_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_icon_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_yes
//

void init_style_stl_button_yes_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][46]));
    lv_style_set_bg_image_src(style, &img_icon_yes);
    lv_style_set_bg_grad_stop(style, 255);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_yes_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_yes_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_yes_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][17]));
    lv_style_set_bg_image_src(style, &img_icon_yes_disabled);
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_yes_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_yes_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_yes(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_yes_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_yes_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_yes(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_yes_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_yes_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_no
//

void init_style_stl_button_no_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][49]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][51]));
    lv_style_set_bg_image_src(style, &img_icon_no);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_no_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_no_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_no_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_no_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_no_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_no(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_no_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_no_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_no(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_no_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_no_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_settings
//

void init_style_stl_button_settings_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_title_settings_dark);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_settings_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_settings_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_settings_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_settings_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_settings_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_eye
//

void init_style_stl_button_eye_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_eye_crossed);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_eye_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_eye_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_eye_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_image_src(style, &img_icon_eye);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
};

lv_style_t *get_style_stl_button_eye_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_eye_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_eye_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_eye_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_eye_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_eye(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_eye_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_eye_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_eye_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_eye(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_eye_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_eye_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_eye_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_wrench
//

void init_style_stl_button_wrench_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_wrench);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_wrench_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_wrench_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_wrench_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_width(style, 4);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][26]));
};

lv_style_t *get_style_stl_button_wrench_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_wrench_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_wrench_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_wrench_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_wrench_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_wrench(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_wrench_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_wrench_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_wrench_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_wrench(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_wrench_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_wrench_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_wrench_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_play_pause
//

void init_style_stl_button_play_pause_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_play);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_play_pause_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_play_pause_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_play_pause_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_image_src(style, &img_icon_pause);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
};

lv_style_t *get_style_stl_button_play_pause_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_play_pause_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_play_pause_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_play_pause_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_play_pause_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_play_pause(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_play_pause_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_play_pause_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_play_pause_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_play_pause(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_play_pause_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_play_pause_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_play_pause_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_lock
//

void init_style_stl_button_lock_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_lock_disabled);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_lock_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_lock_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_lock_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_image_src(style, &img_icon_lock);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
};

lv_style_t *get_style_stl_button_lock_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_lock_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_lock_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_lock_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_lock_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_lock(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_lock_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_lock_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_lock_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_lock(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_lock_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_lock_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_lock_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_letter
//

void init_style_stl_button_letter_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_letter_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_letter_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_letter_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_letter_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_letter_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_letter_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_letter_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_replay
//

void init_style_stl_button_replay_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_replay);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_replay_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_replay_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_replay_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_replay_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_replay_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_replay(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_replay_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_replay_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_replay(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_replay_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_replay_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_online
//

void init_style_stl_button_online_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_connect);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_online_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_online_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_online_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_online_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_online_MAIN_DISABLED(style);
    }
    return style;
};

void init_style_stl_button_online_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_width(style, 4);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][26]));
};

lv_style_t *get_style_stl_button_online_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_online_MAIN_CHECKED(style);
    }
    return style;
};

void add_style_stl_button_online(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_online_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_online_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_add_style(obj, get_style_stl_button_online_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

void remove_style_stl_button_online(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_online_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_online_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_remove_style(obj, get_style_stl_button_online_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

//
// Style: stl_button_slider_knob
//

void init_style_stl_button_slider_knob_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_3_lines);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_slider_knob_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_slider_knob_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_slider_knob_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_slider_knob_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_slider_knob_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_slider_knob(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_slider_knob_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_slider_knob_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_slider_knob(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_slider_knob_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_slider_knob_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_back
//

void init_style_stl_button_back_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][38]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][41]));
    lv_style_set_bg_image_src(style, &img_icon_back);
    lv_style_set_pad_left(style, 4);
    lv_style_set_pad_right(style, 4);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_back_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_back_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_back_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_icon_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_back_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_back_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_back(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_back_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_back_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_back(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_back_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_back_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_keyboard_letter
//

void init_style_stl_button_keyboard_letter_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_MAIN_DEFAULT(style);
    
    lv_style_set_shadow_width(style, 0);
    lv_style_set_margin_left(style, 8);
    lv_style_set_margin_right(style, 8);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_pad_row(style, 0);
    lv_style_set_pad_column(style, 0);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_keyboard_letter_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_keyboard_letter_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_keyboard_letter_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][37]));
    lv_style_set_border_width(style, 2);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
};

lv_style_t *get_style_stl_button_keyboard_letter_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_keyboard_letter_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_keyboard_letter_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_keyboard_letter_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_keyboard_letter_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_keyboard_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_keyboard_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_keyboard_letter_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_keyboard_letter_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_keyboard_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_keyboard_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_keyboard_letter_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_keyboard_letter_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_big_ui_button
//

void init_style_stl_button_big_ui_button_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_MAIN_DEFAULT(style);
    
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_big_ui_button_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_big_ui_button_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_big_ui_button_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][46]));
};

lv_style_t *get_style_stl_button_big_ui_button_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_big_ui_button_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_big_ui_button_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][17]));
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_big_ui_button_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_big_ui_button_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_big_ui_button(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_big_ui_button_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_big_ui_button_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_big_ui_button_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_big_ui_button(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_big_ui_button_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_big_ui_button_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_big_ui_button_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_talk
//

void init_style_stl_button_talk_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_big_ui_button_MAIN_DEFAULT(style);
    
    lv_style_set_bg_image_src(style, &img_icon_talking_disabled);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_talk_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_talk_MAIN_CHECKED(lv_style_t *style) {
    init_style_stl_button_big_ui_button_MAIN_CHECKED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_bg_image_src(style, &img_icon_talking);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][46]));
};

lv_style_t *get_style_stl_button_talk_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_talk_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_big_ui_button_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][17]));
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_talk_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_talk(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_talk_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_talk_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_talk_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_talk(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_talk_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_talk_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_talk_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_talk_stage_active
//

void init_style_stl_button_talk_stage_active_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_talk_MAIN_DEFAULT(style);
    
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][44]));
    lv_style_set_outline_width(style, 4);
    lv_style_set_bg_image_src(style, &img_icon_talking_disabled);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_button_talk_stage_active_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_stage_active_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_talk_stage_active_MAIN_CHECKED(lv_style_t *style) {
    init_style_stl_button_talk_MAIN_CHECKED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_bg_image_src(style, &img_icon_talking);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][46]));
};

lv_style_t *get_style_stl_button_talk_stage_active_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_stage_active_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_button_talk_stage_active_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_talk_MAIN_DISABLED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][15]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][17]));
    lv_style_set_border_width(style, 0);
};

lv_style_t *get_style_stl_button_talk_stage_active_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_talk_stage_active_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_talk_stage_active(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_talk_stage_active_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_talk_stage_active_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_button_talk_stage_active_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_talk_stage_active(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_talk_stage_active_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_talk_stage_active_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_button_talk_stage_active_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_label_keyboard_letter
//

void init_style_stl_label_keyboard_letter_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_font(style, &lv_font_montserrat_48);
};

lv_style_t *get_style_stl_label_keyboard_letter_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_keyboard_letter_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_label_keyboard_letter_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_label_keyboard_letter_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_keyboard_letter_MAIN_CHECKED(style);
    }
    return style;
};

void add_style_stl_label_keyboard_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_keyboard_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_label_keyboard_letter_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

void remove_style_stl_label_keyboard_letter(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_keyboard_letter_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_label_keyboard_letter_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

//
// Style: stl_label_title
//

void init_style_stl_label_title_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_34);
};

lv_style_t *get_style_stl_label_title_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_title_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_title(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_title_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_title(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_title_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_title_home
//

void init_style_stl_label_title_home_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_title_MAIN_DEFAULT(style);
    
    lv_style_set_text_font(style, &lv_font_montserrat_32);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
};

lv_style_t *get_style_stl_label_title_home_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_title_home_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_title_home(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_title_home_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_title_home(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_title_home_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_title_settings
//

void init_style_stl_label_title_settings_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_title_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
    lv_style_set_text_font(style, &lv_font_montserrat_34);
};

lv_style_t *get_style_stl_label_title_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_title_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_title_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_title_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_title_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_title_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_title_receive
//

void init_style_stl_label_title_receive_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_title_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_34);
};

lv_style_t *get_style_stl_label_title_receive_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_title_receive_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_title_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_title_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_title_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_title_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_title_send
//

void init_style_stl_label_title_send_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_title_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_34);
};

lv_style_t *get_style_stl_label_title_send_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_title_send_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_title_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_title_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_title_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_title_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_title
//

void init_style_stl_container_title_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_opa(style, 255);
};

lv_style_t *get_style_stl_container_title_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_title_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_title(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_title_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_title(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_title_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_title_home
//

void init_style_stl_container_title_home_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_title_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][38]));
    lv_style_set_bg_opa(style, 255);
};

lv_style_t *get_style_stl_container_title_home_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_title_home_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_title_home(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_title_home_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_title_home(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_title_home_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_title_receive
//

void init_style_stl_container_title_receive_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_title_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][54]));
    lv_style_set_bg_opa(style, 255);
};

lv_style_t *get_style_stl_container_title_receive_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_title_receive_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_title_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_title_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_title_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_title_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_title_send
//

void init_style_stl_container_title_send_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_title_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][58]));
    lv_style_set_bg_opa(style, 255);
};

lv_style_t *get_style_stl_container_title_send_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_title_send_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_title_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_title_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_title_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_title_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_title_settings
//

void init_style_stl_container_title_settings_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_title_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][27]));
    lv_style_set_bg_opa(style, 255);
};

lv_style_t *get_style_stl_container_title_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_title_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_title_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_title_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_title_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_title_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_button_sub
//

void init_style_stl_label_button_sub_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_align(style, LV_ALIGN_CENTER);
};

lv_style_t *get_style_stl_label_button_sub_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_button_sub_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_button_sub(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_button_sub_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_button_sub(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_button_sub_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_button_sub_receive
//

void init_style_stl_label_button_sub_receive_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_align(style, LV_ALIGN_CENTER);
};

lv_style_t *get_style_stl_label_button_sub_receive_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_button_sub_receive_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_button_sub_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_button_sub_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_button_sub_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_button_sub_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_button_sub_send
//

void init_style_stl_label_button_sub_send_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_align(style, LV_ALIGN_CENTER);
};

lv_style_t *get_style_stl_label_button_sub_send_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_button_sub_send_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_button_sub_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_button_sub_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_button_sub_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_button_sub_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_button_sub_settings
//

void init_style_stl_label_button_sub_settings_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_align(style, LV_ALIGN_CENTER);
};

lv_style_t *get_style_stl_label_button_sub_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_button_sub_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_button_sub_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_button_sub_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_button_sub_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_button_sub_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_morse_element
//

void init_style_stl_panel_morse_element_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_margin_left(style, 0);
    lv_style_set_margin_right(style, 0);
};

lv_style_t *get_style_stl_panel_morse_element_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_morse_element_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_panel_morse_element(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_morse_element_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_panel_morse_element(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_morse_element_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_morse_element_sent
//

void init_style_stl_panel_morse_element_sent_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_morse_element_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_margin_left(style, 0);
    lv_style_set_margin_right(style, 0);
};

lv_style_t *get_style_stl_panel_morse_element_sent_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_morse_element_sent_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_panel_morse_element_sent(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_morse_element_sent_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_panel_morse_element_sent(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_morse_element_sent_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_morse_element_received
//

void init_style_stl_panel_morse_element_received_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_morse_element_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][29]));
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_margin_left(style, 0);
    lv_style_set_margin_right(style, 0);
};

lv_style_t *get_style_stl_panel_morse_element_received_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_morse_element_received_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_panel_morse_element_received(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_morse_element_received_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_panel_morse_element_received(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_morse_element_received_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_morse_element_space
//

void init_style_stl_panel_morse_element_space_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_morse_element_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][8]));
    lv_style_set_border_width(style, 0);
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_margin_left(style, 0);
    lv_style_set_margin_right(style, 0);
};

lv_style_t *get_style_stl_panel_morse_element_space_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_morse_element_space_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_panel_morse_element_space(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_morse_element_space_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_panel_morse_element_space(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_morse_element_space_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_txt_text_area_base
//

void init_style_stl_txt_text_area_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][23]));
    lv_style_set_text_line_space(style, 8);
};

lv_style_t *get_style_stl_txt_text_area_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_base_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_txt_text_area_base_CURSOR_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_opa(style, 0);
    lv_style_set_width(style, 0);
};

lv_style_t *get_style_stl_txt_text_area_base_CURSOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_base_CURSOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_txt_text_area_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_txt_text_area_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_txt_text_area_base_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

void remove_style_stl_txt_text_area_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_base_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

//
// Style: stl_txt_text_area_wifi
//

void init_style_stl_txt_text_area_wifi_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_base_MAIN_DEFAULT(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_text_font(style, &lv_font_montserrat_32);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][23]));
    lv_style_set_text_line_space(style, 8);
};

lv_style_t *get_style_stl_txt_text_area_wifi_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_wifi_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_txt_text_area_wifi_MAIN_FOCUSED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_txt_text_area_wifi_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_wifi_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_txt_text_area_wifi_CURSOR_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_base_CURSOR_DEFAULT(style);
    
    lv_style_set_bg_opa(style, 0);
    lv_style_set_width(style, 0);
};

lv_style_t *get_style_stl_txt_text_area_wifi_CURSOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_wifi_CURSOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_txt_text_area_wifi(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_txt_text_area_wifi_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_txt_text_area_wifi_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_txt_text_area_wifi_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

void remove_style_stl_txt_text_area_wifi(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_wifi_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_wifi_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_wifi_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

//
// Style: stl_txt_area_personalization
//

void init_style_stl_txt_area_personalization_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_wifi_MAIN_DEFAULT(style);
    
    lv_style_set_flex_grow(style, 1);
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_text_font(style, &lv_font_montserrat_32);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][23]));
    lv_style_set_text_line_space(style, 8);
};

lv_style_t *get_style_stl_txt_area_personalization_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_area_personalization_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_txt_area_personalization_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_txt_text_area_wifi_MAIN_FOCUSED(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_txt_area_personalization_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_area_personalization_MAIN_FOCUSED(style);
    }
    return style;
};

void init_style_stl_txt_area_personalization_CURSOR_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_wifi_CURSOR_DEFAULT(style);
    
    lv_style_set_bg_opa(style, 0);
    lv_style_set_width(style, 0);
};

lv_style_t *get_style_stl_txt_area_personalization_CURSOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_area_personalization_CURSOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_txt_area_personalization(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_txt_area_personalization_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_txt_area_personalization_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_add_style(obj, get_style_stl_txt_area_personalization_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

void remove_style_stl_txt_area_personalization(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_txt_area_personalization_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_txt_area_personalization_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_remove_style(obj, get_style_stl_txt_area_personalization_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

//
// Style: stl_txt_text_area
//

void init_style_stl_txt_text_area_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_base_MAIN_DEFAULT(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_text_font(style, &ui_font_roboto_mono_bold_28);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][23]));
    lv_style_set_text_line_space(style, 8);
};

lv_style_t *get_style_stl_txt_text_area_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_txt_text_area_CURSOR_DEFAULT(lv_style_t *style) {
    init_style_stl_txt_text_area_base_CURSOR_DEFAULT(style);
    
    lv_style_set_bg_opa(style, 0);
    lv_style_set_width(style, 0);
};

lv_style_t *get_style_stl_txt_text_area_CURSOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_txt_text_area_CURSOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_txt_text_area(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_txt_text_area_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_txt_text_area_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

void remove_style_stl_txt_text_area(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_txt_text_area_CURSOR_DEFAULT(), LV_PART_CURSOR | LV_STATE_DEFAULT);
};

//
// Style: stl_pnl_result
//

void init_style_stl_pnl_result_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_pnl_result_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_pnl_result_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_pnl_result(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_pnl_result_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_pnl_result(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_pnl_result_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_pnl_cancelled
//

void init_style_stl_pnl_cancelled_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_pnl_result_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][49]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][50]));
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_pnl_cancelled_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_pnl_cancelled_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_pnl_cancelled(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_pnl_cancelled_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_pnl_cancelled(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_pnl_cancelled_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_pnl_selected
//

void init_style_stl_pnl_selected_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_pnl_result_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][45]));
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_border_width(style, 2);
};

lv_style_t *get_style_stl_pnl_selected_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_pnl_selected_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_pnl_selected(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_pnl_selected_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_pnl_selected(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_pnl_selected_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_spinner
//

void init_style_stl_spinner_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_arc_color(style, lv_color_hex(theme_colors[active_theme_index][32]));
};

lv_style_t *get_style_stl_spinner_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_spinner_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_spinner_INDICATOR_DEFAULT(lv_style_t *style) {
    lv_style_set_arc_color(style, lv_color_hex(theme_colors[active_theme_index][30]));
};

lv_style_t *get_style_stl_spinner_INDICATOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_spinner_INDICATOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_spinner(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_spinner_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_spinner_INDICATOR_DEFAULT(), LV_PART_INDICATOR | LV_STATE_DEFAULT);
};

void remove_style_stl_spinner(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_spinner_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_spinner_INDICATOR_DEFAULT(), LV_PART_INDICATOR | LV_STATE_DEFAULT);
};

//
// Style: stl_checkbox
//

void init_style_stl_checkbox_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
};

lv_style_t *get_style_stl_checkbox_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_checkbox_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_checkbox_INDICATOR_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
};

lv_style_t *get_style_stl_checkbox_INDICATOR_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_checkbox_INDICATOR_DEFAULT(style);
    }
    return style;
};

void add_style_stl_checkbox(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_checkbox_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_checkbox_INDICATOR_DEFAULT(), LV_PART_INDICATOR | LV_STATE_DEFAULT);
};

void remove_style_stl_checkbox(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_checkbox_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_checkbox_INDICATOR_DEFAULT(), LV_PART_INDICATOR | LV_STATE_DEFAULT);
};

//
// Style: stl_label_preset
//

void init_style_stl_label_preset_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_label_preset_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_preset_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_preset(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_preset_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_preset(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_preset_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_preset_name
//

void init_style_stl_label_preset_name_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_preset_MAIN_DEFAULT(style);
    
    lv_style_set_text_font(style, &lv_font_montserrat_30);
    lv_style_set_text_decor(style, LV_TEXT_DECOR_UNDERLINE);
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_label_preset_name_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_preset_name_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_preset_name(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_preset_name_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_preset_name(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_preset_name_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_preset_frequency
//

void init_style_stl_label_preset_frequency_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_preset_MAIN_DEFAULT(style);
    
    lv_style_set_text_font(style, &lv_font_montserrat_24);
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_label_preset_frequency_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_preset_frequency_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_preset_frequency(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_preset_frequency_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_preset_frequency(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_preset_frequency_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_flashcard
//

void init_style_stl_label_flashcard_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_font(style, &lv_font_montserrat_48);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_label_flashcard_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_flashcard_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_flashcard(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_flashcard_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_flashcard(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_flashcard_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_flashcard_result
//

void init_style_stl_label_flashcard_result_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_flashcard_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_font(style, &lv_font_montserrat_48);
};

lv_style_t *get_style_stl_label_flashcard_result_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_flashcard_result_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_flashcard_result(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_flashcard_result_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_flashcard_result(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_flashcard_result_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_widget
//

void init_style_stl_panel_widget_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_panel_widget_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_MAIN_FOCUSED(lv_style_t *style) {
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_field
//

void init_style_stl_panel_widget_field_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_DEFAULT(style);
    
    lv_style_set_pad_row(style, 8);
    lv_style_set_pad_column(style, 8);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_panel_widget_field_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_field_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_field_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_field_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_field_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_field(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_field_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_field_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_field(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_field_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_field_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_prosign
//

void init_style_stl_panel_widget_prosign_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_DEFAULT(style);
    
    lv_style_set_flex_main_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_pad_column(style, 24);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_panel_widget_prosign_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_prosign_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_prosign_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_prosign_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_prosign_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_prosign(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_prosign_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_prosign_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_prosign(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_prosign_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_prosign_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_switch
//

void init_style_stl_panel_widget_switch_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_DEFAULT(style);
    
    lv_style_set_pad_right(style, 4);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
};

lv_style_t *get_style_stl_panel_widget_switch_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_switch_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_switch_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_switch_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_switch_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_switch(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_switch_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_switch_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_switch(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_switch_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_switch_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_switch_paired
//

void init_style_stl_panel_widget_switch_paired_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_switch_MAIN_DEFAULT(style);
    
    lv_style_set_pad_right(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
};

lv_style_t *get_style_stl_panel_widget_switch_paired_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_switch_paired_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_switch_paired_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_switch_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_switch_paired_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_switch_paired_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_switch_paired(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_switch_paired_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_switch_paired_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_switch_paired(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_switch_paired_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_switch_paired_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_slider
//

void init_style_stl_panel_widget_slider_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_DEFAULT(style);
    
    lv_style_set_layout(style, LV_LAYOUT_NONE);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_panel_widget_slider_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_slider_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_slider_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_slider_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_slider_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_slider(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_slider_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_slider_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_slider(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_slider_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_slider_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_panel_widget_group
//

void init_style_stl_panel_widget_group_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_DEFAULT(style);
    
    lv_style_set_flex_flow(style, LV_FLEX_FLOW_COLUMN);
    lv_style_set_pad_top(style, 0);
    lv_style_set_pad_bottom(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_pad_row(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_left(style, 8);
};

lv_style_t *get_style_stl_panel_widget_group_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_group_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_panel_widget_group_MAIN_DISABLED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][16]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][17]));
};

lv_style_t *get_style_stl_panel_widget_group_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_group_MAIN_DISABLED(style);
    }
    return style;
};

void init_style_stl_panel_widget_group_MAIN_FOCUSED(lv_style_t *style) {
    init_style_stl_panel_widget_MAIN_FOCUSED(style);
    
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_border_width(style, 2);
    lv_style_set_outline_color(style, lv_color_hex(theme_colors[active_theme_index][24]));
    lv_style_set_outline_width(style, 2);
    lv_style_set_outline_pad(style, -4);
    lv_style_set_outline_opa(style, 255);
};

lv_style_t *get_style_stl_panel_widget_group_MAIN_FOCUSED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_widget_group_MAIN_FOCUSED(style);
    }
    return style;
};

void add_style_stl_panel_widget_group(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_widget_group_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_panel_widget_group_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_add_style(obj, get_style_stl_panel_widget_group_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

void remove_style_stl_panel_widget_group(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_widget_group_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_group_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_remove_style(obj, get_style_stl_panel_widget_group_MAIN_FOCUSED(), LV_PART_MAIN | LV_STATE_FOCUSED);
};

//
// Style: stl_label_widget
//

void init_style_stl_label_widget_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_LEFT_MID);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_align(style, LV_TEXT_ALIGN_LEFT);
};

lv_style_t *get_style_stl_label_widget_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_widget_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_widget(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_widget_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_widget(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_widget_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_widget_monospaced_number
//

void init_style_stl_label_widget_monospaced_number_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_CENTER);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
    lv_style_set_text_font(style, &ui_font_roboto_mono_bold_38);
};

lv_style_t *get_style_stl_label_widget_monospaced_number_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_widget_monospaced_number_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_label_widget_monospaced_number(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_widget_monospaced_number_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_label_widget_monospaced_number(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_widget_monospaced_number_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_settings
//

void init_style_stl_container_settings_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_TOP_MID);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_container_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_container_settings_KNOB_DEFAULT(lv_style_t *style) {
    lv_style_set_align(style, LV_ALIGN_TOP_LEFT);
};

lv_style_t *get_style_stl_container_settings_KNOB_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_settings_KNOB_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_container_settings_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

void remove_style_stl_container_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_container_settings_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

//
// Style: stl_container_widgets_list
//

void init_style_stl_container_widgets_list_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_settings_MAIN_DEFAULT(style);
    
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_flow(style, LV_FLEX_FLOW_COLUMN);
    lv_style_set_flex_grow(style, 1);
    lv_style_set_pad_row(style, 8);
    lv_style_set_pad_right(style, 0);
    lv_style_set_align(style, LV_ALIGN_TOP_MID);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_left(style, 8);
};

lv_style_t *get_style_stl_container_widgets_list_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_widgets_list_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_container_widgets_list_KNOB_DEFAULT(lv_style_t *style) {
    init_style_stl_container_settings_KNOB_DEFAULT(style);
    
    lv_style_set_align(style, LV_ALIGN_TOP_LEFT);
};

lv_style_t *get_style_stl_container_widgets_list_KNOB_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_widgets_list_KNOB_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_widgets_list(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_widgets_list_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_container_widgets_list_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

void remove_style_stl_container_widgets_list(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_widgets_list_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_container_widgets_list_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

//
// Style: stl_container_viewport
//

void init_style_stl_container_viewport_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_container_settings_MAIN_DEFAULT(style);
    
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
    lv_style_set_flex_flow(style, LV_FLEX_FLOW_ROW);
    lv_style_set_flex_cross_place(style, LV_FLEX_ALIGN_CENTER);
    lv_style_set_pad_top(style, 0);
    lv_style_set_pad_column(style, 8);
    lv_style_set_pad_left(style, 0);
    lv_style_set_align(style, LV_ALIGN_TOP_MID);
    lv_style_set_pad_right(style, 8);
};

lv_style_t *get_style_stl_container_viewport_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_viewport_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_container_viewport_KNOB_DEFAULT(lv_style_t *style) {
    init_style_stl_container_settings_KNOB_DEFAULT(style);
    
    lv_style_set_align(style, LV_ALIGN_TOP_LEFT);
};

lv_style_t *get_style_stl_container_viewport_KNOB_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_viewport_KNOB_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_viewport(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_viewport_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_container_viewport_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

void remove_style_stl_container_viewport(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_viewport_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_container_viewport_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
};

//
// Style: stl_label_switch_toggle_text
//

void init_style_stl_label_switch_toggle_text_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
    lv_style_set_text_font(style, &lv_font_montserrat_42);
};

lv_style_t *get_style_stl_label_switch_toggle_text_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_switch_toggle_text_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_label_switch_toggle_text_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][22]));
};

lv_style_t *get_style_stl_label_switch_toggle_text_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_switch_toggle_text_MAIN_CHECKED(style);
    }
    return style;
};

void add_style_stl_label_switch_toggle_text(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_switch_toggle_text_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_label_switch_toggle_text_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

void remove_style_stl_label_switch_toggle_text(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_switch_toggle_text_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_label_switch_toggle_text_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

//
// Style: stl_label_switch_toggle_text_prosign
//

void init_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_switch_toggle_text_MAIN_DEFAULT(style);
    
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
};

lv_style_t *get_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED(lv_style_t *style) {
    init_style_stl_label_switch_toggle_text_MAIN_CHECKED(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][22]));
};

lv_style_t *get_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED(style);
    }
    return style;
};

void add_style_stl_label_switch_toggle_text_prosign(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

void remove_style_stl_label_switch_toggle_text_prosign(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
};

//
// Style: stl_row
//

void init_style_stl_row_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
};

lv_style_t *get_style_stl_row_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_row_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_row(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_row_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_row(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_row_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_column
//

void init_style_stl_column_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_row_MAIN_DEFAULT(style);
    
    lv_style_set_flex_flow(style, LV_FLEX_FLOW_COLUMN);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
};

lv_style_t *get_style_stl_column_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_column_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_column(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_column_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_column(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_column_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_row_wrap
//

void init_style_stl_row_wrap_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_row_MAIN_DEFAULT(style);
    
    lv_style_set_flex_flow(style, LV_FLEX_FLOW_ROW_WRAP);
    lv_style_set_layout(style, LV_LAYOUT_FLEX);
};

lv_style_t *get_style_stl_row_wrap_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_row_wrap_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_row_wrap(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_row_wrap_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_row_wrap(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_row_wrap_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_container_base
//

void init_style_stl_container_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_opa(style, 0);
    lv_style_set_border_width(style, 0);
    lv_style_set_pad_left(style, 0);
    lv_style_set_pad_right(style, 0);
    lv_style_set_pad_top(style, 0);
    lv_style_set_pad_bottom(style, 0);
    lv_style_set_radius(style, 0);
};

lv_style_t *get_style_stl_container_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_base_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_dropdown_base
//

void init_style_stl_dropdown_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_width(style, 0);
    lv_style_set_radius(style, 32767);
    lv_style_set_text_font(style, &lv_font_montserrat_32);
    lv_style_set_text_align(style, LV_TEXT_ALIGN_CENTER);
};

lv_style_t *get_style_stl_dropdown_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_dropdown_base_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_dropdown_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_dropdown_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_dropdown_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_dropdown_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_switch_base
//

void init_style_stl_switch_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][32]));
};

lv_style_t *get_style_stl_switch_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_switch_base_MAIN_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
};

lv_style_t *get_style_stl_switch_base_MAIN_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_MAIN_CHECKED(style);
    }
    return style;
};

void init_style_stl_switch_base_MAIN_DISABLED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][19]));
};

lv_style_t *get_style_stl_switch_base_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_MAIN_DISABLED(style);
    }
    return style;
};

void init_style_stl_switch_base_KNOB_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][30]));
};

lv_style_t *get_style_stl_switch_base_KNOB_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_KNOB_DEFAULT(style);
    }
    return style;
};

void init_style_stl_switch_base_KNOB_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][11]));
};

lv_style_t *get_style_stl_switch_base_KNOB_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_KNOB_CHECKED(style);
    }
    return style;
};

void init_style_stl_switch_base_KNOB_DISABLED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][20]));
};

lv_style_t *get_style_stl_switch_base_KNOB_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_KNOB_DISABLED(style);
    }
    return style;
};

void init_style_stl_switch_base_INDICATOR_CHECKED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
};

lv_style_t *get_style_stl_switch_base_INDICATOR_CHECKED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_INDICATOR_CHECKED(style);
    }
    return style;
};

void init_style_stl_switch_base_INDICATOR_DISABLED(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][19]));
};

lv_style_t *get_style_stl_switch_base_INDICATOR_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_switch_base_INDICATOR_DISABLED(style);
    }
    return style;
};

void add_style_stl_switch_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_switch_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_switch_base_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_switch_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_add_style(obj, get_style_stl_switch_base_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_switch_base_KNOB_CHECKED(), LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_switch_base_KNOB_DISABLED(), LV_PART_KNOB | LV_STATE_DISABLED);
    lv_obj_add_style(obj, get_style_stl_switch_base_INDICATOR_CHECKED(), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_style(obj, get_style_stl_switch_base_INDICATOR_DISABLED(), LV_PART_INDICATOR | LV_STATE_DISABLED);
};

void remove_style_stl_switch_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_switch_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_switch_base_MAIN_CHECKED(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_switch_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_remove_style(obj, get_style_stl_switch_base_KNOB_DEFAULT(), LV_PART_KNOB | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_switch_base_KNOB_CHECKED(), LV_PART_KNOB | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_switch_base_KNOB_DISABLED(), LV_PART_KNOB | LV_STATE_DISABLED);
    lv_obj_remove_style(obj, get_style_stl_switch_base_INDICATOR_CHECKED(), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_remove_style(obj, get_style_stl_switch_base_INDICATOR_DISABLED(), LV_PART_INDICATOR | LV_STATE_DISABLED);
};

//
// Style: stl_image_base
//

void add_style_stl_image_base(lv_obj_t *obj) {
    (void)obj;
};

void remove_style_stl_image_base(lv_obj_t *obj) {
    (void)obj;
};

//
// Style: stl_container_dropdown_list
//

void init_style_stl_container_dropdown_list_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_border_width(style, 2);
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][5]));
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_pad_left(style, 16);
    lv_style_set_pad_right(style, 16);
    lv_style_set_radius(style, 8);
};

lv_style_t *get_style_stl_container_dropdown_list_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_container_dropdown_list_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_container_dropdown_list(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_container_dropdown_list_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_container_dropdown_list(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_container_dropdown_list_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_label_base
//

void init_style_stl_label_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
};

lv_style_t *get_style_stl_label_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_base_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_label_base_MAIN_DISABLED(lv_style_t *style) {
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][18]));
};

lv_style_t *get_style_stl_label_base_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_base_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_label_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_label_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_label_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_label_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_label_hint_error
//

void init_style_stl_label_hint_error_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_label_base_MAIN_DEFAULT(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][49]));
    lv_style_set_text_font(style, &lv_font_montserrat_28);
};

lv_style_t *get_style_stl_label_hint_error_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_hint_error_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_label_hint_error_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_label_base_MAIN_DISABLED(style);
    
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][18]));
};

lv_style_t *get_style_stl_label_hint_error_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_label_hint_error_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_label_hint_error(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_label_hint_error_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_label_hint_error_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_label_hint_error(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_label_hint_error_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_label_hint_error_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_slider_base
//

void init_style_stl_slider_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][33]));
};

lv_style_t *get_style_stl_slider_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_slider_base_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_slider_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_slider_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_slider_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_slider_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_panel_base
//

void init_style_stl_panel_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][3]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][4]));
    lv_style_set_border_width(style, 2);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][9]));
};

lv_style_t *get_style_stl_panel_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_panel_base_MAIN_DEFAULT(style);
    }
    return style;
};

void add_style_stl_panel_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_panel_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

void remove_style_stl_panel_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_panel_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
};

//
// Style: stl_button_base
//

void init_style_stl_button_base_MAIN_DEFAULT(lv_style_t *style) {
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_shadow_width(style, 0);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_base_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_base_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_base_MAIN_DISABLED(lv_style_t *style) {
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_base_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_base_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_base(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_base_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_base_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_lifted
//

void init_style_stl_button_lifted_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_base_MAIN_DEFAULT(style);
    
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_lifted_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_lifted_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_lifted_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_base_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_lifted_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_lifted_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_lifted(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_lifted_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_lifted_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_lifted(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_lifted_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_lifted_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_nav
//

void init_style_stl_button_nav_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DEFAULT(style);
    
    lv_style_set_border_width(style, 4);
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_nav_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_nav_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_nav_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_nav_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_nav_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_nav(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_nav_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_nav_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_nav(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_nav_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_nav_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_sub
//

void init_style_stl_button_sub_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DEFAULT(style);
    
    lv_style_set_bg_opa(style, 255);
    lv_style_set_border_opa(style, 255);
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_sub_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_sub_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_sub_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_sub(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_sub_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_sub_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_sub(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_sub_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_sub_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_sub_receive
//

void init_style_stl_button_sub_receive_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][54]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][56]));
    lv_style_set_bg_opa(style, 255);
    lv_style_set_border_opa(style, 255);
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_sub_receive_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_receive_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_sub_receive_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_sub_receive_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_receive_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_sub_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_sub_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_sub_receive_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_sub_receive(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_sub_receive_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_sub_receive_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_sub_send
//

void init_style_stl_button_sub_send_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][58]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][60]));
    lv_style_set_bg_opa(style, 255);
    lv_style_set_border_opa(style, 255);
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_sub_send_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_send_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_sub_send_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_sub_send_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_send_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_sub_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_sub_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_sub_send_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_sub_send(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_sub_send_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_sub_send_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_sub_settings
//

void init_style_stl_button_sub_settings_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][27]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][28]));
    lv_style_set_bg_opa(style, 255);
    lv_style_set_border_opa(style, 255);
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_sub_settings_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_settings_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_sub_settings_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_sub_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_sub_settings_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_sub_settings_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_sub_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_sub_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_sub_settings_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_sub_settings(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_sub_settings_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_sub_settings_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_flashcard
//

void init_style_stl_button_flashcard_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DEFAULT(style);
    
    lv_style_set_shadow_width(style, 16);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][21]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_flashcard_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_flashcard_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_lifted_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_flashcard_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_flashcard(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_flashcard_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_flashcard_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_flashcard(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_flashcard_correct
//

void init_style_stl_button_flashcard_correct_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][48]));
    lv_style_set_shadow_width(style, 0);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_flashcard_correct_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_correct_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_flashcard_correct_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_flashcard_correct_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_correct_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_flashcard_correct(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_flashcard_correct_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_flashcard_correct_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_flashcard_correct(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_correct_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_correct_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_flashcard_wrong
//

void init_style_stl_button_flashcard_wrong_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DEFAULT(style);
    
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][49]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][52]));
    lv_style_set_shadow_width(style, 0);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_width(style, 2);
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_flashcard_wrong_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_wrong_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_flashcard_wrong_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_flashcard_wrong_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_wrong_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_flashcard_wrong(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_flashcard_wrong_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_flashcard_wrong_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_flashcard_wrong(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_wrong_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_wrong_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
// Style: stl_button_flashcard_revealed
//

void init_style_stl_button_flashcard_revealed_MAIN_DEFAULT(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DEFAULT(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_bg_color(style, lv_color_hex(theme_colors[active_theme_index][43]));
    lv_style_set_shadow_width(style, 0);
    lv_style_set_shadow_ofs_x(style, 0);
    lv_style_set_shadow_ofs_y(style, 6);
    lv_style_set_shadow_spread(style, 0);
    lv_style_set_shadow_opa(style, 127);
    lv_style_set_shadow_color(style, lv_color_hex(theme_colors[active_theme_index][2]));
    lv_style_set_border_color(style, lv_color_hex(theme_colors[active_theme_index][25]));
    lv_style_set_pad_left(style, 8);
    lv_style_set_pad_right(style, 8);
    lv_style_set_pad_top(style, 8);
    lv_style_set_pad_bottom(style, 8);
    lv_style_set_radius(style, 8);
    lv_style_set_text_font(style, &lv_font_montserrat_28);
    lv_style_set_text_color(style, lv_color_hex(theme_colors[active_theme_index][10]));
};

lv_style_t *get_style_stl_button_flashcard_revealed_MAIN_DEFAULT() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_revealed_MAIN_DEFAULT(style);
    }
    return style;
};

void init_style_stl_button_flashcard_revealed_MAIN_DISABLED(lv_style_t *style) {
    init_style_stl_button_flashcard_MAIN_DISABLED(style);
    
    lv_style_set_border_width(style, 0);
    lv_style_set_shadow_width(style, 0);
};

lv_style_t *get_style_stl_button_flashcard_revealed_MAIN_DISABLED() {
    static lv_style_t *style;
    if (!style) {
        style = (lv_style_t *)lv_malloc(sizeof(lv_style_t));
        lv_style_init(style);
        init_style_stl_button_flashcard_revealed_MAIN_DISABLED(style);
    }
    return style;
};

void add_style_stl_button_flashcard_revealed(lv_obj_t *obj) {
    (void)obj;
    lv_obj_add_style(obj, get_style_stl_button_flashcard_revealed_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(obj, get_style_stl_button_flashcard_revealed_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

void remove_style_stl_button_flashcard_revealed(lv_obj_t *obj) {
    (void)obj;
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_revealed_MAIN_DEFAULT(), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_style(obj, get_style_stl_button_flashcard_revealed_MAIN_DISABLED(), LV_PART_MAIN | LV_STATE_DISABLED);
};

//
//
//

void add_style(lv_obj_t *obj, int32_t styleIndex) {
    typedef void (*AddStyleFunc)(lv_obj_t *obj);
    static const AddStyleFunc add_style_funcs[] = {
        add_style_stl_button,
        add_style_stl_button_up,
        add_style_stl_button_up_numeric,
        add_style_stl_button_up_scroll,
        add_style_stl_button_down,
        add_style_stl_button_down_numeric,
        add_style_stl_button_down_scroll,
        add_style_stl_button_icon,
        add_style_stl_button_yes,
        add_style_stl_button_no,
        add_style_stl_button_settings,
        add_style_stl_button_eye,
        add_style_stl_button_wrench,
        add_style_stl_button_play_pause,
        add_style_stl_button_lock,
        add_style_stl_button_letter,
        add_style_stl_button_replay,
        add_style_stl_button_online,
        add_style_stl_button_slider_knob,
        add_style_stl_button_back,
        add_style_stl_button_keyboard_letter,
        add_style_stl_button_big_ui_button,
        add_style_stl_button_talk,
        add_style_stl_button_talk_stage_active,
        add_style_stl_label_keyboard_letter,
        add_style_stl_label_title,
        add_style_stl_label_title_home,
        add_style_stl_label_title_settings,
        add_style_stl_label_title_receive,
        add_style_stl_label_title_send,
        add_style_stl_container_title,
        add_style_stl_container_title_home,
        add_style_stl_container_title_receive,
        add_style_stl_container_title_send,
        add_style_stl_container_title_settings,
        add_style_stl_label_button_sub,
        add_style_stl_label_button_sub_receive,
        add_style_stl_label_button_sub_send,
        add_style_stl_label_button_sub_settings,
        add_style_stl_panel_morse_element,
        add_style_stl_panel_morse_element_sent,
        add_style_stl_panel_morse_element_received,
        add_style_stl_panel_morse_element_space,
        add_style_stl_txt_text_area_base,
        add_style_stl_txt_text_area_wifi,
        add_style_stl_txt_area_personalization,
        add_style_stl_txt_text_area,
        add_style_stl_pnl_result,
        add_style_stl_pnl_cancelled,
        add_style_stl_pnl_selected,
        add_style_stl_spinner,
        add_style_stl_checkbox,
        add_style_stl_label_preset,
        add_style_stl_label_preset_name,
        add_style_stl_label_preset_frequency,
        add_style_stl_label_flashcard,
        add_style_stl_label_flashcard_result,
        add_style_stl_panel_widget,
        add_style_stl_panel_widget_field,
        add_style_stl_panel_widget_prosign,
        add_style_stl_panel_widget_switch,
        add_style_stl_panel_widget_switch_paired,
        add_style_stl_panel_widget_slider,
        add_style_stl_panel_widget_group,
        add_style_stl_label_widget,
        add_style_stl_label_widget_monospaced_number,
        add_style_stl_container_settings,
        add_style_stl_container_widgets_list,
        add_style_stl_container_viewport,
        add_style_stl_label_switch_toggle_text,
        add_style_stl_label_switch_toggle_text_prosign,
        add_style_stl_row,
        add_style_stl_column,
        add_style_stl_row_wrap,
        add_style_stl_container_base,
        add_style_stl_dropdown_base,
        add_style_stl_switch_base,
        add_style_stl_image_base,
        add_style_stl_container_dropdown_list,
        add_style_stl_label_base,
        add_style_stl_label_hint_error,
        add_style_stl_slider_base,
        add_style_stl_panel_base,
        add_style_stl_button_base,
        add_style_stl_button_lifted,
        add_style_stl_button_nav,
        add_style_stl_button_sub,
        add_style_stl_button_sub_receive,
        add_style_stl_button_sub_send,
        add_style_stl_button_sub_settings,
        add_style_stl_button_flashcard,
        add_style_stl_button_flashcard_correct,
        add_style_stl_button_flashcard_wrong,
        add_style_stl_button_flashcard_revealed,
    };
    add_style_funcs[styleIndex](obj);
}

void remove_style(lv_obj_t *obj, int32_t styleIndex) {
    typedef void (*RemoveStyleFunc)(lv_obj_t *obj);
    static const RemoveStyleFunc remove_style_funcs[] = {
        remove_style_stl_button,
        remove_style_stl_button_up,
        remove_style_stl_button_up_numeric,
        remove_style_stl_button_up_scroll,
        remove_style_stl_button_down,
        remove_style_stl_button_down_numeric,
        remove_style_stl_button_down_scroll,
        remove_style_stl_button_icon,
        remove_style_stl_button_yes,
        remove_style_stl_button_no,
        remove_style_stl_button_settings,
        remove_style_stl_button_eye,
        remove_style_stl_button_wrench,
        remove_style_stl_button_play_pause,
        remove_style_stl_button_lock,
        remove_style_stl_button_letter,
        remove_style_stl_button_replay,
        remove_style_stl_button_online,
        remove_style_stl_button_slider_knob,
        remove_style_stl_button_back,
        remove_style_stl_button_keyboard_letter,
        remove_style_stl_button_big_ui_button,
        remove_style_stl_button_talk,
        remove_style_stl_button_talk_stage_active,
        remove_style_stl_label_keyboard_letter,
        remove_style_stl_label_title,
        remove_style_stl_label_title_home,
        remove_style_stl_label_title_settings,
        remove_style_stl_label_title_receive,
        remove_style_stl_label_title_send,
        remove_style_stl_container_title,
        remove_style_stl_container_title_home,
        remove_style_stl_container_title_receive,
        remove_style_stl_container_title_send,
        remove_style_stl_container_title_settings,
        remove_style_stl_label_button_sub,
        remove_style_stl_label_button_sub_receive,
        remove_style_stl_label_button_sub_send,
        remove_style_stl_label_button_sub_settings,
        remove_style_stl_panel_morse_element,
        remove_style_stl_panel_morse_element_sent,
        remove_style_stl_panel_morse_element_received,
        remove_style_stl_panel_morse_element_space,
        remove_style_stl_txt_text_area_base,
        remove_style_stl_txt_text_area_wifi,
        remove_style_stl_txt_area_personalization,
        remove_style_stl_txt_text_area,
        remove_style_stl_pnl_result,
        remove_style_stl_pnl_cancelled,
        remove_style_stl_pnl_selected,
        remove_style_stl_spinner,
        remove_style_stl_checkbox,
        remove_style_stl_label_preset,
        remove_style_stl_label_preset_name,
        remove_style_stl_label_preset_frequency,
        remove_style_stl_label_flashcard,
        remove_style_stl_label_flashcard_result,
        remove_style_stl_panel_widget,
        remove_style_stl_panel_widget_field,
        remove_style_stl_panel_widget_prosign,
        remove_style_stl_panel_widget_switch,
        remove_style_stl_panel_widget_switch_paired,
        remove_style_stl_panel_widget_slider,
        remove_style_stl_panel_widget_group,
        remove_style_stl_label_widget,
        remove_style_stl_label_widget_monospaced_number,
        remove_style_stl_container_settings,
        remove_style_stl_container_widgets_list,
        remove_style_stl_container_viewport,
        remove_style_stl_label_switch_toggle_text,
        remove_style_stl_label_switch_toggle_text_prosign,
        remove_style_stl_row,
        remove_style_stl_column,
        remove_style_stl_row_wrap,
        remove_style_stl_container_base,
        remove_style_stl_dropdown_base,
        remove_style_stl_switch_base,
        remove_style_stl_image_base,
        remove_style_stl_container_dropdown_list,
        remove_style_stl_label_base,
        remove_style_stl_label_hint_error,
        remove_style_stl_slider_base,
        remove_style_stl_panel_base,
        remove_style_stl_button_base,
        remove_style_stl_button_lifted,
        remove_style_stl_button_nav,
        remove_style_stl_button_sub,
        remove_style_stl_button_sub_receive,
        remove_style_stl_button_sub_send,
        remove_style_stl_button_sub_settings,
        remove_style_stl_button_flashcard,
        remove_style_stl_button_flashcard_correct,
        remove_style_stl_button_flashcard_wrong,
        remove_style_stl_button_flashcard_revealed,
    };
    remove_style_funcs[styleIndex](obj);
}