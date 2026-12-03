#include "ui_startup_animation.h"

#include "firmware_version.h"
#include "lvgl.h"
#include "screens.h"

#include <stdbool.h>
#include <stdio.h>

/*
 * The legacy 800x480 UI used -268.  The navigation parent is 120 px taller
 * here, which lowers its centered child by 60 px.  Subtracting that shift
 * preserves the original absolute starting edge while the parent clips it.
 * A further 16 px clears the buttons' drop shadow (shadow_ofs_y 6 plus half
 * of shadow_width 16 reaches 14 px below the tile), so nothing peeks in
 * from the top edge on the first frame.
 *
 * The navigation tiles are Flex children of ctn_top_nav_menu_main, which
 * places them; LVGL ignores a set x or y on a widget a layout places.  Their
 * slide-in therefore animates translate_y, an offset from the Flex position.
 * The captions inside the tiles are not Flex children and still animate y.
 */
enum {
    NAV_CONTAINER_START_Y = -344,
    NAV_CONTAINER_END_Y = 0,
    NAV_LABEL_START_Y = -48,
    NAV_LABEL_END_Y = 0,
    TITLE_BAR_START_Y = -80,
    TITLE_BAR_END_Y = 0,
    COPYRIGHT_END_Y = -16,

    RECEIVE_CONTAINER_MS = 850,
    SEND_CONTAINER_MS = 990,
    SETTINGS_CONTAINER_MS = 950,
    NAV_LABEL_MS = 1000,
    TITLE_BAR_MS = 1000,
    COPYRIGHT_DELAY_MS = 2000,
    SECONDARY_FADE_MS = 1000,
};

static bool s_prepared;
static bool s_pending;
bool ui_startup_animation_pending(void) { return s_pending; }
static lv_timer_t *s_copyright_timer;

static void anim_y_cb(void *var, int32_t value)
{
    lv_obj_set_y((lv_obj_t *)var, value);
}

static void anim_translate_y_cb(void *var, int32_t value)
{
    lv_obj_set_style_translate_y((lv_obj_t *)var, value,
                                 LV_PART_MAIN | LV_STATE_DEFAULT);
}

static void anim_opa_cb(void *var, int32_t value)
{
    lv_obj_set_style_opa_layered((lv_obj_t *)var, (lv_opa_t)value,
                                 LV_PART_MAIN | LV_STATE_DEFAULT);
}

static lv_obj_t *const *status_objects(size_t *count)
{
    static lv_obj_t *objects_to_fade[4];

    objects_to_fade[0] = objects.wgt_title_bar_menu_main__img_icon_wifi;
    objects_to_fade[1] = objects.wgt_title_bar_menu_main__ctn_battery_percent;
    objects_to_fade[2] = objects.wgt_title_bar_menu_main__img_icon_battery;
    objects_to_fade[3] = objects.wgt_title_bar_menu_main__ctn_time;
    *count = sizeof(objects_to_fade) / sizeof(objects_to_fade[0]);
    return objects_to_fade;
}

static void set_status_opacity(lv_opa_t opacity)
{
    size_t count;
    lv_obj_t *const *status = status_objects(&count);
    for (size_t i = 0; i < count; i++) {
        if (status[i] == NULL) continue;
        lv_anim_delete(status[i], anim_opa_cb);
        lv_obj_set_style_opa_layered(status[i], opacity,
                                     LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

static void fade_in_status_objects(void)
{
    size_t count;
    lv_obj_t *const *status = status_objects(&count);
    for (size_t i = 0; i < count; i++) {
        if (status[i] == NULL) continue;

        lv_anim_delete(status[i], anim_opa_cb);
        lv_anim_t anim;
        lv_anim_init(&anim);
        lv_anim_set_var(&anim, status[i]);
        lv_anim_set_exec_cb(&anim, anim_opa_cb);
        lv_anim_set_values(&anim, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_duration(&anim, SECONDARY_FADE_MS);
        lv_anim_start(&anim);
    }
}

static void copyright_delay_cb(lv_timer_t *timer)
{
    (void)timer;
    s_copyright_timer = NULL;

    fade_in_status_objects();

    if (objects.lbl_copyright == NULL) return;

    lv_anim_delete(objects.lbl_copyright, anim_opa_cb);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, objects.lbl_copyright);
    lv_anim_set_exec_cb(&anim, anim_opa_cb);
    lv_anim_set_values(&anim, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&anim, SECONDARY_FADE_MS);
    lv_anim_start(&anim);
}

static void nav_label_complete_cb(lv_anim_t *anim)
{
    s_pending = false;
    (void)anim;
    if (s_copyright_timer != NULL) {
        lv_timer_delete(s_copyright_timer);
        s_copyright_timer = NULL;
    }

    s_copyright_timer = lv_timer_create(copyright_delay_cb,
                                         COPYRIGHT_DELAY_MS, NULL);
    if (s_copyright_timer != NULL) {
        lv_timer_set_repeat_count(s_copyright_timer, 1);
    }
}

static void animate_y(lv_obj_t *obj, int32_t from_y, int32_t to_y,
                      uint32_t duration_ms,
                      lv_anim_completed_cb_t completed_cb)
{
    if (obj == NULL) return;

    lv_anim_delete(obj, anim_y_cb);
    lv_obj_set_y(obj, from_y);

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, anim_y_cb);
    lv_anim_set_values(&anim, from_y, to_y);
    lv_anim_set_duration(&anim, duration_ms);
    if (completed_cb != NULL) {
        lv_anim_set_completed_cb(&anim, completed_cb);
    }
    lv_anim_start(&anim);
}

// Slides a Flex-placed navigation tile by its translate_y offset.
static void animate_nav_container(lv_obj_t *obj, uint32_t duration_ms)
{
    if (obj == NULL) return;

    lv_anim_delete(obj, anim_translate_y_cb);
    anim_translate_y_cb(obj, NAV_CONTAINER_START_Y);

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, anim_translate_y_cb);
    lv_anim_set_values(&anim, NAV_CONTAINER_START_Y, NAV_CONTAINER_END_Y);
    lv_anim_set_duration(&anim, duration_ms);
    lv_anim_start(&anim);
}

static void prepare_nav_container(lv_obj_t *obj, bool enabled)
{
    if (obj == NULL) return;
    lv_anim_delete(obj, anim_translate_y_cb);
    anim_translate_y_cb(obj, enabled ? NAV_CONTAINER_START_Y : NAV_CONTAINER_END_Y);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void prepare_nav_label(lv_obj_t *obj)
{
    if (obj == NULL) return;
    lv_anim_delete(obj, anim_y_cb);
    lv_obj_set_y(obj, NAV_LABEL_START_Y);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void ui_startup_animation_prepare(bool enabled)
{
    prepare_nav_container(objects.ctn_nav_receive, enabled);
    prepare_nav_container(objects.ctn_nav_send, enabled);
    prepare_nav_container(objects.ctn_nav_settings, enabled);

    prepare_nav_label(objects.lbl_nav_receive);
    prepare_nav_label(objects.lbl_nav_send);
    prepare_nav_label(objects.lbl_nav_settings);

    if (objects.wgt_title_bar_menu_main != NULL) {
        lv_anim_delete(objects.wgt_title_bar_menu_main, anim_y_cb);
        lv_obj_set_y(objects.wgt_title_bar_menu_main,
                     enabled ? TITLE_BAR_START_Y : TITLE_BAR_END_Y);
    }
    set_status_opacity(enabled ? LV_OPA_TRANSP : LV_OPA_COVER);

    if (objects.lbl_copyright != NULL) {
        char text[128];
        snprintf(text, sizeof(text),
                 "(C) 2026 MorseScout.com by VA7DVO. FW Version: %s",
                 FIRMWARE_DISPLAY_VERSION);
        lv_label_set_text(objects.lbl_copyright, text);
        lv_anim_delete(objects.lbl_copyright, anim_opa_cb);
        lv_obj_set_y(objects.lbl_copyright, COPYRIGHT_END_Y);
        lv_obj_set_style_opa_layered(objects.lbl_copyright,
                                     enabled ? LV_OPA_TRANSP : LV_OPA_COVER,
                                     LV_PART_MAIN | LV_STATE_DEFAULT);
    }

    if (s_copyright_timer != NULL) {
        lv_timer_delete(s_copyright_timer);
        s_copyright_timer = NULL;
    }
    if (!enabled) {
        lv_obj_t *nav_labels[] = {
            objects.lbl_nav_receive, objects.lbl_nav_send, objects.lbl_nav_settings,
        };
        for (size_t i = 0; i < sizeof(nav_labels) / sizeof(nav_labels[0]); i++) {
            if (nav_labels[i] == NULL) continue;
            lv_obj_set_y(nav_labels[i], NAV_LABEL_END_Y);
            lv_obj_remove_flag(nav_labels[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    s_prepared = enabled;
    s_pending = enabled;
}

void ui_startup_animation_on_note_start(uint8_t note_index)
{
    if (!s_prepared) return;

    switch (note_index) {
    case 0: /* E4: ends when C#5 begins. */
        animate_nav_container(objects.ctn_nav_receive, RECEIVE_CONTAINER_MS);
        break;
    case 1: /* A4: ends when B4 begins. */
        animate_nav_container(objects.ctn_nav_send, SEND_CONTAINER_MS);
        break;
    case 2: /* C#5: ends when E5 begins. */
        animate_nav_container(objects.ctn_nav_settings, SETTINGS_CONTAINER_MS);
        break;
    case 3: /* B4 intentionally has no visual transition. */
        break;
    case 4: /* E5 reveals the captions and title bar together. */
        if (objects.lbl_nav_receive != NULL)
            lv_obj_remove_flag(objects.lbl_nav_receive, LV_OBJ_FLAG_HIDDEN);
        if (objects.lbl_nav_send != NULL)
            lv_obj_remove_flag(objects.lbl_nav_send, LV_OBJ_FLAG_HIDDEN);
        if (objects.lbl_nav_settings != NULL)
            lv_obj_remove_flag(objects.lbl_nav_settings, LV_OBJ_FLAG_HIDDEN);

        animate_y(objects.lbl_nav_receive, NAV_LABEL_START_Y,
                  NAV_LABEL_END_Y, NAV_LABEL_MS, NULL);
        animate_y(objects.lbl_nav_send, NAV_LABEL_START_Y,
                  NAV_LABEL_END_Y, NAV_LABEL_MS, NULL);
        animate_y(objects.lbl_nav_settings, NAV_LABEL_START_Y,
                  NAV_LABEL_END_Y, NAV_LABEL_MS, nav_label_complete_cb);
        animate_y(objects.wgt_title_bar_menu_main, TITLE_BAR_START_Y,
                  TITLE_BAR_END_Y, TITLE_BAR_MS, NULL);
        break;
    default:
        break;
    }
}
