#ifndef EEZ_LVGL_UI_IMAGES_H
#define EEZ_LVGL_UI_IMAGES_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const lv_img_dsc_t img_icon_arrow_down_dark_48x48;
extern const lv_img_dsc_t img_icon_arrow_down_light_48x48;
extern const lv_img_dsc_t img_icon_arrow_up_dark_48x48;
extern const lv_img_dsc_t img_icon_arrow_up_light_48x48;
extern const lv_img_dsc_t img_icon_3_lines_48x48;
extern const lv_img_dsc_t img_icon_send_colorized_128x128;
extern const lv_img_dsc_t img_icon_receive_colorized_128x128;
extern const lv_img_dsc_t img_icon_settings_colorized_128x128;
extern const lv_img_dsc_t img_icon_yes_48x48;
extern const lv_img_dsc_t img_icon_yes_96x96;
extern const lv_img_dsc_t img_icon_no_96x96;
extern const lv_img_dsc_t img_icon_title_receive;
extern const lv_img_dsc_t img_icon_title_send;
extern const lv_img_dsc_t img_icon_battery_charging;
extern const lv_img_dsc_t img_icon_battery_4;
extern const lv_img_dsc_t img_icon_battery_3;
extern const lv_img_dsc_t img_icon_battery_2;
extern const lv_img_dsc_t img_icon_battery_1;
extern const lv_img_dsc_t img_icon_wifi_off;
extern const lv_img_dsc_t img_icon_title_home;
extern const lv_img_dsc_t img_icon_title_settings_dark;
extern const lv_img_dsc_t img_icon_yes;
extern const lv_img_dsc_t img_icon_no;
extern const lv_img_dsc_t img_icon_back;
extern const lv_img_dsc_t img_icon_battery_charging_dark;
extern const lv_img_dsc_t img_icon_battery_4_dark;
extern const lv_img_dsc_t img_icon_battery_3_dark;
extern const lv_img_dsc_t img_icon_battery_2_dark;
extern const lv_img_dsc_t img_icon_battery_1_dark;
extern const lv_img_dsc_t img_icon_wifi_off_dark;
extern const lv_img_dsc_t img_icon_home;
extern const lv_img_dsc_t img_icon_arrow_down_dark;
extern const lv_img_dsc_t img_icon_arrow_down_light;
extern const lv_img_dsc_t img_icon_arrow_up_dark;
extern const lv_img_dsc_t img_icon_arrow_up_light;
extern const lv_img_dsc_t img_icon_3_lines;
extern const lv_img_dsc_t img_icon_arrow_down_disabled;
extern const lv_img_dsc_t img_icon_arrow_up_disabled;
extern const lv_img_dsc_t img_icon_repeat;
extern const lv_img_dsc_t img_icon_wifi_1;
extern const lv_img_dsc_t img_icon_wifi_2;
extern const lv_img_dsc_t img_icon_wifi_3;
extern const lv_img_dsc_t img_icon_wifi_error;
extern const lv_img_dsc_t img_icon_wifi_1_dark;
extern const lv_img_dsc_t img_icon_wifi_2_dark;
extern const lv_img_dsc_t img_icon_wifi_3_dark;
extern const lv_img_dsc_t img_icon_wifi_error_dark;
extern const lv_img_dsc_t img_icon_eye;
extern const lv_img_dsc_t img_icon_eye_crossed;
extern const lv_img_dsc_t img_icon_folder;
extern const lv_img_dsc_t img_icon_folder_up;
extern const lv_img_dsc_t img_icon_document;
extern const lv_img_dsc_t img_icon_chevron_right;
extern const lv_img_dsc_t img_icon_checkmark_square;
extern const lv_img_dsc_t img_icon_sd_card;
extern const lv_img_dsc_t img_icon_connect;
extern const lv_img_dsc_t img_icon_replay;
extern const lv_img_dsc_t img_icon_ear;
extern const lv_img_dsc_t img_icon_book;
extern const lv_img_dsc_t img_icon_check;
extern const lv_img_dsc_t img_icon_wrench;
extern const lv_img_dsc_t img_icon_arrow_back_one;
extern const lv_img_dsc_t img_icon_arrow_back_two;
extern const lv_img_dsc_t img_icon_arrow_forward_one;
extern const lv_img_dsc_t img_icon_arrow_forward_two;
extern const lv_img_dsc_t img_icon_pause;
extern const lv_img_dsc_t img_icon_play;
extern const lv_img_dsc_t img_icon_delete_left;
extern const lv_img_dsc_t img_icon_mute;
extern const lv_img_dsc_t img_icon_unmute;
extern const lv_img_dsc_t img_icon_shuffle;
extern const lv_img_dsc_t img_board_outline;
extern const lv_img_dsc_t img_icon_arrow_cw_grey;
extern const lv_img_dsc_t img_icon_arrow_cw_green;
extern const lv_img_dsc_t img_icon_arrow_cw_yellow;
extern const lv_img_dsc_t img_icon_arrow_ccw_green;
extern const lv_img_dsc_t img_icon_arrow_ccw_grey;
extern const lv_img_dsc_t img_icon_arrow_ccw_yellow;
extern const lv_img_dsc_t img_icon_talking_disabled;
extern const lv_img_dsc_t img_icon_talking;
extern const lv_img_dsc_t img_icon_hand;
extern const lv_img_dsc_t img_icon_activity_send;
extern const lv_img_dsc_t img_icon_activity_talk;
extern const lv_img_dsc_t img_icon_activity_receive;
extern const lv_img_dsc_t img_icon_back_dark;
extern const lv_img_dsc_t img_icon_title_home_dark;
extern const lv_img_dsc_t img_icon_title_receive_dark;
extern const lv_img_dsc_t img_icon_title_send_dark;
extern const lv_img_dsc_t img_icon_sun_dark;
extern const lv_img_dsc_t img_icon_moon_stars;
extern const lv_img_dsc_t img_icon_lock;
extern const lv_img_dsc_t img_icon_lock_disabled;
extern const lv_img_dsc_t img_icon_yes_disabled;

#ifndef EXT_IMG_DESC_T
#define EXT_IMG_DESC_T
typedef struct _ext_img_desc_t {
    const char *name;
    const lv_img_dsc_t *img_dsc;
} ext_img_desc_t;
#endif

extern const ext_img_desc_t images[93];

#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_IMAGES_H*/