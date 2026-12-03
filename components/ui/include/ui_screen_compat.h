#pragma once

// Compatibility between application-managed screen initialization and EEZ
// Studio's generated screen lifecycle.  Keep this outside the generated UI
// directory contents: EEZ overwrites ui.c, ui.h, screens.c, and screens.h.

#include "../screens.h"

#include <stdbool.h>
#include <stdint.h>

// A generated screen may already exist even though ui_app.c has not attached
// its runtime callbacks yet.  Track that second state independently.
static uint32_t s_ui_app_initialized_screens;

static inline lv_obj_tree_walk_res_t
ui_app_fix_disabled_button_cb(lv_obj_t *obj, void *user_data)
{
    LV_UNUSED(user_data);
#if LV_USE_BUTTON
    if (lv_obj_has_class(obj, &lv_button_class)) {
        bool was_disabled = lv_obj_has_state(obj, LV_STATE_DISABLED);
        if (!was_disabled) lv_obj_add_state(obj, LV_STATE_DISABLED);
        lv_color_t bg = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
        if (!was_disabled) lv_obj_remove_state(obj, LV_STATE_DISABLED);
        lv_obj_set_style_recolor_opa(
            obj, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_color_filter_opa(
            obj, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_bg_color(
            obj, bg, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_bg_opa(
            obj, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
        lv_obj_set_style_opa(
            obj, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
    }
#endif
    return LV_OBJ_TREE_WALK_NEXT;
}

static inline void ui_app_fix_disabled_buttons(lv_obj_t *root)
{
    if (root != NULL) {
        lv_obj_tree_walk(root, ui_app_fix_disabled_button_cb, NULL);
    }
}

static inline lv_obj_t *ui_app_screen_object(enum ScreensEnum screen_id)
{
    switch (screen_id) {
    case SCREEN_ID_SCR_MENU_MAIN: return objects.scr_menu_main;
    case SCREEN_ID_SCR_MENU_SUB: return objects.scr_menu_sub;
    case SCREEN_ID_SCR_SETTINGS: return objects.scr_settings;
    case SCREEN_ID_SCR_SETTINGS_SPEED: return objects.scr_settings_speed;
    case SCREEN_ID_SCR_SETTINGS_SIDETONE: return objects.scr_settings_sidetone;
    case SCREEN_ID_SCR_SETTINGS_TIME: return objects.scr_settings_time;
    case SCREEN_ID_SCR_SETTINGS_KEYER: return objects.scr_settings_keyer;
    case SCREEN_ID_SCR_SETTINGS_DEVICE: return objects.scr_settings_device;
    case SCREEN_ID_SCR_SETTINGS_APPEARANCE: return objects.scr_settings_appearance;
    case SCREEN_ID_SCR_SETTINGS_PROSIGNS: return objects.scr_settings_prosigns;
    case SCREEN_ID_SCR_RECEIVE: return objects.scr_receive;
    case SCREEN_ID_SCR_SEND_PRACTICE: return objects.scr_send_practice;
    case SCREEN_ID_SCR_GAME_SETUP: return objects.scr_game_setup;
    case SCREEN_ID_SCR_WORDS_GAME_SETUP: return objects.scr_words_game_setup;
    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP: return objects.scr_callsign_game_setup;
    case SCREEN_ID_SCR_GAME: return objects.scr_game;
    case SCREEN_ID_SCR_FIST_CHECK: return objects.scr_fist_check;
    case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS: return objects.scr_settings_wifi_networks;
    case SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY: return objects.scr_settings_wifi_security;
    case SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS: return objects.scr_settings_wifi_details;
    case SCREEN_ID_SCR_FILE_MANAGER: return objects.scr_file_manager;
    case SCREEN_ID_SCR_RECEIVE_BOOK: return objects.scr_receive_book;
    case SCREEN_ID_SCR_DIAGNOSTICS: return objects.scr_diagnostics;
    case SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE: return objects.scr_c6_firmware_upgrade;
    case SCREEN_ID_SCR_TTS_TEST: return objects.scr_tts_test;
    case SCREEN_ID_SCR_KOCH_GAME_SETUP: return objects.scr_koch_game_setup;
    case SCREEN_ID_SCR_FLASHCARD_GAME_SETUP: return objects.scr_flashcard_game_setup;
    case SCREEN_ID_SCR_FLASHCARD_GAME: return objects.scr_flashcard_game;
    case SCREEN_ID_SCR_SETTINGS_PERSONALIZATION: return objects.scr_settings_personalization;
    case SCREEN_ID_SCR_QSO_GAME_SETUP: return objects.scr_qso_game_setup;
    case SCREEN_ID_SCR_QSO_GAME: return objects.scr_qso_game;
    default: return NULL;
    }
}

static inline bool isScreenCreated(enum ScreensEnum screen_id)
{
    if (screen_id < _SCREEN_ID_FIRST || screen_id > _SCREEN_ID_LAST) {
        return false;
    }

    const uint32_t screen_bit = UINT32_C(1) << (screen_id - _SCREEN_ID_FIRST);
    return ui_app_screen_object(screen_id) != NULL &&
           (s_ui_app_initialized_screens & screen_bit) != 0U;
}

static inline bool createScreen(enum ScreensEnum screen_id)
{
    if (screen_id < _SCREEN_ID_FIRST || screen_id > _SCREEN_ID_LAST ||
        isScreenCreated(screen_id)) {
        return false;
    }

    if (ui_app_screen_object(screen_id) == NULL) {
        switch (screen_id) {
        case SCREEN_ID_SCR_MENU_MAIN: create_screen_scr_menu_main(); break;
        case SCREEN_ID_SCR_MENU_SUB: create_screen_scr_menu_sub(); break;
        case SCREEN_ID_SCR_SETTINGS: create_screen_scr_settings(); break;
        case SCREEN_ID_SCR_SETTINGS_SPEED: create_screen_scr_settings_speed(); break;
        case SCREEN_ID_SCR_SETTINGS_SIDETONE: create_screen_scr_settings_sidetone(); break;
        case SCREEN_ID_SCR_SETTINGS_TIME: create_screen_scr_settings_time(); break;
        case SCREEN_ID_SCR_SETTINGS_KEYER: create_screen_scr_settings_keyer(); break;
        case SCREEN_ID_SCR_SETTINGS_DEVICE: create_screen_scr_settings_device(); break;
        case SCREEN_ID_SCR_SETTINGS_APPEARANCE: create_screen_scr_settings_appearance(); break;
        case SCREEN_ID_SCR_SETTINGS_PROSIGNS: create_screen_scr_settings_prosigns(); break;
        case SCREEN_ID_SCR_RECEIVE: create_screen_scr_receive(); break;
        case SCREEN_ID_SCR_SEND_PRACTICE: create_screen_scr_send_practice(); break;
        case SCREEN_ID_SCR_GAME_SETUP: create_screen_scr_game_setup(); break;
        case SCREEN_ID_SCR_WORDS_GAME_SETUP: create_screen_scr_words_game_setup(); break;
        case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP: create_screen_scr_callsign_game_setup(); break;
        case SCREEN_ID_SCR_GAME: create_screen_scr_game(); break;
        case SCREEN_ID_SCR_FIST_CHECK: create_screen_scr_fist_check(); break;
        case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS: create_screen_scr_settings_wifi_networks(); break;
        case SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY: create_screen_scr_settings_wifi_security(); break;
        case SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS: create_screen_scr_settings_wifi_details(); break;
        case SCREEN_ID_SCR_FILE_MANAGER: create_screen_scr_file_manager(); break;
        case SCREEN_ID_SCR_RECEIVE_BOOK: create_screen_scr_receive_book(); break;
        case SCREEN_ID_SCR_DIAGNOSTICS: create_screen_scr_diagnostics(); break;
        case SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE: create_screen_scr_c6_firmware_upgrade(); break;
        case SCREEN_ID_SCR_TTS_TEST: create_screen_scr_tts_test(); break;
        case SCREEN_ID_SCR_KOCH_GAME_SETUP: create_screen_scr_koch_game_setup(); break;
        case SCREEN_ID_SCR_FLASHCARD_GAME_SETUP: create_screen_scr_flashcard_game_setup(); break;
        case SCREEN_ID_SCR_FLASHCARD_GAME: create_screen_scr_flashcard_game(); break;
        case SCREEN_ID_SCR_SETTINGS_PERSONALIZATION: create_screen_scr_settings_personalization(); break;
        case SCREEN_ID_SCR_QSO_GAME_SETUP: create_screen_scr_qso_game_setup(); break;
        case SCREEN_ID_SCR_QSO_GAME: create_screen_scr_qso_game(); break;
        default: return false;
        }
    }

    if (ui_app_screen_object(screen_id) == NULL) {
        return false;
    }

    s_ui_app_initialized_screens |=
        UINT32_C(1) << (screen_id - _SCREEN_ID_FIRST);
    return true;
}

static inline lv_obj_tree_walk_res_t
ui_app_forget_generated_object_cb(lv_obj_t *obj, void *user_data)
{
    if (obj == (lv_obj_t *)user_data) {
        return LV_OBJ_TREE_WALK_NEXT; // generated delete needs objects.scr_*
    }
    lv_obj_t **object_ptrs = (lv_obj_t **)&objects;
    const size_t object_count = sizeof(objects) / sizeof(lv_obj_t *);
    for (size_t i = 0; i < object_count; i++) {
        if (object_ptrs[i] == obj) {
            object_ptrs[i] = NULL;
        }
    }
    return LV_OBJ_TREE_WALK_NEXT;
}

// The generated delete_screen_*() nulls the screen's own widget pointers but
// not the pointers of its user-widget children (objects.wgt_*__*), so clear
// every objects.* entry that matches a live object on the screen before it is
// deleted. Walk the live tree rather than dereferencing objects.* entries:
// hand-written code (e.g. lv_obj_clean() of a generated panel) can leave a
// generated pointer stale. objects_t holds only lv_obj_t pointers.
static inline void ui_app_forget_generated_objects(lv_obj_t *screen)
{
    lv_obj_tree_walk(screen, ui_app_forget_generated_object_cb, screen);
}

// Mirror of createScreen() (ADR 0004). Deletes the generated LVGL tree, nulls
// every generated objects.* pointer into it and clears the initialized bit so
// isScreenCreated() guards in timer callbacks stay correct. It refuses the
// active screen. Callers must already have released the hand-written state
// that points into the screen, and must not call it from inside one of the
// screen's own event callbacks; ui_app.c runs it only from lv_async_call.
static inline bool destroyScreen(enum ScreensEnum screen_id)
{
    if (screen_id < _SCREEN_ID_FIRST || screen_id > _SCREEN_ID_LAST) {
        return false;
    }

    lv_obj_t *screen = ui_app_screen_object(screen_id);
    if (screen == NULL || screen == lv_screen_active()) {
        return false;
    }

    ui_app_forget_generated_objects(screen);
    delete_screen_by_id(screen_id);
    s_ui_app_initialized_screens &=
        ~(UINT32_C(1) << (screen_id - _SCREEN_ID_FIRST));
    return true;
}
