#ifndef EEZ_LVGL_UI_STYLES_H
#define EEZ_LVGL_UI_STYLES_H

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

// Style: stl_button
lv_style_t *get_style_stl_button_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_MAIN_DISABLED();
void add_style_stl_button(lv_obj_t *obj);
void remove_style_stl_button(lv_obj_t *obj);

// Style: stl_button_up
lv_style_t *get_style_stl_button_up_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_up_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_up_MAIN_PRESSED();
lv_style_t *get_style_stl_button_up_MAIN_DISABLED();
void add_style_stl_button_up(lv_obj_t *obj);
void remove_style_stl_button_up(lv_obj_t *obj);

// Style: stl_button_up_numeric
lv_style_t *get_style_stl_button_up_numeric_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_up_numeric_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_up_numeric_MAIN_PRESSED();
lv_style_t *get_style_stl_button_up_numeric_MAIN_DISABLED();
void add_style_stl_button_up_numeric(lv_obj_t *obj);
void remove_style_stl_button_up_numeric(lv_obj_t *obj);

// Style: stl_button_up_scroll
lv_style_t *get_style_stl_button_up_scroll_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_up_scroll_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_up_scroll_MAIN_PRESSED();
lv_style_t *get_style_stl_button_up_scroll_MAIN_DISABLED();
void add_style_stl_button_up_scroll(lv_obj_t *obj);
void remove_style_stl_button_up_scroll(lv_obj_t *obj);

// Style: stl_button_down
lv_style_t *get_style_stl_button_down_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_down_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_down_MAIN_PRESSED();
lv_style_t *get_style_stl_button_down_MAIN_DISABLED();
void add_style_stl_button_down(lv_obj_t *obj);
void remove_style_stl_button_down(lv_obj_t *obj);

// Style: stl_button_down_numeric
lv_style_t *get_style_stl_button_down_numeric_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_down_numeric_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_down_numeric_MAIN_PRESSED();
lv_style_t *get_style_stl_button_down_numeric_MAIN_DISABLED();
void add_style_stl_button_down_numeric(lv_obj_t *obj);
void remove_style_stl_button_down_numeric(lv_obj_t *obj);

// Style: stl_button_down_scroll
lv_style_t *get_style_stl_button_down_scroll_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_down_scroll_MAIN_FOCUSED();
lv_style_t *get_style_stl_button_down_scroll_MAIN_PRESSED();
lv_style_t *get_style_stl_button_down_scroll_MAIN_DISABLED();
void add_style_stl_button_down_scroll(lv_obj_t *obj);
void remove_style_stl_button_down_scroll(lv_obj_t *obj);

// Style: stl_button_icon
lv_style_t *get_style_stl_button_icon_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_icon_MAIN_DISABLED();
void add_style_stl_button_icon(lv_obj_t *obj);
void remove_style_stl_button_icon(lv_obj_t *obj);

// Style: stl_button_yes
lv_style_t *get_style_stl_button_yes_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_yes_MAIN_DISABLED();
void add_style_stl_button_yes(lv_obj_t *obj);
void remove_style_stl_button_yes(lv_obj_t *obj);

// Style: stl_button_no
lv_style_t *get_style_stl_button_no_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_no_MAIN_DISABLED();
void add_style_stl_button_no(lv_obj_t *obj);
void remove_style_stl_button_no(lv_obj_t *obj);

// Style: stl_button_settings
lv_style_t *get_style_stl_button_settings_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_settings_MAIN_DISABLED();
void add_style_stl_button_settings(lv_obj_t *obj);
void remove_style_stl_button_settings(lv_obj_t *obj);

// Style: stl_button_eye
lv_style_t *get_style_stl_button_eye_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_eye_MAIN_CHECKED();
lv_style_t *get_style_stl_button_eye_MAIN_DISABLED();
void add_style_stl_button_eye(lv_obj_t *obj);
void remove_style_stl_button_eye(lv_obj_t *obj);

// Style: stl_button_wrench
lv_style_t *get_style_stl_button_wrench_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_wrench_MAIN_CHECKED();
lv_style_t *get_style_stl_button_wrench_MAIN_DISABLED();
void add_style_stl_button_wrench(lv_obj_t *obj);
void remove_style_stl_button_wrench(lv_obj_t *obj);

// Style: stl_button_play_pause
lv_style_t *get_style_stl_button_play_pause_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_play_pause_MAIN_CHECKED();
lv_style_t *get_style_stl_button_play_pause_MAIN_DISABLED();
void add_style_stl_button_play_pause(lv_obj_t *obj);
void remove_style_stl_button_play_pause(lv_obj_t *obj);

// Style: stl_button_lock
lv_style_t *get_style_stl_button_lock_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_lock_MAIN_CHECKED();
lv_style_t *get_style_stl_button_lock_MAIN_DISABLED();
void add_style_stl_button_lock(lv_obj_t *obj);
void remove_style_stl_button_lock(lv_obj_t *obj);

// Style: stl_button_letter
lv_style_t *get_style_stl_button_letter_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_letter_MAIN_DISABLED();
void add_style_stl_button_letter(lv_obj_t *obj);
void remove_style_stl_button_letter(lv_obj_t *obj);

// Style: stl_button_replay
lv_style_t *get_style_stl_button_replay_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_replay_MAIN_DISABLED();
void add_style_stl_button_replay(lv_obj_t *obj);
void remove_style_stl_button_replay(lv_obj_t *obj);

// Style: stl_button_online
lv_style_t *get_style_stl_button_online_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_online_MAIN_DISABLED();
lv_style_t *get_style_stl_button_online_MAIN_CHECKED();
void add_style_stl_button_online(lv_obj_t *obj);
void remove_style_stl_button_online(lv_obj_t *obj);

// Style: stl_button_slider_knob
lv_style_t *get_style_stl_button_slider_knob_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_slider_knob_MAIN_DISABLED();
void add_style_stl_button_slider_knob(lv_obj_t *obj);
void remove_style_stl_button_slider_knob(lv_obj_t *obj);

// Style: stl_button_back
lv_style_t *get_style_stl_button_back_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_back_MAIN_DISABLED();
void add_style_stl_button_back(lv_obj_t *obj);
void remove_style_stl_button_back(lv_obj_t *obj);

// Style: stl_button_keyboard_letter
lv_style_t *get_style_stl_button_keyboard_letter_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_keyboard_letter_MAIN_CHECKED();
lv_style_t *get_style_stl_button_keyboard_letter_MAIN_DISABLED();
void add_style_stl_button_keyboard_letter(lv_obj_t *obj);
void remove_style_stl_button_keyboard_letter(lv_obj_t *obj);

// Style: stl_button_big_ui_button
lv_style_t *get_style_stl_button_big_ui_button_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_big_ui_button_MAIN_CHECKED();
lv_style_t *get_style_stl_button_big_ui_button_MAIN_DISABLED();
void add_style_stl_button_big_ui_button(lv_obj_t *obj);
void remove_style_stl_button_big_ui_button(lv_obj_t *obj);

// Style: stl_button_talk
lv_style_t *get_style_stl_button_talk_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_talk_MAIN_CHECKED();
lv_style_t *get_style_stl_button_talk_MAIN_DISABLED();
void add_style_stl_button_talk(lv_obj_t *obj);
void remove_style_stl_button_talk(lv_obj_t *obj);

// Style: stl_button_talk_stage_active
lv_style_t *get_style_stl_button_talk_stage_active_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_talk_stage_active_MAIN_CHECKED();
lv_style_t *get_style_stl_button_talk_stage_active_MAIN_DISABLED();
void add_style_stl_button_talk_stage_active(lv_obj_t *obj);
void remove_style_stl_button_talk_stage_active(lv_obj_t *obj);

// Style: stl_label_keyboard_letter
lv_style_t *get_style_stl_label_keyboard_letter_MAIN_DEFAULT();
lv_style_t *get_style_stl_label_keyboard_letter_MAIN_CHECKED();
void add_style_stl_label_keyboard_letter(lv_obj_t *obj);
void remove_style_stl_label_keyboard_letter(lv_obj_t *obj);

// Style: stl_label_title
lv_style_t *get_style_stl_label_title_MAIN_DEFAULT();
void add_style_stl_label_title(lv_obj_t *obj);
void remove_style_stl_label_title(lv_obj_t *obj);

// Style: stl_label_title_home
lv_style_t *get_style_stl_label_title_home_MAIN_DEFAULT();
void add_style_stl_label_title_home(lv_obj_t *obj);
void remove_style_stl_label_title_home(lv_obj_t *obj);

// Style: stl_label_title_settings
lv_style_t *get_style_stl_label_title_settings_MAIN_DEFAULT();
void add_style_stl_label_title_settings(lv_obj_t *obj);
void remove_style_stl_label_title_settings(lv_obj_t *obj);

// Style: stl_label_title_receive
lv_style_t *get_style_stl_label_title_receive_MAIN_DEFAULT();
void add_style_stl_label_title_receive(lv_obj_t *obj);
void remove_style_stl_label_title_receive(lv_obj_t *obj);

// Style: stl_label_title_send
lv_style_t *get_style_stl_label_title_send_MAIN_DEFAULT();
void add_style_stl_label_title_send(lv_obj_t *obj);
void remove_style_stl_label_title_send(lv_obj_t *obj);

// Style: stl_container_title
lv_style_t *get_style_stl_container_title_MAIN_DEFAULT();
void add_style_stl_container_title(lv_obj_t *obj);
void remove_style_stl_container_title(lv_obj_t *obj);

// Style: stl_container_title_home
lv_style_t *get_style_stl_container_title_home_MAIN_DEFAULT();
void add_style_stl_container_title_home(lv_obj_t *obj);
void remove_style_stl_container_title_home(lv_obj_t *obj);

// Style: stl_container_title_receive
lv_style_t *get_style_stl_container_title_receive_MAIN_DEFAULT();
void add_style_stl_container_title_receive(lv_obj_t *obj);
void remove_style_stl_container_title_receive(lv_obj_t *obj);

// Style: stl_container_title_send
lv_style_t *get_style_stl_container_title_send_MAIN_DEFAULT();
void add_style_stl_container_title_send(lv_obj_t *obj);
void remove_style_stl_container_title_send(lv_obj_t *obj);

// Style: stl_container_title_settings
lv_style_t *get_style_stl_container_title_settings_MAIN_DEFAULT();
void add_style_stl_container_title_settings(lv_obj_t *obj);
void remove_style_stl_container_title_settings(lv_obj_t *obj);

// Style: stl_label_button_sub
lv_style_t *get_style_stl_label_button_sub_MAIN_DEFAULT();
void add_style_stl_label_button_sub(lv_obj_t *obj);
void remove_style_stl_label_button_sub(lv_obj_t *obj);

// Style: stl_label_button_sub_receive
lv_style_t *get_style_stl_label_button_sub_receive_MAIN_DEFAULT();
void add_style_stl_label_button_sub_receive(lv_obj_t *obj);
void remove_style_stl_label_button_sub_receive(lv_obj_t *obj);

// Style: stl_label_button_sub_send
lv_style_t *get_style_stl_label_button_sub_send_MAIN_DEFAULT();
void add_style_stl_label_button_sub_send(lv_obj_t *obj);
void remove_style_stl_label_button_sub_send(lv_obj_t *obj);

// Style: stl_label_button_sub_settings
lv_style_t *get_style_stl_label_button_sub_settings_MAIN_DEFAULT();
void add_style_stl_label_button_sub_settings(lv_obj_t *obj);
void remove_style_stl_label_button_sub_settings(lv_obj_t *obj);

// Style: stl_panel_morse_element
lv_style_t *get_style_stl_panel_morse_element_MAIN_DEFAULT();
void add_style_stl_panel_morse_element(lv_obj_t *obj);
void remove_style_stl_panel_morse_element(lv_obj_t *obj);

// Style: stl_panel_morse_element_sent
lv_style_t *get_style_stl_panel_morse_element_sent_MAIN_DEFAULT();
void add_style_stl_panel_morse_element_sent(lv_obj_t *obj);
void remove_style_stl_panel_morse_element_sent(lv_obj_t *obj);

// Style: stl_panel_morse_element_received
lv_style_t *get_style_stl_panel_morse_element_received_MAIN_DEFAULT();
void add_style_stl_panel_morse_element_received(lv_obj_t *obj);
void remove_style_stl_panel_morse_element_received(lv_obj_t *obj);

// Style: stl_panel_morse_element_space
lv_style_t *get_style_stl_panel_morse_element_space_MAIN_DEFAULT();
void add_style_stl_panel_morse_element_space(lv_obj_t *obj);
void remove_style_stl_panel_morse_element_space(lv_obj_t *obj);

// Style: stl_txt_text_area_base
lv_style_t *get_style_stl_txt_text_area_base_MAIN_DEFAULT();
lv_style_t *get_style_stl_txt_text_area_base_CURSOR_DEFAULT();
void add_style_stl_txt_text_area_base(lv_obj_t *obj);
void remove_style_stl_txt_text_area_base(lv_obj_t *obj);

// Style: stl_txt_text_area_wifi
lv_style_t *get_style_stl_txt_text_area_wifi_MAIN_DEFAULT();
lv_style_t *get_style_stl_txt_text_area_wifi_MAIN_FOCUSED();
lv_style_t *get_style_stl_txt_text_area_wifi_CURSOR_DEFAULT();
void add_style_stl_txt_text_area_wifi(lv_obj_t *obj);
void remove_style_stl_txt_text_area_wifi(lv_obj_t *obj);

// Style: stl_txt_area_personalization
lv_style_t *get_style_stl_txt_area_personalization_MAIN_DEFAULT();
lv_style_t *get_style_stl_txt_area_personalization_MAIN_FOCUSED();
lv_style_t *get_style_stl_txt_area_personalization_CURSOR_DEFAULT();
void add_style_stl_txt_area_personalization(lv_obj_t *obj);
void remove_style_stl_txt_area_personalization(lv_obj_t *obj);

// Style: stl_txt_text_area
lv_style_t *get_style_stl_txt_text_area_MAIN_DEFAULT();
lv_style_t *get_style_stl_txt_text_area_CURSOR_DEFAULT();
void add_style_stl_txt_text_area(lv_obj_t *obj);
void remove_style_stl_txt_text_area(lv_obj_t *obj);

// Style: stl_pnl_result
lv_style_t *get_style_stl_pnl_result_MAIN_DEFAULT();
void add_style_stl_pnl_result(lv_obj_t *obj);
void remove_style_stl_pnl_result(lv_obj_t *obj);

// Style: stl_pnl_cancelled
lv_style_t *get_style_stl_pnl_cancelled_MAIN_DEFAULT();
void add_style_stl_pnl_cancelled(lv_obj_t *obj);
void remove_style_stl_pnl_cancelled(lv_obj_t *obj);

// Style: stl_pnl_selected
lv_style_t *get_style_stl_pnl_selected_MAIN_DEFAULT();
void add_style_stl_pnl_selected(lv_obj_t *obj);
void remove_style_stl_pnl_selected(lv_obj_t *obj);

// Style: stl_spinner
lv_style_t *get_style_stl_spinner_MAIN_DEFAULT();
lv_style_t *get_style_stl_spinner_INDICATOR_DEFAULT();
void add_style_stl_spinner(lv_obj_t *obj);
void remove_style_stl_spinner(lv_obj_t *obj);

// Style: stl_checkbox
lv_style_t *get_style_stl_checkbox_MAIN_DEFAULT();
lv_style_t *get_style_stl_checkbox_INDICATOR_DEFAULT();
void add_style_stl_checkbox(lv_obj_t *obj);
void remove_style_stl_checkbox(lv_obj_t *obj);

// Style: stl_label_preset
lv_style_t *get_style_stl_label_preset_MAIN_DEFAULT();
void add_style_stl_label_preset(lv_obj_t *obj);
void remove_style_stl_label_preset(lv_obj_t *obj);

// Style: stl_label_preset_name
lv_style_t *get_style_stl_label_preset_name_MAIN_DEFAULT();
void add_style_stl_label_preset_name(lv_obj_t *obj);
void remove_style_stl_label_preset_name(lv_obj_t *obj);

// Style: stl_label_preset_frequency
lv_style_t *get_style_stl_label_preset_frequency_MAIN_DEFAULT();
void add_style_stl_label_preset_frequency(lv_obj_t *obj);
void remove_style_stl_label_preset_frequency(lv_obj_t *obj);

// Style: stl_label_flashcard
lv_style_t *get_style_stl_label_flashcard_MAIN_DEFAULT();
void add_style_stl_label_flashcard(lv_obj_t *obj);
void remove_style_stl_label_flashcard(lv_obj_t *obj);

// Style: stl_label_flashcard_result
lv_style_t *get_style_stl_label_flashcard_result_MAIN_DEFAULT();
void add_style_stl_label_flashcard_result(lv_obj_t *obj);
void remove_style_stl_label_flashcard_result(lv_obj_t *obj);

// Style: stl_panel_widget
lv_style_t *get_style_stl_panel_widget_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_MAIN_FOCUSED();
void add_style_stl_panel_widget(lv_obj_t *obj);
void remove_style_stl_panel_widget(lv_obj_t *obj);

// Style: stl_panel_widget_field
lv_style_t *get_style_stl_panel_widget_field_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_field_MAIN_FOCUSED();
void add_style_stl_panel_widget_field(lv_obj_t *obj);
void remove_style_stl_panel_widget_field(lv_obj_t *obj);

// Style: stl_panel_widget_prosign
lv_style_t *get_style_stl_panel_widget_prosign_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_prosign_MAIN_FOCUSED();
void add_style_stl_panel_widget_prosign(lv_obj_t *obj);
void remove_style_stl_panel_widget_prosign(lv_obj_t *obj);

// Style: stl_panel_widget_switch
lv_style_t *get_style_stl_panel_widget_switch_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_switch_MAIN_FOCUSED();
void add_style_stl_panel_widget_switch(lv_obj_t *obj);
void remove_style_stl_panel_widget_switch(lv_obj_t *obj);

// Style: stl_panel_widget_switch_paired
lv_style_t *get_style_stl_panel_widget_switch_paired_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_switch_paired_MAIN_FOCUSED();
void add_style_stl_panel_widget_switch_paired(lv_obj_t *obj);
void remove_style_stl_panel_widget_switch_paired(lv_obj_t *obj);

// Style: stl_panel_widget_slider
lv_style_t *get_style_stl_panel_widget_slider_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_slider_MAIN_FOCUSED();
void add_style_stl_panel_widget_slider(lv_obj_t *obj);
void remove_style_stl_panel_widget_slider(lv_obj_t *obj);

// Style: stl_panel_widget_group
lv_style_t *get_style_stl_panel_widget_group_MAIN_DEFAULT();
lv_style_t *get_style_stl_panel_widget_group_MAIN_DISABLED();
lv_style_t *get_style_stl_panel_widget_group_MAIN_FOCUSED();
void add_style_stl_panel_widget_group(lv_obj_t *obj);
void remove_style_stl_panel_widget_group(lv_obj_t *obj);

// Style: stl_label_widget
lv_style_t *get_style_stl_label_widget_MAIN_DEFAULT();
void add_style_stl_label_widget(lv_obj_t *obj);
void remove_style_stl_label_widget(lv_obj_t *obj);

// Style: stl_label_widget_monospaced_number
lv_style_t *get_style_stl_label_widget_monospaced_number_MAIN_DEFAULT();
void add_style_stl_label_widget_monospaced_number(lv_obj_t *obj);
void remove_style_stl_label_widget_monospaced_number(lv_obj_t *obj);

// Style: stl_container_settings
lv_style_t *get_style_stl_container_settings_MAIN_DEFAULT();
lv_style_t *get_style_stl_container_settings_KNOB_DEFAULT();
void add_style_stl_container_settings(lv_obj_t *obj);
void remove_style_stl_container_settings(lv_obj_t *obj);

// Style: stl_container_widgets_list
lv_style_t *get_style_stl_container_widgets_list_MAIN_DEFAULT();
lv_style_t *get_style_stl_container_widgets_list_KNOB_DEFAULT();
void add_style_stl_container_widgets_list(lv_obj_t *obj);
void remove_style_stl_container_widgets_list(lv_obj_t *obj);

// Style: stl_container_viewport
lv_style_t *get_style_stl_container_viewport_MAIN_DEFAULT();
lv_style_t *get_style_stl_container_viewport_KNOB_DEFAULT();
void add_style_stl_container_viewport(lv_obj_t *obj);
void remove_style_stl_container_viewport(lv_obj_t *obj);

// Style: stl_label_switch_toggle_text
lv_style_t *get_style_stl_label_switch_toggle_text_MAIN_DEFAULT();
lv_style_t *get_style_stl_label_switch_toggle_text_MAIN_CHECKED();
void add_style_stl_label_switch_toggle_text(lv_obj_t *obj);
void remove_style_stl_label_switch_toggle_text(lv_obj_t *obj);

// Style: stl_label_switch_toggle_text_prosign
lv_style_t *get_style_stl_label_switch_toggle_text_prosign_MAIN_DEFAULT();
lv_style_t *get_style_stl_label_switch_toggle_text_prosign_MAIN_CHECKED();
void add_style_stl_label_switch_toggle_text_prosign(lv_obj_t *obj);
void remove_style_stl_label_switch_toggle_text_prosign(lv_obj_t *obj);

// Style: stl_row
lv_style_t *get_style_stl_row_MAIN_DEFAULT();
void add_style_stl_row(lv_obj_t *obj);
void remove_style_stl_row(lv_obj_t *obj);

// Style: stl_column
lv_style_t *get_style_stl_column_MAIN_DEFAULT();
void add_style_stl_column(lv_obj_t *obj);
void remove_style_stl_column(lv_obj_t *obj);

// Style: stl_row_wrap
lv_style_t *get_style_stl_row_wrap_MAIN_DEFAULT();
void add_style_stl_row_wrap(lv_obj_t *obj);
void remove_style_stl_row_wrap(lv_obj_t *obj);

// Style: stl_container_base
lv_style_t *get_style_stl_container_base_MAIN_DEFAULT();
void add_style_stl_container_base(lv_obj_t *obj);
void remove_style_stl_container_base(lv_obj_t *obj);

// Style: stl_dropdown_base
lv_style_t *get_style_stl_dropdown_base_MAIN_DEFAULT();
void add_style_stl_dropdown_base(lv_obj_t *obj);
void remove_style_stl_dropdown_base(lv_obj_t *obj);

// Style: stl_switch_base
lv_style_t *get_style_stl_switch_base_MAIN_DEFAULT();
lv_style_t *get_style_stl_switch_base_MAIN_CHECKED();
lv_style_t *get_style_stl_switch_base_MAIN_DISABLED();
lv_style_t *get_style_stl_switch_base_KNOB_DEFAULT();
lv_style_t *get_style_stl_switch_base_KNOB_CHECKED();
lv_style_t *get_style_stl_switch_base_KNOB_DISABLED();
lv_style_t *get_style_stl_switch_base_INDICATOR_CHECKED();
lv_style_t *get_style_stl_switch_base_INDICATOR_DISABLED();
void add_style_stl_switch_base(lv_obj_t *obj);
void remove_style_stl_switch_base(lv_obj_t *obj);

// Style: stl_image_base
void add_style_stl_image_base(lv_obj_t *obj);
void remove_style_stl_image_base(lv_obj_t *obj);

// Style: stl_container_dropdown_list
lv_style_t *get_style_stl_container_dropdown_list_MAIN_DEFAULT();
void add_style_stl_container_dropdown_list(lv_obj_t *obj);
void remove_style_stl_container_dropdown_list(lv_obj_t *obj);

// Style: stl_label_base
lv_style_t *get_style_stl_label_base_MAIN_DEFAULT();
lv_style_t *get_style_stl_label_base_MAIN_DISABLED();
void add_style_stl_label_base(lv_obj_t *obj);
void remove_style_stl_label_base(lv_obj_t *obj);

// Style: stl_label_hint_error
lv_style_t *get_style_stl_label_hint_error_MAIN_DEFAULT();
lv_style_t *get_style_stl_label_hint_error_MAIN_DISABLED();
void add_style_stl_label_hint_error(lv_obj_t *obj);
void remove_style_stl_label_hint_error(lv_obj_t *obj);

// Style: stl_slider_base
lv_style_t *get_style_stl_slider_base_MAIN_DEFAULT();
void add_style_stl_slider_base(lv_obj_t *obj);
void remove_style_stl_slider_base(lv_obj_t *obj);

// Style: stl_panel_base
lv_style_t *get_style_stl_panel_base_MAIN_DEFAULT();
void add_style_stl_panel_base(lv_obj_t *obj);
void remove_style_stl_panel_base(lv_obj_t *obj);

// Style: stl_button_base
lv_style_t *get_style_stl_button_base_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_base_MAIN_DISABLED();
void add_style_stl_button_base(lv_obj_t *obj);
void remove_style_stl_button_base(lv_obj_t *obj);

// Style: stl_button_lifted
lv_style_t *get_style_stl_button_lifted_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_lifted_MAIN_DISABLED();
void add_style_stl_button_lifted(lv_obj_t *obj);
void remove_style_stl_button_lifted(lv_obj_t *obj);

// Style: stl_button_nav
lv_style_t *get_style_stl_button_nav_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_nav_MAIN_DISABLED();
void add_style_stl_button_nav(lv_obj_t *obj);
void remove_style_stl_button_nav(lv_obj_t *obj);

// Style: stl_button_sub
lv_style_t *get_style_stl_button_sub_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_sub_MAIN_DISABLED();
void add_style_stl_button_sub(lv_obj_t *obj);
void remove_style_stl_button_sub(lv_obj_t *obj);

// Style: stl_button_sub_receive
lv_style_t *get_style_stl_button_sub_receive_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_sub_receive_MAIN_DISABLED();
void add_style_stl_button_sub_receive(lv_obj_t *obj);
void remove_style_stl_button_sub_receive(lv_obj_t *obj);

// Style: stl_button_sub_send
lv_style_t *get_style_stl_button_sub_send_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_sub_send_MAIN_DISABLED();
void add_style_stl_button_sub_send(lv_obj_t *obj);
void remove_style_stl_button_sub_send(lv_obj_t *obj);

// Style: stl_button_sub_settings
lv_style_t *get_style_stl_button_sub_settings_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_sub_settings_MAIN_DISABLED();
void add_style_stl_button_sub_settings(lv_obj_t *obj);
void remove_style_stl_button_sub_settings(lv_obj_t *obj);

// Style: stl_button_flashcard
lv_style_t *get_style_stl_button_flashcard_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_flashcard_MAIN_DISABLED();
void add_style_stl_button_flashcard(lv_obj_t *obj);
void remove_style_stl_button_flashcard(lv_obj_t *obj);

// Style: stl_button_flashcard_correct
lv_style_t *get_style_stl_button_flashcard_correct_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_flashcard_correct_MAIN_DISABLED();
void add_style_stl_button_flashcard_correct(lv_obj_t *obj);
void remove_style_stl_button_flashcard_correct(lv_obj_t *obj);

// Style: stl_button_flashcard_wrong
lv_style_t *get_style_stl_button_flashcard_wrong_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_flashcard_wrong_MAIN_DISABLED();
void add_style_stl_button_flashcard_wrong(lv_obj_t *obj);
void remove_style_stl_button_flashcard_wrong(lv_obj_t *obj);

// Style: stl_button_flashcard_revealed
lv_style_t *get_style_stl_button_flashcard_revealed_MAIN_DEFAULT();
lv_style_t *get_style_stl_button_flashcard_revealed_MAIN_DISABLED();
void add_style_stl_button_flashcard_revealed(lv_obj_t *obj);
void remove_style_stl_button_flashcard_revealed(lv_obj_t *obj);

#ifdef __cplusplus
}
#endif

#endif /*EEZ_LVGL_UI_STYLES_H*/