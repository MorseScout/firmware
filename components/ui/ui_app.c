#include "ui_app.h"
#include "ui_startup_animation.h"
#include "ui_events.h"
#include "ui_internal.h"
#include "ui_keyboard.h"
#include "ui_palette.h"
#include "ui_color_theme.h"
#include "receive_words_lists.h"
#include "storage_entry_policy.h"
#include "runtime_ui_contracts.h"
#include "copy_call_weights.h"
#include "station_profile.h"
#include "qso_game_settings.h"
#include "ui.h"
#include "screens.h"
#include "images.h"
#include "styles.h"
#include "fonts.h"
#include "vars.h"
#include "board_support.h"
#include "board_rtc.h"
#include "esp_attr.h"
#include "firmware_version.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "sdkconfig.h"
#if MORSESCOUT_USB_LINK
#include "usb_link.h"
#endif
#include <dirent.h>
#include <sys/stat.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* Receive Book owns the playback state; keep the UI component independent of
 * the app_logic component dependency graph. */
extern void receive_book_set_talk_enabled(bool enabled);
extern bool receive_book_talk_enabled(void);

/* EEZ native variable bound to scr_receive_book/btn_talk's checked state
 * (UI-FR-148). The generated tick_screen_scr_receive_book() applies the value
 * and a tap calls the setter; C makes no state calls on btn_talk. */
bool get_var_receive_book_talk_enabled(void)
{
    return receive_book_talk_enabled();
}

void set_var_receive_book_talk_enabled(bool value)
{
    receive_book_set_talk_enabled(value);
}

static const char *TAG = "ui_app";
const char *ui_app_firmware_version(void) { return FIRMWARE_DISPLAY_VERSION; }
static bool s_c6_identity_checked;
static bool s_c6_identity_available;
static bool s_c6_identity_matches;
static char s_c6_identity_version[32];
static ui_c6_status_t s_c6_status = {.phase = UI_C6_CHECKING};
static bool s_c6_usb_confirmation, s_c6_automatic, s_c6_prompt_shown;
static enum ScreensEnum s_c6_origin = SCREEN_ID_SCR_MENU_MAIN;

enum {
    UI_EVENTS_PER_LOOP_MAX = 8,
    UI_BATTERY_PERCENT_MIN_UPDATE_MS = 60000,
    WIFI_KEYBOARD_ANIM_MS = 500,
    WIFI_KEYBOARD_TRIGGER_Y = 424,
    WIFI_KEYBOARD_SHOW_Y = 254,
    WIFI_KEYBOARD_HIDE_Y = 600,
    WIFI_SECURITY_USERNAME_REST_Y = 254,
    WIFI_SECURITY_USERNAME_KEYBOARD_Y = 84,
    WIFI_SECURITY_PASSWORD_PERSONAL_REST_Y = 254,
    WIFI_SECURITY_PASSWORD_PEAP_REST_Y = 340,
    WIFI_SECURITY_PASSWORD_KEYBOARD_Y = 168,
    WIFI_SECURITY_CONNECTED_HOLD_MS = 1500,
    // Settings -> Personalization keyboard motion, like Wi-Fi Security. Every
    // Y target is derived from EEZ geometry captured at screen creation.
    PERSONALIZATION_KEYBOARD_ANIM_MS = 500,
    PROSIGN_RENDER_CONTEXT_COUNT = 12,
    PROSIGN_RENDER_RANGE_COUNT = 256,
};

typedef struct {
    uint16_t start;
    uint8_t length;
} prosign_render_range_t;

typedef struct {
    lv_obj_t *label;
    uint16_t range_count;
    prosign_render_range_t ranges[PROSIGN_RENDER_RANGE_COUNT];
} prosign_render_context_t;

EXT_RAM_BSS_ATTR static prosign_render_context_t
    s_prosign_render_contexts[PROSIGN_RENDER_CONTEXT_COUNT];
static uint8_t s_prosign_display_mode;

static ui_app_action_cb_t s_action_cb = NULL;
static void *s_action_ctx = NULL;
static bool s_action_handlers_attached = false;
static bool s_wifi_connected = false;
static uint8_t s_time_display = UI_TIME_DISPLAY_LOCAL;
static bool s_battery_status_valid = false;
static ui_battery_status_t s_battery_status;
static int64_t s_battery_percent_last_update_us;
static bool s_diagnostics_screen;
static bool s_diagnostics_min_captured;
static bool s_diagnostics_max_captured;
static int32_t s_diagnostics_min_raw;
static int32_t s_diagnostics_max_raw;
static ui_connectivity_snapshot_t s_diagnostics_snapshot;
static ui_settings_result_t s_diagnostics_pending_result;
static bool s_diagnostics_result_pending;
static lv_timer_t *s_diagnostics_result_timer;
static uint32_t s_diagnostics_last_cw;
static uint32_t s_diagnostics_last_ccw;
static uint32_t s_diagnostics_cw_activity_tick;
static uint32_t s_diagnostics_ccw_activity_tick;
static uint8_t s_diagnostics_last_pot;
static uint32_t s_diagnostics_pot_activity_tick;
static bool s_diagnostics_had_pot_sample;
static void clear_settings_rows(void);
static void open_diagnostics_screen(void);
static void open_tts_test_screen(void);
static void show_diagnostics_result(const ui_settings_result_t *result);
static void initialize_lazy_screen(enum ScreensEnum screen_id);
static void prosign_text_draw_event_cb(lv_event_t *event);

// Security/EAP/CA-mode enums live in ui_events.h (shared with app_logic).

typedef enum {
    WIFI_SECURITY_FIELD_NONE = 0,
    WIFI_SECURITY_FIELD_USERNAME,
    WIFI_SECURITY_FIELD_PASSWORD,
} wifi_security_field_t;

// Screen family: the Home, Receive, Send or Settings identity of a screen.
// It selects the title-bar profile and the family's EEZ style variants; the
// colors themselves live in the EEZ project (UI-FR-026, UI-FR-042, UI-FR-044).
typedef enum {
    SCREEN_FAMILY_HOME = 0,
    SCREEN_FAMILY_RECEIVE,
    SCREEN_FAMILY_SEND,
    SCREEN_FAMILY_SETTINGS,
} ui_screen_family_t;

// Title-bar role buttons (UI-FR-027). Each has its fixed EEZ style; C only
// shows and hides them, in the flex order below.
typedef enum {
    TITLE_BUTTON_BACK = 0,
    TITLE_BUTTON_NO,
    TITLE_BUTTON_YES,
    TITLE_BUTTON_WRENCH,
    TITLE_BUTTON_REPLAY,
    TITLE_BUTTON_LETTER,
    TITLE_BUTTON_PLAY_PAUSE,
    TITLE_BUTTON_COUNT,
} title_button_t;

#define TITLE_BUTTONS(button) (1U << (button))

typedef struct {
    lv_obj_t *background;
    lv_obj_t *title_bar;
    lv_obj_t *buttons[TITLE_BUTTON_COUNT];
    lv_obj_t *speed;
    lv_obj_t *speed_popup;
    lv_obj_t *icon;
    lv_obj_t *label;
    lv_obj_t *wifi;
    lv_obj_t *battery_percent;
    lv_obj_t *battery;
    lv_obj_t *time_label;
} title_bar_refs_t;

#define TITLE_BAR_REFS(prefix) ((title_bar_refs_t) { \
    .background = objects.prefix##__ctn_background, \
    .title_bar = objects.prefix##__ctn_title_bar, \
    .buttons = { \
        [TITLE_BUTTON_BACK] = objects.prefix##__btn_title_back, \
        [TITLE_BUTTON_NO] = objects.prefix##__btn_title_no, \
        [TITLE_BUTTON_YES] = objects.prefix##__btn_title_yes, \
        [TITLE_BUTTON_WRENCH] = objects.prefix##__btn_title_wrench, \
        [TITLE_BUTTON_REPLAY] = objects.prefix##__btn_title_replay, \
        [TITLE_BUTTON_LETTER] = objects.prefix##__btn_title_letter, \
        [TITLE_BUTTON_PLAY_PAUSE] = objects.prefix##__btn_title_play_pause, \
    }, \
    .speed = objects.prefix##__wgt_speed_control_titlebar, \
    .speed_popup = objects.prefix##__wgt_speed_control_titlebar__pnl_speed_controls, \
    .icon = objects.prefix##__img_title_icon, \
    .label = objects.prefix##__lbl_title, \
    .wifi = objects.prefix##__img_icon_wifi, \
    .battery_percent = objects.prefix##__lbl_battery_percent, \
    .battery = objects.prefix##__img_icon_battery, \
    .time_label = objects.prefix##__lbl_time, \
})

typedef enum {
    SUB_ACTION_NONE = 0,
    SUB_ACTION_SEND_PRACTICE,
    SUB_ACTION_SEND_COPY_ONE,
    SUB_ACTION_SEND_COPY_TWO,
    SUB_ACTION_SEND_COPY_WORD,
    SUB_ACTION_SEND_COPY_CALL,
    SUB_ACTION_SEND_COPY_ABBREVIATION,
    SUB_ACTION_SEND_COPY_Q_CODE,
    SUB_ACTION_SEND_FIST_CHECK,
    SUB_ACTION_SEND_QSO_GAME,
    SUB_ACTION_RECEIVE_KOCH,
    SUB_ACTION_RECEIVE_FLASHCARDS,
    SUB_ACTION_RECEIVE_LETTERS,
    SUB_ACTION_RECEIVE_WORDS,
    SUB_ACTION_RECEIVE_BOOK,
    SUB_ACTION_RECEIVE_TTS_TEST,
    SUB_ACTION_SETTINGS_SPEED,
    SUB_ACTION_SETTINGS_SIDETONE,
    SUB_ACTION_SETTINGS_TIME,
    SUB_ACTION_SETTINGS_PROSIGNS,
    SUB_ACTION_SETTINGS_KEYER,
    SUB_ACTION_SETTINGS_DEVICE,
    SUB_ACTION_SETTINGS_APPEARANCE,
    SUB_ACTION_SETTINGS_WIFI,
    SUB_ACTION_SETTINGS_PERSONALIZATION,
    SUB_ACTION_SETTINGS_DIAGNOSTICS,
} submenu_action_t;

typedef struct {
    const char *label;
    submenu_action_t action;
} submenu_item_t;

typedef struct {
    lv_obj_t *row;
    lv_obj_t *value;
    lv_obj_t *secondary_value;
    // Time rows only: the hour and minute value panels and their up and down
    // buttons, {panel, up, down}. The panel takes the encoder focus.
    lv_obj_t *hour_parts[3];
    lv_obj_t *minute_parts[3];
    // Read-only rows (Master Volume while the potentiometer controls it)
    // stay in the table so that their value can be shown, but never take
    // the encoder focus (UI-FR-099F).
    bool read_only;
    ui_setting_row_type_t type;
    uint8_t row_id;
} setting_row_obj_t;

typedef struct {
    lv_obj_t *content;
    lv_obj_t *container;
    lv_obj_t *page_up;
    lv_obj_t *page_down;
    lv_obj_t *track;
    lv_obj_t *knob;
    int32_t drag_pointer_offset_y;
    bool pause_receive_on_knob;
    bool knob_pause_active;
    bool hide_when_unused;
    int32_t (*get_virtual_max)(void);
    int32_t (*get_virtual_pos)(void);
    void (*set_virtual_pos)(int32_t pos);
} ui_scrollbar_binding_t;

typedef enum {
    GAME_SETUP_NONE = 0,
    GAME_SETUP_RECEIVE_WORDS,
    GAME_SETUP_COPY_CALL,
} game_setup_kind_t;

typedef enum {
    GAME_SETUP_ROW_DROPDOWN = 0,
    GAME_SETUP_ROW_CHECKBOX,
    GAME_SETUP_ROW_NUMERIC,
    GAME_SETUP_ROW_SWITCH,
    GAME_SETUP_ROW_SLIDER,
    GAME_SETUP_ROW_BUTTON,
} game_setup_row_type_t;

static const submenu_item_t RECEIVE_ITEMS[] = {
    { "Koch Method", SUB_ACTION_RECEIVE_KOCH },
    { "Flashcards", SUB_ACTION_RECEIVE_FLASHCARDS },
    { "Letters", SUB_ACTION_RECEIVE_LETTERS },
    { "Words",   SUB_ACTION_RECEIVE_WORDS },
    { "Book",    SUB_ACTION_RECEIVE_BOOK },
    { "TTS Test", SUB_ACTION_RECEIVE_TTS_TEST },
};

static const submenu_item_t SEND_ITEMS[] = {
    { "Practice",  SUB_ACTION_SEND_PRACTICE },
    { "Copy One",  SUB_ACTION_SEND_COPY_ONE },
    { "Copy Two",  SUB_ACTION_SEND_COPY_TWO },
    { "Copy Word", SUB_ACTION_SEND_COPY_WORD },
    { "Copy Abbreviation", SUB_ACTION_SEND_COPY_ABBREVIATION },
    { "Copy Q-Code",       SUB_ACTION_SEND_COPY_Q_CODE },
    { "Copy Call",         SUB_ACTION_SEND_COPY_CALL },
    { "Timing Check",        SUB_ACTION_SEND_FIST_CHECK },
    { "QSO Practice",            SUB_ACTION_SEND_QSO_GAME },
};

static const submenu_item_t SETTINGS_ITEMS[] = {
    { "Keyer",    SUB_ACTION_SETTINGS_KEYER },
    { "Speed",    SUB_ACTION_SETTINGS_SPEED },
    { "Sidetone", SUB_ACTION_SETTINGS_SIDETONE },
    { "Device",   SUB_ACTION_SETTINGS_DEVICE },
    { "Appearance", SUB_ACTION_SETTINGS_APPEARANCE },
    { "Time",     SUB_ACTION_SETTINGS_TIME },
    { "Prosigns", SUB_ACTION_SETTINGS_PROSIGNS },
    { "Wi-Fi",    SUB_ACTION_SETTINGS_WIFI },
    { "Personalization", SUB_ACTION_SETTINGS_PERSONALIZATION },
#if CONFIG_APP_DIAGNOSTICS
    { "Diagnostics", SUB_ACTION_SETTINGS_DIAGNOSTICS },
#endif
};

// Runtime navigation model of a submenu (UI-FR-042). It names the screen
// family; the family's look comes from its EEZ style variants (UI-FR-044).
typedef struct {
    ui_screen_family_t family;
    const char *title;
    const char *activity;
    const submenu_item_t *items;
    size_t item_count;
} submenu_model_t;

static const submenu_model_t SUBMENU_RECEIVE = {
    .family = SCREEN_FAMILY_RECEIVE,
    .title = "RECEIVE",
    .activity = "Select Receiving Exercise",
    .items = RECEIVE_ITEMS,
    .item_count = sizeof(RECEIVE_ITEMS) / sizeof(RECEIVE_ITEMS[0]),
};

static const submenu_model_t SUBMENU_SEND = {
    .family = SCREEN_FAMILY_SEND,
    .title = "SEND",
    .activity = "Select Sending Exercise",
    .items = SEND_ITEMS,
    .item_count = sizeof(SEND_ITEMS) / sizeof(SEND_ITEMS[0]),
};

static const submenu_model_t SUBMENU_SETTINGS = {
    .family = SCREEN_FAMILY_SETTINGS,
    .title = "SETTINGS",
    .activity = "Change Settings",
    .items = SETTINGS_ITEMS,
    .item_count = sizeof(SETTINGS_ITEMS) / sizeof(SETTINGS_ITEMS[0]),
};

enum {
    RECEIVE_PAGE_VISIBLE_LINES = 11,
    RECEIVE_PAGE_LINE_CHARS = 53,
    RECEIVE_PAGE_HISTORY_COUNT = 16,
    RECEIVE_PAGE_TEXT_LEN = 768,
    SEND_PRACTICE_TEXT_LIMIT = RECEIVE_PAGE_HISTORY_COUNT * RECEIVE_PAGE_TEXT_LEN,
    RECEIVE_WORDS_LIST_OPTIONS_MAX = 4096,
};

typedef struct {
    char text[RECEIVE_PAGE_TEXT_LEN];
    size_t len;
    uint8_t lines;
    uint8_t line_chars;
} receive_page_t;

static ui_screen_family_t s_current_submenu_family = SCREEN_FAMILY_HOME;
// True while the Send Practice title bar wears the Settings look for the
// Computer Link panel; its status icons are then drawn dark (UI-FR-057A).
static bool s_send_practice_title_editing = false;
static submenu_action_t s_submenu_actions[12];
static setting_row_obj_t s_setting_rows[UI_SETTINGS_MAX_ROWS];
static uint8_t s_setting_row_count = 0;
static bool s_setting_rows_runtime_created = false;
static bool s_settings_time_minutes_selected = false;
static void update_time_label(void);
#if MORSESCOUT_POWER_TEST
static bool s_power_test_active;
static void power_test_capture_book(const ui_receive_book_state_t *state);
#endif // MORSESCOUT_POWER_TEST
static lv_timer_t *s_settings_result_timer = NULL;
// Settings screen that showed the result; teardown stops only its own timer.
static enum ScreensEnum s_settings_result_owner = SCREEN_ID_SCR_SETTINGS;
static lv_obj_t *s_game_setup_rows[11];
static lv_obj_t *s_game_setup_controls[11];
static game_setup_row_type_t s_game_setup_row_types[11];
static uint8_t s_game_setup_row_count = 0;
static bool s_game_setup_rows_are_static = false;
static lv_obj_t *s_receive_words_list_dropdown = NULL;
static lv_obj_t *s_receive_words_key_dropdown = NULL;
static lv_obj_t *s_receive_words_skill_dropdown = NULL;
static lv_obj_t *s_receive_words_duration_label = NULL;
static lv_obj_t *s_receive_words_recognition_label = NULL;
static lv_obj_t *s_receive_words_explain_abbreviations_switch = NULL;
static uint16_t s_receive_words_list_index = 0;
static char s_receive_words_list_filename[RECEIVE_WORDS_LIST_FILENAME_MAX];
static char s_receive_words_list_options[RECEIVE_WORDS_LIST_OPTIONS_MAX];
static uint16_t s_receive_words_key_index = 0;
static uint16_t s_receive_words_skill_index = 0;
static uint8_t s_receive_words_duration_min = 5;
static uint8_t s_receive_words_recognition_s = 2;
static bool s_receive_words_explain_abbreviations = false;
static bool s_receive_words_setup_loaded = false;
static bool s_receive_words_paused = false;
static bool s_receive_words_running = false;
static bool s_receive_words_say_before = false;
static bool s_receive_words_say_after = true;
// Whether the button has the stage variant instead of stl_button_talk.
static bool s_receive_words_say_before_stage_styled = false;
static bool s_receive_words_say_after_stage_styled = false;
static lv_timer_t *s_receive_words_back_timer = NULL;
static lv_timer_t *s_receive_words_countdown_timer = NULL;
static int64_t s_receive_words_deadline_us = 0;
static int64_t s_receive_words_pause_started_us = 0;
static uint32_t s_receive_words_displayed_seconds = UINT32_MAX;
static bool s_receive_letters_ui_active = false;
static bool s_receive_letters_paused = false;
static lv_timer_t *s_receive_letters_elapsed_timer = NULL;
static int64_t s_receive_letters_started_us = 0;
static int64_t s_receive_letters_pause_started_us = 0;
static int64_t s_receive_letters_paused_total_us = 0;
static uint32_t s_receive_letters_displayed_seconds = UINT32_MAX;
static lv_obj_t *s_copy_call_us_checkbox = NULL;
static lv_obj_t *s_copy_call_canada_checkbox = NULL;
static lv_obj_t *s_copy_call_international_checkbox = NULL;
static lv_obj_t *s_copy_call_show_info_checkbox = NULL;
static void update_scrollbar(ui_scrollbar_binding_t *bar);
static void encoder_set_focus(lv_obj_t *obj);
static void set_hidden(lv_obj_t *obj, bool hidden);
static ui_scrollbar_binding_t s_scroll_callsign_game_setup;
static uint8_t s_game_setup_encoder_index = 0;
typedef struct {
    bool include_us;
    bool include_canada;
    bool include_international;
    bool show_country;
    bool advanced_options;
    uint8_t us_weight;
    uint8_t canada_weight;
    uint8_t international_weight;
    uint8_t remembered_weight[COPY_CALL_ORIGIN_COUNT];
    int8_t locked_origin;
} copy_call_setup_draft_t;

static copy_call_setup_draft_t s_copy_call_draft = {
    .include_us = true, .include_canada = true, .include_international = true,
    .show_country = true, .advanced_options = false,
    .us_weight = 80U, .canada_weight = 15U, .international_weight = 5U,
    .remembered_weight = {80U, 15U, 5U},
    .locked_origin = -1,
};

static lv_obj_t *copy_call_checkbox(uint8_t origin)
{
    if (origin == 0U) return s_copy_call_us_checkbox;
    if (origin == 1U) return s_copy_call_canada_checkbox;
    return s_copy_call_international_checkbox;
}

static lv_obj_t *copy_call_checkbox_panel(uint8_t origin)
{
    if (origin == 0U) return objects.pnl_checkbox_callsigns_us;
    if (origin == 1U) return objects.pnl_checkbox_callsigns_canada;
    return objects.pnl_checkbox_callsigns_international;
}

static lv_obj_t *copy_call_slider(uint8_t origin)
{
    if (origin == 0U) return objects.sld_callsign_percentage_us;
    if (origin == 1U) return objects.sld_callsign_percentage_canada;
    return objects.sld_callsign_percentage_international;
}

static lv_obj_t *copy_call_label(uint8_t origin)
{
    if (origin == 0U) return objects.lbl_callsign_percentage_us;
    if (origin == 1U) return objects.lbl_callsign_percentage_canada;
    return objects.lbl_callsign_percentage_international;
}

static lv_obj_t *copy_call_lock_button(uint8_t origin)
{
    if (origin == 0U) return objects.btn_lock_callsign_percentage_us;
    if (origin == 1U) return objects.btn_lock_callsign_percentage_canada;
    return objects.btn_lock_callsign_percentage_international;
}

static void copy_call_apply_focus(lv_obj_t *obj)
{
    if (obj != NULL) {
        lv_color_t yellow = lv_color_hex(
            theme_colors[active_theme_index][COLOR_ID_YELLOW_BORDER]);
        lv_obj_set_style_border_color(obj, yellow,
                                      LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_border_width(obj, 2,
                                      LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_outline_color(obj, yellow,
                                       LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(obj, 2,
                                       LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_outline_pad(obj, -4,
                                     LV_PART_MAIN | LV_STATE_FOCUSED);
        lv_obj_set_style_outline_opa(obj, LV_OPA_COVER,
                                     LV_PART_MAIN | LV_STATE_FOCUSED);
    }
    encoder_set_focus(obj);
}

static copy_call_weights_t copy_call_weight_model(void)
{
    return (copy_call_weights_t){
        .enabled = {s_copy_call_draft.include_us,
                    s_copy_call_draft.include_canada,
                    s_copy_call_draft.include_international},
        .weight = {s_copy_call_draft.us_weight,
                   s_copy_call_draft.canada_weight,
                   s_copy_call_draft.international_weight},
        .remembered = {s_copy_call_draft.remembered_weight[0],
                       s_copy_call_draft.remembered_weight[1],
                       s_copy_call_draft.remembered_weight[2]},
        .locked_origin = s_copy_call_draft.locked_origin,
    };
}

static void copy_call_store_weight_model(const copy_call_weights_t *model)
{
    s_copy_call_draft.us_weight = model->weight[0];
    s_copy_call_draft.canada_weight = model->weight[1];
    s_copy_call_draft.international_weight = model->weight[2];
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        s_copy_call_draft.remembered_weight[i] = model->remembered[i];
    }
    s_copy_call_draft.locked_origin = model->locked_origin;
}

static void copy_call_render_weights(void)
{
    copy_call_weights_t model = copy_call_weight_model();
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        lv_obj_t *slider = copy_call_slider(i);
        lv_obj_t *label = copy_call_label(i);
        lv_obj_t *lock = copy_call_lock_button(i);
        if (slider == NULL || label == NULL || lock == NULL) continue;
        lv_slider_set_range(slider, copy_call_weights_min(&model, i),
                           copy_call_weights_max(&model, i));
        lv_slider_set_value(slider, model.weight[i], LV_ANIM_OFF);
        lv_label_set_text_fmt(label, "%u%%", (unsigned)model.weight[i]);
        if (copy_call_weights_lock_available(&model, i) &&
            model.locked_origin != (int8_t)i)
            lv_obj_remove_state(slider, LV_STATE_DISABLED);
        else
            lv_obj_add_state(slider, LV_STATE_DISABLED);
        if (model.locked_origin == (int8_t)i) lv_obj_add_state(lock, LV_STATE_CHECKED);
        else lv_obj_remove_state(lock, LV_STATE_CHECKED);
        if (copy_call_weights_lock_available(&model, i))
            lv_obj_remove_state(lock, LV_STATE_DISABLED);
        else
            lv_obj_add_state(lock, LV_STATE_DISABLED);
    }
}

static void copy_call_build_focus_order(lv_obj_t *preferred)
{
    uint8_t count = 0U;
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        s_game_setup_rows[count] = s_copy_call_draft.advanced_options
                                       ? copy_call_checkbox(i)
                                       : copy_call_checkbox_panel(i);
        s_game_setup_controls[count] = copy_call_checkbox(i);
        s_game_setup_row_types[count++] = GAME_SETUP_ROW_CHECKBOX;
        if (s_copy_call_draft.advanced_options) {
            if (!lv_obj_has_state(copy_call_slider(i), LV_STATE_DISABLED)) {
                s_game_setup_rows[count] = copy_call_slider(i);
                s_game_setup_controls[count] = copy_call_slider(i);
                s_game_setup_row_types[count++] = GAME_SETUP_ROW_SLIDER;
            }
            if (!lv_obj_has_state(copy_call_lock_button(i), LV_STATE_DISABLED)) {
                s_game_setup_rows[count] = copy_call_lock_button(i);
                s_game_setup_controls[count] = copy_call_lock_button(i);
                s_game_setup_row_types[count++] = GAME_SETUP_ROW_BUTTON;
            }
        }
    }
    s_game_setup_rows[count] = s_copy_call_draft.advanced_options
                                   ? s_copy_call_show_info_checkbox
                                   : objects.pnl_checkbox_show_country;
    s_game_setup_controls[count] = s_copy_call_show_info_checkbox;
    s_game_setup_row_types[count++] = GAME_SETUP_ROW_CHECKBOX;
    s_game_setup_rows[count] = s_copy_call_draft.advanced_options
                                   ? objects.swt_advanced_options_callsign_game_setup
                                   : objects.pnl_switch_advanced_options_callsign_game_setup;
    s_game_setup_controls[count] = objects.swt_advanced_options_callsign_game_setup;
    s_game_setup_row_types[count++] = GAME_SETUP_ROW_SWITCH;
    s_game_setup_row_count = count;
    s_game_setup_encoder_index = 0U;
    for (uint8_t i = 0U; i < count; ++i) {
        if (s_game_setup_rows[i] == preferred ||
            s_game_setup_controls[i] == preferred) {
            s_game_setup_encoder_index = i;
            break;
        }
    }
    copy_call_apply_focus(s_game_setup_rows[s_game_setup_encoder_index]);
}

static void copy_call_set_advanced_visible(bool visible)
{
    set_hidden(objects.ctn_advanced_options_us, !visible);
    set_hidden(objects.ctn_advanced_options_canada, !visible);
    set_hidden(objects.ctn_advanced_options_international, !visible);
    copy_call_build_focus_order(visible ? NULL :
        objects.swt_advanced_options_callsign_game_setup);
    update_scrollbar(&s_scroll_callsign_game_setup);
}
static game_setup_kind_t s_game_setup_kind = GAME_SETUP_NONE;
static ui_scrollbar_binding_t s_scroll_settings;
static ui_scrollbar_binding_t s_scroll_settings_speed;
static ui_scrollbar_binding_t s_scroll_settings_sidetone;
static ui_scrollbar_binding_t s_scroll_settings_time;
static ui_scrollbar_binding_t s_scroll_settings_keyer;
static ui_scrollbar_binding_t s_scroll_settings_device;
static ui_scrollbar_binding_t s_scroll_settings_appearance;
static ui_scrollbar_binding_t s_scroll_settings_prosigns;
static bool s_settings_prosigns_overline_preview;
static ui_scrollbar_binding_t s_scroll_send_practice;
static ui_scrollbar_binding_t s_scroll_receive;
static ui_scrollbar_binding_t s_scroll_game_setup;
static ui_scrollbar_binding_t s_scroll_words_game_setup;
static ui_scrollbar_binding_t s_scroll_qso_game_setup;
static ui_scrollbar_binding_t s_scroll_qso_game;
static ui_scrollbar_binding_t s_scroll_wifi_networks;
static ui_scrollbar_binding_t s_scroll_wifi_details;
static ui_scrollbar_binding_t s_scroll_file_manager;
static ui_scrollbar_binding_t s_scroll_receive_book;
static ui_scrollbar_binding_t s_scroll_tts_test;
/* 4.3 KB UI copy of the Wi-Fi model; UI-task CPU access only, so PSRAM. */
EXT_RAM_BSS_ATTR static ui_wifi_model_t s_wifi_model;
static ui_wifi_conn_state_t s_wifi_conn_state = UI_WIFI_CONN_IDLE;
static uint8_t s_wifi_page_index = 0;
static char s_wifi_selected_ssid[UI_WIFI_SSID_LEN];
static lv_timer_t *s_wifi_conn_anim_timer = NULL;
static uint8_t s_wifi_conn_anim_frame = 0;
static lv_timer_t *s_wifi_security_success_timer = NULL;
// True while a connect the USER initiated is in flight. Background
// reconnect attempts must not raise overlays or navigate (they only update
// rows and title-bar icons).
static bool s_wifi_ui_attempt_active = false;
// Security-screen presentation state for a manual connection attempt. Keep it
// separate from s_wifi_ui_attempt_active because saved-network attempts start
// from the networks screen and must not affect these controls.
static bool s_wifi_security_connecting = false;
// Row whose in-row "FORGET NETWORK" button is revealed (-1 = none); any
// model re-render cancels the reveal.
static int8_t s_wifi_forget_row = -1;
// Whether the network open on the security screen has a stored profile
// (empty password submit then means "use the saved credential").
static bool s_wifi_selected_saved = false;
static ui_wifi_security_t s_wifi_security_type = UI_WIFI_SEC_WPA_PERSONAL;
static wifi_security_field_t s_wifi_active_field = WIFI_SECURITY_FIELD_NONE;
// CA certificate pick/validate/import lifecycle (UI-FR-183); path holds the
// imported /spiflash reference once VALID.
static ui_wifi_ca_state_t s_wifi_ca_state = UI_WIFI_CA_STATE_NONE;
static char s_wifi_ca_path[UI_WIFI_CA_PATH_LEN];
static char s_wifi_ca_name[64];

// EAP-TLS client identity (pnl_user_certificate). Tracked separately from the
// server CA above: they are two different certificates, normally issued by two
// different CAs (S5-FR-024), and the screen shows both at once.
static ui_wifi_ca_state_t s_wifi_pfx_state = UI_WIFI_CA_STATE_NONE;
static char s_wifi_pfx_path[UI_WIFI_CA_PATH_LEN];
static char s_wifi_pfx_name[64];
static char s_wifi_pfx_error[UI_WIFI_STATUS_LEN];
// True between "user picked a .pfx" and "the import has been dispatched": the
// password row is on screen and its content is the container password, NOT a
// network credential. It is cleared as soon as the import is queued — the PFX
// password never persists anywhere (S5-FR-019).
static bool s_wifi_pfx_await_password;

static char s_wifi_ca_error[UI_WIFI_STATUS_LEN];
// A long press also delivers CLICKED on release; swallow that one.
static bool s_wifi_row_suppress_click = false;
static lv_obj_t *s_resume_cover = NULL;
static receive_page_t *s_receive_pages = NULL;
static uint8_t s_receive_page_count = 0;
static uint8_t s_receive_visible_page = 0;
static uint8_t s_receive_rendered_page = 0;
static size_t s_receive_rendered_len = 0;
static char *s_send_practice_text = NULL;
static char *s_send_practice_display_text = NULL;
EXT_RAM_BSS_ATTR static ui_receive_book_state_t s_receive_book_state;
EXT_RAM_BSS_ATTR static char
    s_receive_book_sent_text[UI_RECEIVE_BOOK_TEXT_LEN];
EXT_RAM_BSS_ATTR static char
    s_receive_book_unsent_text[UI_RECEIVE_BOOK_TEXT_LEN];
static lv_obj_t *s_receive_book_spans;
static lv_span_t *s_receive_book_sent_span;
static lv_span_t *s_receive_book_unsent_span;
static uint32_t s_receive_book_generation;
static bool s_receive_book_page_editor;
static bool s_receive_book_page_changed;
static bool s_receive_book_cursor_visible;
static bool s_receive_book_drag_was_playing;
static char s_receive_book_page_input[12];
static lv_timer_t *s_receive_book_cursor_timer;
static size_t s_send_practice_text_len = 0;
static ui_adv_preset_model_t s_adv_preset_model;
static ui_game_status_t s_last_game_status;
static ui_flashcard_status_t s_last_flashcard_status;
static bool s_last_game_status_valid;
static bool s_last_flashcard_status_valid;
static bool s_adv_preset_model_valid = false;
static int8_t s_adv_preset_selected = -1;
static bool s_qsb_ui_initializing = false;
static bool s_qsb_last_publish_valid = false;
static bool s_qsb_last_published_enabled = false;
static int8_t s_qsb_last_published_intensity = -1;
static uint32_t s_qsb_last_publish_tick = 0;
static bool s_qrn_ui_initializing = false;
static bool s_qrn_last_publish_valid = false;
static bool s_qrn_last_published_enabled = false;
static int8_t s_qrn_last_published_intensity = -1;
static uint32_t s_qrn_last_publish_tick = 0;
static bool s_qrm_ui_initializing = false;
static bool s_advanced_controls_enabled = false;
static bool s_qrm_last_publish_valid = false;
static bool s_qrm_last_published_enabled = false;
static int8_t s_qrm_last_published_intensity = -1;
static uint32_t s_qrm_last_publish_tick = 0;
static bool s_send_effects_muted = false;
static bool s_mute_restore_qsb = false;
static bool s_mute_restore_qrn = false;
static bool s_mute_restore_qrm = false;
static bool s_receive_review_mode = false;
static bool s_receive_recolor_active = false;
static lv_timer_t *s_game_score_timer = NULL;
static lv_timer_t *s_game_result_timer = NULL;
static uint16_t s_game_pending_score = 0;
static bool s_game_last_result_correct = false;
static lv_timer_t *s_flashcard_score_timer = NULL;
static lv_timer_t *s_flashcard_result_timer = NULL;
static uint16_t s_flashcard_pending_score = 0;
static bool s_game_is_koch = false;
static uint8_t s_last_send_game_mode = UI_SEND_GAME_COPY_ONE;
static uint8_t s_last_send_game_flags = UINT8_C(0x07);
static bool s_koch_setup_loaded = false;
static uint16_t s_koch_lesson_mask = UINT16_C(0x0001);
static uint8_t s_koch_encoder_index = 0;
static enum ScreensEnum s_active_screen = SCREEN_ID_SCR_MENU_MAIN;
static lv_obj_t *s_open_speed_button = NULL;
static lv_obj_t *s_open_speed_popup = NULL;
static lv_obj_t *s_encoder_focus_obj = NULL;
static uint8_t s_main_encoder_index = 0;
static uint8_t s_submenu_encoder_index = 0;
static uint8_t s_flashcard_set = 0;
static uint16_t s_flashcard_masks[3] = { 1U, UINT16_C(0x03ff), UINT16_C(0x001f) };
static uint8_t s_settings_encoder_index = 0;
static bool s_settings_return_to_fist_check = false;
static char s_fist_target = 'R';
static lv_obj_t *s_fist_target_segments[UI_FIST_CHECK_MAX_SEGMENTS];
static lv_obj_t *s_fist_user_segments[UI_FIST_CHECK_MAX_SEGMENTS];
static bool s_fist_graphs_initialized = false;
static lv_timer_t *s_fist_target_timer = NULL;
static ui_fist_check_segment_t
    s_fist_target_animation_segments[UI_FIST_CHECK_MAX_SEGMENTS];
static uint8_t s_fist_target_animation_count = 0;
static uint16_t s_fist_target_animation_unit_ms = 1;
static uint32_t s_fist_target_animation_started = 0;
static uint32_t s_fist_target_playback_id = 0;
static bool s_fist_target_animation_active = false;
static lv_timer_t *s_fist_user_timer = NULL;
static ui_fist_check_segment_t
    s_fist_user_animation_segments[UI_FIST_CHECK_MAX_SEGMENTS];
static uint8_t s_fist_user_animation_count = 0;
static uint16_t s_fist_user_animation_unit_ms = 1;
static uint32_t s_fist_user_animation_started = 0;
static uint32_t s_fist_user_playback_id = 0;
static bool s_fist_user_animation_active = false;
static uint32_t s_appearance_open_theme = THEME_ID_DARK;

static void update_scrollbar(ui_scrollbar_binding_t *bar);
static void invoke_simple_action(ui_app_action_t action);
static void encoder_set_focus(lv_obj_t *obj);
static void attach_row_tap_focus_handlers(void);
static uint8_t wrap_index_u8(uint8_t index, int8_t delta, uint8_t count);
static lv_obj_t *koch_panel(size_t index);
static void handle_encoder_event(const ui_encoder_event_t *encoder);
static void set_hidden(lv_obj_t *obj, bool hidden);
static void appearance_render(uint32_t theme);
static void render_settings_appearance_model(const ui_settings_model_t *model);
static void configure_receive_letters_controls(void);
static void configure_receive_words_controls(void);
static void receive_letters_elapsed_stop(void);
static void clear_send_practice_text(void);
#if MORSESCOUT_USB_LINK
static void send_practice_online_panel_close(void);
static void send_practice_title_bar_restore(void);
#endif
static void send_practice_pin_cursor_in_view(void);
static void open_fist_check(void);
static void render_wifi_networks_screen(const ui_wifi_model_t *model);
static void open_wifi_security_screen(const char *ssid);
static void open_wifi_details_screen(void);
static void wifi_security_set_connecting(bool connecting);
static void wifi_details_pin_cursor_in_view(void);
static void wifi_rescan_timer_start(void);
static void prepare_file_manager_screen(void);
static void file_manager_render_rows(void);
static void invoke_action(const ui_app_action_event_t *event);
static void open_personalization_screen(void);
static void open_qso_game_setup(void);
static void handle_qso_event(const ui_event_t *evt);
static void initialize_qso_game_setup_screen(void);
static void initialize_qso_game_screen(void);

static lv_obj_t *send_preset_button(size_t index)
{
    lv_obj_t *const buttons[UI_ADV_PRESET_COUNT] = {
        objects.btn_preset_1, objects.btn_preset_2, objects.btn_preset_3,
        objects.btn_preset_4, objects.btn_preset_5, objects.btn_preset_6,
        objects.btn_preset_7, objects.btn_preset_8, objects.btn_preset_9,
        objects.btn_preset_10, objects.btn_preset_11, objects.btn_preset_12,
        objects.btn_preset_13, objects.btn_preset_14, objects.btn_preset_15,
        objects.btn_preset_16, objects.btn_preset_17,
    };
    return index < UI_ADV_PRESET_COUNT ? buttons[index] : NULL;
}

static lv_obj_t *send_preset_name_label(size_t index)
{
    lv_obj_t *const labels[UI_ADV_PRESET_COUNT] = {
        objects.lbl_preset_name_1, objects.lbl_preset_name_2,
        objects.lbl_preset_name_3, objects.lbl_preset_name_4,
        objects.lbl_preset_name_5, objects.lbl_preset_name_6,
        objects.lbl_preset_name_7, objects.lbl_preset_name_8,
        objects.lbl_preset_name_9, objects.lbl_preset_name_10,
        objects.lbl_preset_name_11, objects.lbl_preset_name_12,
        objects.lbl_preset_name_13, objects.lbl_preset_name_14,
        objects.lbl_preset_name_15, objects.lbl_preset_name_16,
        objects.lbl_preset_name_17,
    };
    return index < UI_ADV_PRESET_COUNT ? labels[index] : NULL;
}

static lv_obj_t *send_preset_frequency_label(size_t index)
{
    lv_obj_t *const labels[UI_ADV_PRESET_COUNT] = {
        objects.lbl_frequency_1, objects.lbl_frequency_2,
        objects.lbl_frequency_3, objects.lbl_frequency_4,
        objects.lbl_frequency_5, objects.lbl_frequency_6,
        objects.lbl_frequency_7, objects.lbl_frequency_8,
        objects.lbl_frequency_9, objects.lbl_frequency_10,
        objects.lbl_frequency_11, objects.lbl_frequency_12,
        objects.lbl_frequency_13, objects.lbl_frequency_14,
        objects.lbl_frequency_15, objects.lbl_frequency_16,
        objects.lbl_frequency_17,
    };
    return index < UI_ADV_PRESET_COUNT ? labels[index] : NULL;
}

static void send_preset_clear_checked_state(void)
{
    for (size_t i = 0; i < UI_ADV_PRESET_COUNT; i++) {
        lv_obj_t *button = send_preset_button(i);
        if (button != NULL) {
            lv_obj_remove_state(button, LV_STATE_CHECKED);
        }
    }
    s_adv_preset_selected = -1;
}

static void render_send_preset_model(const ui_adv_preset_model_t *model)
{
    if (model != NULL) {
        s_adv_preset_model = *model;
        s_adv_preset_model_valid = true;
    }

    char frequency[16];
    size_t available_count = 0;
    for (size_t i = 0; i < UI_ADV_PRESET_COUNT; i++) {
        lv_obj_t *button = send_preset_button(i);
        lv_obj_t *name = send_preset_name_label(i);
        lv_obj_t *frequency_label = send_preset_frequency_label(i);
        bool available = s_adv_preset_model_valid &&
                         i < s_adv_preset_model.count &&
                         s_adv_preset_model.presets[i].available;
        if (available) {
            available_count++;
        }

        if (button != NULL) {
            if (available) {
                lv_obj_remove_state(button, LV_STATE_DISABLED);
            } else {
                lv_obj_add_state(button, LV_STATE_DISABLED);
                lv_obj_remove_state(button, LV_STATE_CHECKED);
            }
        }
        if (name != NULL) {
            lv_label_set_text(name, available ?
                              s_adv_preset_model.presets[i].name : "N/A");
        }
        if (frequency_label != NULL) {
            if (available) {
                snprintf(frequency, sizeof(frequency), "%u Hz",
                         (unsigned)s_adv_preset_model.presets[i].frequency_hz);
                lv_label_set_text(frequency_label, frequency);
            } else {
                lv_label_set_text(frequency_label, "");
            }
        }
    }

    if (objects.btn_shuffle != NULL) {
        if (available_count > 0U) {
            lv_obj_remove_state(objects.btn_shuffle, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(objects.btn_shuffle, LV_STATE_DISABLED);
        }
    }
}

enum {
    GAME_SCORE_Y = -96,
    GAME_RESULT_Y = 96,
    GAME_SCORE_SIZE = 96,
    GAME_SCORE_POP_SIZE = 112,
    GAME_RESULT_ANIM_MS = 1000,
    GAME_SCORE_POP_MS = 500,
    /* Y offsets within ctn_flashcard_game_score, as defined in EEZ Studio. */
    FLASHCARD_SCORE_Y = -144,
    FLASHCARD_RESULT_Y = 120,
};

enum {
    FILE_MANAGER_VISIBLE_ROWS = 5,
    FILE_MANAGER_MAX_ENTRIES = 96,
    FILE_MANAGER_PATH_LEN = 256,
    FILE_MANAGER_NAME_LEN = 96,
    FILE_MANAGER_MOUNT_PATH_LEN = 16,
};

typedef enum {
    FILE_ROW_EMPTY = 0,
    FILE_ROW_BACK,
    FILE_ROW_STORAGE,
    FILE_ROW_FOLDER,
    FILE_ROW_FILE,
} file_row_type_t;

typedef struct {
    char name[FILE_MANAGER_NAME_LEN];
    char path[FILE_MANAGER_MOUNT_PATH_LEN]; // STORAGE rows only.
    file_row_type_t type;
    uint32_t size_bytes; // FILE rows only; shown in picker mode (UI-FR-182)
    bool available; // STORAGE rows only.
} file_manager_entry_t;

typedef struct {
    lv_obj_t *wrapper;
    lv_obj_t *panel;
    lv_obj_t *type_icon;
    lv_obj_t *name_panel;
    lv_obj_t *label;
    lv_obj_t *status_icon;
} file_row_refs_t;

static file_manager_entry_t *s_file_entries = NULL;
static uint8_t s_file_entry_count = 0;
static uint8_t s_file_page_index = 0;
static int16_t s_file_selected_index = -1;
// An empty path represents the UI-only storage-selection root.
static char s_file_current_path[FILE_MANAGER_PATH_LEN];
static char s_file_selected_path[FILE_MANAGER_PATH_LEN];
static lv_timer_t *s_file_result_timer = NULL;

// Picker mode (UI-FR-182): the file manager doubles as a modal file picker
// confined to `root`, filtered to `exts` (NULL-terminated list of
// lowercase extensions), reporting the pick through `cb` (NULL path =
// cancelled). The callback owns navigation away from the screen.
typedef void (*file_picker_cb_t)(const char *path);
static struct {
    bool active;
    bool virtual_root;
    char root[32];
    const char *const *exts;
    file_picker_cb_t cb;
} s_file_picker;

static void app_ensure_screen(enum ScreensEnum screen_id)
{
    if (isScreenCreated(screen_id)) {
        return;
    }

    size_t internal_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (!createScreen(screen_id)) {
        ESP_LOGE(TAG, "Failed to create UI screen %d", (int)screen_id);
        return;
    }
    ui_app_fix_disabled_buttons(ui_app_screen_object(screen_id));
    ui_color_theme_apply_screen_bitmaps(screen_id);
    initialize_lazy_screen(screen_id);
    size_t internal_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t psram_after = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG,
             "Lazy UI screen %d created: internal %u -> %u B, PSRAM %u -> %u B",
             (int)screen_id, (unsigned)internal_before, (unsigned)internal_after,
             (unsigned)psram_before, (unsigned)psram_after);
}

static void app_load_screen(enum ScreensEnum screen_id)
{
    app_ensure_screen(screen_id);
    if (!isScreenCreated(screen_id)) {
        ESP_LOGE(TAG, "Cannot load UI screen %d: creation failed", (int)screen_id);
        return;
    }
    if (s_active_screen == SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS &&
        screen_id != SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS) {
        invoke_simple_action(UI_APP_ACTION_WIFI_DETAILS_CLOSE);
    }
    s_active_screen = screen_id;
    s_encoder_focus_obj = NULL;
    // Touch is registered after ui_app_init(), so (re)attach here, where the
    // pointer input device exists. Attaching removes an earlier copy first.
    attach_row_tap_focus_handlers();
    loadScreen(screen_id);
}

static const lv_img_dsc_t *battery_flex_icon_for_percent(uint8_t percent)
{
    if (percent < 25U) return &img_icon_battery_1;
    if (percent < 50U) return &img_icon_battery_2;
    if (percent < 75U) return &img_icon_battery_3;
    return &img_icon_battery_4;
}

static const lv_img_dsc_t *battery_flex_dark_icon_for_percent(uint8_t percent)
{
    if (percent < 25U) return &img_icon_battery_1_dark;
    if (percent < 50U) return &img_icon_battery_2_dark;
    if (percent < 75U) return &img_icon_battery_3_dark;
    return &img_icon_battery_4_dark;
}

static void set_battery_percent(lv_obj_t *label, uint8_t percent)
{
    if (label != NULL) {
        lv_label_set_text_fmt(label, "%u%%", (unsigned)percent);
    }
}

static void set_battery_percent_unknown_all_screens(void)
{
    lv_obj_t *labels[] = {
        objects.wgt_title_bar_menu_main__lbl_battery_percent,
        objects.wgt_title_bar_menu_sub__lbl_battery_percent,
        objects.wgt_title_bar_settings__lbl_battery_percent,
        objects.wgt_title_bar_settings_keyer__lbl_battery_percent,
        objects.wgt_title_bar_settings_speed__lbl_battery_percent,
        objects.wgt_title_bar_settings_sidetone__lbl_battery_percent,
        objects.wgt_title_bar_settings_time__lbl_battery_percent,
        objects.wgt_title_bar_personalization__lbl_battery_percent,
        objects.wgt_title_bar_settings_device__lbl_battery_percent,
        objects.wgt_title_bar_settings_appearance__lbl_battery_percent,
        objects.wgt_title_bar_settings_prosigns__lbl_battery_percent,
        objects.wgt_title_bar_receive__lbl_battery_percent,
        objects.wgt_title_bar_send_practice__lbl_battery_percent,
        objects.wgt_title_bar_game_setup__lbl_battery_percent,
        objects.wgt_title_bar_words_game_setup__lbl_battery_percent,
        objects.wgt_title_bar_qso_game_setup__lbl_battery_percent,
        objects.wgt_title_bar_qso_game__lbl_battery_percent,
        objects.wgt_title_bar_callsign_setup__lbl_battery_percent,
        objects.wgt_title_bar_koch_game_setup__lbl_battery_percent,
        objects.wgt_title_bar_flashcard_game_setup__lbl_battery_percent,
        objects.wgt_title_bar_flashcard_game__lbl_battery_percent,
        objects.wgt_title_bar_game__lbl_battery_percent,
        objects.wgt_title_bar_fist_check__lbl_battery_percent,
        objects.wgt_title_bar_wifi_networks__lbl_battery_percent,
        objects.wgt_title_bar_wifi_security__lbl_battery_percent,
        objects.wgt_title_bar_wifi_details__lbl_battery_percent,
        objects.wgt_title_bar_file_manager__lbl_battery_percent,
        objects.wgt_title_bar_receive_1__lbl_battery_percent,
        objects.wgt_title_bar_diagnostics__lbl_battery_percent,
        objects.wgt_title_bar_c6_upgrade__lbl_battery_percent,
        objects.wgt_title_bar_tts_test__lbl_battery_percent,
    };
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        if (labels[i] != NULL) {
            lv_label_set_text_static(labels[i], "--%");
        }
    }
}

// Critical battery (SE-FR-010): every title-bar battery icon flashes once per
// second, 500 ms shown and 500 ms hidden. Opacity, not the hidden flag, so the
// title-bar layout does not move. Screens built while flashing join on the
// next tick.
enum { BATTERY_FLASH_HALF_PERIOD_MS = 500 };
static lv_timer_t *s_battery_flash_timer;
static bool s_battery_flash_visible = true;

static void set_battery_icons_opa(lv_opa_t opa)
{
    lv_obj_t *icons[] = {
        objects.wgt_title_bar_menu_main__img_icon_battery,
        objects.wgt_title_bar_menu_sub__img_icon_battery,
        objects.wgt_title_bar_settings__img_icon_battery,
        objects.wgt_title_bar_settings_keyer__img_icon_battery,
        objects.wgt_title_bar_settings_speed__img_icon_battery,
        objects.wgt_title_bar_settings_sidetone__img_icon_battery,
        objects.wgt_title_bar_settings_time__img_icon_battery,
        objects.wgt_title_bar_personalization__img_icon_battery,
        objects.wgt_title_bar_settings_device__img_icon_battery,
        objects.wgt_title_bar_settings_appearance__img_icon_battery,
        objects.wgt_title_bar_settings_prosigns__img_icon_battery,
        objects.wgt_title_bar_receive__img_icon_battery,
        objects.wgt_title_bar_send_practice__img_icon_battery,
        objects.wgt_title_bar_game_setup__img_icon_battery,
        objects.wgt_title_bar_words_game_setup__img_icon_battery,
        objects.wgt_title_bar_qso_game_setup__img_icon_battery,
        objects.wgt_title_bar_qso_game__img_icon_battery,
        objects.wgt_title_bar_callsign_setup__img_icon_battery,
        objects.wgt_title_bar_koch_game_setup__img_icon_battery,
        objects.wgt_title_bar_flashcard_game_setup__img_icon_battery,
        objects.wgt_title_bar_flashcard_game__img_icon_battery,
        objects.wgt_title_bar_game__img_icon_battery,
        objects.wgt_title_bar_fist_check__img_icon_battery,
        objects.wgt_title_bar_wifi_networks__img_icon_battery,
        objects.wgt_title_bar_wifi_security__img_icon_battery,
        objects.wgt_title_bar_wifi_details__img_icon_battery,
        objects.wgt_title_bar_file_manager__img_icon_battery,
        objects.wgt_title_bar_receive_1__img_icon_battery,
        objects.wgt_title_bar_diagnostics__img_icon_battery,
        objects.wgt_title_bar_c6_upgrade__img_icon_battery,
        objects.wgt_title_bar_tts_test__img_icon_battery,
    };
    for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++) {
        if (icons[i] != NULL) {
            lv_obj_set_style_opa(icons[i], opa, LV_PART_MAIN);
        }
    }
}

static void battery_flash_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_battery_flash_visible = !s_battery_flash_visible;
    set_battery_icons_opa(s_battery_flash_visible ? LV_OPA_COVER : LV_OPA_TRANSP);
}

static void set_battery_flashing(bool flashing)
{
    if (flashing && s_battery_flash_timer == NULL) {
        s_battery_flash_timer = lv_timer_create(battery_flash_timer_cb,
                                                BATTERY_FLASH_HALF_PERIOD_MS, NULL);
    } else if (!flashing && s_battery_flash_timer != NULL) {
        lv_timer_delete(s_battery_flash_timer);
        s_battery_flash_timer = NULL;
        s_battery_flash_visible = true;
        set_battery_icons_opa(LV_OPA_COVER);
    }
}

// Update the battery icon on every title bar instance across all screens.
static void update_battery_all_screens(const ui_battery_status_t *battery)
{
    ui_battery_status_t displayed = *battery;
    int64_t now_us = esp_timer_get_time();
    bool percent_update_due = !s_battery_status_valid ||
        (now_us - s_battery_percent_last_update_us >=
         (int64_t)UI_BATTERY_PERCENT_MIN_UPDATE_MS * 1000LL);
    if (!percent_update_due) {
        displayed.estimated_percent = s_battery_status.estimated_percent;
    } else if (!s_battery_status_valid ||
               displayed.estimated_percent != s_battery_status.estimated_percent) {
        s_battery_percent_last_update_us = now_us;
    }

    s_battery_status = displayed;
    s_battery_status_valid = true;
    set_battery_flashing(displayed.critical_battery);
    const lv_img_dsc_t *flex_icon =
        displayed.likely_charging
            ? &img_icon_battery_charging
            : battery_flex_icon_for_percent(displayed.estimated_percent);
    const lv_img_dsc_t *dark_icon =
        displayed.likely_charging
            ? &img_icon_battery_charging_dark
            : battery_flex_dark_icon_for_percent(displayed.estimated_percent);
    // Light color theme: dark icons on every title bar (UI-FR-224).
    if (ui_color_theme_is_light()) flex_icon = dark_icon;

    set_battery_percent(objects.wgt_title_bar_menu_main__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_menu_sub__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_keyer__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_speed__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_sidetone__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_time__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_personalization__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_device__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_appearance__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_settings_prosigns__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_receive__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_send_practice__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_game_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_words_game_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_qso_game_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_qso_game__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_callsign_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_koch_game_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_flashcard_game_setup__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_flashcard_game__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_game__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_fist_check__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_wifi_networks__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_wifi_security__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_wifi_details__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_file_manager__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_receive_1__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_diagnostics__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_c6_upgrade__lbl_battery_percent,
                        displayed.estimated_percent);
    set_battery_percent(objects.wgt_title_bar_tts_test__lbl_battery_percent,
                        displayed.estimated_percent);

    // Repeat for every screen that has a title bar battery widget.
    // Add new entries here when new screens are added to the EEZ Studio project.
    if (objects.wgt_title_bar_menu_main__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_menu_main__img_icon_battery, flex_icon);

    if (objects.wgt_title_bar_settings__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_keyer__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_keyer__img_icon_battery,
                         dark_icon);
    if (objects.wgt_title_bar_settings_speed__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_speed__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_sidetone__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_sidetone__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_time__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_time__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_personalization__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_personalization__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_device__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_device__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_appearance__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_appearance__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_settings_prosigns__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_settings_prosigns__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_send_practice__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_send_practice__img_icon_battery,
                         s_send_practice_title_editing ? dark_icon : flex_icon);
    if (objects.wgt_title_bar_game__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_game__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_receive__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_receive__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_menu_sub__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_menu_sub__img_icon_battery,
                         s_current_submenu_family == SCREEN_FAMILY_SETTINGS ? dark_icon : flex_icon);
    if (objects.wgt_title_bar_game_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_game_setup__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_words_game_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_words_game_setup__img_icon_battery,
                         flex_icon);
    if (objects.wgt_title_bar_qso_game_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_qso_game_setup__img_icon_battery,
                         flex_icon);
    if (objects.wgt_title_bar_qso_game__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_qso_game__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_callsign_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_callsign_setup__img_icon_battery,
                         flex_icon);
    if (objects.wgt_title_bar_koch_game_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_koch_game_setup__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_flashcard_game_setup__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_flashcard_game_setup__img_icon_battery,
                         flex_icon);
    if (objects.wgt_title_bar_flashcard_game__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_flashcard_game__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_fist_check__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_fist_check__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_wifi_networks__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_wifi_networks__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_wifi_security__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_wifi_security__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_wifi_details__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_wifi_details__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_file_manager__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_file_manager__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_receive_1__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_receive_1__img_icon_battery, flex_icon);
    if (objects.wgt_title_bar_diagnostics__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_diagnostics__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_c6_upgrade__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_c6_upgrade__img_icon_battery, dark_icon);
    if (objects.wgt_title_bar_tts_test__img_icon_battery)
        lv_image_set_src(objects.wgt_title_bar_tts_test__img_icon_battery, flex_icon);
}

static const lv_img_dsc_t *wifi_signal_icon(uint8_t level, bool dark);

// Live signal tier for the title-bar icons (1..3); refreshed by the 10 s
// RSSI poll via UI_EVENT_WIFI_STATUS (UI-FR-187).
static uint8_t s_wifi_signal_level = 3;

// Update Wi-Fi icon on every title bar instance across all screens.
static void update_wifi_all_screens(bool connected)
{
    s_wifi_connected = connected;
    const lv_img_dsc_t *dark = wifi_signal_icon(s_wifi_signal_level, true);
    // Light color theme: dark icons on every title bar (UI-FR-224).
    const lv_img_dsc_t *light = ui_color_theme_is_light()
        ? dark : wifi_signal_icon(s_wifi_signal_level, false);

    lv_obj_t *light_icons[] = {
        objects.wgt_title_bar_menu_main__img_icon_wifi,
        objects.wgt_title_bar_send_practice__img_icon_wifi,
        objects.wgt_title_bar_game__img_icon_wifi,
        objects.wgt_title_bar_receive__img_icon_wifi,
        objects.wgt_title_bar_receive_1__img_icon_wifi,
        objects.wgt_title_bar_tts_test__img_icon_wifi,
        objects.wgt_title_bar_game_setup__img_icon_wifi,
        objects.wgt_title_bar_words_game_setup__img_icon_wifi,
        objects.wgt_title_bar_qso_game_setup__img_icon_wifi,
        objects.wgt_title_bar_qso_game__img_icon_wifi,
        objects.wgt_title_bar_callsign_setup__img_icon_wifi,
        objects.wgt_title_bar_koch_game_setup__img_icon_wifi,
        objects.wgt_title_bar_flashcard_game_setup__img_icon_wifi,
        objects.wgt_title_bar_flashcard_game__img_icon_wifi,
        objects.wgt_title_bar_fist_check__img_icon_wifi,
    };
    for (size_t i = 0; i < sizeof(light_icons) / sizeof(light_icons[0]); i++) {
        if (light_icons[i] != NULL) {
            lv_image_set_src(light_icons[i], light);
            set_hidden(light_icons[i], !connected);
        }
    }

    lv_obj_t *settings_icons[] = {
        objects.wgt_title_bar_settings__img_icon_wifi,
        objects.wgt_title_bar_settings_keyer__img_icon_wifi,
        objects.wgt_title_bar_settings_speed__img_icon_wifi,
        objects.wgt_title_bar_settings_sidetone__img_icon_wifi,
        objects.wgt_title_bar_settings_time__img_icon_wifi,
        objects.wgt_title_bar_personalization__img_icon_wifi,
        objects.wgt_title_bar_settings_device__img_icon_wifi,
        objects.wgt_title_bar_settings_appearance__img_icon_wifi,
        objects.wgt_title_bar_settings_prosigns__img_icon_wifi,
        objects.wgt_title_bar_wifi_networks__img_icon_wifi,
        objects.wgt_title_bar_wifi_security__img_icon_wifi,
        objects.wgt_title_bar_wifi_details__img_icon_wifi,
        objects.wgt_title_bar_file_manager__img_icon_wifi,
        objects.wgt_title_bar_diagnostics__img_icon_wifi,
        objects.wgt_title_bar_c6_upgrade__img_icon_wifi,
    };
    for (size_t i = 0;
        i < sizeof(settings_icons) / sizeof(settings_icons[0]); i++) {
        if (settings_icons[i] != NULL) {
            lv_image_set_src(settings_icons[i], dark);
            set_hidden(settings_icons[i], !connected);
        }
    }

    if (objects.wgt_title_bar_menu_sub__img_icon_wifi != NULL) {
        lv_image_set_src(objects.wgt_title_bar_menu_sub__img_icon_wifi,
                         s_current_submenu_family == SCREEN_FAMILY_SETTINGS
                             ? dark : light);
        set_hidden(objects.wgt_title_bar_menu_sub__img_icon_wifi, !connected);
    }
    if (s_send_practice_title_editing &&
        objects.wgt_title_bar_send_practice__img_icon_wifi != NULL) {
        lv_image_set_src(objects.wgt_title_bar_send_practice__img_icon_wifi, dark);
    }
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (obj == NULL) {
        return;
    }

    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool prosign_token_length(const char *text, size_t *token_length)
{
    static const char *const tokens[] = {
        "<AR>", "<AS>", "<BT>", "<KN>", "<SK>",
        "<KA>", "<CL>", "<BK>", "<SOS>",
    };
    if (text == NULL) return false;
    for (size_t i = 0; i < sizeof(tokens) / sizeof(tokens[0]); i++) {
        size_t length = strlen(tokens[i]);
        if (strncmp(text, tokens[i], length) == 0) {
            if (token_length != NULL) *token_length = length;
            return true;
        }
    }
    return false;
}

static prosign_render_context_t *prosign_render_context(lv_obj_t *label,
                                                        bool create)
{
    if (label == NULL) return NULL;
    prosign_render_context_t *free_context = NULL;
    for (size_t i = 0; i < PROSIGN_RENDER_CONTEXT_COUNT; i++) {
        if (s_prosign_render_contexts[i].label == label) {
            return &s_prosign_render_contexts[i];
        }
        if (free_context == NULL && s_prosign_render_contexts[i].label == NULL) {
            free_context = &s_prosign_render_contexts[i];
        }
    }
    if (!create || free_context == NULL) return NULL;
    free_context->label = label;
    free_context->range_count = 0;
    lv_obj_add_event_cb(label, prosign_text_draw_event_cb, LV_EVENT_ALL, NULL);
    return free_context;
}

static void prosign_format_text(lv_obj_t *label, const char *source,
                                char *output, size_t output_size)
{
    if (output == NULL || output_size == 0U) return;
    if (source == NULL) source = "";
    prosign_render_context_t *context = prosign_render_context(label, true);
    if (context != NULL) context->range_count = 0;

    size_t in = 0;
    size_t out = 0;
    uint16_t char_index = 0;
    while (source[in] != '\0' && out + 1U < output_size) {
        size_t token_length = 0;
        if (s_prosign_display_mode == 1U &&
            prosign_token_length(&source[in], &token_length)) {
            size_t letters = token_length - 2U;
            if (out + letters >= output_size) break;
            if (context != NULL &&
                context->range_count < PROSIGN_RENDER_RANGE_COUNT) {
                context->ranges[context->range_count++] =
                    (prosign_render_range_t) {
                        .start = char_index,
                        .length = (uint8_t)letters,
                    };
            }
            memcpy(&output[out], &source[in + 1U], letters);
            out += letters;
            char_index = (uint16_t)(char_index + letters);
            in += token_length;
            continue;
        }
        output[out++] = source[in++];
        char_index++;
    }
    output[out] = '\0';
}

static void prosign_text_draw_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *label = lv_event_get_target_obj(event);
    prosign_render_context_t *context = prosign_render_context(label, false);
    if (context == NULL) return;
    if (code == LV_EVENT_DELETE) {
        memset(context, 0, sizeof(*context));
        return;
    }
    if (code != LV_EVENT_DRAW_MAIN_END || s_prosign_display_mode != 1U ||
        context->range_count == 0U) return;

    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    int32_t letter_space =
        lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
    lv_area_t coords;
    lv_obj_get_content_coords(label, &coords);
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = lv_obj_get_style_text_color(label, LV_PART_MAIN);
    line_dsc.width = 2;

    for (uint16_t range = 0; range < context->range_count; range++) {
        for (uint8_t offset = 0; offset < context->ranges[range].length; offset++) {
            uint32_t char_id = context->ranges[range].start + offset;
            lv_point_t pos;
            lv_label_get_letter_pos(label, char_id, &pos);
            int32_t width = lv_font_get_glyph_width(font, 'A', 0) + letter_space;
            line_dsc.p1.x = coords.x1 + pos.x;
            line_dsc.p1.y = coords.y1 + pos.y + 1;
            line_dsc.p2.x = line_dsc.p1.x + width;
            line_dsc.p2.y = line_dsc.p1.y;
            lv_draw_line(lv_event_get_layer(event), &line_dsc);
        }
    }
}

static void prosign_label_set_text(lv_obj_t *label, const char *source)
{
    if (label == NULL) return;
    char displayed[256];
    prosign_format_text(label, source, displayed, sizeof(displayed));
    lv_label_set_text(label, displayed);
}

static void prosign_textarea_set_text(lv_obj_t *textarea, const char *source,
                                      char *displayed, size_t displayed_size)
{
    if (textarea == NULL || displayed == NULL || displayed_size == 0U) return;
    lv_obj_t *label = lv_textarea_get_label(textarea);
    prosign_format_text(label, source, displayed, displayed_size);
    lv_textarea_set_text(textarea, displayed);
}

static void clear_title_bar_container_styles(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }

    remove_style_stl_container_title_home(obj);
    remove_style_stl_container_title_receive(obj);
    remove_style_stl_container_title_send(obj);
    remove_style_stl_container_title_settings(obj);
}

// Show exactly the title-bar role buttons in `buttons` (a TITLE_BUTTONS()
// mask) and hide the others. The buttons are never restyled (UI-FR-027).
static void show_title_bar_buttons(title_bar_refs_t bar, unsigned buttons)
{
    for (int i = 0; i < TITLE_BUTTON_COUNT; i++) {
        set_hidden(bar.buttons[i], (buttons & TITLE_BUTTONS(i)) == 0U);
    }
}

static void clear_title_bar_label_styles(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }

    remove_style_stl_label_title_home(obj);
    remove_style_stl_label_title_receive(obj);
    remove_style_stl_label_title_send(obj);
    remove_style_stl_label_title_settings(obj);
}

static void apply_title_bar_profile(title_bar_refs_t bar,
                                    ui_screen_family_t family,
                                    const char *title)
{
    const lv_img_dsc_t *icon_src = &img_icon_title_home;
    const lv_img_dsc_t *wifi_src = &img_icon_wifi_3;
    const lv_img_dsc_t *battery_src = &img_icon_battery_4;
    const char *default_title = "MORSE SCOUT : Discover the Code";
    bool show_speed = false;
    unsigned buttons = 0U;

    bool buttons_available = true;
    for (int i = 0; i < TITLE_BUTTON_COUNT; i++) {
        buttons_available = buttons_available && bar.buttons[i] != NULL;
    }
    if (bar.background == NULL || bar.title_bar == NULL || !buttons_available ||
        bar.speed == NULL || bar.icon == NULL || bar.label == NULL ||
        bar.wifi == NULL || bar.battery_percent == NULL ||
        bar.battery == NULL || bar.time_label == NULL) {
        ESP_LOGW(TAG, "Flex title bar objects are unavailable");
        return;
    }

    clear_title_bar_container_styles(bar.background);
    clear_title_bar_label_styles(bar.label);
    clear_title_bar_label_styles(bar.battery_percent);
    clear_title_bar_label_styles(bar.time_label);

    switch (family) {
    case SCREEN_FAMILY_RECEIVE:
        add_style_stl_container_title_receive(bar.background);
        icon_src = &img_icon_title_receive;
        default_title = "RECEIVE";
        add_style_stl_label_title_receive(bar.label);
        add_style_stl_label_title_receive(bar.battery_percent);
        add_style_stl_label_title_receive(bar.time_label);
        show_speed = true;
        buttons = TITLE_BUTTONS(TITLE_BUTTON_BACK);
        break;

    case SCREEN_FAMILY_SEND:
        add_style_stl_container_title_send(bar.background);
        icon_src = &img_icon_title_send;
        default_title = "SEND";
        add_style_stl_label_title_send(bar.label);
        add_style_stl_label_title_send(bar.battery_percent);
        add_style_stl_label_title_send(bar.time_label);
        show_speed = true;
        buttons = TITLE_BUTTONS(TITLE_BUTTON_BACK);
        break;

    case SCREEN_FAMILY_SETTINGS:
        add_style_stl_container_title_settings(bar.background);
        buttons = TITLE_BUTTONS(TITLE_BUTTON_NO) | TITLE_BUTTONS(TITLE_BUTTON_YES);
        icon_src = &img_icon_title_settings_dark;
        wifi_src = &img_icon_wifi_3_dark;
        battery_src = &img_icon_battery_charging_dark;
        default_title = "SETTINGS";
        add_style_stl_label_title_settings(bar.label);
        add_style_stl_label_title_settings(bar.battery_percent);
        add_style_stl_label_title_settings(bar.time_label);
        break;

    case SCREEN_FAMILY_HOME:
    default:
        add_style_stl_container_title_home(bar.background);
        add_style_stl_label_title_home(bar.label);
        add_style_stl_label_title_home(bar.battery_percent);
        add_style_stl_label_title_home(bar.time_label);
        break;
    }

    // Settings draws dark icons on its light yellow title bar; the Light
    // color theme draws them on every title bar (UI-FR-224).
    const bool dark_icons = family == SCREEN_FAMILY_SETTINGS || ui_color_theme_is_light();
    if (dark_icons) {
        if (icon_src == &img_icon_title_home) icon_src = &img_icon_title_home_dark;
        else if (icon_src == &img_icon_title_receive) icon_src = &img_icon_title_receive_dark;
        else if (icon_src == &img_icon_title_send) icon_src = &img_icon_title_send_dark;
        wifi_src = &img_icon_wifi_3_dark;
        battery_src = &img_icon_battery_charging_dark;
    }

    if (s_battery_status_valid) {
        set_battery_percent(bar.battery_percent,
                            s_battery_status.estimated_percent);
        if (s_battery_status.likely_charging) {
            battery_src = dark_icons ? &img_icon_battery_charging_dark
                                     : &img_icon_battery_charging;
        } else {
            battery_src = dark_icons
                              ? battery_flex_dark_icon_for_percent(s_battery_status.estimated_percent)
                              : battery_flex_icon_for_percent(s_battery_status.estimated_percent);
        }
    }

    show_title_bar_buttons(bar, buttons);
    lv_obj_add_flag(bar.speed, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    set_hidden(bar.speed, !show_speed);
    set_hidden(bar.speed_popup, true);
    set_hidden(bar.icon, false);
    lv_image_set_src(bar.icon, icon_src);
    lv_image_set_src(bar.wifi, wifi_src);
    set_hidden(bar.wifi, !s_wifi_connected);
    lv_image_set_src(bar.battery, battery_src);
    lv_label_set_text(bar.label, title != NULL ? title : default_title);
    lv_obj_update_layout(bar.title_bar);
    lv_obj_invalidate(bar.background);
}

static bool point_is_on_obj(lv_obj_t *obj, const lv_point_t *point)
{
    if (obj == NULL || point == NULL) {
        return false;
    }

    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    return point->x >= area.x1 && point->x <= area.x2 &&
           point->y >= area.y1 && point->y <= area.y2;
}

static void close_speed_popup(void)
{
    set_hidden(s_open_speed_popup, true);
    s_open_speed_button = NULL;
    s_open_speed_popup = NULL;
}

static void speed_popup_pointer_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_PRESSED ||
        s_open_speed_popup == NULL ||
        lv_obj_has_flag(s_open_speed_popup, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }

    lv_indev_t *indev = lv_event_get_user_data(event);
    if (indev == NULL || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
        return;
    }

    lv_point_t point;
    lv_indev_get_point(indev, &point);
    if (!point_is_on_obj(s_open_speed_popup, &point) &&
        !point_is_on_obj(s_open_speed_button, &point)) {
        close_speed_popup();
    }
}

static void attach_speed_popup_pointer_handlers(void)
{
    for (lv_indev_t *indev = lv_indev_get_next(NULL);
         indev != NULL;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
            lv_indev_remove_event_cb_with_user_data(
                indev, speed_popup_pointer_event_cb, indev);
            lv_indev_add_event_cb(indev, speed_popup_pointer_event_cb,
                                  LV_EVENT_PRESSED, indev);
        }
    }
}

// Make the encoder's settings row a row that can take focus, moving forward
// past read-only rows (UI-FR-099F), and return the object that shows its
// focus: the hour or minute panel of a time row, the row itself otherwise
// (UI-FR-101B). NULL when no row can take focus.
static lv_obj_t *settings_focus_current(void)
{
    if (s_setting_row_count == 0U) return NULL;
    if (s_settings_encoder_index >= s_setting_row_count) s_settings_encoder_index = 0;
    uint8_t tries = 0;
    while (s_setting_rows[s_settings_encoder_index].read_only) {
        if (++tries >= s_setting_row_count) return NULL;
        s_settings_encoder_index = wrap_index_u8(s_settings_encoder_index, 1,
                                                 s_setting_row_count);
        s_settings_time_minutes_selected = false;
    }
    const setting_row_obj_t *row = &s_setting_rows[s_settings_encoder_index];
    if (row->type == UI_SETTING_ROW_TIME) {
        lv_obj_t *half = s_settings_time_minutes_selected ? row->minute_parts[0]
                                                          : row->hour_parts[0];
        if (half != NULL) return half;
    }
    return row->row;
}

static bool obj_is_or_contains(lv_obj_t *ancestor, lv_obj_t *obj)
{
    for (; obj != NULL; obj = lv_obj_get_parent(obj)) {
        if (obj == ancestor) return true;
    }
    return false;
}

// The row under the tap point, as an index into rows, or -1. The tapped
// object must be the row, inside it, or one of its containers: a title bar
// drawn over a row that has scrolled under it is none of these.
static int row_index_at(const lv_point_t *point, lv_obj_t *tapped,
                        lv_obj_t *const *rows, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        lv_obj_t *row = rows[i];
        if (row == NULL || lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN) ||
            !point_is_on_obj(row, point)) {
            continue;
        }
        if (obj_is_or_contains(row, tapped) || obj_is_or_contains(tapped, row)) {
            return (int)i;
        }
    }
    return -1;
}

// Focus follows a tap (UI-FR-101B): a tap on a settings or game-setup row,
// or on anything inside it, makes that row the encoder's row. The rows are
// not CLICK_FOCUSABLE, so LVGL never marks a second row FOCUSED. CLICKED is
// not sent for a drag that scrolls the list, so scrolling keeps the focus.
static void row_tap_focus_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    lv_indev_t *indev = lv_event_get_user_data(event);
    lv_obj_t *tapped = lv_event_get_param(event);
    if (indev == NULL || tapped == NULL ||
        lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) {
        return;
    }
    lv_point_t point;
    lv_indev_get_point(indev, &point);

    switch (s_active_screen) {
    case SCREEN_ID_SCR_SETTINGS:
    case SCREEN_ID_SCR_SETTINGS_SPEED:
    case SCREEN_ID_SCR_SETTINGS_SIDETONE:
    case SCREEN_ID_SCR_SETTINGS_TIME:
    case SCREEN_ID_SCR_SETTINGS_KEYER:
    case SCREEN_ID_SCR_SETTINGS_DEVICE:
    case SCREEN_ID_SCR_SETTINGS_APPEARANCE:
    case SCREEN_ID_SCR_SETTINGS_PROSIGNS: {
        lv_obj_t *rows[UI_SETTINGS_MAX_ROWS];
        for (size_t i = 0; i < s_setting_row_count; i++) rows[i] = s_setting_rows[i].row;
        int index = row_index_at(&point, tapped, rows, s_setting_row_count);
        if (index < 0 || s_setting_rows[index].read_only) break;
        const setting_row_obj_t *row = &s_setting_rows[index];
        bool minutes = (uint8_t)index == s_settings_encoder_index &&
                       s_settings_time_minutes_selected;
        if (row->type == UI_SETTING_ROW_TIME) {
            // A tap on the hour or minute panel or one of its buttons picks
            // that value; elsewhere on the row keeps the current choice.
            for (size_t i = 0; i < 3U; i++) {
                if (row->minute_parts[i] != NULL &&
                    obj_is_or_contains(row->minute_parts[i], tapped)) minutes = true;
                if (row->hour_parts[i] != NULL &&
                    obj_is_or_contains(row->hour_parts[i], tapped)) minutes = false;
            }
        } else {
            minutes = false;
        }
        s_settings_encoder_index = (uint8_t)index;
        s_settings_time_minutes_selected = minutes;
        encoder_set_focus(settings_focus_current());
        break;
    }
    case SCREEN_ID_SCR_KOCH_GAME_SETUP: {
        lv_obj_t *panels[15];
        for (uint8_t i = 0; i < 15U; i++) panels[i] = koch_panel(i);
        int index = row_index_at(&point, tapped, panels, 15U);
        if (index >= 0 && (uint8_t)index != s_koch_encoder_index) {
            s_koch_encoder_index = (uint8_t)index;
            encoder_set_focus(panels[index]);
        }
        break;
    }
    case SCREEN_ID_SCR_GAME_SETUP:
    case SCREEN_ID_SCR_WORDS_GAME_SETUP: {
        int index = row_index_at(&point, tapped, s_game_setup_rows, s_game_setup_row_count);
        if (index >= 0 && (uint8_t)index != s_game_setup_encoder_index) {
            s_game_setup_encoder_index = (uint8_t)index;
            encoder_set_focus(s_game_setup_rows[index]);
        }
        break;
    }
    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP: {
        int index = -1;
        for (uint8_t i = 0U; i < s_game_setup_row_count; ++i) {
            if (obj_is_or_contains(s_game_setup_controls[i], tapped)) {
                index = (int)i;
                break;
            }
        }
        if (index >= 0 && (uint8_t)index != s_game_setup_encoder_index) {
            s_game_setup_encoder_index = (uint8_t)index;
            copy_call_apply_focus(s_game_setup_rows[index]);
        }
        break;
    }
    default:
        break;
    }
}

static void attach_row_tap_focus_handlers(void)
{
    for (lv_indev_t *indev = lv_indev_get_next(NULL);
         indev != NULL;
         indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) {
            lv_indev_remove_event_cb_with_user_data(indev, row_tap_focus_event_cb, indev);
            lv_indev_add_event_cb(indev, row_tap_focus_event_cb, LV_EVENT_CLICKED, indev);
        }
    }
}

static void toggle_speed_popup(lv_obj_t *button, lv_obj_t *popup)
{
    if (button == NULL || popup == NULL) {
        return;
    }

    bool open = lv_obj_has_flag(popup, LV_OBJ_FLAG_HIDDEN);
    if (open) {
        // Touch is registered after ui_app_init() so bind here as well, when
        // the pointer input device is guaranteed to be available.
        attach_speed_popup_pointer_handlers();
        if (s_open_speed_popup != popup) {
            close_speed_popup();
        }
        lv_obj_t *screen = lv_obj_get_screen(button);
        lv_area_t button_area;

        lv_obj_update_layout(screen);
        lv_obj_get_coords(button, &button_area);
        lv_obj_set_parent(popup, screen);
        lv_obj_set_pos(popup, button_area.x1, button_area.y2 + 1);
        lv_obj_move_foreground(popup);
        s_open_speed_button = button;
        s_open_speed_popup = popup;
        set_hidden(popup, false);
    } else {
        close_speed_popup();
    }
}

static void set_disabled(lv_obj_t *obj, bool disabled)
{
    if (obj == NULL) {
        return;
    }

    if (disabled) {
        lv_obj_add_state(obj, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(obj, LV_STATE_DISABLED);
    }
}

static int32_t clamp_i32(int32_t value, int32_t min_value, int32_t max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static void receive_clear_page(receive_page_t *page)
{
    if (page == NULL) {
        return;
    }

    page->text[0] = '\0';
    page->len = 0;
    page->lines = 1;
    page->line_chars = 0;
}

static bool receive_ensure_pages(void)
{
    if (s_receive_pages != NULL) {
        return true;
    }

    const size_t page_bytes =
        RECEIVE_PAGE_HISTORY_COUNT * sizeof(s_receive_pages[0]);
    s_receive_pages = heap_caps_calloc(RECEIVE_PAGE_HISTORY_COUNT,
                                       sizeof(s_receive_pages[0]),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_receive_pages == NULL) {
        ESP_LOGE(TAG, "No PSRAM for Receive page history (%u bytes)",
                 (unsigned)page_bytes);
        return false;
    }

    ESP_LOGI(TAG, "Receive page PSRAM history allocated: %u bytes",
             (unsigned)page_bytes);
    for (uint8_t i = 0; i < RECEIVE_PAGE_HISTORY_COUNT; i++) {
        receive_clear_page(&s_receive_pages[i]);
    }
    return true;
}

static void receive_display_page(uint8_t page_index)
{
    if (s_receive_pages == NULL || s_receive_page_count == 0U) {
        return;
    }

    if (page_index >= s_receive_page_count) {
        page_index = s_receive_page_count - 1U;
    }
    s_receive_visible_page = page_index;

    if (objects.txt_receive != NULL) {
        char displayed[RECEIVE_PAGE_TEXT_LEN];
        prosign_textarea_set_text(objects.txt_receive,
                                  s_receive_pages[page_index].text,
                                  displayed, sizeof(displayed));
        lv_obj_scroll_to_y(objects.txt_receive, 0, LV_ANIM_OFF);
    }
    s_receive_rendered_page = page_index;
    s_receive_rendered_len = s_receive_pages[page_index].len;
}

static void receive_reset_pages(void)
{
    if (!receive_ensure_pages()) {
        s_receive_page_count = 0;
        s_receive_visible_page = 0;
        s_receive_review_mode = false;
        s_receive_recolor_active = false;
        if (objects.txt_receive != NULL) {
            char displayed[1];
            prosign_textarea_set_text(objects.txt_receive, "",
                                      displayed, sizeof(displayed));
        }
        update_scrollbar(&s_scroll_receive);
        return;
    }

    for (uint8_t i = 0; i < RECEIVE_PAGE_HISTORY_COUNT; i++) {
        receive_clear_page(&s_receive_pages[i]);
    }

    s_receive_page_count = 1;
    s_receive_visible_page = 0;
    s_receive_review_mode = false;
    s_receive_recolor_active = false;
    receive_display_page(0);
    update_scrollbar(&s_scroll_receive);
}

static receive_page_t *receive_latest_page(void)
{
    if (s_receive_page_count == 0U) {
        receive_reset_pages();
    }

    if (s_receive_pages == NULL || s_receive_page_count == 0U) {
        return NULL;
    }

    return &s_receive_pages[s_receive_page_count - 1U];
}

static void receive_start_new_page(void)
{
    if (!receive_ensure_pages()) {
        return;
    }

    if (s_receive_page_count < RECEIVE_PAGE_HISTORY_COUNT) {
        receive_clear_page(&s_receive_pages[s_receive_page_count]);
        s_receive_page_count++;
    } else {
        memmove(&s_receive_pages[0],
                &s_receive_pages[1],
                sizeof(s_receive_pages[0]) * (RECEIVE_PAGE_HISTORY_COUNT - 1U));
        receive_clear_page(&s_receive_pages[RECEIVE_PAGE_HISTORY_COUNT - 1U]);
        if (s_receive_visible_page > 0U) {
            s_receive_visible_page--;
        }
    }
    s_receive_rendered_len = SIZE_MAX;
}

static void receive_append_stored_char(char ch, bool printable)
{
    receive_page_t *page = receive_latest_page();
    if (page == NULL) {
        return;
    }

    if (printable &&
        ch == '\n' &&
        page->lines >= RECEIVE_PAGE_VISIBLE_LINES) {
        receive_start_new_page();
        return;
    }

    if (printable &&
        ch == ' ' &&
        page->line_chars >= RECEIVE_PAGE_LINE_CHARS) {
        receive_append_stored_char('\n', true);
        return;
    }

    if (printable &&
        ch != '\n' &&
        page->line_chars >= RECEIVE_PAGE_LINE_CHARS) {
        receive_append_stored_char('\n', true);
        page = receive_latest_page();
        if (page == NULL) {
            return;
        }
    }

    if (page->len >= (RECEIVE_PAGE_TEXT_LEN - 2U)) {
        receive_start_new_page();
        page = receive_latest_page();
        if (page == NULL) {
            return;
        }
    }

    page->text[page->len++] = ch;
    page->text[page->len] = '\0';
    if (!printable) {
        return;
    }

    if (ch == '\n') {
        if (page->lines < UINT8_MAX) {
            page->lines++;
        }
        page->line_chars = 0;
    } else if (page->line_chars < UINT8_MAX) {
        page->line_chars++;
    }
}

static void receive_append_char(char ch)
{
    receive_append_stored_char(ch, true);
}

static bool receive_text_starts_recolor(const char *text)
{
    if (text == NULL || text[0] != '#') {
        return false;
    }

    for (size_t i = 1; i <= 6U; i++) {
        char ch = text[i];
        bool hex = (ch >= '0' && ch <= '9') ||
                   (ch >= 'A' && ch <= 'F') ||
                   (ch >= 'a' && ch <= 'f');
        if (!hex) {
            return false;
        }
    }

    return text[7] == ' ';
}

static void receive_append_paged_text(const char *text)
{
    if (text == NULL || text[0] == '\0') {
        return;
    }

    uint8_t old_page_count = s_receive_page_count;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '#' && s_receive_recolor_active) {
            receive_append_stored_char(*p, false);
            s_receive_recolor_active = false;
            continue;
        }

        if (*p == '#' && receive_text_starts_recolor(p)) {
            for (size_t i = 0; i < 8U; i++) {
                receive_append_stored_char(p[i], false);
            }
            p += 7U;
            s_receive_recolor_active = true;
            continue;
        }

        receive_append_char(*p);
    }

    if (!s_receive_review_mode && s_receive_page_count > 0U) {
        uint8_t latest_page = s_receive_page_count - 1U;
        receive_page_t *page =
            s_receive_pages != NULL ? &s_receive_pages[latest_page] : NULL;
        if (objects.txt_receive != NULL &&
            page != NULL &&
            s_receive_visible_page == latest_page &&
            s_receive_rendered_page == latest_page &&
            s_receive_rendered_len <= page->len) {
            char displayed[RECEIVE_PAGE_TEXT_LEN];
            prosign_textarea_set_text(objects.txt_receive, page->text,
                                      displayed, sizeof(displayed));
            lv_obj_scroll_to_y(objects.txt_receive, 0, LV_ANIM_OFF);
            s_receive_rendered_len = page->len;
        } else {
            receive_display_page(latest_page);
        }
    }
    if (old_page_count != s_receive_page_count || s_receive_review_mode) {
        update_scrollbar(&s_scroll_receive);
    }
}

static void receive_recolor_last_word(void)
{
    if (s_receive_page_count == 0U) {
        return;
    }

    receive_page_t *page = receive_latest_page();
    if (page == NULL || page->len == 0U) {
        return;
    }

    size_t end = page->len;
    while (end > 0U &&
           (page->text[end - 1U] == ' ' || page->text[end - 1U] == '\n')) {
        end--;
    }
    if (end == 0U) {
        return;
    }

    size_t start = end;
    while (start > 0U &&
           page->text[start - 1U] != ' ' &&
           page->text[start - 1U] != '\n') {
        start--;
    }

    char prefix[UI_PALETTE_MARKUP_SIZE];
    ui_palette_markup(COLOR_ID_RED, prefix);
    static const char suffix[] = "#";
    size_t prefix_len = UI_PALETTE_MARKUP_LEN;
    size_t suffix_len = sizeof(suffix) - 1U;
    size_t extra_len = prefix_len + suffix_len;
    if (page->len + extra_len >= sizeof(page->text)) {
        return;
    }

    memmove(&page->text[start + prefix_len],
            &page->text[start],
            page->len - start + 1U);
    memcpy(&page->text[start], prefix, prefix_len);
    page->len += prefix_len;
    end += prefix_len;

    memmove(&page->text[end + suffix_len],
            &page->text[end],
            page->len - end + 1U);
    memcpy(&page->text[end], suffix, suffix_len);
    page->len += suffix_len;

    uint8_t latest_page = s_receive_page_count - 1U;
    if (!s_receive_review_mode || s_receive_visible_page == latest_page) {
        receive_display_page(latest_page);
    }
}

static int32_t receive_virtual_max(void)
{
    return s_receive_page_count > 0U ? (int32_t)s_receive_page_count - 1 : 0;
}

static int32_t receive_virtual_pos(void)
{
    return (int32_t)s_receive_visible_page;
}

static void receive_set_virtual_pos(int32_t pos)
{
    int32_t max_pos = receive_virtual_max();
    receive_display_page((uint8_t)clamp_i32(pos, 0, max_pos));
}

static uint8_t wifi_page_count(void)
{
    if (!s_wifi_model.enabled || s_wifi_model.network_count == 0U) {
        return 0;
    }
    return (uint8_t)((s_wifi_model.network_count + 4U) / 5U);
}

static int32_t wifi_virtual_max(void)
{
    uint8_t pages = wifi_page_count();
    return pages > 0U ? (int32_t)pages - 1 : 0;
}

static int32_t wifi_virtual_pos(void)
{
    return (int32_t)s_wifi_page_index;
}

static const lv_img_dsc_t *wifi_signal_icon(uint8_t level, bool dark)
{
    switch (level) {
    case 3:
        return dark ? &img_icon_wifi_3_dark : &img_icon_wifi_3;
    case 2:
        return dark ? &img_icon_wifi_2_dark : &img_icon_wifi_2;
    case 1:
    default:
        return dark ? &img_icon_wifi_1_dark : &img_icon_wifi_1;
    }
}

static lv_obj_t *wifi_forget_button(uint8_t row)
{
    switch (row) {
    case 0: return objects.wgt_ssid_1__btn_forget_network;
    case 1: return objects.wgt_ssid_2__btn_forget_network;
    case 2: return objects.wgt_ssid_3__btn_forget_network;
    case 3: return objects.wgt_ssid_4__btn_forget_network;
    case 4: return objects.wgt_ssid_5__btn_forget_network;
    default: return NULL;
    }
}

static lv_obj_t *wifi_status_container(uint8_t row)
{
    switch (row) {
    case 0: return objects.wgt_ssid_1__ctn_connection_status;
    case 1: return objects.wgt_ssid_2__ctn_connection_status;
    case 2: return objects.wgt_ssid_3__ctn_connection_status;
    case 3: return objects.wgt_ssid_4__ctn_connection_status;
    case 4: return objects.wgt_ssid_5__ctn_connection_status;
    default: return NULL;
    }
}

static void wifi_hide_forget_buttons(void)
{
    for (uint8_t i = 0; i < 5U; i++) {
        set_hidden(wifi_forget_button(i), true);
    }
    s_wifi_forget_row = -1;
}

static void wifi_render_rows(void)
{
    // Model changed: cancel any revealed in-row forget button.
    wifi_hide_forget_buttons();

    lv_obj_t *rows[5] = {
        objects.wgt_ssid_1,
        objects.wgt_ssid_2,
        objects.wgt_ssid_3,
        objects.wgt_ssid_4,
        objects.wgt_ssid_5,
    };
    lv_obj_t *panels[5] = {
        objects.wgt_ssid_1__pnl_wifi_network,
        objects.wgt_ssid_2__pnl_wifi_network,
        objects.wgt_ssid_3__pnl_wifi_network,
        objects.wgt_ssid_4__pnl_wifi_network,
        objects.wgt_ssid_5__pnl_wifi_network,
    };
    lv_obj_t *icons[5] = {
        objects.wgt_ssid_1__img_signal_strength,
        objects.wgt_ssid_2__img_signal_strength,
        objects.wgt_ssid_3__img_signal_strength,
        objects.wgt_ssid_4__img_signal_strength,
        objects.wgt_ssid_5__img_signal_strength,
    };
    lv_obj_t *ssid_labels[5] = {
        objects.wgt_ssid_1__lbl_wifi_ssid,
        objects.wgt_ssid_2__lbl_wifi_ssid,
        objects.wgt_ssid_3__lbl_wifi_ssid,
        objects.wgt_ssid_4__lbl_wifi_ssid,
        objects.wgt_ssid_5__lbl_wifi_ssid,
    };
    lv_obj_t *status_containers[5] = {
        objects.wgt_ssid_1__ctn_connection_status,
        objects.wgt_ssid_2__ctn_connection_status,
        objects.wgt_ssid_3__ctn_connection_status,
        objects.wgt_ssid_4__ctn_connection_status,
        objects.wgt_ssid_5__ctn_connection_status,
    };
    lv_obj_t *status_labels[5] = {
        objects.wgt_ssid_1__lbl_connection_status,
        objects.wgt_ssid_2__lbl_connection_status,
        objects.wgt_ssid_3__lbl_connection_status,
        objects.wgt_ssid_4__lbl_connection_status,
        objects.wgt_ssid_5__lbl_connection_status,
    };

    uint8_t start = (uint8_t)(s_wifi_page_index * 5U);
    for (uint8_t i = 0; i < 5U; i++) {
        uint8_t index = (uint8_t)(start + i);
        bool visible = s_wifi_model.enabled && index < s_wifi_model.network_count;
        set_hidden(rows[i], !visible);
        if (!visible) {
            // Rows are reused as the page changes. Clear scan-only styling so
            // a later network never inherits the previous row's state.
            set_disabled(ssid_labels[i], false);
            set_disabled(status_labels[i], false);
            continue;
        }

        const ui_wifi_network_t *network = &s_wifi_model.networks[index];
        // Scan results other than the active connection are a cached snapshot
        // until the scan completes. Keep the rows in place to avoid layout
        // movement, but use the EEZ-defined disabled label styles to signal
        // that their displayed information may temporarily be stale.
        bool scan_result_stale = s_wifi_model.scanning && !network->connected;
        set_disabled(ssid_labels[i], scan_result_stale);
        set_disabled(status_labels[i], scan_result_stale);

        if (icons[i] != NULL) {
            lv_image_set_src(icons[i],
                             wifi_signal_icon(network->signal_level, false));
        }
        if (ssid_labels[i] != NULL) {
            lv_label_set_text(ssid_labels[i], network->ssid);
        }

        bool show_status = network->status[0] != '\0';
        set_hidden(status_containers[i], !show_status);
        if (status_labels[i] != NULL && show_status) {
            lv_label_set_text(status_labels[i], network->status);
        }

        if (panels[i] != NULL) {
            if (network->connected) {
                lv_obj_add_state(panels[i], LV_STATE_CHECKED);
            } else {
                lv_obj_remove_state(panels[i], LV_STATE_CHECKED);
            }
        }
    }
}

static void wifi_set_virtual_pos(int32_t pos)
{
    int32_t max_pos = wifi_virtual_max();
    s_wifi_page_index = (uint8_t)clamp_i32(pos, 0, max_pos);
    wifi_render_rows();
}

static int32_t scrollbar_max_scroll(const ui_scrollbar_binding_t *bar)
{
    int32_t top;
    int32_t bottom;

    if (bar == NULL) {
        return 0;
    }
    if (bar->get_virtual_max != NULL) {
        return bar->get_virtual_max();
    }
    if (bar->content == NULL) {
        return 0;
    }

    top = lv_obj_get_scroll_top(bar->content);
    bottom = lv_obj_get_scroll_bottom(bar->content);
    if (top < 0) {
        top = 0;
    }
    if (bottom < 0) {
        bottom = 0;
    }
    return top + bottom;
}

static int32_t scrollbar_knob_y(int32_t track_y,
                                int32_t travel,
                                int32_t current,
                                int32_t max_scroll)
{
    if (travel <= 0 || max_scroll <= 0) {
        return track_y;
    }

    return track_y +
           (int32_t)(((int64_t)current * travel + max_scroll / 2) /
                     max_scroll);
}

static int32_t scrollbar_pos_from_knob_offset(int32_t knob_offset,
                                               int32_t travel,
                                               int32_t max_scroll)
{
    if (travel <= 0 || max_scroll <= 0) {
        return 0;
    }

    knob_offset = clamp_i32(knob_offset, 0, travel);
    return (int32_t)(((int64_t)knob_offset * max_scroll + travel / 2) /
                     travel);
}

static void update_scrollbar(ui_scrollbar_binding_t *bar)
{
    if (bar == NULL || bar->content == NULL || bar->container == NULL ||
        bar->page_up == NULL || bar->page_down == NULL || bar->track == NULL ||
        bar->knob == NULL) {
        return;
    }

    lv_obj_update_layout(bar->content);
    lv_obj_update_layout(bar->container);

    int32_t max_scroll = scrollbar_max_scroll(bar);
    int32_t current = bar->get_virtual_pos != NULL ?
                      bar->get_virtual_pos() :
                      lv_obj_get_scroll_top(bar->content);
    current = clamp_i32(current, 0, max_scroll);

    bool useful = max_scroll > 0;
    bool can_scroll_up = useful && current > 0;
    bool can_scroll_down = useful && current < max_scroll;
    // DISABLED is the only "can't be operated" look. A page arrow that can
    // scroll shows its default state, from stl_button_up_scroll or
    // stl_button_down_scroll; FOCUSED stays focus only, because LVGL removes
    // it when a tap focuses another object.
    set_disabled(bar->container, !useful);
    set_disabled(bar->page_up, !can_scroll_up);
    set_disabled(bar->page_down, !can_scroll_down);
    set_disabled(bar->track, !useful);
    set_disabled(bar->knob, !useful);
    set_hidden(bar->knob, !useful);
    if (bar->hide_when_unused) {
        set_hidden(bar->container, !useful);
        lv_obj_update_layout(lv_obj_get_parent(bar->container));
    }

    if (!useful) {
        return;
    }

    lv_area_t track_area;
    lv_area_t knob_parent_area;
    lv_obj_get_coords(bar->track, &track_area);
    lv_obj_get_coords(lv_obj_get_parent(bar->knob), &knob_parent_area);

    int32_t track_y = track_area.y1 - knob_parent_area.y1;
    int32_t track_h = lv_area_get_height(&track_area);
    int32_t knob_h = lv_obj_get_height(bar->knob);
    int32_t travel = track_h - knob_h;
    if (travel < 0) {
        travel = 0;
    }

    int32_t knob_y = scrollbar_knob_y(track_y, travel, current, max_scroll);

    lv_obj_set_y(bar->knob, knob_y);
    lv_obj_move_foreground(bar->knob);
}

static void update_all_scrollbars(void)
{
    update_scrollbar(&s_scroll_settings);
    update_scrollbar(&s_scroll_settings_speed);
    update_scrollbar(&s_scroll_settings_sidetone);
    update_scrollbar(&s_scroll_settings_time);
    update_scrollbar(&s_scroll_settings_keyer);
    update_scrollbar(&s_scroll_settings_device);
    update_scrollbar(&s_scroll_settings_appearance);
    update_scrollbar(&s_scroll_settings_prosigns);
    update_scrollbar(&s_scroll_send_practice);
    update_scrollbar(&s_scroll_receive);
    update_scrollbar(&s_scroll_game_setup);
    update_scrollbar(&s_scroll_words_game_setup);
    update_scrollbar(&s_scroll_qso_game_setup);
    update_scrollbar(&s_scroll_qso_game);
    update_scrollbar(&s_scroll_callsign_game_setup);
    update_scrollbar(&s_scroll_wifi_networks);
    update_scrollbar(&s_scroll_wifi_details);
    update_scrollbar(&s_scroll_file_manager);
    update_scrollbar(&s_scroll_receive_book);
    update_scrollbar(&s_scroll_tts_test);
}

static void scrollbar_scroll_to(ui_scrollbar_binding_t *bar, int32_t y)
{
    if (bar == NULL) {
        return;
    }

    int32_t clamped = clamp_i32(y, 0, scrollbar_max_scroll(bar));
    if (bar->set_virtual_pos != NULL) {
        bar->set_virtual_pos(clamped);
    } else if (bar->content != NULL) {
        lv_obj_scroll_to_y(bar->content, clamped, LV_ANIM_OFF);
        if (bar == &s_scroll_send_practice) {
            send_practice_pin_cursor_in_view();
        }
    }
    update_scrollbar(bar);
}

static void scrollbar_page(ui_scrollbar_binding_t *bar, int32_t direction)
{
    if (bar == NULL || direction == 0) {
        return;
    }

    if (bar == &s_scroll_receive_book) {
        ui_app_action_event_t action = {
            .action = UI_APP_ACTION_RECEIVE_BOOK_PEEK_PAGE_DELTA,
            .data.receive_book.value = direction > 0 ? 1 : -1,
        };
        invoke_action(&action);
        return;
    }

    int32_t page = 1;
    int32_t current = bar->get_virtual_pos != NULL ?
                      bar->get_virtual_pos() :
                      (bar->content != NULL ? lv_obj_get_scroll_top(bar->content) : 0);

    if (bar->get_virtual_pos == NULL && bar->content != NULL) {
        page = lv_obj_get_height(bar->content) - 32;
    }
    if (page < 64) {
        page = bar->get_virtual_pos != NULL ? 1 : 64;
    }

    scrollbar_scroll_to(bar, current + (direction > 0 ? page : -page));
}

static void scrollbar_content_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_SCROLL || code == LV_EVENT_SIZE_CHANGED ||
        code == LV_EVENT_CHILD_CHANGED) {
        update_scrollbar((ui_scrollbar_binding_t *)lv_event_get_user_data(event));
    }
}

static void scrollbar_page_up_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        scrollbar_page((ui_scrollbar_binding_t *)lv_event_get_user_data(event), -1);
    }
}

static void scrollbar_page_down_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        scrollbar_page((ui_scrollbar_binding_t *)lv_event_get_user_data(event), 1);
    }
}

static void scrollbar_track_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    ui_scrollbar_binding_t *bar =
        (ui_scrollbar_binding_t *)lv_event_get_user_data(event);
    if (bar == NULL || bar->knob == NULL) {
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) {
        return;
    }

    lv_point_t point;
    lv_area_t knob_area;
    lv_indev_get_point(indev, &point);
    lv_obj_get_coords(bar->knob, &knob_area);

    int32_t knob_center = knob_area.y1 + lv_area_get_height(&knob_area) / 2;
    scrollbar_page(bar, point.y >= knob_center ? 1 : -1);
}

static void scrollbar_set_knob_pause(ui_scrollbar_binding_t *bar, bool paused)
{
    if (bar == NULL || !bar->pause_receive_on_knob) {
        return;
    }

    if (paused == bar->knob_pause_active) {
        return;
    }

    bar->knob_pause_active = paused;
    s_receive_review_mode = paused;
    invoke_simple_action(paused ? UI_APP_ACTION_RECEIVE_PAUSE :
                                  UI_APP_ACTION_RECEIVE_RESUME);

    if (!paused && s_receive_page_count > 0U) {
        receive_display_page(s_receive_page_count - 1U);
        update_scrollbar(&s_scroll_receive);
    }
}

static void scrollbar_knob_event_cb(lv_event_t *event)
{
    ui_scrollbar_binding_t *bar =
        (ui_scrollbar_binding_t *)lv_event_get_user_data(event);
    lv_event_code_t code = lv_event_get_code(event);

    if (bar == NULL || bar->content == NULL || bar->track == NULL || bar->knob == NULL) {
        return;
    }

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        scrollbar_set_knob_pause(bar, false);
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL) {
        return;
    }

    lv_point_t point;
    lv_indev_get_point(indev, &point);

    if (code == LV_EVENT_PRESSED) {
        lv_area_t knob_area;
        lv_obj_get_coords(bar->knob, &knob_area);
        bar->drag_pointer_offset_y = clamp_i32(
            point.y - knob_area.y1, 0, lv_area_get_height(&knob_area) - 1);
        scrollbar_set_knob_pause(bar, true);
        return;
    }

    if (code != LV_EVENT_PRESSING) {
        return;
    }

    lv_area_t track_area;
    lv_obj_get_coords(bar->track, &track_area);
    int32_t track_h = lv_area_get_height(&track_area);
    int32_t knob_h = lv_obj_get_height(bar->knob);
    int32_t travel = track_h - knob_h;
    int32_t max_scroll = scrollbar_max_scroll(bar);
    if (travel <= 0 || max_scroll <= 0) {
        return;
    }

    int32_t knob_offset = point.y - bar->drag_pointer_offset_y - track_area.y1;
    scrollbar_scroll_to(
        bar, scrollbar_pos_from_knob_offset(knob_offset, travel, max_scroll));
}

static void configure_scrollbar_binding(ui_scrollbar_binding_t *bar,
                                        lv_obj_t *content,
                                        lv_obj_t *container,
                                        lv_obj_t *page_up,
                                        lv_obj_t *page_down,
                                        lv_obj_t *track,
                                        lv_obj_t *knob,
                                        bool pause_receive_on_knob,
                                        int32_t (*get_virtual_max)(void),
                                        int32_t (*get_virtual_pos)(void),
                                        void (*set_virtual_pos)(int32_t pos))
{
    if (bar == NULL || content == NULL || container == NULL ||
        page_up == NULL || page_down == NULL || track == NULL || knob == NULL) {
        return;
    }

    *bar = (ui_scrollbar_binding_t) {
        .content = content,
        .container = container,
        .page_up = page_up,
        .page_down = page_down,
        .track = track,
        .knob = knob,
        .drag_pointer_offset_y = 0,
        .pause_receive_on_knob = pause_receive_on_knob,
        .knob_pause_active = false,
        .get_virtual_max = get_virtual_max,
        .get_virtual_pos = get_virtual_pos,
        .set_virtual_pos = set_virtual_pos,
    };

    lv_obj_add_flag(page_up, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(page_down, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(track, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(knob, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    /* The wgt_scroll_bar template already clears the knob's scroll flags. */
    lv_obj_remove_flag(knob, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_remove_state(page_up, LV_STATE_PRESSED);
    lv_obj_remove_state(page_down, LV_STATE_PRESSED);
    lv_obj_set_style_align(knob, LV_ALIGN_TOP_MID, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_event_cb(content, scrollbar_content_event_cb, LV_EVENT_ALL, bar);
    lv_obj_add_event_cb(page_up, scrollbar_page_up_event_cb, LV_EVENT_CLICKED, bar);
    lv_obj_add_event_cb(page_down, scrollbar_page_down_event_cb, LV_EVENT_CLICKED, bar);
    lv_obj_add_event_cb(track, scrollbar_track_event_cb, LV_EVENT_CLICKED, bar);
    lv_obj_add_event_cb(knob, scrollbar_knob_event_cb, LV_EVENT_PRESSED, bar);
    lv_obj_add_event_cb(knob, scrollbar_knob_event_cb, LV_EVENT_PRESSING, bar);
    lv_obj_add_event_cb(knob, scrollbar_knob_event_cb, LV_EVENT_RELEASED, bar);
    lv_obj_add_event_cb(knob, scrollbar_knob_event_cb, LV_EVENT_PRESS_LOST, bar);
    update_scrollbar(bar);
}

static file_row_refs_t file_row_refs(uint8_t row)
{
    switch (row) {
    case 0:
        return (file_row_refs_t) {
            objects.wgt_file_1,
            objects.wgt_file_1__pnl_file,
            objects.wgt_file_1__img_file_type,
            objects.wgt_file_1__pnl_file_name,
            objects.wgt_file_1__lbl_file_name,
            objects.wgt_file_1__img_status,
        };
    case 1:
        return (file_row_refs_t) {
            objects.wgt_file_2,
            objects.wgt_file_2__pnl_file,
            objects.wgt_file_2__img_file_type,
            objects.wgt_file_2__pnl_file_name,
            objects.wgt_file_2__lbl_file_name,
            objects.wgt_file_2__img_status,
        };
    case 2:
        return (file_row_refs_t) {
            objects.wgt_file_3,
            objects.wgt_file_3__pnl_file,
            objects.wgt_file_3__img_file_type,
            objects.wgt_file_3__pnl_file_name,
            objects.wgt_file_3__lbl_file_name,
            objects.wgt_file_3__img_status,
        };
    case 3:
        return (file_row_refs_t) {
            objects.wgt_file_4,
            objects.wgt_file_4__pnl_file,
            objects.wgt_file_4__img_file_type,
            objects.wgt_file_4__pnl_file_name,
            objects.wgt_file_4__lbl_file_name,
            objects.wgt_file_4__img_status,
        };
    case 4:
        return (file_row_refs_t) {
            objects.wgt_file_5,
            objects.wgt_file_5__pnl_file,
            objects.wgt_file_5__img_file_type,
            objects.wgt_file_5__pnl_file_name,
            objects.wgt_file_5__lbl_file_name,
            objects.wgt_file_5__img_status,
        };
    default:
        return (file_row_refs_t) { 0 };
    }
}

static bool file_manager_uses_virtual_root(void)
{
    return !s_file_picker.active || s_file_picker.virtual_root;
}

static const char *file_manager_fixed_root(void)
{
    return s_file_picker.active && !s_file_picker.virtual_root ?
           s_file_picker.root : NULL;
}

static bool file_manager_at_root(void)
{
    const char *root = file_manager_fixed_root();
    return file_manager_uses_virtual_root() ?
           s_file_current_path[0] == '\0' :
           root != NULL && strcmp(s_file_current_path, root) == 0;
}

static bool file_manager_path_is_within(const char *path, const char *root)
{
    if (path == NULL || root == NULL) return false;
    size_t root_len = strlen(root);
    return strcmp(path, root) == 0 ||
           (strncmp(path, root, root_len) == 0 && path[root_len] == '/');
}

static const char *file_manager_mount_root(const char *path)
{
    if (file_manager_path_is_within(path, "/sdcard")) return "/sdcard";
    if (file_manager_path_is_within(path, "/spiflash")) return "/spiflash";
    return NULL;
}

static const char *file_manager_mount_label(const char *mount_root)
{
    if (mount_root == NULL) return "Storage";
    if (strcmp(mount_root, "/sdcard") == 0) return "SD Card";
    if (strcmp(mount_root, "/spiflash") == 0) return "Internal Storage";
    return mount_root;
}

// Picker filter: hide files whose extension is not in the allowed list.
static bool file_picker_ext_match(const char *name)
{
    if (!s_file_picker.active || s_file_picker.exts == NULL) {
        return true;
    }
    const char *dot = strrchr(name, '.');
    if (dot == NULL) {
        return false;
    }
    for (const char *const *ext = s_file_picker.exts; *ext != NULL; ext++) {
        if (strcasecmp(dot, *ext) == 0) {
            return true;
        }
    }
    return false;
}

static void file_manager_join_path(char *dst, size_t dst_len,
                                   const char *dir, const char *name)
{
    if (dst == NULL || dst_len == 0 || dir == NULL || name == NULL) {
        return;
    }
    dst[0] = '\0';
    if (strcmp(dir, "/") == 0) {
        strlcpy(dst, "/", dst_len);
        strlcat(dst, name, dst_len);
    } else {
        strlcpy(dst, dir, dst_len);
        strlcat(dst, "/", dst_len);
        strlcat(dst, name, dst_len);
    }
}

static int file_manager_entry_compare(const file_manager_entry_t *a,
                                      const file_manager_entry_t *b)
{
    if (a->type == FILE_ROW_BACK && b->type != FILE_ROW_BACK) {
        return -1;
    }
    if (b->type == FILE_ROW_BACK && a->type != FILE_ROW_BACK) {
        return 1;
    }
    if (a->type != b->type) {
        if (a->type == FILE_ROW_FOLDER) return -1;
        if (b->type == FILE_ROW_FOLDER) return 1;
    }
    return strcasecmp(a->name, b->name);
}

static bool file_manager_ensure_entry_cache(void)
{
    if (s_file_entries != NULL) {
        return true;
    }

    const size_t entry_bytes =
        FILE_MANAGER_MAX_ENTRIES * sizeof(s_file_entries[0]);
    s_file_entries = heap_caps_calloc(FILE_MANAGER_MAX_ENTRIES,
                                      sizeof(s_file_entries[0]),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_file_entries == NULL) {
        ESP_LOGE(TAG, "File manager cannot allocate %u byte PSRAM entry cache",
                 (unsigned)entry_bytes);
        return false;
    }

    ESP_LOGI(TAG, "File manager PSRAM entry cache allocated: %u bytes",
             (unsigned)entry_bytes);
    return true;
}

static void file_manager_insert_entry(const file_manager_entry_t *entry)
{
    if (entry == NULL || s_file_entries == NULL ||
        s_file_entry_count >= FILE_MANAGER_MAX_ENTRIES) {
        return;
    }

    uint8_t pos = s_file_entry_count;
    while (pos > 0 &&
           file_manager_entry_compare(entry, &s_file_entries[pos - 1]) < 0) {
        s_file_entries[pos] = s_file_entries[pos - 1];
        pos--;
    }
    s_file_entries[pos] = *entry;
    s_file_entry_count++;
}

static void file_manager_load_directory(void)
{
    s_file_entry_count = 0;
    s_file_selected_index = -1;
    s_file_selected_path[0] = '\0';

    if (!file_manager_ensure_entry_cache()) {
        return;
    }

    if (file_manager_uses_virtual_root() &&
        s_file_current_path[0] == '\0') {
        static const struct {
            const char *label;
            const char *path;
        } mounts[] = {
            { "SD Card", "/sdcard" },
            { "Internal Storage", "/spiflash" },
        };
        for (size_t i = 0; i < sizeof(mounts) / sizeof(mounts[0]); i++) {
            struct stat st;
            bool available =
                stat(mounts[i].path, &st) == 0 && S_ISDIR(st.st_mode);
            file_manager_entry_t entry = {
                .type = FILE_ROW_STORAGE,
                .available = available,
            };
            snprintf(entry.name, sizeof(entry.name), "%s%s",
                     mounts[i].label, available ? "" : " unavailable");
            strlcpy(entry.path, mounts[i].path, sizeof(entry.path));
            s_file_entries[s_file_entry_count++] = entry;
        }
        return;
    }

    if (!file_manager_at_root()) {
        file_manager_entry_t back = {
            .type = FILE_ROW_BACK,
            .name = "Back...",
        };
        s_file_entries[s_file_entry_count++] = back;
    }

    DIR *dir = opendir(s_file_current_path);
    if (dir == NULL) {
        ESP_LOGW(TAG, "File manager cannot open %s", s_file_current_path);
        if (s_file_entry_count == 0) {
            const char *mount = file_manager_mount_root(s_file_current_path);
            file_manager_entry_t empty = {
                .type = FILE_ROW_EMPTY,
            };
            snprintf(empty.name, sizeof(empty.name), "%s unavailable",
                     file_manager_mount_label(mount));
            s_file_entries[s_file_entry_count++] = empty;
        }
        return;
    }

    const char *listing_mount = file_manager_mount_root(s_file_current_path);
    const bool listing_sd = listing_mount != NULL &&
                            strcmp(listing_mount, "/sdcard") == 0;
    const bool listing_sd_root = listing_sd &&
                                 strcmp(s_file_current_path, "/sdcard") == 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL &&
           s_file_entry_count < FILE_MANAGER_MAX_ENTRIES) {
        if ((listing_sd &&
             !storage_entry_visible(ent->d_name, listing_sd_root)) ||
            (!listing_sd &&
             (ent->d_name[0] == '\0' ||
              strcmp(ent->d_name, ".") == 0 ||
              strcmp(ent->d_name, "..") == 0))) {
            continue;
        }

        char full_path[FILE_MANAGER_PATH_LEN];
        file_manager_join_path(full_path, sizeof(full_path),
                               s_file_current_path, ent->d_name);

        struct stat st;
        if (stat(full_path, &st) != 0) {
            continue;
        }

        file_manager_entry_t entry = { 0 };
        entry.type = S_ISDIR(st.st_mode) ? FILE_ROW_FOLDER : FILE_ROW_FILE;
        if (entry.type == FILE_ROW_FILE) {
            if (!file_picker_ext_match(ent->d_name)) {
                continue;
            }
            entry.size_bytes = (uint32_t)st.st_size;
        }
        strlcpy(entry.name, ent->d_name, sizeof(entry.name));
        file_manager_insert_entry(&entry);
    }
    closedir(dir);

    if (s_file_entry_count == 0) {
        file_manager_entry_t empty = {
            .type = FILE_ROW_EMPTY,
            .name = "No files found",
        };
        s_file_entries[s_file_entry_count++] = empty;
    }
}

static int32_t file_manager_virtual_max(void)
{
    if (s_file_entry_count <= FILE_MANAGER_VISIBLE_ROWS) {
        return 0;
    }
    return (int32_t)((s_file_entry_count - 1U) / FILE_MANAGER_VISIBLE_ROWS);
}

static int32_t file_manager_virtual_pos(void)
{
    return s_file_page_index;
}

static void file_manager_set_virtual_pos(int32_t pos)
{
    int32_t max_pos = file_manager_virtual_max();
    s_file_page_index = (uint8_t)clamp_i32(pos, 0, max_pos);
    file_manager_render_rows();
}

static void configure_file_manager_scrollbar(void)
{
    configure_scrollbar_binding(&s_scroll_file_manager,
                                objects.ctn_files,
                                objects.wgt_scroll_bar_file_manager__ctn_scroll_bar,
                                objects.wgt_scroll_bar_file_manager__btn_page_up,
                                objects.wgt_scroll_bar_file_manager__btn_page_down,
                                objects.wgt_scroll_bar_file_manager__pnl_scroll_track,
                                objects.wgt_scroll_bar_file_manager__btn_knob,
                                false,
                                file_manager_virtual_max,
                                file_manager_virtual_pos,
                                file_manager_set_virtual_pos);
}

static void file_manager_path_parent(void)
{
    if (file_manager_at_root()) {
        return;
    }

    const char *root = file_manager_fixed_root();
    if (file_manager_uses_virtual_root()) {
        root = file_manager_mount_root(s_file_current_path);
        if (root == NULL) {
            s_file_current_path[0] = '\0';
            return;
        }
        if (strcmp(s_file_current_path, root) == 0) {
            s_file_current_path[0] = '\0';
            return;
        }
    }

    char *slash = strrchr(s_file_current_path, '/');
    if (slash == NULL || slash == s_file_current_path) {
        if (root != NULL) {
            strlcpy(s_file_current_path, root, sizeof(s_file_current_path));
        }
        return;
    }
    *slash = '\0';
    // Never rise above the configured root (UI-TC-050 confinement).
    if (root != NULL &&
        !file_manager_path_is_within(s_file_current_path, root)) {
        strlcpy(s_file_current_path, root, sizeof(s_file_current_path));
    }
}

static void file_manager_update_path_label(void)
{
    if (objects.lbl_file_path == NULL) {
        return;
    }

    lv_label_set_recolor(objects.lbl_file_path, true);

    char accent[UI_PALETTE_MARKUP_SIZE];
    ui_palette_markup(COLOR_ID_YELLOW_TEXT, accent);
    if (s_file_current_path[0] == '\0') {
        char storage[UI_PALETTE_MARKUP_SIZE + 8];
        snprintf(storage, sizeof(storage), "%sSTORAGE#", accent);
        lv_label_set_text(objects.lbl_file_path, storage);
        return;
    }

    const char *mount = file_manager_mount_root(s_file_current_path);
    const char *mount_label = file_manager_mount_label(mount);
    const char *relative = mount != NULL ?
                           s_file_current_path + strlen(mount) :
                           s_file_current_path;
    while (*relative == '/') relative++;

    char tmp[FILE_MANAGER_PATH_LEN];
    strlcpy(tmp, relative, sizeof(tmp));

    const char *parts[8];
    uint8_t count = 0;
    char *saveptr = NULL;
    for (char *tok = strtok_r(tmp, "/", &saveptr);
         tok != NULL && count < 8;
         tok = strtok_r(NULL, "/", &saveptr)) {
        parts[count++] = tok;
    }

    char label[FILE_MANAGER_PATH_LEN + 32] = { 0 };
    if (count == 0) {
        snprintf(label, sizeof(label), "%s%s#", accent, mount_label);
    } else {
        strlcpy(label, mount_label, sizeof(label));
        strlcat(label, " > ", sizeof(label));
        uint8_t start = count > 2 ? (uint8_t)(count - 2) : 0;
        if (start > 0) {
            strlcat(label, "... > ", sizeof(label));
        }
        for (uint8_t i = start; i < count; i++) {
            if (i > start) {
                strlcat(label, " > ", sizeof(label));
            }
            if (i == count - 1) {
                strlcat(label, accent, sizeof(label));
            }
            strlcat(label, parts[i], sizeof(label));
            if (i == count - 1) {
                strlcat(label, "#", sizeof(label));
            }
        }
    }

    lv_label_set_text(objects.lbl_file_path, label);
}

static void file_manager_clear_row_style(const file_row_refs_t *row)
{
    if (row == NULL || row->panel == NULL) {
        return;
    }

    lv_obj_remove_state(row->panel, LV_STATE_CHECKED | LV_STATE_FOCUSED |
                                    LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(row->panel, ui_palette_color(COLOR_ID_WELL_BG),
                              LV_PART_MAIN | LV_STATE_DEFAULT);
    if (row->label != NULL) {
        lv_obj_set_style_text_color(row->label, ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

static void file_manager_render_rows(void)
{
    uint8_t start = (uint8_t)(s_file_page_index * FILE_MANAGER_VISIBLE_ROWS);

    for (uint8_t row_idx = 0; row_idx < FILE_MANAGER_VISIBLE_ROWS; row_idx++) {
        file_row_refs_t row = file_row_refs(row_idx);
        uint8_t entry_index = (uint8_t)(start + row_idx);
        if (row.wrapper == NULL || row.panel == NULL || row.label == NULL ||
            row.type_icon == NULL || row.status_icon == NULL) {
            continue;
        }

        bool has_entry = entry_index < s_file_entry_count;
        set_hidden(row.wrapper, !has_entry);
        if (!has_entry) {
            continue;
        }

        const file_manager_entry_t *entry = &s_file_entries[entry_index];
        file_manager_clear_row_style(&row);
        lv_label_set_text(row.label, entry->name);
        set_hidden(row.status_icon, true);

        switch (entry->type) {
        case FILE_ROW_EMPTY:
            lv_image_set_src(row.type_icon, &img_icon_document);
            lv_obj_add_state(row.panel, LV_STATE_DISABLED);
            break;
        case FILE_ROW_BACK:
            lv_image_set_src(row.type_icon, &img_icon_folder_up);
            lv_obj_set_style_text_color(row.label, ui_palette_color(COLOR_ID_YELLOW_TEXT),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
            break;
        case FILE_ROW_STORAGE:
            lv_image_set_src(row.type_icon, &img_icon_folder);
            if (entry->available) {
                lv_image_set_src(row.status_icon, &img_icon_chevron_right);
                set_hidden(row.status_icon, false);
                lv_obj_set_style_bg_color(row.panel, ui_palette_color(COLOR_ID_NAVY),
                                          LV_PART_MAIN | LV_STATE_DEFAULT);
            } else {
                lv_obj_add_state(row.panel, LV_STATE_DISABLED);
            }
            break;
        case FILE_ROW_FOLDER:
            lv_image_set_src(row.type_icon, &img_icon_folder);
            lv_image_set_src(row.status_icon, &img_icon_chevron_right);
            set_hidden(row.status_icon, false);
            lv_obj_set_style_bg_color(row.panel, ui_palette_color(COLOR_ID_NAVY),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
            break;
        case FILE_ROW_FILE:
            lv_image_set_src(row.type_icon, &img_icon_document);
            if (s_file_picker.active) {
                // Picker rows show a bounded size next to the name
                // (UI-FR-182).
                char label_text[FILE_MANAGER_NAME_LEN + 16];
                if (entry->size_bytes < 1024U) {
                    snprintf(label_text, sizeof(label_text), "%s (%u B)",
                             entry->name, (unsigned)entry->size_bytes);
                } else {
                    snprintf(label_text, sizeof(label_text), "%s (%u.%u KB)",
                             entry->name,
                             (unsigned)(entry->size_bytes / 1024U),
                             (unsigned)((entry->size_bytes % 1024U) * 10U /
                                        1024U));
                }
                lv_label_set_text(row.label, label_text);
            }
            if ((int16_t)entry_index == s_file_selected_index) {
                lv_obj_add_state(row.panel, LV_STATE_CHECKED);
                lv_image_set_src(row.status_icon, &img_icon_checkmark_square);
                set_hidden(row.status_icon, false);
            }
            break;
        default:
            break;
        }
    }

    // Select appears only once there is something to select (UI-FR-201).
    set_hidden(objects.wgt_title_bar_file_manager__btn_title_yes,
               s_file_selected_index < 0);
    update_scrollbar(&s_scroll_file_manager);
}

static void file_manager_result_timer_cb(lv_timer_t *timer)
{
    if (timer == s_file_result_timer) {
        s_file_result_timer = NULL;
    }
    set_hidden(objects.pnl_result_file_manager, true);
    lv_timer_delete(timer);
}

static void file_manager_show_result(bool selected)
{
    if (objects.pnl_result_file_manager == NULL) {
        return;
    }

    if (s_file_result_timer != NULL) {
        lv_timer_delete(s_file_result_timer);
        s_file_result_timer = NULL;
    }

    remove_style_stl_pnl_selected(objects.pnl_result_file_manager);
    remove_style_stl_pnl_cancelled(objects.pnl_result_file_manager);

    if (selected) {
        add_style_stl_pnl_selected(objects.pnl_result_file_manager);
        if (objects.img_result_1 != NULL) {
            lv_image_set_src(objects.img_result_1, &img_icon_yes);
        }
        if (objects.lbl_action != NULL) {
            lv_label_set_text(objects.lbl_action, "SELECTED");
        }
        if (objects.lbl_selected_file != NULL) {
            lv_label_set_text(objects.lbl_selected_file, s_file_selected_path);
        }
    } else {
        add_style_stl_pnl_cancelled(objects.pnl_result_file_manager);
        if (objects.img_result_1 != NULL) {
            lv_image_set_src(objects.img_result_1, &img_icon_no);
        }
        if (objects.lbl_action != NULL) {
            lv_label_set_text(objects.lbl_action, "CANCELLED");
        }
        if (objects.lbl_selected_file != NULL) {
            lv_label_set_text(objects.lbl_selected_file, "");
        }
    }

    set_hidden(objects.pnl_result_file_manager, false);
    lv_obj_move_foreground(objects.pnl_result_file_manager);
    s_file_result_timer =
        lv_timer_create(file_manager_result_timer_cb, 2000, NULL);
    if (s_file_result_timer != NULL) {
        lv_timer_set_repeat_count(s_file_result_timer, 1);
    }
}

static void file_manager_row_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    uint8_t row = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    uint8_t entry_index =
        (uint8_t)(s_file_page_index * FILE_MANAGER_VISIBLE_ROWS + row);
    if (entry_index >= s_file_entry_count) {
        return;
    }

    const file_manager_entry_t *entry = &s_file_entries[entry_index];
    if (entry->type == FILE_ROW_BACK) {
        file_manager_path_parent();
        s_file_page_index = 0;
        file_manager_load_directory();
        file_manager_update_path_label();
        file_manager_render_rows();
    } else if (entry->type == FILE_ROW_STORAGE && entry->available) {
        strlcpy(s_file_current_path, entry->path,
                sizeof(s_file_current_path));
        s_file_page_index = 0;
        file_manager_load_directory();
        file_manager_update_path_label();
        file_manager_render_rows();
    } else if (entry->type == FILE_ROW_FOLDER) {
        char next_path[FILE_MANAGER_PATH_LEN];
        file_manager_join_path(next_path, sizeof(next_path),
                               s_file_current_path, entry->name);
        strlcpy(s_file_current_path, next_path, sizeof(s_file_current_path));
        s_file_page_index = 0;
        file_manager_load_directory();
        file_manager_update_path_label();
        file_manager_render_rows();
    } else if (entry->type == FILE_ROW_FILE) {
        s_file_selected_index = entry_index;
        file_manager_join_path(s_file_selected_path,
                               sizeof(s_file_selected_path),
                               s_file_current_path, entry->name);
        file_manager_render_rows();
    }
}

// Hand the pick (or NULL on cancel) to the requester and leave picker mode.
// The callback navigates to the follow-up screen.
static void file_manager_finish_picker(const char *path)
{
    file_picker_cb_t cb = s_file_picker.cb;
    s_file_picker.active = false;
    s_file_picker.virtual_root = false;
    s_file_picker.root[0] = '\0';
    s_file_picker.exts = NULL;
    s_file_picker.cb = NULL;
    // A later plain file-manager visit starts at the storage chooser.
    s_file_current_path[0] = '\0';
    if (cb != NULL) {
        cb(path);
    }
}

static void file_manager_yes_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        s_file_selected_index < 0) {
        return;
    }
    if (s_file_picker.active) {
        file_manager_finish_picker(s_file_selected_path);
        return;
    }
    file_manager_show_result(true);
}

static void file_manager_no_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_file_picker.active) {
        file_manager_finish_picker(NULL);
        return;
    }
    file_manager_show_result(false);
}

// Open the file manager as a modal picker. A NULL root exposes the UI-only
// storage chooser; a physical root confines the caller to that mount.
static void file_manager_open_picker(const char *root,
                                     const char *const *exts,
                                     file_picker_cb_t cb)
{
    s_file_picker.active = true;
    s_file_picker.virtual_root = root == NULL;
    if (root != NULL) {
        strlcpy(s_file_picker.root, root, sizeof(s_file_picker.root));
        strlcpy(s_file_current_path, root, sizeof(s_file_current_path));
    } else {
        s_file_picker.root[0] = '\0';
        s_file_current_path[0] = '\0';
    }
    s_file_picker.exts = exts;
    s_file_picker.cb = cb;
    s_file_page_index = 0;

    // The file-manager screen is created lazily. Ensure its object tree
    // exists before prepare_file_manager_screen() styles or populates it.
    app_ensure_screen(SCREEN_ID_SCR_FILE_MANAGER);
    if (!isScreenCreated(SCREEN_ID_SCR_FILE_MANAGER)) {
        ESP_LOGE(TAG, "Cannot open file picker: file-manager screen creation failed");
        s_file_picker.active = false;
        s_file_picker.exts = NULL;
        s_file_picker.cb = NULL;
        return;
    }
    prepare_file_manager_screen();
    app_load_screen(SCREEN_ID_SCR_FILE_MANAGER);
}

static void file_manager_attach_row_callbacks(void)
{
    for (uint8_t i = 0; i < FILE_MANAGER_VISIBLE_ROWS; i++) {
        file_row_refs_t row = file_row_refs(i);
        void *user_data = (void *)(uintptr_t)i;
        if (row.wrapper != NULL) {
            lv_obj_add_event_cb(row.wrapper, file_manager_row_event_cb,
                                LV_EVENT_CLICKED, user_data);
            lv_obj_add_flag(row.wrapper, LV_OBJ_FLAG_CLICKABLE);
        }
        if (row.panel != NULL) {
            lv_obj_add_event_cb(row.panel, file_manager_row_event_cb,
                                LV_EVENT_CLICKED, user_data);
            lv_obj_add_flag(row.panel, LV_OBJ_FLAG_CLICKABLE);
        }
        if (row.type_icon != NULL) {
            lv_obj_add_event_cb(row.type_icon, file_manager_row_event_cb,
                                LV_EVENT_CLICKED, user_data);
            lv_obj_add_flag(row.type_icon, LV_OBJ_FLAG_CLICKABLE);
        }
        if (row.name_panel != NULL) {
            lv_obj_add_event_cb(row.name_panel, file_manager_row_event_cb,
                                LV_EVENT_CLICKED, user_data);
            // EEZ owns the Clickable flag on pnl_file_name. Keep its child
            // label passive so every touch within the full flex-grown panel
            // resolves to this single row callback.
            if (row.label != NULL) {
                lv_obj_remove_flag(row.label, LV_OBJ_FLAG_CLICKABLE);
            }
        }
        if (row.status_icon != NULL) {
            lv_obj_add_event_cb(row.status_icon, file_manager_row_event_cb,
                                LV_EVENT_CLICKED, user_data);
            lv_obj_add_flag(row.status_icon, LV_OBJ_FLAG_CLICKABLE);
        }
    }
}

static void prepare_file_manager_screen(void)
{
    s_active_screen = SCREEN_ID_SCR_FILE_MANAGER;
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_file_manager),
                            SCREEN_FAMILY_SETTINGS, "FILE MANAGER");
    set_hidden(objects.wgt_title_bar_file_manager__wgt_speed_control_titlebar,
               true);
    set_hidden(objects.wgt_title_bar_file_manager__wgt_speed_control_titlebar__pnl_speed_controls,
               true);
    set_hidden(objects.pnl_result_file_manager, true);
    file_manager_load_directory();
    file_manager_update_path_label();
    file_manager_render_rows();
}

static int32_t receive_book_virtual_max(void)
{
    return s_receive_book_state.total_lines > 0U ?
           (int32_t)s_receive_book_state.total_lines - 1 : 0;
}

static int32_t receive_book_virtual_pos(void)
{
    return s_receive_book_state.current_line > 0U ?
           (int32_t)s_receive_book_state.current_line - 1 : 0;
}

static void receive_book_set_virtual_pos(int32_t pos)
{
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_BOOK_PEEK_LINE,
        .data.receive_book.value = pos + 1,
    };
    invoke_action(&action);
}

static void receive_book_update_page_label(void)
{
    if (objects.lbl_page_number == NULL) return;
    uint32_t current = s_receive_book_state.current_page;
    uint32_t total = s_receive_book_state.total_pages;
    char text[64];
    if (s_receive_book_page_editor) {
        const char *digits = s_receive_book_page_input;
        char fallback[12];
        if (digits[0] == '\0') {
            fallback[0] = '\0';
            digits = fallback;
        }
        // A hidden cursor takes the button's blue, so the width stays fixed.
        char digits_color[UI_PALETTE_MARKUP_SIZE];
        char cursor_color[UI_PALETTE_MARKUP_SIZE];
        ui_palette_markup(COLOR_ID_TEXT_PRIMARY, digits_color);
        ui_palette_markup(s_receive_book_cursor_visible ? COLOR_ID_TEXT_PRIMARY :
                                                          COLOR_ID_BLUE,
                          cursor_color);
        snprintf(text, sizeof(text), "%s%s#%s|# /%u",
                 digits_color, digits, cursor_color, (unsigned)total);
        lv_label_set_recolor(objects.lbl_page_number, true);
    } else {
        snprintf(text, sizeof(text), "%u/%u", (unsigned)current,
                 (unsigned)total);
        lv_label_set_recolor(objects.lbl_page_number, false);
    }
    lv_label_set_text(objects.lbl_page_number, text);
}

static void receive_book_cursor_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_receive_book_page_editor) return;
    s_receive_book_cursor_visible = !s_receive_book_cursor_visible;
    receive_book_update_page_label();
}

static void receive_book_close_page_editor(bool commit)
{
    if (!s_receive_book_page_editor) return;
    if (commit && s_receive_book_page_input[0] != '\0') {
        unsigned long page = strtoul(s_receive_book_page_input, NULL, 10);
        if (page == 0U) page = 1U;
        if (page > s_receive_book_state.total_pages) {
            page = s_receive_book_state.total_pages;
        }
        ui_app_action_event_t action = {
            .action = UI_APP_ACTION_RECEIVE_BOOK_SEEK_PAGE,
            .data.receive_book.value = (int32_t)page,
        };
        invoke_action(&action);
    }
    s_receive_book_page_editor = false;
    s_receive_book_cursor_visible = false;
    set_hidden(objects.pnl_numeric_keyboard, true);
    lv_obj_remove_state(objects.btn_page_number, LV_STATE_CHECKED);
    lv_obj_remove_state(objects.lbl_page_number, LV_STATE_CHECKED);
    if (s_receive_book_cursor_timer != NULL) {
        lv_timer_pause(s_receive_book_cursor_timer);
    }
    receive_book_update_page_label();
}

static void receive_book_open_page_editor(void)
{
    if (!s_receive_book_state.loaded ||
        s_receive_book_state.total_pages == 0U) return;
    snprintf(s_receive_book_page_input, sizeof(s_receive_book_page_input), "%u",
             (unsigned)s_receive_book_state.current_page);
    s_receive_book_page_changed = false;
    s_receive_book_page_editor = true;
    s_receive_book_cursor_visible = true;
    set_hidden(objects.pnl_numeric_keyboard, false);
    lv_obj_move_foreground(objects.pnl_numeric_keyboard);
    lv_obj_add_state(objects.btn_page_number, LV_STATE_CHECKED);
    lv_obj_add_state(objects.lbl_page_number, LV_STATE_CHECKED);
    if (s_receive_book_cursor_timer == NULL) {
        s_receive_book_cursor_timer =
            lv_timer_create(receive_book_cursor_timer_cb, 500, NULL);
    } else {
        lv_timer_resume(s_receive_book_cursor_timer);
        lv_timer_reset(s_receive_book_cursor_timer);
    }
    receive_book_update_page_label();
}

static void receive_book_configure_viewport_labels(void)
{
    if (objects.txt_receive_book == NULL) return;
    lv_obj_t *label = lv_textarea_get_label(objects.txt_receive_book);
    if (label == NULL) return;

    lv_label_set_recolor(label, false);
    lv_label_set_text(label, "");

    if (s_receive_book_spans == NULL) {
        s_receive_book_spans =
            lv_spangroup_create(objects.txt_receive_book);
        lv_obj_set_pos(s_receive_book_spans, 0, 0);
        lv_obj_set_size(s_receive_book_spans, lv_pct(100), lv_pct(100));
        lv_obj_remove_flag(s_receive_book_spans,
                           LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_opa(s_receive_book_spans, LV_OPA_TRANSP,
                                LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(s_receive_book_spans, 0,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_pad_all(s_receive_book_spans, 0,
                                 LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_spangroup_set_mode(s_receive_book_spans, LV_SPAN_MODE_BREAK);
        lv_spangroup_set_overflow(s_receive_book_spans,
                                  LV_SPAN_OVERFLOW_CLIP);
        s_receive_book_sent_span =
            lv_spangroup_add_span(s_receive_book_spans);
        s_receive_book_unsent_span =
            lv_spangroup_add_span(s_receive_book_spans);
        lv_span_set_text_static(s_receive_book_sent_span,
                                s_receive_book_sent_text);
        lv_span_set_text_static(s_receive_book_unsent_span,
                                s_receive_book_unsent_text);
    }

    const lv_font_t *font =
        lv_obj_get_style_text_font(objects.txt_receive_book, LV_PART_MAIN);
    int32_t letter_space = lv_obj_get_style_text_letter_space(
        objects.txt_receive_book, LV_PART_MAIN);
    int32_t line_space = lv_obj_get_style_text_line_space(
        objects.txt_receive_book, LV_PART_MAIN);
    lv_style_t *sent_style = lv_span_get_style(s_receive_book_sent_span);
    lv_style_t *unsent_style = lv_span_get_style(s_receive_book_unsent_span);
    lv_style_set_text_font(sent_style, font);
    lv_style_set_text_font(unsent_style, font);
    lv_style_set_text_letter_space(sent_style, letter_space);
    lv_style_set_text_letter_space(unsent_style, letter_space);
    lv_style_set_text_line_space(sent_style, line_space);
    lv_style_set_text_line_space(unsent_style, line_space);
    lv_style_set_text_color(sent_style, ui_palette_color(COLOR_ID_TEXT_PRIMARY));
    lv_style_set_text_color(unsent_style, ui_palette_color(COLOR_ID_YELLOW_BORDER_DARK));
    lv_obj_move_foreground(s_receive_book_spans);
}

static void receive_book_set_viewport_text(const char *text, size_t sent_bytes,
                                           enum Colors unsent_color)
{
    if (objects.txt_receive_book == NULL) return;
    receive_book_configure_viewport_labels();
    if (s_receive_book_spans == NULL ||
        s_receive_book_sent_span == NULL ||
        s_receive_book_unsent_span == NULL) return;

    // This viewport is read-only. Calling lv_textarea_set_text() while the
    // textarea has a nonzero max length makes LVGL insert every character
    // separately, with a full cursor/font layout pass per insertion. A book
    // page then becomes O(n^2) work in ui_task and can starve IDLE0 long enough
    // to trip the task watchdog. Update the owned label atomically instead.
    const char *page = text != NULL ? text : "";
    size_t page_len = strlen(page);
    if (sent_bytes > page_len) sent_bytes = page_len;
    memcpy(s_receive_book_sent_text, page, sent_bytes);
    s_receive_book_sent_text[sent_bytes] = '\0';
    memcpy(s_receive_book_unsent_text, page + sent_bytes,
           page_len - sent_bytes);
    s_receive_book_unsent_text[page_len - sent_bytes] = '\0';
    lv_style_set_text_color(lv_span_get_style(s_receive_book_unsent_span),
                            ui_palette_color(unsent_color));
    lv_spangroup_refresh(s_receive_book_spans);
}

static void receive_book_render(const ui_receive_book_state_t *state)
{
    if (state == NULL || state->generation < s_receive_book_generation) return;
    s_receive_book_generation = state->generation;
    s_receive_book_state = *state;

    if (objects.wgt_title_bar_receive_1__lbl_title != NULL) {
        lv_label_set_long_mode(objects.wgt_title_bar_receive_1__lbl_title,
                               LV_LABEL_LONG_DOT);
        lv_label_set_text(objects.wgt_title_bar_receive_1__lbl_title,
                          state->title[0] ? state->title : "BOOK");
    }
    if (objects.txt_receive_book != NULL) {
        if (state->error[0] != '\0') {
            lv_obj_set_style_text_color(objects.txt_receive_book,
                                        ui_palette_color(COLOR_ID_RED_BORDER_LIGHT),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
            receive_book_set_viewport_text(state->error, 0U, COLOR_ID_RED_BORDER_LIGHT);
        } else if (state->indexing) {
            lv_obj_set_style_text_color(objects.txt_receive_book,
                                        ui_palette_color(COLOR_ID_YELLOW_TEXT_LIGHT),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
            receive_book_set_viewport_text("INDEXING BOOK...", 0U,
                                           COLOR_ID_YELLOW_TEXT_LIGHT);
        } else if (state->loaded) {
            size_t input_len = strnlen(state->text, sizeof(state->text));
            size_t sent_len = state->sent_bytes < input_len ?
                              state->sent_bytes : input_len;
            lv_obj_set_style_text_color(objects.txt_receive_book,
                                        ui_palette_color(COLOR_ID_YELLOW_BORDER_DARK),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
            receive_book_set_viewport_text(state->text, sent_len,
                                           COLOR_ID_YELLOW_BORDER_DARK);
        } else {
            receive_book_set_viewport_text("", 0U, COLOR_ID_YELLOW_BORDER_DARK);
        }
    }
    if (objects.btn_play_pause != NULL) {
        lv_obj_set_style_bg_image_src(objects.btn_play_pause,
                                      state->playing ? &img_icon_pause :
                                                       &img_icon_play,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    bool unavailable = !state->loaded || state->indexing ||
                       state->error[0] != '\0';
    set_disabled(objects.btn_play_pause, unavailable || !state->can_play);
    set_disabled(objects.btn_page_number, unavailable);
    set_disabled(objects.btn_back_page, unavailable || !state->can_back);
    set_disabled(objects.btn_back_word, unavailable || !state->can_back);
    set_disabled(objects.btn_forward_page, unavailable || !state->can_forward);
    set_disabled(objects.btn_forward_word, unavailable || !state->can_forward);
    set_disabled(objects.wgt_scroll_bar_receive_book, unavailable);
    if (!s_receive_book_page_editor) receive_book_update_page_label();
    update_scrollbar(&s_scroll_receive_book);
    set_disabled(objects.wgt_scroll_bar_receive_book__btn_page_up,
                 unavailable || state->current_page <= 1U);
    set_disabled(objects.wgt_scroll_bar_receive_book__btn_page_down,
                 unavailable || state->current_page >= state->total_pages);
}

static void receive_book_prepare_screen(void)
{
    receive_book_set_talk_enabled(true);
    // Apply the binding now, so that the icon is right before the next
    // ui_tick() and before a deep-sleep resume uncovers the screen.
    if (isScreenCreated(SCREEN_ID_SCR_RECEIVE_BOOK))
        tick_screen_by_id(SCREEN_ID_SCR_RECEIVE_BOOK);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_receive_1),
                            SCREEN_FAMILY_RECEIVE, "BOOK");
    set_hidden(objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar, false);
    set_hidden(objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__pnl_speed_controls,
               true);
    set_hidden(objects.pnl_numeric_keyboard, true);
    if (objects.lbl_page_number != NULL) {
        lv_obj_set_style_text_color(objects.lbl_page_number,
                                    ui_palette_color(COLOR_ID_DISABLED_TEXT),
                                    LV_PART_MAIN | LV_STATE_CHECKED);
        lv_obj_remove_state(objects.lbl_page_number, LV_STATE_CHECKED);
    }
    if (objects.btn_page_number != NULL) {
        lv_obj_remove_state(objects.btn_page_number, LV_STATE_CHECKED);
    }
    if (objects.txt_receive_book != NULL) {
        // The worker already bounds snapshots. Zero keeps LVGL on its atomic
        // label replacement path instead of its per-character editor path.
        lv_textarea_set_max_length(objects.txt_receive_book, 0U);
        receive_book_configure_viewport_labels();
        receive_book_set_viewport_text("", 0U, COLOR_ID_YELLOW_BORDER_DARK);
        lv_obj_remove_flag(objects.txt_receive_book, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    }
    memset(&s_receive_book_state, 0, sizeof(s_receive_book_state));
    receive_book_render(&s_receive_book_state);
}

static void receive_book_get_layout(ui_receive_book_layout_t *layout)
{
    if (layout == NULL || objects.txt_receive_book == NULL) {
        return;
    }
    memset(layout, 0, sizeof(*layout));
    lv_obj_update_layout(objects.txt_receive_book);
    receive_book_configure_viewport_labels();
    lv_obj_update_layout(s_receive_book_spans);
    const lv_font_t *font =
        lv_obj_get_style_text_font(objects.txt_receive_book, LV_PART_MAIN);
    int32_t letter_space =
        lv_obj_get_style_text_letter_space(objects.txt_receive_book,
                                           LV_PART_MAIN);
    int32_t line_space =
        lv_obj_get_style_text_line_space(objects.txt_receive_book,
                                         LV_PART_MAIN);
    int32_t line_height = font != NULL ? lv_font_get_line_height(font) : 28;
    int32_t width = lv_obj_get_content_width(s_receive_book_spans);
    int32_t height = lv_obj_get_content_height(objects.txt_receive_book);
    int32_t row_height = line_height + line_space;
    layout->width_px = (uint16_t)(width > 0 ? width : 952);
    layout->rows = (uint16_t)(row_height > 0 ? height / row_height : 10);
    if (layout->rows == 0U) layout->rows = 10U;
    if (letter_space < INT16_MIN) letter_space = INT16_MIN;
    if (letter_space > INT16_MAX) letter_space = INT16_MAX;
    layout->letter_space_px = (int16_t)letter_space;
    if (font != NULL) {
        for (uint32_t cp = 0; cp < UI_RECEIVE_BOOK_GLYPH_COUNT; cp++) {
            int32_t glyph = lv_font_get_glyph_width(font, cp, 0);
            if (glyph > 0) layout->glyph_width_px[cp] = (uint16_t)glyph;
        }
        int32_t fallback = lv_font_get_glyph_width(font, 0xfffdU, 0);
        if (fallback <= 0) fallback = lv_font_get_glyph_width(font, '?', 0);
        if (fallback > 0) layout->fallback_width_px = (uint16_t)fallback;
    }
    if (layout->fallback_width_px == 0U) layout->fallback_width_px = 17U;
}

static void receive_book_picker_done(const char *path)
{
    app_load_screen(SCREEN_ID_SCR_RECEIVE_BOOK);
    if (path == NULL) {
        receive_book_render(&s_receive_book_state);
        return;
    }
    receive_book_prepare_screen();

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_BOOK_OPEN,
    };
    receive_book_get_layout(&action.data.receive_book.layout);
    snprintf(action.data.receive_book.path,
             sizeof(action.data.receive_book.path), "%s", path);
    invoke_action(&action);
}

static void render_wifi_networks_screen(const ui_wifi_model_t *model)
{
    if (model != NULL) {
        s_wifi_model = *model;
    }

    if (s_wifi_page_index > (uint8_t)wifi_virtual_max()) {
        s_wifi_page_index = (uint8_t)wifi_virtual_max();
    }

    bool enabled = s_wifi_model.enabled;
    if (objects.swt_switch_enable_wi_fi != NULL) {
        if (enabled) {
            lv_obj_add_state(objects.swt_switch_enable_wi_fi, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(objects.swt_switch_enable_wi_fi, LV_STATE_CHECKED);
        }
    }

    bool sleeping = enabled && s_wifi_model.radio_sleeping;
    set_hidden(objects.pnl_wi_fi_status, !enabled);
    set_hidden(objects.ctn_ssids, !enabled || sleeping);
    // Five reusable rows make up one virtual page.  Keep the custom scrollbar
    // out of the layout until there is a second page to reach.
    set_hidden(objects.wgt_scroll_bar_wifi_networks,
               !enabled || sleeping || s_wifi_model.network_count <= 5U);

    // The spinner sits inside the rescan button. During a scan, retain the
    // button as a stable visual anchor but disable it and draw the spinner over
    // it so the action cannot be triggered again.
    bool scanning = enabled && s_wifi_model.scanning;
    bool connecting = s_wifi_conn_state == UI_WIFI_CONN_CONNECTING ||
                      s_wifi_conn_state == UI_WIFI_CONN_RETRY_WAIT;
    set_hidden(objects.btn_rescan, !enabled);
    set_disabled(objects.btn_rescan, scanning || connecting);
    set_hidden(objects.spn_scanning, !scanning);

    const char *status_text = "READY";
    enum Colors status_color = COLOR_ID_TEXT_PRIMARY;
    enum Colors border_color = COLOR_ID_SURFACE_BORDER;
    if (sleeping) {
        status_text = "SLEEPING";
        status_color = COLOR_ID_SURFACE_BORDER;
    } else if (scanning) {
        status_text = "SCANNING";
        status_color = COLOR_ID_YELLOW_TEXT;
        border_color = COLOR_ID_YELLOW_BORDER;
    } else if (connecting) {
        status_text = "CONNECTING";
        status_color = COLOR_ID_YELLOW_TEXT;
        border_color = COLOR_ID_YELLOW_BORDER;
    } else if (s_wifi_conn_state == UI_WIFI_CONN_CONNECTED) {
        status_text = "CONNECTED";
        border_color = COLOR_ID_GREEN_BORDER_LIGHT;
    } else if (s_wifi_conn_state == UI_WIFI_CONN_FAILED) {
        status_text = "NOT CONNECTED";
    }
    if (objects.lbl_wi_fi_status != NULL) {
        lv_label_set_text(objects.lbl_wi_fi_status, status_text);
        lv_obj_set_style_text_color(objects.lbl_wi_fi_status,
                                    ui_palette_color(status_color),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    if (objects.pnl_wi_fi_status != NULL) {
        lv_obj_set_style_border_color(objects.pnl_wi_fi_status,
                                      ui_palette_color(border_color),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    if (objects.lbl_wi_fi_action != NULL) {
        lv_label_set_text(objects.lbl_wi_fi_action,
                          sleeping ? "WAKE AND SCAN" : "RESCAN");
    }

    wifi_render_rows();
    update_scrollbar(&s_scroll_wifi_networks);
}

static void wifi_conn_anim_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (objects.img_status_1 == NULL) {
        return;
    }
    s_wifi_conn_anim_frame = (uint8_t)((s_wifi_conn_anim_frame + 1U) % 3U);
    // Frames 0..2 are signal levels 1..3; dark icons in Light (UI-FR-224).
    lv_image_set_src(objects.img_status_1,
                     wifi_signal_icon((uint8_t)(s_wifi_conn_anim_frame + 1U),
                                      ui_color_theme_is_light()));
}

static void wifi_conn_anim_start(void)
{
    s_wifi_conn_anim_frame = 0;
    if (objects.img_status_1 != NULL) {
        lv_image_set_src(objects.img_status_1,
                         wifi_signal_icon(1, ui_color_theme_is_light()));
    }
    if (s_wifi_conn_anim_timer == NULL) {
        s_wifi_conn_anim_timer = lv_timer_create(wifi_conn_anim_timer_cb, 300, NULL);
    } else {
        lv_timer_resume(s_wifi_conn_anim_timer);
        lv_timer_reset(s_wifi_conn_anim_timer);
    }
}

static void wifi_conn_anim_stop(void)
{
    if (s_wifi_conn_anim_timer != NULL) {
        lv_timer_pause(s_wifi_conn_anim_timer);
    }
}

static void wifi_security_cancel_success_delay(void)
{
    if (s_wifi_security_success_timer != NULL) {
        lv_timer_delete(s_wifi_security_success_timer);
        s_wifi_security_success_timer = NULL;
    }
}

static void wifi_security_success_timer_cb(lv_timer_t *timer)
{
    if (timer == s_wifi_security_success_timer) {
        s_wifi_security_success_timer = NULL;
    }
    lv_timer_delete(timer);

    // A later disconnect or a user navigation can cancel the success hold.
    // Only close the screen if this is still the screen being presented.
    if (s_active_screen != SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY) {
        return;
    }

    if (objects.btn_connect != NULL) {
        lv_obj_remove_state(objects.btn_connect, LV_STATE_CHECKED);
        lv_obj_add_flag(objects.btn_connect, LV_OBJ_FLAG_CLICKABLE);
    }
    render_wifi_networks_screen(NULL);
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
}

static void wifi_security_show_connected(void)
{
    wifi_security_cancel_success_delay();
    s_wifi_security_connecting = false;
    set_hidden(objects.spn_connecting, true);

    if (objects.btn_connect != NULL) {
        // Do not combine CHECKED with DISABLED: the disabled background would
        // mask the green Checked style configured for this button in EEZ.
        lv_obj_remove_state(objects.btn_connect, LV_STATE_DISABLED);
        lv_obj_add_state(objects.btn_connect, LV_STATE_CHECKED);
        lv_obj_remove_flag(objects.btn_connect, LV_OBJ_FLAG_CLICKABLE);
    }
    if (objects.lbl_connect != NULL) {
        lv_label_set_text(objects.lbl_connect, "CONNECTED");
    }

    s_wifi_security_success_timer = lv_timer_create(
        wifi_security_success_timer_cb, WIFI_SECURITY_CONNECTED_HOLD_MS, NULL);
    if (s_wifi_security_success_timer != NULL) {
        lv_timer_set_repeat_count(s_wifi_security_success_timer, 1);
    } else {
        // A timer allocation failure must not strand the user on a completed
        // connection screen.
        render_wifi_networks_screen(NULL);
        app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
        wifi_rescan_timer_start();
    }
}

// Consume UI_EVENT_WIFI_STATUS: drives the security-screen progress overlay
// and the title-bar Wi-Fi icons on every screen.
static void render_wifi_conn_status(const ui_wifi_conn_status_t *status)
{
    if (status == NULL) {
        return;
    }
    s_wifi_conn_state = status->state;

    if (status->state == UI_WIFI_CONN_CONNECTED) {
        // Same tier thresholds as the backend's signal_level_from_rssi
        // (UI-FR-187); rssi 0 means "not measured yet" — assume full.
        s_wifi_signal_level = (status->rssi == 0 || status->rssi >= -64) ? 3
                              : (status->rssi >= -79) ? 2 : 1;
    } else if (s_active_screen == SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS) {
        // The connection the details screen describes is gone.
        render_wifi_networks_screen(NULL);
        app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
    }
    update_wifi_all_screens(status->state == UI_WIFI_CONN_CONNECTED);

    bool on_security = s_active_screen == SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY;
    char text[UI_WIFI_SSID_LEN + 32];

    switch (status->state) {
    case UI_WIFI_CONN_CONNECTING:
        if (on_security && s_wifi_ui_attempt_active) {
            wifi_security_set_connecting(true);
            if (objects.lbl_status != NULL) {
                snprintf(text, sizeof(text), "Connecting to \"%s\"...",
                         status->ssid);
                lv_label_set_text(objects.lbl_status, text);
            }
        }
        break;

    case UI_WIFI_CONN_CONNECTED:
        wifi_conn_anim_stop();
        if (s_wifi_ui_attempt_active && on_security) {
            // Leave no credentials behind in the entry fields.
            if (objects.txt_entry_wifi_password != NULL) {
                lv_textarea_set_text(objects.txt_entry_wifi_password, "");
            }
            if (objects.txt_entry_wifi_identity != NULL) {
                lv_textarea_set_text(objects.txt_entry_wifi_identity,
                                     "");
            }
            set_hidden(objects.pnl_status, true);
            wifi_security_show_connected();
        } else if (on_security) {
            wifi_security_set_connecting(false);
        }
        s_wifi_ui_attempt_active = false;
        break;

    case UI_WIFI_CONN_FAILED: {
        wifi_conn_anim_stop();
        if (!s_wifi_ui_attempt_active) {
            // Background retry outcome; rows and icons already reflect it.
            break;
        }
        bool creds_rejected =
            strcmp(status->error, "Credentials rejected") == 0;
        bool auth_failed =
            strcmp(status->error, "Wrong password") == 0 ||
            strcmp(status->error, "Invalid password") == 0 ||
            strcmp(status->error, "No saved password") == 0 ||
            creds_rejected;
        if (on_security) {
            set_hidden(objects.pnl_status, false);
            if (objects.pnl_status != NULL) {
                // Keyboard mode raises the active credential row above its
                // siblings. A failure panel must become the topmost screen
                // object so Personal, PEAP, and TLS fields cannot cover it.
                lv_obj_move_foreground(objects.pnl_status);
            }
            // Normalize panel content in case an Enterprise certificate review
            // used this same panel immediately before the connection failed.
            set_hidden(objects.img_status_1, false);
            set_hidden(objects.btn_accept, true);
            set_hidden(objects.btn_reject, true);
            if (objects.img_status_1 != NULL) {
                lv_image_set_src(objects.img_status_1,
                                 ui_color_theme_is_light() ? &img_icon_wifi_error_dark
                                                           : &img_icon_wifi_error);
            }
            if (objects.lbl_status != NULL) {
                lv_label_set_text(objects.lbl_status,
                                  status->error[0] != '\0' ? status->error
                                                           : "Connection failed");
            }
            set_hidden(objects.btn_close, false);
        } else if (auth_failed) {
            // Saved-network tap rejected: fall through to manual entry,
            // phone-style. A saved PEAP profile preselects the enterprise
            // flow via the model's security hint (AL-FR-156).
            open_wifi_security_screen(status->ssid);
            snprintf(text, sizeof(text), "%s for \"%s\"",
                     creds_rejected ? "Credentials rejected"
                                    : "Password rejected",
                     status->ssid);
            if (objects.lbl_message != NULL) {
                lv_label_set_text(objects.lbl_message, text);
            }
        } else {
            // e.g. network out of range: restore the row texts.
            render_wifi_networks_screen(NULL);
        }
        s_wifi_ui_attempt_active = false;
        if (on_security) {
            wifi_security_set_connecting(false);
        }
        break;
    }

    case UI_WIFI_CONN_RETRY_WAIT:
        // Link lost; backend retries with backoff. The affected row already
        // shows "Reconnecting..." via the model; icons show disconnected.
        wifi_conn_anim_stop();
        if (on_security) {
            wifi_security_set_connecting(false);
        }
        break;

    case UI_WIFI_CONN_IDLE:
    default:
        wifi_conn_anim_stop();
        if (on_security) {
            wifi_security_set_connecting(false);
        }
        break;
    }

    if (s_active_screen == SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS) {
        render_wifi_networks_screen(NULL);
    }
}

static void configure_send_practice_textarea(void)
{
    if (objects.txt_send_practice == NULL) {
        return;
    }

    lv_obj_t *label = lv_textarea_get_label(objects.txt_send_practice);
    if (label != NULL) {
        lv_label_set_recolor(label, true);
    }
}

static void configure_receive_textarea(void)
{
    if (objects.txt_receive == NULL) {
        return;
    }

    // Pages are already bounded (RECEIVE_PAGE_TEXT_LEN). A nonzero maximum
    // length makes lv_textarea_set_text() rebuild the text one character at
    // a time, which is quadratic in the page length and runs on every
    // appended letter; long Receive Letters sessions then saturate the UI
    // task (issue #64). Zero keeps LVGL on its single label replacement.
    lv_textarea_set_max_length(objects.txt_receive, 0U);

    lv_obj_t *label = lv_textarea_get_label(objects.txt_receive);
    if (label != NULL) {
        lv_label_set_recolor(label, true);
    }
}

static void invoke_action(const ui_app_action_event_t *event)
{
    if (s_action_cb != NULL && event != NULL) {
        s_action_cb(event, s_action_ctx);
    }
}

static void invoke_simple_action(ui_app_action_t action)
{
    ui_app_action_event_t event = {
        .action = action,
    };
    invoke_action(&event);
}

static void stop_active_exercise(void)
{
    receive_letters_elapsed_stop();
    invoke_simple_action(UI_APP_ACTION_RECEIVE_STOP);
    invoke_simple_action(UI_APP_ACTION_SEND_STOP);
}

static void open_receive_words_setup(void);
static void clear_game_setup_rows(void);

static void update_receive_speed_label(uint8_t wpm)
{
    char text[8];
    snprintf(text, sizeof(text), "%u", (unsigned)wpm);

    if (objects.wgt_title_bar_receive__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__lbl_speed, text);
    }
    if (objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(
            objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__lbl_speed,
            text);
    }
    if (objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(
            objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__lbl_speed,
            text);
    }
}

// A textarea always tries to keep its cursor visible. Send Practice normally
// parks that cursor at the input tail, so a manual page-up is otherwise undone
// as soon as LVGL refreshes the cursor. Keep the invisible cursor inside the
// reviewed viewport until append_send_text() receives new Morse text and
// deliberately returns the view to the live input tail.
static void send_practice_pin_cursor_in_view(void)
{
    lv_obj_t *txt = objects.txt_send_practice;
    if (txt == NULL) {
        return;
    }

    lv_obj_t *label = lv_textarea_get_label(txt);
    if (label == NULL) {
        return;
    }

    int32_t font_h = lv_font_get_line_height(
        lv_obj_get_style_text_font(txt, LV_PART_MAIN));
    lv_point_t p = {
        .x = 8,
        .y = lv_obj_get_scroll_top(txt) + font_h + 4,
    };
    uint32_t idx = lv_label_get_letter_on(label, &p, false);
    lv_textarea_set_cursor_pos(txt, (int32_t)idx);
}

static void update_send_speed_label(uint8_t wpm)
{
    char text[8];
    snprintf(text, sizeof(text), "%u", (unsigned)wpm);

    if (objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__lbl_speed, text);
    }
    if (objects.wgt_title_bar_game__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(objects.wgt_title_bar_game__wgt_speed_control_titlebar__lbl_speed, text);
    }
    if (objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__lbl_speed,
                          text);
    }
    if (objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__lbl_speed != NULL) {
        lv_label_set_text(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__lbl_speed,
                          text);
    }
}

static lv_obj_t *create_fist_segment(lv_obj_t *parent)
{
    lv_obj_t *segment = lv_obj_create(parent);
    lv_obj_set_size(segment, 1, 184);
    lv_obj_set_style_pad_all(segment, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_margin_all(segment, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(segment, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_remove_flag(segment, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    set_hidden(segment, true);
    return segment;
}

static void initialize_fist_graphs(void)
{
    if (s_fist_graphs_initialized ||
        objects.pnl_sent_letter_graph == NULL ||
        objects.pnl_received_letter_graph == NULL) {
        return;
    }

    // The panels' generated children are replaced by runtime segments; clear
    // their objects.* slots first so none is left dangling (UI-FR-129).
    ui_app_forget_generated_objects(objects.pnl_sent_letter_graph);
    ui_app_forget_generated_objects(objects.pnl_received_letter_graph);
    lv_obj_clean(objects.pnl_sent_letter_graph);
    lv_obj_clean(objects.pnl_received_letter_graph);
    for (uint8_t i = 0; i < UI_FIST_CHECK_MAX_SEGMENTS; i++) {
        s_fist_target_segments[i] = create_fist_segment(objects.pnl_sent_letter_graph);
        s_fist_user_segments[i] = create_fist_segment(objects.pnl_received_letter_graph);
    }
    s_fist_graphs_initialized = true;
}

static void style_fist_segment(lv_obj_t *segment, bool target, bool mark)
{
    remove_style_stl_panel_morse_element_sent(segment);
    remove_style_stl_panel_morse_element_received(segment);
    remove_style_stl_panel_morse_element_space(segment);
    if (!mark) {
        add_style_stl_panel_morse_element_space(segment);
    } else if (target) {
        add_style_stl_panel_morse_element_sent(segment);
    } else {
        add_style_stl_panel_morse_element_received(segment);
    }
}

static void render_fist_segments(lv_obj_t **objects_list,
                                 const ui_fist_check_segment_t *segments,
                                 uint8_t count,
                                 uint16_t unit_ms,
                                 bool target)
{
    for (uint8_t i = 0; i < UI_FIST_CHECK_MAX_SEGMENTS; i++) {
        lv_obj_t *segment = objects_list[i];
        if (segment == NULL) {
            continue;
        }
        if (i >= count) {
            set_hidden(segment, true);
            continue;
        }
        uint32_t width = ((uint32_t)segments[i].duration_ms * 32U +
                          unit_ms / 2U) / unit_ms;
        if (width < 1U) width = 1U;
        if (width > 1000U) width = 1000U;
        style_fist_segment(segment, target, segments[i].mark);
        lv_obj_set_width(segment, (int32_t)width);
        set_hidden(segment, false);
    }
}

static void fist_target_animation_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    uint32_t elapsed_ms = lv_tick_elaps(s_fist_target_animation_started);
    uint32_t consumed_ms = 0;
    uint8_t visible_count = 0;
    ui_fist_check_segment_t visible[UI_FIST_CHECK_MAX_SEGMENTS] = {0};

    for (uint8_t i = 0; i < s_fist_target_animation_count; i++) {
        uint16_t duration = s_fist_target_animation_segments[i].duration_ms;
        visible[i] = s_fist_target_animation_segments[i];
        if (elapsed_ms >= consumed_ms + duration) {
            visible_count = i + 1U;
            consumed_ms += duration;
            continue;
        }
        if (elapsed_ms > consumed_ms) {
            visible[i].duration_ms = (uint16_t)(elapsed_ms - consumed_ms);
            visible_count = i + 1U;
        }
        break;
    }

    render_fist_segments(s_fist_target_segments, visible, visible_count,
                         s_fist_target_animation_unit_ms, true);
    if (visible_count == s_fist_target_animation_count &&
        elapsed_ms >= consumed_ms) {
        render_fist_segments(s_fist_target_segments,
                             s_fist_target_animation_segments,
                             s_fist_target_animation_count,
                             s_fist_target_animation_unit_ms, true);
        if (objects.pnl_sent_letter_graph != NULL) {
            lv_obj_update_layout(objects.pnl_sent_letter_graph);
            lv_obj_invalidate(objects.pnl_sent_letter_graph);
        }
        s_fist_target_animation_active = false;
        lv_timer_pause(s_fist_target_timer);
    }
}

static void start_fist_target_animation(const ui_fist_check_status_t *status,
                                        uint16_t unit_ms)
{
    s_fist_target_animation_count = status->target_segment_count;
    memcpy(s_fist_target_animation_segments, status->target_segments,
           sizeof(s_fist_target_animation_segments));
    s_fist_target_animation_unit_ms = unit_ms;
    s_fist_target_animation_started = lv_tick_get();
    s_fist_target_animation_active = true;
    render_fist_segments(s_fist_target_segments,
                         s_fist_target_animation_segments, 0, unit_ms, true);

    if (s_fist_target_timer == NULL) {
        s_fist_target_timer = lv_timer_create(fist_target_animation_timer_cb, 10, NULL);
    } else {
        lv_timer_resume(s_fist_target_timer);
        lv_timer_reset(s_fist_target_timer);
    }
}

static void fist_user_animation_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    uint32_t elapsed_ms = lv_tick_elaps(s_fist_user_animation_started);
    uint32_t consumed_ms = 0;
    uint8_t visible_count = 0;
    ui_fist_check_segment_t visible[UI_FIST_CHECK_MAX_SEGMENTS] = {0};

    for (uint8_t i = 0; i < s_fist_user_animation_count; i++) {
        uint16_t duration = s_fist_user_animation_segments[i].duration_ms;
        visible[i] = s_fist_user_animation_segments[i];
        if (elapsed_ms >= consumed_ms + duration) {
            visible_count = i + 1U;
            consumed_ms += duration;
            continue;
        }
        if (elapsed_ms > consumed_ms) {
            visible[i].duration_ms = (uint16_t)(elapsed_ms - consumed_ms);
            visible_count = i + 1U;
        }
        break;
    }

    render_fist_segments(s_fist_user_segments, visible, visible_count,
                         s_fist_user_animation_unit_ms, false);
    if (visible_count == s_fist_user_animation_count &&
        elapsed_ms >= consumed_ms) {
        render_fist_segments(s_fist_user_segments,
                             s_fist_user_animation_segments,
                             s_fist_user_animation_count,
                             s_fist_user_animation_unit_ms, false);
        if (objects.pnl_received_letter_graph != NULL) {
            lv_obj_update_layout(objects.pnl_received_letter_graph);
            lv_obj_invalidate(objects.pnl_received_letter_graph);
        }
        s_fist_user_animation_active = false;
        lv_timer_pause(s_fist_user_timer);
    }
}

static void start_fist_user_animation(const ui_fist_check_status_t *status,
                                      uint16_t unit_ms)
{
    s_fist_user_animation_count = status->user_segment_count;
    memcpy(s_fist_user_animation_segments, status->user_segments,
           sizeof(s_fist_user_animation_segments));
    s_fist_user_animation_unit_ms = unit_ms;
    s_fist_user_animation_started = lv_tick_get();
    s_fist_user_animation_active = true;
    render_fist_segments(s_fist_user_segments,
                         s_fist_user_animation_segments, 0, unit_ms, false);

    if (s_fist_user_timer == NULL) {
        s_fist_user_timer = lv_timer_create(fist_user_animation_timer_cb, 10, NULL);
    } else {
        lv_timer_resume(s_fist_user_timer);
        lv_timer_reset(s_fist_user_timer);
    }
}

static void render_fist_check_status(const ui_fist_check_status_t *status)
{
    if (status == NULL) {
        return;
    }
    initialize_fist_graphs();

    uint16_t unit_ms = status->target_wpm != 0U ?
                       (uint16_t)(1200U / status->target_wpm) : 1U;
    if (status->target_playback_id != 0U &&
        status->target_playback_id != s_fist_target_playback_id) {
        s_fist_target_playback_id = status->target_playback_id;
        start_fist_target_animation(status, unit_ms);
    } else if (!s_fist_target_animation_active) {
        render_fist_segments(s_fist_target_segments, status->target_segments,
                             status->target_segment_count, unit_ms, true);
    }
    if (status->user_playback_id != 0U &&
        status->user_playback_id != s_fist_user_playback_id) {
        s_fist_user_playback_id = status->user_playback_id;
        start_fist_user_animation(status, unit_ms);
    } else if (!s_fist_user_animation_active) {
        render_fist_segments(s_fist_user_segments, status->user_segments,
                             status->user_segment_count, unit_ms, false);
    }

    if (objects.lbl_sent_letter != NULL) {
        char target[2] = {status->target_char, '\0'};
        lv_label_set_text(objects.lbl_sent_letter, target);
    }
    if (objects.lbl_review != NULL) {
        lv_label_set_text(objects.lbl_review, status->summary);
    }

    if (status->attempt_complete) {
        char decoded[2] = {status->decoded_char != '\0' ?
                           status->decoded_char : '?', '\0'};
        if (objects.lbl_received_letter != NULL) {
            lv_label_set_text(objects.lbl_received_letter, decoded);
        }
        lv_obj_remove_state(objects.pnl_received_letter, LV_STATE_DISABLED);
    } else {
        if (objects.lbl_received_letter != NULL) {
            lv_label_set_text(objects.lbl_received_letter, "");
        }
        lv_obj_add_state(objects.pnl_received_letter, LV_STATE_DISABLED);
    }

    if (status->replay_available) {
        lv_obj_remove_state(objects.btn_repeat_receive, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(objects.btn_repeat_receive, LV_STATE_DISABLED);
    }
    if (objects.lbl_hint_text != NULL && status->manual_key_unavailable) {
        lv_label_set_text(objects.lbl_hint_text,
                          "Timing Check requires a Straight Key or Bug.\n"
                          "Configure one in Keyer Settings.");
    }
    set_hidden(objects.pnl_hint, !status->manual_key_unavailable);
    update_send_speed_label(status->target_wpm);
}

static void game_anim_y_cb(void *obj, int32_t value)
{
    lv_obj_set_y((lv_obj_t *)obj, value);
}

static void game_anim_opa_cb(void *obj, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)value,
                         LV_PART_MAIN | LV_STATE_DEFAULT);
}

static void game_anim_size_cb(void *obj, int32_t value)
{
    lv_obj_set_size((lv_obj_t *)obj, value, value);
}

static void game_anim_slider_cb(void *obj, int32_t value)
{
    lv_slider_set_value((lv_obj_t *)obj, value, LV_ANIM_OFF);
}

static void game_set_focus_and_timer(ui_game_focus_t focus, uint16_t timer_ms)
{
    lv_obj_t *sliders[] = {objects.sld_call_timer, objects.sld_answer_timer};
    for (size_t i = 0; i < 2U; ++i) {
        if (sliders[i] == NULL) continue;
        lv_anim_delete(sliders[i], NULL);
        lv_slider_set_range(sliders[i], 0, 100);
        lv_slider_set_value(sliders[i], 0, LV_ANIM_OFF);
        lv_obj_remove_flag(sliders[i], LV_OBJ_FLAG_CLICKABLE);
        set_hidden(sliders[i], true);
    }

    lv_obj_t *active_slider = focus == UI_GAME_FOCUS_CALL ? objects.sld_call_timer :
                              focus == UI_GAME_FOCUS_ANSWER ? objects.sld_answer_timer : NULL;
    if (active_slider != NULL && timer_ms > 0U) {
        set_hidden(active_slider, false);
        lv_anim_t timer;
        lv_anim_init(&timer);
        lv_anim_set_var(&timer, active_slider);
        lv_anim_set_exec_cb(&timer, game_anim_slider_cb);
        lv_anim_set_values(&timer, 0, 100);
        lv_anim_set_duration(&timer, timer_ms);
        lv_anim_start(&timer);
    }
}

static void game_set_activity(ui_game_focus_t focus, ui_game_activity_t activity)
{
    const lv_color_t idle = ui_palette_color(COLOR_ID_WELL_BG);
    const lv_color_t purple = ui_palette_color(COLOR_ID_PURPLE_DARK);
    const lv_color_t teal = ui_palette_color(COLOR_ID_TEAL_DARK);
    lv_obj_t *panel = NULL;
    lv_obj_t *icon = NULL;

    if (objects.pnl_call != NULL) {
        lv_obj_set_style_bg_color(objects.pnl_call, idle,
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(objects.pnl_call,
                                      ui_palette_color(COLOR_ID_YELLOW_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_FOCUSED);
    }
    if (objects.pnl_answer != NULL) {
        lv_obj_set_style_bg_color(objects.pnl_answer, idle,
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(objects.pnl_answer,
                                      ui_palette_color(COLOR_ID_YELLOW_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_FOCUSED);
    }
    set_hidden(objects.img_activity_call, true);
    set_hidden(objects.img_activity_answer, true);

    switch (activity) {
    case UI_GAME_ACTIVITY_COPY_SCOUT_SENDS:
        if (objects.pnl_call != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_call, purple,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        if (objects.pnl_answer != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_answer, teal,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        if (objects.img_activity_call != NULL) {
            lv_image_set_src(objects.img_activity_call, &img_icon_activity_send);
            set_hidden(objects.img_activity_call, false);
        }
        if (objects.img_activity_answer != NULL) {
            lv_image_set_src(objects.img_activity_answer, &img_icon_activity_receive);
            set_hidden(objects.img_activity_answer, false);
        }
        return;
    case UI_GAME_ACTIVITY_COPY_USER_SENDS:
        if (objects.pnl_call != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_call, teal,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        if (objects.pnl_answer != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_answer, purple,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        if (objects.img_activity_call != NULL) {
            lv_image_set_src(objects.img_activity_call, &img_icon_activity_receive);
            set_hidden(objects.img_activity_call, false);
        }
        if (objects.img_activity_answer != NULL) {
            lv_image_set_src(objects.img_activity_answer, &img_icon_activity_send);
            set_hidden(objects.img_activity_answer, false);
        }
        return;
    case UI_GAME_ACTIVITY_COPY_CORRECT:
        if (objects.pnl_answer != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_answer, ui_palette_color(COLOR_ID_GREEN),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        return;
    case UI_GAME_ACTIVITY_COPY_WRONG:
        if (objects.pnl_answer != NULL) {
            lv_obj_set_style_bg_color(objects.pnl_answer, ui_palette_color(COLOR_ID_RED),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        return;
    default:
        break;
    }

    if (focus == UI_GAME_FOCUS_CALL) {
        panel = objects.pnl_call;
        icon = objects.img_activity_call;
    } else if (focus == UI_GAME_FOCUS_ANSWER) {
        panel = objects.pnl_answer;
        icon = objects.img_activity_answer;
    }
    if (panel == NULL) return;

    lv_color_t color = idle;
    const lv_image_dsc_t *source = NULL;
    switch (activity) {
    case UI_GAME_ACTIVITY_SEND:
        color = purple;
        source = &img_icon_activity_send;
        break;
    case UI_GAME_ACTIVITY_RECEIVE:
        color = teal;
        source = &img_icon_activity_receive;
        break;
    case UI_GAME_ACTIVITY_TALK:
        color = teal;
        source = &img_icon_activity_talk;
        break;
    case UI_GAME_ACTIVITY_USER_TALK:
        color = purple;
        source = &img_icon_activity_talk;
        break;
    case UI_GAME_ACTIVITY_REVEAL_SEND:
        color = teal;
        source = &img_icon_activity_send;
        break;
    case UI_GAME_ACTIVITY_CORRECT:
        color = ui_palette_color(COLOR_ID_GREEN);
        break;
    case UI_GAME_ACTIVITY_WRONG:
        color = ui_palette_color(COLOR_ID_RED);
        break;
    case UI_GAME_ACTIVITY_WRONG_TALK:
        color = ui_palette_color(COLOR_ID_RED);
        source = &img_icon_activity_talk;
        break;
    case UI_GAME_ACTIVITY_WRONG_SEND:
        color = ui_palette_color(COLOR_ID_RED);
        source = &img_icon_activity_send;
        break;
    default:
        break;
    }
    lv_obj_set_style_bg_color(panel, color, LV_PART_MAIN | LV_STATE_DEFAULT);
    if (icon != NULL && source != NULL) {
        lv_image_set_src(icon, source);
        set_hidden(icon, false);
    }
}

static void game_cancel_timers(void)
{
    if (s_game_score_timer != NULL) {
        lv_timer_delete(s_game_score_timer);
        s_game_score_timer = NULL;
    }
    if (s_game_result_timer != NULL) {
        lv_timer_delete(s_game_result_timer);
        s_game_result_timer = NULL;
    }
}

static void game_reset_result_objects(void)
{
    game_cancel_timers();
    if (objects.img_result_yes != NULL) {
        lv_anim_delete(objects.img_result_yes, NULL);
        lv_obj_set_y(objects.img_result_yes, GAME_RESULT_Y);
        lv_obj_set_style_opa(objects.img_result_yes, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
        set_hidden(objects.img_result_yes, true);
    }
    if (objects.img_result_no != NULL) {
        lv_anim_delete(objects.img_result_no, NULL);
        lv_obj_set_y(objects.img_result_no, GAME_RESULT_Y);
        lv_obj_set_style_opa(objects.img_result_no, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
        set_hidden(objects.img_result_no, true);
    }
    if (objects.pnl_score != NULL) {
        lv_anim_delete(objects.pnl_score, NULL);
        lv_obj_set_y(objects.pnl_score, GAME_SCORE_Y);
        lv_obj_set_size(objects.pnl_score, GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_opa(objects.pnl_score, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

static void game_set_panel_phase(ui_game_phase_t phase)
{
    if (objects.pnl_call != NULL) {
        if (phase == UI_GAME_PHASE_SENDING) {
            lv_obj_add_state(objects.pnl_call, LV_STATE_FOCUSED);
        } else {
            lv_obj_remove_state(objects.pnl_call, LV_STATE_FOCUSED);
        }
    }
    if (objects.pnl_answer != NULL) {
        if (phase == UI_GAME_PHASE_ANSWERING) {
            lv_obj_add_state(objects.pnl_answer, LV_STATE_FOCUSED);
        } else {
            lv_obj_remove_state(objects.pnl_answer, LV_STATE_FOCUSED);
        }
    }
}

static void game_score_pop_done_cb(lv_timer_t *timer)
{
    if (timer == s_game_score_timer) {
        s_game_score_timer = NULL;
    }

    if (objects.pnl_score != NULL) {
        lv_obj_set_size(objects.pnl_score, GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_border_color(objects.pnl_score,
                                      ui_palette_color(COLOR_ID_YELLOW_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    if (objects.lbl_score != NULL) {
        char text[16];
        snprintf(text, sizeof(text), "%u", (unsigned)s_game_pending_score);
        lv_label_set_text(objects.lbl_score, text);
        lv_obj_set_style_text_color(objects.lbl_score, ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
        set_hidden(objects.lbl_score, false);
    }

    lv_timer_delete(timer);
}

static void game_wrong_result_done_cb(lv_timer_t *timer)
{
    if (timer == s_game_result_timer) {
        s_game_result_timer = NULL;
    }

    set_hidden(objects.img_result_no, true);
    set_hidden(objects.pnl_score, true);
    if (objects.pnl_score != NULL) {
        lv_obj_set_y(objects.pnl_score, GAME_SCORE_Y);
        lv_obj_set_size(objects.pnl_score, GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_opa(objects.pnl_score, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
    }

    lv_timer_delete(timer);
}

static void game_correct_anim_done_cb(lv_anim_t *anim)
{
    (void)anim;

    set_hidden(objects.img_result_yes, true);
    set_hidden(objects.lbl_score, true);

    if (objects.pnl_score != NULL) {
        lv_anim_delete(objects.pnl_score, NULL);
        lv_obj_set_y(objects.pnl_score, GAME_SCORE_Y);
        lv_obj_set_style_opa(objects.pnl_score, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_size(objects.pnl_score, GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        set_hidden(objects.pnl_score, false);

        lv_anim_t anim_size;
        lv_anim_init(&anim_size);
        lv_anim_set_var(&anim_size, objects.pnl_score);
        lv_anim_set_exec_cb(&anim_size, game_anim_size_cb);
        lv_anim_set_values(&anim_size, GAME_SCORE_SIZE, GAME_SCORE_POP_SIZE);
        lv_anim_set_duration(&anim_size, GAME_SCORE_POP_MS / 2);
        lv_anim_set_playback_duration(&anim_size, GAME_SCORE_POP_MS / 2);
        lv_anim_start(&anim_size);
    }

    s_game_score_timer = lv_timer_create(game_score_pop_done_cb,
                                         GAME_SCORE_POP_MS,
                                         NULL);
    if (s_game_score_timer != NULL) {
        lv_timer_set_repeat_count(s_game_score_timer, 1);
    }
}

static void game_start_correct_animation(uint16_t score)
{
    game_reset_result_objects();
    s_game_last_result_correct = true;
    s_game_pending_score = score;

    if (objects.img_result_yes != NULL) {
        set_hidden(objects.img_result_yes, false);
        lv_obj_move_foreground(objects.img_result_yes);

        lv_anim_t anim_y;
        lv_anim_init(&anim_y);
        lv_anim_set_var(&anim_y, objects.img_result_yes);
        lv_anim_set_exec_cb(&anim_y, game_anim_y_cb);
        lv_anim_set_values(&anim_y, GAME_RESULT_Y, GAME_SCORE_Y);
        lv_anim_set_duration(&anim_y, GAME_RESULT_ANIM_MS);
        lv_anim_start(&anim_y);

        lv_anim_t anim_opa;
        lv_anim_init(&anim_opa);
        lv_anim_set_var(&anim_opa, objects.img_result_yes);
        lv_anim_set_exec_cb(&anim_opa, game_anim_opa_cb);
        lv_anim_set_values(&anim_opa, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&anim_opa, GAME_RESULT_ANIM_MS);
        lv_anim_set_completed_cb(&anim_opa, game_correct_anim_done_cb);
        lv_anim_start(&anim_opa);
    }
}

static void game_start_wrong_animation(void)
{
    game_reset_result_objects();
    s_game_last_result_correct = false;

    if (objects.img_result_no != NULL) {
        set_hidden(objects.img_result_no, false);
        lv_obj_move_foreground(objects.img_result_no);
    }

    if (objects.pnl_score != NULL && !lv_obj_has_flag(objects.pnl_score, LV_OBJ_FLAG_HIDDEN)) {
        lv_anim_t anim_y;
        lv_anim_init(&anim_y);
        lv_anim_set_var(&anim_y, objects.pnl_score);
        lv_anim_set_exec_cb(&anim_y, game_anim_y_cb);
        lv_anim_set_values(&anim_y, GAME_SCORE_Y, GAME_RESULT_Y);
        lv_anim_set_duration(&anim_y, GAME_RESULT_ANIM_MS);
        lv_anim_start(&anim_y);

        lv_anim_t anim_opa;
        lv_anim_init(&anim_opa);
        lv_anim_set_var(&anim_opa, objects.pnl_score);
        lv_anim_set_exec_cb(&anim_opa, game_anim_opa_cb);
        lv_anim_set_values(&anim_opa, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&anim_opa, GAME_RESULT_ANIM_MS);
        lv_anim_start(&anim_opa);
    }

    s_game_result_timer = lv_timer_create(game_wrong_result_done_cb,
                                          GAME_RESULT_ANIM_MS,
                                          NULL);
    if (s_game_result_timer != NULL) {
        lv_timer_set_repeat_count(s_game_result_timer, 1);
    }
}

static void game_hide_result(void)
{
    game_reset_result_objects();
    if (s_game_last_result_correct && s_game_pending_score > 0U) {
        set_hidden(objects.pnl_score, false);
        if (objects.lbl_score != NULL) {
            char text[16];
            snprintf(text, sizeof(text), "%u", (unsigned)s_game_pending_score);
            lv_label_set_text(objects.lbl_score, text);
            lv_obj_set_style_text_color(objects.lbl_score, ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
            set_hidden(objects.lbl_score, false);
        }
    } else {
        set_hidden(objects.pnl_score, true);
        set_hidden(objects.lbl_score, true);
    }
}

static void render_game_status(const ui_game_status_t *status)
{
    if (status == NULL) {
        return;
    }

    s_last_game_status = *status;
    s_last_game_status_valid = true;
    update_send_speed_label(status->wpm);

    if (status->title[0] != '\0' && objects.wgt_title_bar_game__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_game__lbl_title, status->title);
    }
    if (objects.lbl_call != NULL) {
        prosign_label_set_text(objects.lbl_call, status->prompt);
    }
    if (objects.lbl_answer != NULL) {
        lv_label_set_recolor(objects.lbl_answer, true);
        prosign_label_set_text(objects.lbl_answer, status->answer);
    }
    if (status->result == UI_GAME_RESULT_NONE) {
        const bool show_score = status->score > 0U;
        if (objects.lbl_score != NULL) {
            char score_text[16];
            snprintf(score_text, sizeof(score_text), "%u", (unsigned)status->score);
            lv_label_set_text(objects.lbl_score, score_text);
            set_hidden(objects.lbl_score, !show_score);
        }
        set_hidden(objects.pnl_score, !show_score);
    }

    bool show_info = status->info[0] != '\0';
    if (objects.lbl_info != NULL) {
        prosign_label_set_text(objects.lbl_info, status->info);
    }
    set_hidden(objects.lbl_info, !show_info);

    if (status->focus == UI_GAME_FOCUS_CALL) {
        game_set_panel_phase(UI_GAME_PHASE_SENDING);
    } else if (status->focus == UI_GAME_FOCUS_ANSWER) {
        game_set_panel_phase(UI_GAME_PHASE_ANSWERING);
    } else {
        game_set_panel_phase(status->phase);
    }
    game_set_focus_and_timer(status->focus, status->timer_ms);
    game_set_activity(status->focus, status->activity);

    if (status->result == UI_GAME_RESULT_CORRECT) {
        game_start_correct_animation(status->score);
    } else if (status->result == UI_GAME_RESULT_WRONG) {
        game_start_wrong_animation();
    } else if (status->phase == UI_GAME_PHASE_IDLE) {
        game_hide_result();
    }
}

static void flashcard_cancel_result_timers(void)
{
    if (s_flashcard_score_timer != NULL) {
        lv_timer_delete(s_flashcard_score_timer);
        s_flashcard_score_timer = NULL;
    }
    if (s_flashcard_result_timer != NULL) {
        lv_timer_delete(s_flashcard_result_timer);
        s_flashcard_result_timer = NULL;
    }
}

static void flashcard_reset_result_objects(void)
{
    flashcard_cancel_result_timers();
    lv_obj_t *images[2] = {
        objects.img_result_yes_flashcard,
        objects.img_result_no_flashcard,
    };
    for (size_t i = 0; i < 2U; i++) {
        if (images[i] == NULL) continue;
        lv_anim_delete(images[i], NULL);
        lv_obj_set_y(images[i], FLASHCARD_RESULT_Y);
        lv_obj_set_style_opa(images[i], LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
        set_hidden(images[i], true);
    }
    if (objects.pnl_score_flashcard != NULL) {
        lv_anim_delete(objects.pnl_score_flashcard, NULL);
        lv_obj_set_y(objects.pnl_score_flashcard, FLASHCARD_SCORE_Y);
        lv_obj_set_size(objects.pnl_score_flashcard,
                        GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_opa(objects.pnl_score_flashcard, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
    }
}

static void flashcard_score_pop_done_cb(lv_timer_t *timer)
{
    if (timer == s_flashcard_score_timer) s_flashcard_score_timer = NULL;
    if (objects.pnl_score_flashcard != NULL) {
        lv_obj_set_size(objects.pnl_score_flashcard,
                        GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_border_color(objects.pnl_score_flashcard,
                                      ui_palette_color(COLOR_ID_YELLOW_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    if (objects.lbl_score_flashcard != NULL) {
        char text[16];
        snprintf(text, sizeof(text), "%u", (unsigned)s_flashcard_pending_score);
        lv_label_set_text(objects.lbl_score_flashcard, text);
        lv_obj_set_style_text_color(objects.lbl_score_flashcard,
                                    ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
        set_hidden(objects.lbl_score_flashcard, false);
    }
    lv_timer_delete(timer);
}

static void flashcard_correct_anim_done_cb(lv_anim_t *anim)
{
    (void)anim;
    set_hidden(objects.img_result_yes_flashcard, true);
    set_hidden(objects.lbl_score_flashcard, true);
    if (objects.pnl_score_flashcard != NULL) {
        lv_anim_delete(objects.pnl_score_flashcard, NULL);
        lv_obj_set_y(objects.pnl_score_flashcard, FLASHCARD_SCORE_Y);
        lv_obj_set_style_opa(objects.pnl_score_flashcard, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_size(objects.pnl_score_flashcard,
                        GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        set_hidden(objects.pnl_score_flashcard, false);
        lv_anim_t size;
        lv_anim_init(&size);
        lv_anim_set_var(&size, objects.pnl_score_flashcard);
        lv_anim_set_exec_cb(&size, game_anim_size_cb);
        lv_anim_set_values(&size, GAME_SCORE_SIZE, GAME_SCORE_POP_SIZE);
        lv_anim_set_duration(&size, GAME_SCORE_POP_MS / 2);
        lv_anim_set_playback_duration(&size, GAME_SCORE_POP_MS / 2);
        lv_anim_start(&size);
    }
    s_flashcard_score_timer = lv_timer_create(flashcard_score_pop_done_cb,
                                               GAME_SCORE_POP_MS, NULL);
    if (s_flashcard_score_timer != NULL)
        lv_timer_set_repeat_count(s_flashcard_score_timer, 1);
}

static void flashcard_wrong_anim_done_cb(lv_timer_t *timer)
{
    if (timer == s_flashcard_result_timer) s_flashcard_result_timer = NULL;
    set_hidden(objects.img_result_no_flashcard, true);
    set_hidden(objects.pnl_score_flashcard, true);
    if (objects.pnl_score_flashcard != NULL) {
        lv_obj_set_y(objects.pnl_score_flashcard, FLASHCARD_SCORE_Y);
        lv_obj_set_size(objects.pnl_score_flashcard,
                        GAME_SCORE_SIZE, GAME_SCORE_SIZE);
        lv_obj_set_style_opa(objects.pnl_score_flashcard, LV_OPA_COVER,
                             LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    lv_timer_delete(timer);
}

static void flashcard_start_correct_animation(uint16_t score)
{
    flashcard_reset_result_objects();
    s_flashcard_pending_score = score;
    if (objects.img_result_yes_flashcard == NULL) return;
    set_hidden(objects.img_result_yes_flashcard, false);
    lv_obj_move_foreground(objects.img_result_yes_flashcard);
    lv_anim_t y;
    lv_anim_init(&y);
    lv_anim_set_var(&y, objects.img_result_yes_flashcard);
    lv_anim_set_exec_cb(&y, game_anim_y_cb);
    lv_anim_set_values(&y, FLASHCARD_RESULT_Y, FLASHCARD_SCORE_Y);
    lv_anim_set_duration(&y, GAME_RESULT_ANIM_MS);
    lv_anim_start(&y);
    lv_anim_t opacity;
    lv_anim_init(&opacity);
    lv_anim_set_var(&opacity, objects.img_result_yes_flashcard);
    lv_anim_set_exec_cb(&opacity, game_anim_opa_cb);
    lv_anim_set_values(&opacity, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&opacity, GAME_RESULT_ANIM_MS);
    lv_anim_set_completed_cb(&opacity, flashcard_correct_anim_done_cb);
    lv_anim_start(&opacity);
}

static void flashcard_start_wrong_animation(void)
{
    flashcard_reset_result_objects();
    if (objects.img_result_no_flashcard != NULL) {
        set_hidden(objects.img_result_no_flashcard, false);
        lv_obj_move_foreground(objects.img_result_no_flashcard);
    }
    if (objects.pnl_score_flashcard != NULL &&
        !lv_obj_has_flag(objects.pnl_score_flashcard, LV_OBJ_FLAG_HIDDEN)) {
        lv_anim_t y;
        lv_anim_init(&y);
        lv_anim_set_var(&y, objects.pnl_score_flashcard);
        lv_anim_set_exec_cb(&y, game_anim_y_cb);
        lv_anim_set_values(&y, FLASHCARD_SCORE_Y, FLASHCARD_RESULT_Y);
        lv_anim_set_duration(&y, GAME_RESULT_ANIM_MS);
        lv_anim_start(&y);
        lv_anim_t opacity;
        lv_anim_init(&opacity);
        lv_anim_set_var(&opacity, objects.pnl_score_flashcard);
        lv_anim_set_exec_cb(&opacity, game_anim_opa_cb);
        lv_anim_set_values(&opacity, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&opacity, GAME_RESULT_ANIM_MS);
        lv_anim_start(&opacity);
    }
    s_flashcard_result_timer = lv_timer_create(flashcard_wrong_anim_done_cb,
                                                GAME_RESULT_ANIM_MS, NULL);
    if (s_flashcard_result_timer != NULL)
        lv_timer_set_repeat_count(s_flashcard_result_timer, 1);
}

/* Answer feedback follows the state rule (UI-FR-222): each graded look is a
 * child style variant of stl_button_flashcard and stl_label_flashcard, which
 * C swaps with the base style through the generated add/remove style
 * functions. No state carries the grade; FOCUSED stays encoder focus. */
typedef enum {
    FLASHCARD_LOOK_NORMAL = 0,
    FLASHCARD_LOOK_CORRECT,   /* the selected answer is correct */
    FLASHCARD_LOOK_WRONG,     /* the selected answer is wrong */
    FLASHCARD_LOOK_REVEALED,  /* the correct answer, after a wrong choice */
} flashcard_answer_look_t;

/* The look each answer has now. The generated screen starts every answer on
 * the base styles, and screens are never deleted, so the tracking stays
 * valid; it also avoids a style refresh on every status event. */
static flashcard_answer_look_t s_flashcard_answer_looks[4];

static void flashcard_remove_button_look(lv_obj_t *button, flashcard_answer_look_t look)
{
    switch (look) {
    case FLASHCARD_LOOK_CORRECT: remove_style_stl_button_flashcard_correct(button); break;
    case FLASHCARD_LOOK_WRONG: remove_style_stl_button_flashcard_wrong(button); break;
    case FLASHCARD_LOOK_REVEALED: remove_style_stl_button_flashcard_revealed(button); break;
    default: remove_style_stl_button_flashcard(button); break;
    }
}

static void flashcard_add_button_look(lv_obj_t *button, flashcard_answer_look_t look)
{
    switch (look) {
    case FLASHCARD_LOOK_CORRECT: add_style_stl_button_flashcard_correct(button); break;
    case FLASHCARD_LOOK_WRONG: add_style_stl_button_flashcard_wrong(button); break;
    case FLASHCARD_LOOK_REVEALED: add_style_stl_button_flashcard_revealed(button); break;
    default: add_style_stl_button_flashcard(button); break;
    }
}

static void flashcard_set_answer_look(size_t index, lv_obj_t *button, lv_obj_t *label,
                                      flashcard_answer_look_t look)
{
    flashcard_answer_look_t old = s_flashcard_answer_looks[index];
    if (old == look) return;
    if (button != NULL) {
        flashcard_remove_button_look(button, old);
        flashcard_add_button_look(button, look);
    }
    if (label != NULL) {
        if (old == FLASHCARD_LOOK_NORMAL) {
            remove_style_stl_label_flashcard(label);
            add_style_stl_label_flashcard_result(label);
        } else if (look == FLASHCARD_LOOK_NORMAL) {
            remove_style_stl_label_flashcard_result(label);
            add_style_stl_label_flashcard(label);
        }
    }
    s_flashcard_answer_looks[index] = look;
}

static void render_flashcard_status(const ui_flashcard_status_t *status)
{
    if (status == NULL || objects.scr_flashcard_game == NULL) return;
    s_last_flashcard_status = *status;
    s_last_flashcard_status_valid = true;
    lv_obj_t *buttons[4] = {
        objects.btn_flashcard_answer_1, objects.btn_flashcard_answer_2,
        objects.btn_flashcard_answer_3, objects.btn_flashcard_answer_4,
    };
    lv_obj_t *labels[4] = {
        objects.lbl_answer_1, objects.lbl_answer_2,
        objects.lbl_answer_3, objects.lbl_answer_4,
    };
    flashcard_answer_look_t looks[4] = {
        FLASHCARD_LOOK_NORMAL, FLASHCARD_LOOK_NORMAL,
        FLASHCARD_LOOK_NORMAL, FLASHCARD_LOOK_NORMAL,
    };
    if (status->phase == UI_FLASHCARD_PHASE_RESULT) {
        if (status->selected_index >= 0 && status->selected_index < 4) {
            looks[status->selected_index] =
                status->result == UI_GAME_RESULT_CORRECT ?
                FLASHCARD_LOOK_CORRECT : FLASHCARD_LOOK_WRONG;
        }
        if (status->result == UI_GAME_RESULT_WRONG &&
            status->correct_index >= 0 && status->correct_index < 4) {
            looks[status->correct_index] = FLASHCARD_LOOK_REVEALED;
        }
    }
    for (size_t i = 0; i < 4U; i++) {
        if (labels[i]) prosign_label_set_text(labels[i], status->answers[i]);
        if (buttons[i]) {
            lv_obj_remove_state(buttons[i], LV_STATE_DISABLED);
            if (status->phase == UI_FLASHCARD_PHASE_ANSWERING)
                lv_obj_add_flag(buttons[i], LV_OBJ_FLAG_CLICKABLE);
            else
                lv_obj_remove_flag(buttons[i], LV_OBJ_FLAG_CLICKABLE);
            if (status->phase != UI_FLASHCARD_PHASE_ANSWERING &&
                status->phase != UI_FLASHCARD_PHASE_RESULT)
                lv_obj_add_state(buttons[i], LV_STATE_DISABLED);
        }
        flashcard_set_answer_look(i, buttons[i], labels[i], looks[i]);
    }
    update_send_speed_label(status->wpm);
    if (objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__lbl_speed) {
        char speed[8];
        snprintf(speed, sizeof(speed), "%u", (unsigned)status->wpm);
        lv_label_set_text(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__lbl_speed,
                          speed);
    }
    /* Match scr_game: do not publish the new score until the correct-answer
     * travel and pop animations have completed. */
    if (status->result == UI_GAME_RESULT_NONE &&
        objects.lbl_score_flashcard) {
        char score[16];
        snprintf(score, sizeof(score), "%u", (unsigned)status->score);
        lv_label_set_text(objects.lbl_score_flashcard, score);
    }
    if (status->phase == UI_FLASHCARD_PHASE_RESULT &&
        status->result == UI_GAME_RESULT_CORRECT) {
        flashcard_start_correct_animation(status->score);
    } else if (status->phase == UI_FLASHCARD_PHASE_RESULT &&
               status->result == UI_GAME_RESULT_WRONG) {
        flashcard_start_wrong_animation();
    } else {
        flashcard_reset_result_objects();
        set_hidden(objects.pnl_score_flashcard, status->score == 0U);
        set_hidden(objects.lbl_score_flashcard, status->score == 0U);
    }
}

static lv_obj_t *submenu_button(size_t index)
{
    switch (index) {
    case 0: return objects.btn_sub_item_1;
    case 1: return objects.btn_sub_item_2;
    case 2: return objects.btn_sub_item_3;
    case 3: return objects.btn_sub_item_4;
    case 4: return objects.btn_sub_item_5;
    case 5: return objects.btn_sub_item_6;
    case 6: return objects.btn_sub_item_7;
    case 7: return objects.btn_sub_item_8;
    case 8: return objects.btn_sub_item_9;
    case 9: return objects.btn_sub_item_10;
    case 10: return objects.btn_sub_item_11;
    case 11: return objects.btn_sub_item_12;
    default: return NULL;
    }
}

static lv_obj_t *submenu_label(size_t index)
{
    switch (index) {
    case 0: return objects.lbl_sub_item_1;
    case 1: return objects.lbl_sub_item_2;
    case 2: return objects.lbl_sub_item_3;
    case 3: return objects.lbl_sub_item_4;
    case 4: return objects.lbl_sub_item_5;
    case 5: return objects.lbl_sub_item_6;
    case 6: return objects.lbl_sub_item_7;
    case 7: return objects.lbl_sub_item_8;
    case 8: return objects.lbl_sub_item_9;
    case 9: return objects.lbl_sub_item_10;
    case 10: return objects.lbl_sub_item_11;
    case 11: return objects.lbl_sub_item_12;
    default: return NULL;
    }
}

// Applies a screen family's submenu-button variants with the generated EEZ
// style functions. Each variant flattens its base (`stl_button_sub`,
// `stl_label_button_sub`), so one variant per object is enough.
static void apply_submenu_button_family(lv_obj_t *button, lv_obj_t *label,
                                        ui_screen_family_t family)
{
    if (button == NULL || label == NULL) {
        return;
    }

    remove_style_stl_button_sub_receive(button);
    remove_style_stl_button_sub_send(button);
    remove_style_stl_button_sub_settings(button);
    remove_style_stl_label_button_sub_receive(label);
    remove_style_stl_label_button_sub_send(label);
    remove_style_stl_label_button_sub_settings(label);

    switch (family) {
    case SCREEN_FAMILY_RECEIVE:
        add_style_stl_button_sub_receive(button);
        add_style_stl_label_button_sub_receive(label);
        break;
    case SCREEN_FAMILY_SEND:
        add_style_stl_button_sub_send(button);
        add_style_stl_label_button_sub_send(label);
        break;
    case SCREEN_FAMILY_SETTINGS:
        add_style_stl_button_sub_settings(button);
        add_style_stl_label_button_sub_settings(label);
        break;
    case SCREEN_FAMILY_HOME:
    default:
        break;
    }
}

static void configure_submenu(const submenu_model_t *model)
{
    if (model == NULL) {
        return;
    }

    s_current_submenu_family = model->family;
    memset(s_submenu_actions, 0, sizeof(s_submenu_actions));
    s_submenu_encoder_index = 0;

    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_menu_sub), model->family, model->title);
    set_hidden(objects.wgt_title_bar_menu_sub__wgt_speed_control_titlebar, true);
    set_hidden(objects.wgt_title_bar_menu_sub__wgt_speed_control_titlebar__pnl_speed_controls, true);
    if (model->family == SCREEN_FAMILY_SETTINGS) {
        show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_menu_sub),
                               TITLE_BUTTONS(TITLE_BUTTON_BACK));
    }

    if (objects.lbl_activity != NULL) {
        lv_label_set_text(objects.lbl_activity, model->activity);
    }

    for (size_t i = 0; i < 12U; i++) {
        lv_obj_t *button = submenu_button(i);
        lv_obj_t *label = submenu_label(i);
        bool visible = i < model->item_count;

        set_hidden(button, !visible);
        set_disabled(button, !visible);
        apply_submenu_button_family(button, label, model->family);

        if (visible && model->items != NULL) {
            s_submenu_actions[i] = model->items[i].action;
            if (label != NULL) {
                lv_label_set_text(label, model->items[i].label);
            }
        }
    }
}

static void prepare_receive_submenu(void)
{
    app_ensure_screen(SCREEN_ID_SCR_MENU_SUB);
    if (!isScreenCreated(SCREEN_ID_SCR_MENU_SUB)) {
        ESP_LOGE(TAG, "Cannot open Receive submenu: screen creation failed");
        return;
    }
    configure_submenu(&SUBMENU_RECEIVE);
}

static void prepare_send_submenu(void)
{
    app_ensure_screen(SCREEN_ID_SCR_MENU_SUB);
    if (!isScreenCreated(SCREEN_ID_SCR_MENU_SUB)) {
        ESP_LOGE(TAG, "Cannot open Send submenu: screen creation failed");
        return;
    }
    configure_submenu(&SUBMENU_SEND);
}

static void prepare_settings_submenu(void)
{
    app_ensure_screen(SCREEN_ID_SCR_MENU_SUB);
    if (!isScreenCreated(SCREEN_ID_SCR_MENU_SUB)) {
        ESP_LOGE(TAG, "Cannot open Settings submenu: screen creation failed");
        return;
    }
    configure_submenu(&SUBMENU_SETTINGS);
}

static void send_nav_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        prepare_send_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void receive_nav_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        prepare_receive_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void settings_nav_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        prepare_settings_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void submenu_home_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        app_load_screen(SCREEN_ID_SCR_MENU_MAIN);
    }
}

static void send_practice_render_percentages(void);

static void open_send_practice(bool preserve_text)
{
    app_ensure_screen(SCREEN_ID_SCR_SEND_PRACTICE);
    if (!isScreenCreated(SCREEN_ID_SCR_SEND_PRACTICE)) {
        ESP_LOGE(TAG, "Cannot open Send Practice: screen creation failed");
        return;
    }
    clear_send_practice_text();
    send_preset_clear_checked_state();
    render_send_preset_model(NULL);

    /* QSB is deliberately session-local: re-entry starts disabled at 50%. */
    s_qsb_ui_initializing = true;
    if (objects.cbx_qsb != NULL) {
        lv_obj_remove_state(objects.cbx_qsb, LV_STATE_CHECKED);
    }
    if (objects.sld_qsb != NULL) {
        lv_slider_set_range(objects.sld_qsb, 0, 100);
        lv_slider_set_value(objects.sld_qsb, 50, LV_ANIM_OFF);
    }
    s_qsb_ui_initializing = false;
    s_qsb_last_publish_valid = false;
    s_qsb_last_published_intensity = -1;

    /* QRN is deliberately session-local: re-entry starts disabled at 50%. */
    s_qrn_ui_initializing = true;
    if (objects.cbx_qrn != NULL) {
        lv_obj_remove_state(objects.cbx_qrn, LV_STATE_CHECKED);
    }
    if (objects.sld_qrn != NULL) {
        lv_slider_set_range(objects.sld_qrn, 0, 100);
        lv_slider_set_value(objects.sld_qrn, 50, LV_ANIM_OFF);
    }
    s_qrn_ui_initializing = false;
    s_qrn_last_publish_valid = false;
    s_qrn_last_published_intensity = -1;

    /* QRM also starts muted, while its prepared QSO continues off-air. */
    s_qrm_ui_initializing = true;
    if (objects.cbx_qrm != NULL) {
        lv_obj_remove_state(objects.cbx_qrm, LV_STATE_CHECKED);
    }
    if (objects.sld_qrm != NULL) {
        lv_slider_set_range(objects.sld_qrm, 0, 100);
        lv_slider_set_value(objects.sld_qrm, 50, LV_ANIM_OFF);
    }
    s_qrm_ui_initializing = false;
    s_qrm_last_publish_valid = false;
    s_qrm_last_published_intensity = -1;

    s_send_effects_muted = false;
    s_mute_restore_qsb = false;
    s_mute_restore_qrn = false;
    s_mute_restore_qrm = false;
    if (objects.btn_mute != NULL) {
        lv_obj_remove_state(objects.btn_mute, LV_STATE_CHECKED);
    }
    send_practice_render_percentages();

    set_hidden(objects.pnl_preset, true);
#if MORSESCOUT_USB_LINK
    // An unconfirmed Computer Link panel is discarded on re-entry.
    set_hidden(objects.pnl_online, true);
    if (s_send_practice_title_editing) {
        send_practice_title_bar_restore();
    }
    set_hidden(objects.wgt_title_bar_send_practice__btn_title_online, false);
#endif
    set_hidden(objects.wgt_title_bar_send_practice__btn_title_wrench,
               !s_advanced_controls_enabled);
    if (objects.wgt_title_bar_send_practice__btn_title_wrench != NULL) {
        lv_obj_remove_state(objects.wgt_title_bar_send_practice__btn_title_wrench,
                            LV_STATE_CHECKED);
    }
    set_hidden(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls, true);
    app_load_screen(SCREEN_ID_SCR_SEND_PRACTICE);
    update_scrollbar(&s_scroll_send_practice);
    ui_app_action_event_t start_action = {
        .action = UI_APP_ACTION_SEND_PRACTICE_START,
        .data.send_practice_preserve_text = preserve_text,
    };
    invoke_action(&start_action);
}

typedef struct {
    lv_obj_t *button;
    char value;
} fist_key_binding_t;

static size_t get_fist_key_bindings(fist_key_binding_t *bindings, size_t capacity)
{
#define FIST_KEY(obj_name, ch) do { \
    if (count < capacity) bindings[count++] = (fist_key_binding_t){objects.obj_name, ch}; \
} while (0)
    size_t count = 0;
    FIST_KEY(btn_a, 'A'); FIST_KEY(btn_b, 'B'); FIST_KEY(btn_c, 'C');
    FIST_KEY(btn_d, 'D'); FIST_KEY(btn_e, 'E'); FIST_KEY(btn_f, 'F');
    FIST_KEY(btn_g, 'G'); FIST_KEY(btn_h, 'H'); FIST_KEY(btn_i, 'I');
    FIST_KEY(btn_j, 'J'); FIST_KEY(btn_k, 'K'); FIST_KEY(btn_l, 'L');
    FIST_KEY(btn_m, 'M'); FIST_KEY(btn_n, 'N'); FIST_KEY(btn_o, 'O');
    FIST_KEY(btn_p, 'P'); FIST_KEY(btn_q, 'Q'); FIST_KEY(btn_r, 'R');
    FIST_KEY(btn_s, 'S'); FIST_KEY(btn_t, 'T'); FIST_KEY(btn_u, 'U');
    FIST_KEY(btn_v, 'V'); FIST_KEY(btn_w, 'W'); FIST_KEY(btn_x, 'X');
    FIST_KEY(btn_y, 'Y'); FIST_KEY(btn_z, 'Z');
    FIST_KEY(btn_zero, '0'); FIST_KEY(btn_one, '1'); FIST_KEY(btn_two, '2');
    FIST_KEY(btn_three, '3'); FIST_KEY(btn_four, '4'); FIST_KEY(btn_five, '5');
    FIST_KEY(btn_six, '6'); FIST_KEY(btn_seven, '7'); FIST_KEY(btn_eight, '8');
    FIST_KEY(btn_nine, '9');
    FIST_KEY(btn_dash, '-'); FIST_KEY(btn_exclamation, '!');
    FIST_KEY(btn_comma, ','); FIST_KEY(btn_period, '.');
    FIST_KEY(btn_slash, '/'); FIST_KEY(btn_question, '?');
#undef FIST_KEY
    return count;
}

static void set_fist_keyboard_selection(char selected)
{
    fist_key_binding_t bindings[42];
    size_t count = get_fist_key_bindings(bindings, 42);
    for (size_t i = 0; i < count; i++) {
        if (bindings[i].button == NULL) {
            continue;
        }
        if (bindings[i].value == selected) {
            lv_obj_add_state(bindings[i].button, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(bindings[i].button, LV_STATE_CHECKED);
        }
    }
}

static void open_fist_check(void)
{
    app_ensure_screen(SCREEN_ID_SCR_FIST_CHECK);
    if (!isScreenCreated(SCREEN_ID_SCR_FIST_CHECK)) {
        ESP_LOGE(TAG, "Cannot open Timing Check: screen creation failed");
        return;
    }
    stop_active_exercise();
    initialize_fist_graphs();
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_fist_check),
                            SCREEN_FAMILY_SEND, "TIMING CHECK");
    set_hidden(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar, false);
    set_hidden(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__pnl_speed_controls,
               true);
    set_hidden(objects.pnl_keyboard, true);
    set_hidden(objects.pnl_hint, true);
    lv_label_set_text(objects.lbl_received_letter, "");
    lv_obj_add_state(objects.pnl_received_letter, LV_STATE_DISABLED);
    lv_obj_add_state(objects.btn_repeat_receive, LV_STATE_DISABLED);
    set_fist_keyboard_selection(s_fist_target);
    app_load_screen(SCREEN_ID_SCR_FIST_CHECK);
    invoke_simple_action(UI_APP_ACTION_FIST_CHECK_START);
}

static void style_game_screen_title(void)
{
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game),
                            SCREEN_FAMILY_SEND, NULL);
}

static void reset_game_screen(const char *title)
{
    style_game_screen_title();
    if (objects.wgt_title_bar_game__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_game__lbl_title,
                          title != NULL ? title : "COPY ONE");
    }
    if (objects.lbl_call != NULL) {
        prosign_label_set_text(objects.lbl_call, "");
    }
    if (objects.lbl_answer != NULL) {
        prosign_label_set_text(objects.lbl_answer, "");
    }
    if (objects.lbl_info != NULL) {
        prosign_label_set_text(objects.lbl_info, "");
    }
    if (objects.lbl_score != NULL) {
        lv_label_set_text(objects.lbl_score, "0");
        set_hidden(objects.lbl_score, true);
    }
    set_hidden(objects.lbl_info, true);
    game_set_focus_and_timer(UI_GAME_FOCUS_NONE, 0);
    set_hidden(objects.pnl_score, true);
    game_set_panel_phase(UI_GAME_PHASE_IDLE);
    game_reset_result_objects();
    set_hidden(objects.wgt_title_bar_game__wgt_speed_control_titlebar__pnl_speed_controls, true);
}

static const char *copy_game_title(ui_send_game_mode_t mode)
{
    switch (mode) {
    case UI_SEND_GAME_COPY_TWO:
        return "COPY TWO";
    case UI_SEND_GAME_COPY_WORD:
        return "COPY WORD";
    case UI_SEND_GAME_COPY_CALL:
        return "COPY CALL";
    case UI_SEND_GAME_COPY_ABBREVIATION:
        return "COPY ABBREVIATION";
    case UI_SEND_GAME_COPY_Q_CODE:
        return "COPY Q-CODE";
    case UI_SEND_GAME_COPY_ONE:
    default:
        return "COPY ONE";
    }
}

static void open_send_game(ui_send_game_mode_t mode,
                           bool include_us,
                           bool include_canada,
                           bool include_international,
                           uint8_t us_weight,
                           uint8_t canada_weight,
                           uint8_t international_weight,
                           bool show_info)
{
    s_last_send_game_mode = (uint8_t)mode;
    s_last_send_game_flags = (include_us ? UINT8_C(0x01) : 0U) |
                             (include_canada ? UINT8_C(0x02) : 0U) |
                             (include_international ? UINT8_C(0x04) : 0U) |
                             (show_info ? UINT8_C(0x08) : 0U);
    s_game_is_koch = false;
    stop_active_exercise();
    app_ensure_screen(SCREEN_ID_SCR_GAME);
    if (!isScreenCreated(SCREEN_ID_SCR_GAME)) {
        ESP_LOGE(TAG, "Cannot open game screen: creation failed");
        return;
    }
    reset_game_screen(copy_game_title(mode));
    app_load_screen(SCREEN_ID_SCR_GAME);

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SEND_GAME_START,
        .data = {
            .send_game = {
                .mode = (uint8_t)mode,
                .include_us = include_us,
                .include_canada = include_canada,
                .include_international = include_international,
                .us_weight = us_weight,
                .canada_weight = canada_weight,
                .international_weight = international_weight,
                .show_info = show_info,
                .advanced_options = mode == UI_SEND_GAME_COPY_CALL
                                        ? s_copy_call_draft.advanced_options
                                        : false,
                .remembered_weight = {
                    mode == UI_SEND_GAME_COPY_CALL
                        ? s_copy_call_draft.remembered_weight[0] : us_weight,
                    mode == UI_SEND_GAME_COPY_CALL
                        ? s_copy_call_draft.remembered_weight[1] : canada_weight,
                    mode == UI_SEND_GAME_COPY_CALL
                        ? s_copy_call_draft.remembered_weight[2] : international_weight,
                },
                .locked_origin = mode == UI_SEND_GAME_COPY_CALL
                                     ? s_copy_call_draft.locked_origin : -1,
            },
        },
    };
    invoke_action(&action);
}

static lv_obj_t *koch_checkbox(size_t index)
{
    switch (index) {
    case 0: return objects.cbx_lesson_1;
    case 1: return objects.cbx_lesson_2;
    case 2: return objects.cbx_lesson_3;
    case 3: return objects.cbx_lesson_4;
    case 4: return objects.cbx_lesson_5;
    case 5: return objects.cbx_lesson_6;
    case 6: return objects.cbx_lesson_7;
    case 7: return objects.cbx_lesson_8;
    case 8: return objects.cbx_lesson_9;
    case 9: return objects.cbx_lesson_10;
    case 10: return objects.cbx_lesson_11;
    case 11: return objects.cbx_lesson_12;
    case 12: return objects.cbx_lesson_13;
    case 13: return objects.cbx_lesson_14;
    case 14: return objects.cbx_lesson_15;
    default: return NULL;
    }
}

static lv_obj_t *koch_panel(size_t index)
{
    switch (index) {
    case 0: return objects.pnl_lesson_1;
    case 1: return objects.pnl_lesson_2;
    case 2: return objects.pnl_lesson_3;
    case 3: return objects.pnl_lesson_4;
    case 4: return objects.pnl_lesson_5;
    case 5: return objects.pnl_lesson_6;
    case 6: return objects.pnl_lesson_7;
    case 7: return objects.pnl_lesson_8;
    case 8: return objects.pnl_lesson_9;
    case 9: return objects.pnl_lesson_10;
    case 10: return objects.pnl_lesson_11;
    case 11: return objects.pnl_lesson_12;
    case 12: return objects.pnl_lesson_13;
    case 13: return objects.pnl_lesson_14;
    case 14: return objects.pnl_lesson_15;
    default: return NULL;
    }
}

static uint16_t koch_read_mask(void)
{
    uint16_t mask = 0U;
    for (size_t i = 0; i < 15U; i++) {
        lv_obj_t *checkbox = koch_checkbox(i);
        if (checkbox != NULL &&
            lv_obj_has_state(checkbox, LV_STATE_CHECKED)) {
            mask |= (uint16_t)(UINT16_C(1) << i);
        }
    }
    return mask;
}

static void koch_update_start_enabled(void)
{
    set_disabled(objects.btn_start_koch_game, koch_read_mask() == 0U);
}

static void koch_load_selection(void)
{
    if (!s_koch_setup_loaded) {
        s_koch_setup_loaded = true;
        nvs_handle_t handle = 0;
        esp_err_t ret = nvs_open("koch_game", NVS_READONLY, &handle);
        uint16_t stored = 0U;
        if (ret == ESP_OK) ret = nvs_get_u16(handle, "lessons", &stored);
        if (handle != 0) nvs_close(handle);
        if (ret == ESP_OK && (stored & UINT16_C(0x7fff)) != 0U) {
            s_koch_lesson_mask = stored & UINT16_C(0x7fff);
        } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "Cannot load Koch lessons (%s); using Lesson 1",
                     esp_err_to_name(ret));
        }
    }
    for (size_t i = 0; i < 15U; i++) {
        lv_obj_t *checkbox = koch_checkbox(i);
        if (checkbox == NULL) continue;
        if ((s_koch_lesson_mask & (UINT16_C(1) << i)) != 0U) {
            lv_obj_add_state(checkbox, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(checkbox, LV_STATE_CHECKED);
        }
    }
    koch_update_start_enabled();
}

static void koch_save_selection(uint16_t mask)
{
    s_koch_lesson_mask = mask;
    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open("koch_game", NVS_READWRITE, &handle);
    if (ret == ESP_OK) ret = nvs_set_u16(handle, "lessons", mask);
    if (ret == ESP_OK) ret = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot save Koch lessons (%s)", esp_err_to_name(ret));
    }
}

static void open_koch_setup(void)
{
    stop_active_exercise();
    app_ensure_screen(SCREEN_ID_SCR_KOCH_GAME_SETUP);
    if (!isScreenCreated(SCREEN_ID_SCR_KOCH_GAME_SETUP)) {
        ESP_LOGE(TAG, "Cannot open Koch setup: screen creation failed");
        return;
    }
    koch_load_selection();
    s_koch_encoder_index = 0;
    app_load_screen(SCREEN_ID_SCR_KOCH_GAME_SETUP);
    encoder_set_focus(koch_panel(0));
}

static void start_koch_game(uint16_t mask)
{
    stop_active_exercise();
    app_ensure_screen(SCREEN_ID_SCR_GAME);
    if (!isScreenCreated(SCREEN_ID_SCR_GAME)) {
        ESP_LOGE(TAG, "Cannot open Koch game: screen creation failed");
        return;
    }
    koch_save_selection(mask);
    s_game_is_koch = true;
    reset_game_screen("KOCH METHOD");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game),
                            SCREEN_FAMILY_RECEIVE, "KOCH METHOD");
    app_load_screen(SCREEN_ID_SCR_GAME);
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_KOCH_GAME_START,
        .data.koch_game.lesson_mask = mask,
    };
    invoke_action(&action);
}

static void koch_checkbox_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        koch_update_start_enabled();
    }
}

static void koch_setup_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        prepare_receive_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void koch_start_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    uint16_t mask = koch_read_mask();
    if (mask != 0U) start_koch_game(mask);
}

static lv_obj_t *flashcard_checkbox(uint8_t set, size_t index)
{
    if (set == 0U) {
        switch (index) {
        case 0: return objects.cbx_koch_lesson_1; case 1: return objects.cbx_koch_lesson_2;
        case 2: return objects.cbx_koch_lesson_3; case 3: return objects.cbx_koch_lesson_4;
        case 4: return objects.cbx_koch_lesson_5; case 5: return objects.cbx_koch_lesson_6;
        case 6: return objects.cbx_koch_lesson_7; case 7: return objects.cbx_koch_lesson_8;
        case 8: return objects.cbx_koch_lesson_9; case 9: return objects.cbx_koch_lesson_10;
        case 10: return objects.cbx_koch_lesson_11; case 11: return objects.cbx_koch_lesson_12;
        case 12: return objects.cbx_koch_lesson_13; case 13: return objects.cbx_koch_lesson_14;
        case 14: return objects.cbx_koch_lesson_15; default: return NULL;
        }
    }
    if (set == 1U) {
        switch (index) {
        case 0: return objects.cbx_numbers_lesson_1; case 1: return objects.cbx_numbers_lesson_2;
        case 2: return objects.cbx_numbers_lesson_3; case 3: return objects.cbx_numbers_lesson_4;
        case 4: return objects.cbx_numbers_lesson_5; case 5: return objects.cbx_numbers_lesson_6;
        case 6: return objects.cbx_numbers_lesson_7; case 7: return objects.cbx_numbers_lesson_8;
        case 8: return objects.cbx_numbers_lesson_9; case 9: return objects.cbx_numbers_lesson_10;
        default: return NULL;
        }
    }
    if (set == 2U) {
        switch (index) {
        case 0: return objects.cbx_punctuations_lesson_1;
        case 1: return objects.cbx_punctuations_lesson_2;
        case 2: return objects.cbx_punctuations_lesson_3;
        case 3: return objects.cbx_punctuations_lesson_4;
        case 4: return objects.cbx_punctuations_lesson_5;
        default: return NULL;
        }
    }
    return NULL;
}

static size_t flashcard_checkbox_count(uint8_t set)
{
    return set == 0U ? 15U : (set == 1U ? 10U : (set == 2U ? 5U : 0U));
}

static uint16_t flashcard_read_mask(uint8_t set)
{
    uint16_t mask = 0U;
    for (size_t i = 0; i < flashcard_checkbox_count(set); i++) {
        lv_obj_t *checkbox = flashcard_checkbox(set, i);
        if (checkbox && lv_obj_has_state(checkbox, LV_STATE_CHECKED)) mask |= UINT16_C(1) << i;
    }
    return mask;
}

static void flashcard_update_setup(void)
{
    set_hidden(objects.ctn_flashcard_selections_koch, s_flashcard_set != 0U);
    set_hidden(objects.ctn_flashcard_selections_numbers, s_flashcard_set != 1U);
    set_hidden(objects.ctn_flashcard_selections_punctuations, s_flashcard_set != 2U);
    bool disabled = s_flashcard_set < 3U && flashcard_read_mask(s_flashcard_set) == 0U;
    set_disabled(objects.btn_start_flashcard_game, disabled);
}

static void flashcard_category_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    s_flashcard_set = (uint8_t)lv_dropdown_get_selected(objects.ddn_flashcard_category);
    flashcard_update_setup();
}

static void flashcard_selection_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) flashcard_update_setup();
}

static void open_flashcard_setup(void)
{
    stop_active_exercise();
    invoke_simple_action(UI_APP_ACTION_FLASHCARD_GAME_STOP);
    app_ensure_screen(SCREEN_ID_SCR_FLASHCARD_GAME_SETUP);
    if (!isScreenCreated(SCREEN_ID_SCR_FLASHCARD_GAME_SETUP)) return;
    s_flashcard_set = 0U;
    lv_dropdown_set_selected(objects.ddn_flashcard_category, 0U);
    for (uint8_t set = 0; set < 3U; set++) {
        for (size_t i = 0; i < flashcard_checkbox_count(set); i++) {
            lv_obj_t *cb = flashcard_checkbox(set, i);
            if (cb == NULL) continue;
            if ((s_flashcard_masks[set] & (UINT16_C(1) << i)) != 0U)
                lv_obj_add_state(cb, LV_STATE_CHECKED);
            else lv_obj_remove_state(cb, LV_STATE_CHECKED);
        }
    }
    flashcard_update_setup();
    app_load_screen(SCREEN_ID_SCR_FLASHCARD_GAME_SETUP);
}

static void flashcard_setup_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        prepare_receive_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void flashcard_start_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    uint16_t mask = s_flashcard_set < 3U ? flashcard_read_mask(s_flashcard_set) : 0U;
    if (s_flashcard_set < 3U && mask == 0U) return;
    if (s_flashcard_set < 3U) s_flashcard_masks[s_flashcard_set] = mask;
    app_ensure_screen(SCREEN_ID_SCR_FLASHCARD_GAME);
    if (!isScreenCreated(SCREEN_ID_SCR_FLASHCARD_GAME)) return;
    app_load_screen(SCREEN_ID_SCR_FLASHCARD_GAME);
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_FLASHCARD_GAME_START,
        .data.flashcard_game = { .set = s_flashcard_set, .selection_mask = mask },
    };
    invoke_action(&action);
}

static void flashcard_game_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) open_flashcard_setup();
}

static void flashcard_replay_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED)
        invoke_simple_action(UI_APP_ACTION_FLASHCARD_REPLAY);
}

static void flashcard_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        toggle_speed_popup(
            objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed,
            objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__pnl_speed_controls);
    }
}

static void flashcard_answer_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_FLASHCARD_ANSWER,
        .data.flashcard_answer = (uint8_t)(uintptr_t)lv_event_get_user_data(event),
    };
    invoke_action(&action);
}

static void open_copy_call_setup(void)
{
    stop_active_exercise();
    app_ensure_screen(SCREEN_ID_SCR_CALLSIGN_GAME_SETUP);
    if (!isScreenCreated(SCREEN_ID_SCR_CALLSIGN_GAME_SETUP)) {
        ESP_LOGE(TAG, "Cannot open Copy Call setup: screen creation failed");
        return;
    }
    s_game_setup_kind = GAME_SETUP_COPY_CALL;
    s_game_setup_encoder_index = 0;
    clear_game_setup_rows();

    s_copy_call_us_checkbox = objects.cbx_callsigns_us;
    s_copy_call_canada_checkbox = objects.cbx_callsigns_canada;
    s_copy_call_international_checkbox = objects.cbx_callsigns_international;
    s_copy_call_show_info_checkbox = objects.cbx_show_country;
    s_game_setup_rows_are_static = true;
    lv_obj_t *checkboxes[] = {s_copy_call_us_checkbox, s_copy_call_canada_checkbox,
        s_copy_call_international_checkbox, s_copy_call_show_info_checkbox};
    const bool checked[] = {s_copy_call_draft.include_us,
        s_copy_call_draft.include_canada, s_copy_call_draft.include_international,
        s_copy_call_draft.show_country};
    for (uint8_t i = 0U; i < 4U; ++i) {
        if (checked[i]) lv_obj_add_state(checkboxes[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(checkboxes[i], LV_STATE_CHECKED);
    }
    if (s_copy_call_draft.advanced_options)
        lv_obj_add_state(objects.swt_advanced_options_callsign_game_setup, LV_STATE_CHECKED);
    else
        lv_obj_remove_state(objects.swt_advanced_options_callsign_game_setup, LV_STATE_CHECKED);
    copy_call_render_weights();
    copy_call_set_advanced_visible(s_copy_call_draft.advanced_options);
    app_load_screen(SCREEN_ID_SCR_CALLSIGN_GAME_SETUP);
    copy_call_build_focus_order(s_copy_call_us_checkbox);
}

static void open_receive_letters(void)
{
    app_ensure_screen(SCREEN_ID_SCR_RECEIVE);
    if (!isScreenCreated(SCREEN_ID_SCR_RECEIVE)) {
        ESP_LOGE(TAG, "Cannot open Receive screen: creation failed");
        return;
    }
    receive_reset_pages();
    s_game_setup_kind = GAME_SETUP_NONE;
    configure_receive_letters_controls();
    if (objects.wgt_title_bar_receive__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_receive__lbl_title, "LETTERS");
    }
    set_hidden(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls, true);
    app_load_screen(SCREEN_ID_SCR_RECEIVE);
    invoke_simple_action(UI_APP_ACTION_RECEIVE_LETTERS_START);
}

static void open_receive_book(void)
{
    stop_active_exercise();
    app_load_screen(SCREEN_ID_SCR_RECEIVE_BOOK);
    receive_book_prepare_screen();
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_BOOK_REOPEN_LAST,
    };
    receive_book_get_layout(&action.data.receive_book.layout);
    invoke_action(&action);
}

static void open_settings_screen(ui_settings_screen_t screen)
{
    enum ScreensEnum screen_id = SCREEN_ID_SCR_SETTINGS;
    if (screen == UI_SETTINGS_SCREEN_SPEED) {
        screen_id = SCREEN_ID_SCR_SETTINGS_SPEED;
    } else if (screen == UI_SETTINGS_SCREEN_SIDETONE) {
        screen_id = SCREEN_ID_SCR_SETTINGS_SIDETONE;
    } else if (screen == UI_SETTINGS_SCREEN_TIME) {
        screen_id = SCREEN_ID_SCR_SETTINGS_TIME;
    } else if (screen == UI_SETTINGS_SCREEN_KEYER) {
        screen_id = SCREEN_ID_SCR_SETTINGS_KEYER;
    } else if (screen == UI_SETTINGS_SCREEN_DEVICE) {
        screen_id = SCREEN_ID_SCR_SETTINGS_DEVICE;
    } else if (screen == UI_SETTINGS_SCREEN_APPEARANCE) {
        screen_id = SCREEN_ID_SCR_SETTINGS_APPEARANCE;
    } else if (screen == UI_SETTINGS_SCREEN_PROSIGNS) {
        screen_id = SCREEN_ID_SCR_SETTINGS_PROSIGNS;
    }
    app_ensure_screen(screen_id);
    if (!isScreenCreated(screen_id)) {
        ESP_LOGE(TAG, "Cannot open Settings screen: creation failed");
        return;
    }
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SETTINGS_OPEN,
        .data = {
            .settings_screen = screen,
        },
    };

    if (screen == UI_SETTINGS_SCREEN_SPEED) {
        set_hidden(objects.pnl_result_settings_speed, true);
    } else if (screen == UI_SETTINGS_SCREEN_SIDETONE) {
        set_hidden(objects.pnl_result_settings_sidetone, true);
    } else if (screen == UI_SETTINGS_SCREEN_TIME) {
        set_hidden(objects.pnl_result_settings_time, true);
    } else if (screen == UI_SETTINGS_SCREEN_KEYER) {
        set_hidden(objects.pnl_result_settings_keyer, true);
    } else if (screen == UI_SETTINGS_SCREEN_DEVICE) {
        set_hidden(objects.pnl_result_settings_device, true);
    } else if (screen == UI_SETTINGS_SCREEN_APPEARANCE) {
        set_hidden(objects.pnl_result_settings_appearance, true);
    } else if (screen == UI_SETTINGS_SCREEN_PROSIGNS) {
        set_hidden(objects.pnl_result_settings_prosigns, true);
    } else {
        set_hidden(objects.pnl_result, true);
    }
    s_settings_encoder_index = 0;
    s_settings_time_minutes_selected = false;
    app_load_screen(screen_id);
    if (screen == UI_SETTINGS_SCREEN_APPEARANCE) {
        s_appearance_open_theme = active_theme_index;
        appearance_render(active_theme_index);
    }
    invoke_action(&action);
}

static void open_wifi_networks_screen(void)
{
    stop_active_exercise();
    // This screen is created lazily. Create it before touching any of its
    // generated object pointers; app_load_screen() otherwise does so too late.
    app_ensure_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    if (!isScreenCreated(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS)) {
        ESP_LOGE(TAG, "Cannot open Wi-Fi networks screen: creation failed");
        return;
    }
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                            SCREEN_FAMILY_SETTINGS, "WI-FI");
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK));
    set_hidden(objects.wgt_title_bar_wifi_networks__wgt_speed_control_titlebar, true);
    set_hidden(objects.wgt_title_bar_wifi_networks__wgt_speed_control_titlebar__pnl_speed_controls,
               true);
    s_wifi_page_index = 0;
    render_wifi_networks_screen(NULL);
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
    invoke_simple_action(UI_APP_ACTION_WIFI_OPEN);
}

// Network the details screen is showing (for its forget/auto actions).
static char s_wifi_details_ssid[UI_WIFI_SSID_LEN];
static bool s_wifi_details_saved = false;

// Periodic rescan while the networks screen is visible (UI-FR-171): the
// list stays live without manual refreshes.
#define WIFI_RESCAN_PERIOD_MS 60000
static lv_timer_t *s_wifi_rescan_timer = NULL;

static void wifi_rescan_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_active_screen != SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS ||
        !s_wifi_model.enabled) {
        lv_timer_delete(s_wifi_rescan_timer);
        s_wifi_rescan_timer = NULL;
        return;
    }
    if (s_wifi_model.radio_sleeping) {
        return;
    }
    // Don't yank an open forget reveal or race an in-flight scan/attempt.
    if (s_wifi_forget_row >= 0 || s_wifi_model.scanning ||
        s_wifi_ui_attempt_active) {
        return;
    }
    invoke_simple_action(UI_APP_ACTION_WIFI_REFRESH);
}

static void wifi_rescan_timer_start(void)
{
    if (s_wifi_rescan_timer == NULL) {
        s_wifi_rescan_timer =
            lv_timer_create(wifi_rescan_timer_cb, WIFI_RESCAN_PERIOD_MS, NULL);
    }
}

// Details screen for the currently connected network: live connection info,
// the auto-reconnect switch, and Forget (phone-style).
static void open_wifi_details_screen(void)
{
    const ui_wifi_network_t *net = NULL;
    for (uint8_t i = 0; i < s_wifi_model.network_count; i++) {
        if (s_wifi_model.networks[i].connected) {
            net = &s_wifi_model.networks[i];
            break;
        }
    }
    if (net == NULL) {
        return;
    }
    // The details screen is lazy-created, so its generated object pointers
    // are not valid until creation completes.
    app_ensure_screen(SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS);
    if (!isScreenCreated(SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS)) {
        ESP_LOGE(TAG, "Cannot open Wi-Fi details screen: creation failed");
        return;
    }
    strlcpy(s_wifi_details_ssid, net->ssid, sizeof(s_wifi_details_ssid));
    s_wifi_details_saved = net->saved;

    char title[UI_WIFI_SSID_LEN + 12];
    snprintf(title, sizeof(title), "%s DETAILS", net->ssid);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_details),
                            SCREEN_FAMILY_SETTINGS, title);
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_details),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK));
    set_hidden(objects.wgt_title_bar_wifi_details__wgt_speed_control_titlebar,
               true);

    if (objects.txt_wifi_details != NULL) {
        lv_textarea_set_text(objects.txt_wifi_details,
                             "Gathering connection details...");
        // Read-only info view: no visible cursor.
        lv_obj_set_style_opa(objects.txt_wifi_details, LV_OPA_TRANSP,
                             LV_PART_CURSOR);
        // Start at the top: reading order is top-to-bottom via page-down.
        lv_obj_scroll_to_y(objects.txt_wifi_details, 0, LV_ANIM_OFF);
        wifi_details_pin_cursor_in_view();
    }
    // The touch blocker overlaps the scrollbar's left edge; keep the
    // scrollbar on top so its knob and buttons get every press.
    if (objects.wgt_scroll_bar_wifi_details != NULL) {
        lv_obj_move_foreground(objects.wgt_scroll_bar_wifi_details);
    }

    // Auto-reconnect switch: writable for saved networks; a session-only
    // connection has no stored credential to re-enable, so it is off and
    // disabled.
    lv_obj_t *sw = objects.swt_switch_reconnect_automatically_wifi_details;
    if (sw != NULL) {
        if (net->saved && net->auto_conn) {
            lv_obj_add_state(sw, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(sw, LV_STATE_CHECKED);
        }
        set_disabled(sw, !net->saved);
    }
    set_hidden(objects.btn_forget_network_1, !net->saved);

    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS);
    invoke_simple_action(UI_APP_ACTION_WIFI_DETAILS_OPEN);
}

// The textarea scrolls itself to keep its CURSOR visible whenever it sees a
// (deferred) size/style change — with the cursor parked at the end by
// set_text, that yanks the view to the bottom after any manual scroll-up.
// Neutralize the mechanism by construction: after every scroll, move the
// cursor to a character near the top of the current view, so any
// scroll-to-cursor is a no-op. (The cursor itself is styled invisible.)
static void wifi_details_pin_cursor_in_view(void)
{
    lv_obj_t *txt = objects.txt_wifi_details;
    if (txt == NULL) {
        return;
    }
    lv_obj_t *label = lv_textarea_get_label(txt);
    if (label == NULL) {
        return;
    }
    int32_t font_h = lv_font_get_line_height(
        lv_obj_get_style_text_font(txt, LV_PART_MAIN));
    lv_point_t p = {
        .x = 8,
        .y = lv_obj_get_scroll_top(txt) + font_h + 4,
    };
    uint32_t idx = lv_label_get_letter_on(label, &p, false);
    lv_textarea_set_cursor_pos(txt, (int32_t)idx);
}

static void wifi_details_scroll_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_SCROLL) {
        wifi_details_pin_cursor_in_view();
    }
}

// Consume UI_EVENT_WIFI_DETAILS (posted on open and by each RSSI poll).
static void render_wifi_details(const ui_wifi_details_t *det)
{
    if (det == NULL ||
        s_active_screen != SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS ||
        objects.txt_wifi_details == NULL) {
        return;
    }

    char text[512];
    snprintf(text, sizeof(text),
             "SSID: %s\n"
             "BSSID: %s\n"
             "CHANNEL: %u\n"
             "SIGNAL: %u%% (%d dBm)\n"
             "SECURITY: %s\n"
             "\n"
             "IP CONFIGURATION: %s\n"
             "IP: %s\n"
             "MASK: %s\n"
             "GATEWAY: %s\n"
             "DNS 1: %s\n"
             "DNS 2: %s\n",
             det->ssid, det->bssid, (unsigned)det->channel,
             (unsigned)det->signal_percent, (int)det->rssi, det->security,
             det->dhcp ? "DHCP" : "Static", det->ip, det->netmask,
             det->gateway, det->dns1[0] != '\0' ? det->dns1 : "-",
             det->dns2[0] != '\0' ? det->dns2 : "-");
    // Skip the rewrite when nothing changed (the 10 s refresh usually only
    // touches the SIGNAL line) so the view is never disturbed needlessly.
    const char *current = lv_textarea_get_text(objects.txt_wifi_details);
    if (current != NULL && strcmp(current, text) == 0) {
        return;
    }

    // set_text parks the cursor at the end, and the textarea re-scrolls to
    // the cursor on every (deferred) LV_EVENT_SIZE_CHANGED — so flush the
    // layout NOW to make that scroll fire, kill its animation, and only
    // then restore the reader's position. Otherwise the deferred event
    // fires inside the next layout pass and drags the view to the bottom
    // after the restore.
    int32_t scroll_y = lv_obj_get_scroll_y(objects.txt_wifi_details);
    lv_textarea_set_text(objects.txt_wifi_details, text);
    lv_obj_update_layout(objects.txt_wifi_details);
    lv_anim_delete(objects.txt_wifi_details, NULL);
    lv_obj_scroll_to_y(objects.txt_wifi_details, scroll_y, LV_ANIM_OFF);
    wifi_details_pin_cursor_in_view();
    update_scrollbar(&s_scroll_wifi_details);
}

static void wifi_details_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    render_wifi_networks_screen(NULL);
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
}

static void wifi_details_switch_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED ||
        !s_wifi_details_saved || s_wifi_details_ssid[0] == '\0') {
        return;
    }
    lv_obj_t *sw = objects.swt_switch_reconnect_automatically_wifi_details;
    if (sw == NULL) {
        return;
    }
    bool enable = lv_obj_has_state(sw, LV_STATE_CHECKED);

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_SET_AUTO;
    strlcpy(action.data.wifi_connect.ssid, s_wifi_details_ssid,
            sizeof(action.data.wifi_connect.ssid));
    action.data.wifi_connect.auto_connect = enable;
    invoke_action(&action);

    // Keep the local model in step until the next scan refreshes it.
    for (uint8_t i = 0; i < s_wifi_model.network_count; i++) {
        if (strcmp(s_wifi_model.networks[i].ssid, s_wifi_details_ssid) == 0) {
            s_wifi_model.networks[i].auto_conn = enable;
        }
    }
}

static void wifi_details_forget_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        s_wifi_details_ssid[0] == '\0') {
        return;
    }

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_FORGET;
    strlcpy(action.data.wifi_connect.ssid, s_wifi_details_ssid,
            sizeof(action.data.wifi_connect.ssid));
    invoke_action(&action);

    render_wifi_networks_screen(NULL);
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
}

static bool wifi_security_is_enterprise(ui_wifi_security_t type)
{
    return type == UI_WIFI_SEC_WPA_ENTERPRISE ||
           type == UI_WIFI_SEC_WPA3_ENTERPRISE;
}

static bool wifi_security_is_personal(ui_wifi_security_t type)
{
    return type == UI_WIFI_SEC_WPA_PERSONAL ||
           type == UI_WIFI_SEC_WPA3_PERSONAL;
}

static void wifi_security_reset_dropdown_selections(void)
{
    if (objects.ddn_wifi_security != NULL) {
#if CONFIG_APP_BOARD_ELECROW
        lv_dropdown_set_options_static(objects.ddn_wifi_security,
            s_c6_identity_matches ? "Open\nWPA/WPA2-Personal\nWPA3-Personal\nWPA/WPA2-Enterprise\nWPA3-Enterprise" :
            "Open\nWPA/WPA2-Personal\nWPA3-Personal");
#endif
        lv_dropdown_set_selected(objects.ddn_wifi_security,
#if CONFIG_APP_BOARD_ELECROW
                                 !s_c6_identity_matches && wifi_security_is_enterprise(s_wifi_security_type) ? 0 :
#endif
                                 (uint16_t)s_wifi_security_type);
    }

    if (objects.ddn_wifi_eap_method != NULL) {
        lv_dropdown_set_selected(objects.ddn_wifi_eap_method,
                                 UI_WIFI_EAP_PEAP);
    }
    if (objects.ddn_wifi_server_ca != NULL) {
        lv_dropdown_set_selected(objects.ddn_wifi_server_ca,
                                 UI_WIFI_CA_ACCEPT_RUNTIME);
    }
}

static bool wifi_security_password_present(void)
{
    const char *password = objects.txt_entry_wifi_password != NULL
                               ? lv_textarea_get_text(
                                     objects.txt_entry_wifi_password)
                               : NULL;
    return password != NULL && password[0] != '\0';
}

static bool wifi_security_username_present(void)
{
    const char *username = objects.txt_entry_wifi_identity != NULL
                               ? lv_textarea_get_text(
                                     objects.txt_entry_wifi_identity)
                               : NULL;
    return username != NULL && username[0] != '\0';
}

static ui_wifi_eap_t wifi_security_selected_eap(void)
{
    if (objects.ddn_wifi_eap_method == NULL) {
        return UI_WIFI_EAP_PEAP;
    }
    return (ui_wifi_eap_t)lv_dropdown_get_selected(
        objects.ddn_wifi_eap_method);
}

static ui_wifi_ca_mode_t wifi_security_selected_ca(void)
{
    if (objects.ddn_wifi_server_ca == NULL) {
        return UI_WIFI_CA_ACCEPT_RUNTIME;
    }
    return (ui_wifi_ca_mode_t)lv_dropdown_get_selected(
        objects.ddn_wifi_server_ca);
}

static void wifi_security_update_connect_enabled(void)
{
    bool enabled = false;

    if (s_wifi_security_type == UI_WIFI_SEC_OPEN) {
        enabled = true;
    } else if (wifi_security_is_personal(s_wifi_security_type)) {
        enabled = wifi_security_password_present() || s_wifi_selected_saved;
    } else if (wifi_security_is_enterprise(s_wifi_security_type)) {
        // Gated on the capability probe (AL-FR-120). CA rule (UI-FR-184):
        // Do-Not-Validate connects immediately (explicit insecure choice);
        // Pick-from-File requires a validated + imported certificate;
        // Accept-at-Runtime stays a blocked placeholder.
        ui_wifi_ca_mode_t ca = wifi_security_selected_ca();
        bool ca_ok = ca == UI_WIFI_CA_DO_NOT_VALIDATE ||
                     (ca == UI_WIFI_CA_PICK_FILE &&
                      s_wifi_ca_state == UI_WIFI_CA_STATE_VALID);
        if (wifi_security_selected_eap() == UI_WIFI_EAP_TLS) {
            // The certificate replaces the password, but NOT the identity:
            // RADIUS routes on the outer identity and will reject one it does
            // not like long before the certificate is ever examined
            // (S5-FR-052). The certificate must be fully imported, not merely
            // picked, and the server-trust choice must be satisfied — the same
            // CA rules as PEAP, concerning a DIFFERENT certificate than the one
            // just imported (S5-FR-024).
            //
            // Accept-at-Runtime is a valid choice for TLS: the first Connect
            // probes the server certificate for review (the connection itself
            // waits for Accept), so it enables Connect here (S5-FR-076).
            bool ca_ok_tls = ca_ok || ca == UI_WIFI_CA_ACCEPT_RUNTIME;
            enabled = s_wifi_model.enterprise_supported &&
                      wifi_security_username_present() &&
                      !s_wifi_pfx_await_password &&
                      s_wifi_pfx_state == UI_WIFI_CA_STATE_VALID && ca_ok_tls;
        } else {
            // PEAP. Accept-at-Runtime is valid here too (S5-FR-090): the first
            // Connect probes the server certificate for review, and the
            // connection itself waits for Accept.
            bool ca_ok_peap = ca_ok || ca == UI_WIFI_CA_ACCEPT_RUNTIME;
            enabled = s_wifi_model.enterprise_supported &&
                      wifi_security_username_present() &&
                      wifi_security_password_present() && ca_ok_peap;
        }
    }

    set_disabled(objects.btn_connect,
                 !enabled || s_wifi_security_connecting);
}

static void wifi_security_set_connecting(bool connecting)
{
    wifi_security_cancel_success_delay();
    s_wifi_security_connecting = connecting;
    if (objects.btn_connect != NULL) {
        lv_obj_remove_state(objects.btn_connect, LV_STATE_CHECKED);
        lv_obj_add_flag(objects.btn_connect, LV_OBJ_FLAG_CLICKABLE);
    }
    if (objects.lbl_connect != NULL) {
        lv_label_set_text(objects.lbl_connect,
                          connecting ? "CONNECTING" : "CONNECT");
    }
    set_hidden(objects.spn_connecting, !connecting);

    if (connecting) {
        set_disabled(objects.btn_connect, true);
    } else {
        // Restore the normal credential/certificate gating after the attempt.
        wifi_security_update_connect_enabled();
    }
}

static void wifi_keyboard_hide_anim_done_cb(lv_anim_t *anim)
{
    (void)anim;
    set_hidden(objects.kbr_wifi_keyboard, true);
}

static uint32_t wifi_keyboard_field_handoff_ms(void)
{
    return (uint32_t)((WIFI_KEYBOARD_ANIM_MS *
                       (WIFI_KEYBOARD_HIDE_Y - WIFI_KEYBOARD_TRIGGER_Y)) /
                      (WIFI_KEYBOARD_HIDE_Y - WIFI_KEYBOARD_SHOW_Y));
}

static void wifi_security_animate_obj_y(lv_obj_t *obj,
                                        int32_t target_y,
                                        uint32_t duration_ms,
                                        uint32_t delay_ms)
{
    if (obj == NULL) {
        return;
    }

    lv_anim_delete(obj, game_anim_y_cb);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, game_anim_y_cb);
    lv_anim_set_values(&anim, lv_obj_get_y(obj), target_y);
    lv_anim_set_duration(&anim, duration_ms);
    lv_anim_set_delay(&anim, delay_ms);
    lv_anim_start(&anim);
}

static void wifi_security_position_keyboard_widgets(bool keyboard_mode,
                                                    bool animate,
                                                    bool peap,
                                                    bool personal,
                                                    bool tls)
{
    lv_obj_t *keyboard = objects.kbr_wifi_keyboard;
    // TLS puts the certificate panel on the top row (254) and the EAP Identity
    // below it (340) to match the pick-then-verify flow; every other mode keeps
    // Identity on top (254).
    int32_t user_rest = tls ? WIFI_SECURITY_PASSWORD_PEAP_REST_Y
                            : WIFI_SECURITY_USERNAME_REST_Y;
    uint32_t handoff_ms = wifi_keyboard_field_handoff_ms();
    uint32_t field_ms = WIFI_KEYBOARD_ANIM_MS - handoff_ms;

    if (!animate) {
        if (objects.pnl_entry_wifi_identity != NULL) {
            lv_obj_set_y(objects.pnl_entry_wifi_identity,
                         keyboard_mode && peap
                             ? WIFI_SECURITY_USERNAME_KEYBOARD_Y
                             : user_rest);
        }
        if (objects.pnl_entry_wifi_password != NULL) {
            int32_t rest_y = peap ? WIFI_SECURITY_PASSWORD_PEAP_REST_Y
                                  : WIFI_SECURITY_PASSWORD_PERSONAL_REST_Y;
            lv_obj_set_y(objects.pnl_entry_wifi_password,
                         keyboard_mode && (peap || personal)
                             ? WIFI_SECURITY_PASSWORD_KEYBOARD_Y
                             : rest_y);
        }
        if (keyboard != NULL) {
            lv_anim_delete(keyboard, game_anim_y_cb);
            lv_obj_set_pos(keyboard, 0,
                           keyboard_mode ? WIFI_KEYBOARD_SHOW_Y
                                         : WIFI_KEYBOARD_HIDE_Y);
            set_hidden(keyboard, !keyboard_mode);
        }
        return;
    }

    if (keyboard_mode) {
        if (objects.pnl_entry_wifi_identity != NULL && peap) {
            wifi_security_animate_obj_y(objects.pnl_entry_wifi_identity,
                                        WIFI_SECURITY_USERNAME_KEYBOARD_Y,
                                        field_ms,
                                        handoff_ms);
        }
        if (objects.pnl_entry_wifi_password != NULL && (peap || personal)) {
            wifi_security_animate_obj_y(objects.pnl_entry_wifi_password,
                                        WIFI_SECURITY_PASSWORD_KEYBOARD_Y,
                                        field_ms,
                                        handoff_ms);
        }
    } else {
        if (objects.pnl_entry_wifi_identity != NULL) {
            wifi_security_animate_obj_y(objects.pnl_entry_wifi_identity,
                                        user_rest,
                                        handoff_ms,
                                        0);
        }
        if (objects.pnl_entry_wifi_password != NULL) {
            int32_t rest_y = peap ? WIFI_SECURITY_PASSWORD_PEAP_REST_Y
                                  : WIFI_SECURITY_PASSWORD_PERSONAL_REST_Y;
            wifi_security_animate_obj_y(objects.pnl_entry_wifi_password,
                                        rest_y,
                                        handoff_ms,
                                        0);
        }
    }

    if (keyboard == NULL) {
        return;
    }
    lv_anim_delete(keyboard, game_anim_y_cb);
    lv_obj_set_x(keyboard, 0);
    if (keyboard_mode) {
        set_hidden(keyboard, false);
        lv_obj_move_foreground(keyboard);
    }

    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, keyboard);
    lv_anim_set_exec_cb(&anim, game_anim_y_cb);
    lv_anim_set_values(&anim, lv_obj_get_y(keyboard),
                       keyboard_mode ? WIFI_KEYBOARD_SHOW_Y
                                     : WIFI_KEYBOARD_HIDE_Y);
    lv_anim_set_duration(&anim, WIFI_KEYBOARD_ANIM_MS);
    if (!keyboard_mode) {
        lv_anim_set_completed_cb(&anim, wifi_keyboard_hide_anim_done_cb);
    }
    lv_anim_start(&anim);
}

// The certificate panel's single label serves as both its empty-state prompt
// and its selected-file summary. The EEZ flex layout gives it the remaining
// panel width beside the Pick button, so preserve the complete file name.
static void wifi_user_cert_update_label(void)
{
    if (objects.lbl_user_certificate_panel_label == NULL) {
        return;
    }
    if (s_wifi_pfx_state == UI_WIFI_CA_STATE_NONE ||
        s_wifi_pfx_name[0] == '\0') {
        lv_label_set_text(objects.lbl_user_certificate_panel_label,
                          "Select User Certificate");
        return;
    }

    char label[sizeof(s_wifi_pfx_name) + sizeof("Certificate: ")];
    snprintf(label, sizeof(label), "Certificate: %s", s_wifi_pfx_name);
    lv_label_set_text(objects.lbl_user_certificate_panel_label, label);
}

static void wifi_security_apply_layout(bool keyboard_mode, bool animate)
{
    bool enterprise = wifi_security_is_enterprise(s_wifi_security_type);
    bool personal = wifi_security_is_personal(s_wifi_security_type);
    bool peap = enterprise && wifi_security_selected_eap() == UI_WIFI_EAP_PEAP;
    bool tls = enterprise && wifi_security_selected_eap() == UI_WIFI_EAP_TLS;

    // EAP-TLS rows:
    //
    //   254  User Certificate       (pnl_user_certificate)  [TLS]
    //   340  EAP Identity           (pnl_entry_wifi_identity)          [254 for PEAP]
    //   426  Server CA Certificate  (pnl_dropdown_wifi_server_ca)
    //   512  Reconnect Automatically
    //
    // The identity field is NOT cosmetic and must not be inferred away. RADIUS
    // routes on the outer identity, and a certificate's subject CN is a display
    // name, not a username: a real deployment rejected a CN such as
    // "Jane Smith" outright because FreeRADIUS's stock filter_username policy refuses any
    // User-Name containing whitespace. The user types what their network
    // expects (S5-FR-052).
    //
    // The two certificates are independent and usually come from different CAs
    // (S5-FR-024): the .pfx is the client identity, the CA is the server's
    // trust anchor. The password row appears only while the .pfx container
    // password is being entered, and what it holds then is the container
    // password, not a network credential.
    bool tls_password = tls && s_wifi_pfx_await_password;

    // Make the confirmation action visually explicit for every credential
    // entry workflow. It closes the keyboard for Personal, PEAP, and normal
    // TLS identity entry; during PFX password entry it submits the import and
    // then closes the keyboard.
    ui_keyboard_set_confirm_highlight(
        objects.kbr_wifi_keyboard,
        keyboard_mode && (personal || peap || tls));

    set_hidden(objects.ctn_security, false);
    set_hidden(objects.pnl_dropdown_wifi_eap_method, !enterprise);
    // While the .pfx password is being entered, the identity row is hidden: it
    // sits at Y=254 and would otherwise cover lbl_message, which is prompting for
    // the certificate password. It returns once the password entry completes.
    set_hidden(objects.pnl_entry_wifi_identity, !(peap || tls) || tls_password);
    set_hidden(objects.pnl_entry_wifi_password, !(personal || peap || tls_password));
    set_hidden(objects.pnl_user_certificate, !tls);
    set_hidden(objects.pnl_dropdown_wifi_server_ca, !(peap || tls));
    set_hidden(objects.pnl_switch_reconnect_automatically, false);
    set_hidden(objects.btn_connect, false);

    if (objects.ctn_security != NULL) {
        lv_obj_update_layout(objects.ctn_security);
    }

    if (objects.lbl_entry_wifi_identity != NULL) {
        lv_label_set_text(objects.lbl_entry_wifi_identity,
                          tls ? "EAP Identity:" : "PEAP Identity:");
    }
    if (objects.lbl_entry_wifi_password != NULL) {
        // On the TLS path this row holds the .pfx container password, which is
        // used once to decrypt the file and then discarded — it is not the
        // network credential, and the label must not imply that it is.
        lv_label_set_text(objects.lbl_entry_wifi_password,
                          tls ? "Certificate Password:" : "Password:");
    }
    if (objects.txt_entry_wifi_password != NULL) {
        lv_textarea_set_password_mode(objects.txt_entry_wifi_password,
                                      true);
        lv_textarea_set_placeholder_text(
            objects.txt_entry_wifi_password,
            (personal && s_wifi_selected_saved) ? "(saved)" : "");
    }

    if (keyboard_mode) {
        if (peap) {
            if (objects.pnl_entry_wifi_identity != NULL) {
                lv_obj_set_x(objects.pnl_entry_wifi_identity, 8);
                lv_obj_move_foreground(objects.pnl_entry_wifi_identity);
            }
            if (objects.pnl_entry_wifi_password != NULL) {
                lv_obj_set_x(objects.pnl_entry_wifi_password, 8);
            }
        } else if (personal) {
            if (objects.pnl_entry_wifi_password != NULL) {
                lv_obj_set_x(objects.pnl_entry_wifi_password, 8);
            }
        }
        if (objects.pnl_entry_wifi_password != NULL) {
            lv_obj_move_foreground(objects.pnl_entry_wifi_password);
        }
        set_disabled(objects.ddn_wifi_security, true);
        set_disabled(objects.ddn_wifi_eap_method, true);
        set_disabled(objects.ddn_wifi_server_ca, true);
        wifi_security_position_keyboard_widgets(true, animate, peap || tls,
                                                personal, tls);
    } else {
        if (objects.pnl_entry_wifi_identity != NULL) {
            lv_obj_set_x(objects.pnl_entry_wifi_identity, 8);
        }
        if (objects.pnl_entry_wifi_password != NULL) {
            lv_obj_set_x(objects.pnl_entry_wifi_password, 8);
        }
        if (objects.pnl_user_certificate != NULL) {
            // Top row in TLS: pick the certificate first, which then populates
            // the Identity below it (positioned by the widgets helper).
            lv_obj_set_pos(objects.pnl_user_certificate, 8,
                           WIFI_SECURITY_USERNAME_REST_Y);
        }
        if (objects.pnl_dropdown_wifi_server_ca != NULL) {
            lv_obj_set_pos(objects.pnl_dropdown_wifi_server_ca, 8, 426);
        }
        set_disabled(objects.ddn_wifi_security, false);
        set_disabled(objects.ddn_wifi_eap_method, false);
        set_disabled(objects.ddn_wifi_server_ca, false);
        set_disabled(objects.btn_pick_certificate, false);
        // In TLS the identity rests one row lower (340) than PEAP (254) so the
        // certificate panel can take the top row — the helper handles it.
        wifi_security_position_keyboard_widgets(false, animate, peap || tls,
                                                personal, tls);
        s_wifi_active_field = WIFI_SECURITY_FIELD_NONE;
    }

    // Entering the certificate password: the password row rises to the
    // keyboard workspace and every selector is locked, so the only thing the
    // user can do is finish (or cancel) the import.
    if (tls_password) {
        if (objects.pnl_entry_wifi_password != NULL) {
            lv_obj_set_pos(objects.pnl_entry_wifi_password, 8,
                           WIFI_SECURITY_PASSWORD_KEYBOARD_Y);
            lv_obj_move_foreground(objects.pnl_entry_wifi_password);
        }
        set_disabled(objects.ddn_wifi_security, true);
        set_disabled(objects.ddn_wifi_eap_method, true);
        set_disabled(objects.ddn_wifi_server_ca, true);
        set_disabled(objects.btn_pick_certificate, true);
    }

    // Keep the picked-certificate name in sync whenever the layout is applied.
    wifi_user_cert_update_label();

    if (objects.lbl_message != NULL) {
#if CONFIG_APP_BOARD_ELECROW
        if (!s_c6_identity_matches) {
            lv_label_set_text(objects.lbl_message, !s_c6_identity_checked ?
                "Checking C6 firmware..." : !s_c6_identity_available ?
                "C6 unavailable. Retry connection." : "WPA-ENT requires C6 update.");
        } else
#endif
        if (s_wifi_security_type == UI_WIFI_SEC_OPEN) {
            lv_label_set_text(objects.lbl_message,
                              "Open network - no password required");
        } else if (personal) {
            lv_label_set_text(objects.lbl_message, "Enter Wi-Fi Password");
        } else if (enterprise && !s_wifi_model.enterprise_supported) {
            lv_label_set_text(objects.lbl_message,
                              "Enterprise not supported by Wi-Fi module "
                              "firmware");
        } else if (tls) {
            // Step-by-step guidance through the TLS flow: (1) confirm settings +
            // pick the certificate, (2) enter its password to import it, then
            // (3) verify the auto-filled identity and Connect.
            char tls_text[UI_WIFI_STATUS_LEN + 80];
            if (s_wifi_pfx_await_password) {
                strlcpy(tls_text, "2. Enter the certificate password",
                        sizeof(tls_text));
            } else {
                switch (s_wifi_pfx_state) {
                case UI_WIFI_CA_STATE_SELECTED:
                case UI_WIFI_CA_STATE_VALIDATING:
                    strlcpy(tls_text, "Importing certificate...",
                            sizeof(tls_text));
                    break;
                case UI_WIFI_CA_STATE_VALID:
                    strlcpy(tls_text, "3. Verify the identity, then Connect",
                            sizeof(tls_text));
                    break;
                case UI_WIFI_CA_STATE_ERROR:
                    // Non-secret class, e.g. "Wrong password" vs "Unsupported
                    // legacy encryption" — the user needs to tell those apart.
                    snprintf(tls_text, sizeof(tls_text), "Certificate error: %s",
                             s_wifi_pfx_error);
                    break;
                default:
                    strlcpy(tls_text,
                            "1. Confirm the settings and pick the certificate",
                            sizeof(tls_text));
                    break;
                }
            }
            lv_label_set_text(objects.lbl_message, tls_text);
        } else if (wifi_security_selected_ca() == UI_WIFI_CA_PICK_FILE) {
            char ca_text[UI_WIFI_STATUS_LEN + 80];
            switch (s_wifi_ca_state) {
            case UI_WIFI_CA_STATE_SELECTED:
            case UI_WIFI_CA_STATE_VALIDATING:
                snprintf(ca_text, sizeof(ca_text), "CA: %s - validating...",
                         s_wifi_ca_name);
                break;
            case UI_WIFI_CA_STATE_VALID:
                // Honest scope (AL-FR-124 limitation): the server chain is
                // verified against this CA; expiry cannot be checked.
                snprintf(ca_text, sizeof(ca_text),
                         "CA: %s - valid (expiry not checked)",
                         s_wifi_ca_name);
                break;
            case UI_WIFI_CA_STATE_ERROR:
                snprintf(ca_text, sizeof(ca_text), "CA error: %s",
                         s_wifi_ca_error);
                break;
            default:
                strlcpy(ca_text, "Pick a CA certificate file",
                        sizeof(ca_text));
                break;
            }
            lv_label_set_text(objects.lbl_message, ca_text);
        } else if (wifi_security_selected_ca() ==
                   UI_WIFI_CA_DO_NOT_VALIDATE) {
            // AL-FR-153: skipping validation must be an explicit, visible
            // choice.
            lv_label_set_text(objects.lbl_message,
                              "Warning: server identity will NOT be "
                              "verified");
        } else if (wifi_security_selected_ca() ==
                   UI_WIFI_CA_ACCEPT_RUNTIME) {
            lv_label_set_text(objects.lbl_message,
                              "Server certificate will be shown for review "
                              "on connect");
        } else if (s_wifi_security_type == UI_WIFI_SEC_WPA3_ENTERPRISE) {
            lv_label_set_text(objects.lbl_message,
                              "PEAP Authentication (WPA3 not "
                              "hardware-validated)");
        } else {
            lv_label_set_text(objects.lbl_message, "PEAP Authentication");
        }
    }

    wifi_security_update_connect_enabled();
}

static void wifi_pfx_set_password_pending(bool pending)
{
    s_wifi_pfx_await_password = pending;
}

static void wifi_security_show_keyboard(wifi_security_field_t field)
{
    lv_obj_t *target = NULL;
    if (field == WIFI_SECURITY_FIELD_USERNAME) {
        target = objects.txt_entry_wifi_identity;
    } else if (field == WIFI_SECURITY_FIELD_PASSWORD) {
        target = objects.txt_entry_wifi_password;
    }

    if (objects.kbr_wifi_keyboard == NULL || target == NULL) {
        return;
    }
    s_wifi_active_field = field;
    lv_keyboard_set_textarea(objects.kbr_wifi_keyboard, target);
    if (!lv_obj_has_flag(objects.kbr_wifi_keyboard, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    wifi_security_apply_layout(true, true);
}

static void wifi_security_hide_keyboard(void)
{
    wifi_security_apply_layout(false, true);
}

static bool wifi_security_handle_keyboard_nav_key(const char *key_text)
{
    if (!wifi_security_is_enterprise(s_wifi_security_type) ||
        wifi_security_selected_eap() != UI_WIFI_EAP_PEAP ||
        key_text == NULL) {
        return false;
    }

    if (strcmp(key_text, LV_SYMBOL_LEFT) == 0 || strcmp(key_text, "<") == 0) {
        if (s_wifi_active_field == WIFI_SECURITY_FIELD_PASSWORD) {
            wifi_security_show_keyboard(WIFI_SECURITY_FIELD_USERNAME);
        }
        return true;
    }

    if (strcmp(key_text, LV_SYMBOL_RIGHT) == 0 || strcmp(key_text, ">") == 0) {
        if (s_wifi_active_field == WIFI_SECURITY_FIELD_USERNAME) {
            wifi_security_show_keyboard(WIFI_SECURITY_FIELD_PASSWORD);
        }
        return true;
    }

    return false;
}

// Consume UI_EVENT_WIFI_CA_STATUS: track the CA validate/import lifecycle
// and refresh the security screen's message + Connect gating (UI-FR-183/184).
static void render_wifi_ca_status(const ui_wifi_ca_status_t *status)
{
    if (status == NULL) {
        return;
    }

    // Two independent certificates share this event, so route on `kind` rather
    // than guessing: the client identity (.pfx) and the server's CA are
    // different files, normally from different CAs (S5-FR-024).
    if (status->kind == UI_WIFI_CERT_IDENTITY) {
        s_wifi_pfx_state = status->state;
        strlcpy(s_wifi_pfx_error, status->error, sizeof(s_wifi_pfx_error));
        if (status->name[0] != '\0') {
            strlcpy(s_wifi_pfx_name, status->name, sizeof(s_wifi_pfx_name));
        }
        if (status->state != UI_WIFI_CA_STATE_VALID) {
            // A failed import leaves nothing stored, so the selection must not
            // look usable: the user has to pick (or re-enter) again.
            s_wifi_pfx_path[0] = '\0';
        } else if (status->identity[0] != '\0' &&
                   objects.txt_entry_wifi_identity != NULL) {
            // Pre-fill the EAP Identity from the certificate as a convenience,
            // but only when the user has not already typed one — the field
            // stays authoritative and editable (S5-FR-052).
            const char *cur = lv_textarea_get_text(
                objects.txt_entry_wifi_identity);
            if (cur == NULL || cur[0] == '\0') {
                lv_textarea_set_text(objects.txt_entry_wifi_identity,
                                     status->identity);
            }
        }
    } else {
        s_wifi_ca_state = status->state;
        strlcpy(s_wifi_ca_error, status->error, sizeof(s_wifi_ca_error));
        if (status->name[0] != '\0') {
            strlcpy(s_wifi_ca_name, status->name, sizeof(s_wifi_ca_name));
        }
        if (status->state == UI_WIFI_CA_STATE_VALID) {
            strlcpy(s_wifi_ca_path, status->path, sizeof(s_wifi_ca_path));
        } else {
            s_wifi_ca_path[0] = '\0';
        }
    }

    if (s_active_screen == SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY) {
        wifi_security_apply_layout(false, false);
        wifi_security_update_connect_enabled();
    }
}

// Consume UI_EVENT_WIFI_CERT_REVIEW: show the probed server certificate in the
// status overlay with Accept/Reject, or the probe error with Close
// (Accept-at-Runtime, S5-FR-077 / §10.5).
static void render_wifi_cert_review(const ui_wifi_cert_review_t *rev)
{
    if (rev == NULL ||
        s_active_screen != SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY) {
        return;
    }

    // The probe attempt is over; stop the connecting spinner and take over the
    // panel for the trust decision.
    wifi_conn_anim_stop();
    s_wifi_ui_attempt_active = false;
    wifi_security_set_connecting(false);
    set_hidden(objects.pnl_status, false);
    if (objects.pnl_status != NULL) {
        lv_obj_move_foreground(objects.pnl_status);
    }
    set_hidden(objects.img_status_1, true); // no spinner during a trust decision

    if (!rev->ok) {
        if (objects.lbl_status != NULL) {
            lv_label_set_text(objects.lbl_status,
                              rev->error[0] != '\0'
                                  ? rev->error
                                  : "Could not read the server certificate");
        }
        set_hidden(objects.btn_accept, true);
        set_hidden(objects.btn_reject, true);
        set_hidden(objects.btn_close, false);
        return;
    }

    // SHA-256 split after 16 bytes for readability (§10.5). The fingerprint is
    // "XX:XX:...:XX"; byte 15's trailing colon is at index 47.
    char fp[110];
    strlcpy(fp, rev->fingerprint, sizeof(fp));
    if (fp[47] == ':') {
        fp[47] = '\n';
    }

    // subject(192) + issuer(192) + fingerprint(~95) + thumbprint(~60) + dates +
    // labels. Must be large enough that the trailing SHA-256 is never truncated
    // away. 896 covers the worst case with margin.
    char buf[896];
    snprintf(buf, sizeof(buf),
             "AUTHENTICATION SERVER CERTIFICATE\n"
             "Issued to: %s\n"
             "Issued by: %s%s\n"
             "Valid: %s to %s\n"
             "Key: %s-%u\n"
             "Thumbprint (SHA-1): %s\n"
             "SHA-256:\n%s",
             rev->subject, rev->issuer,
             rev->self_signed ? " (self-signed)" : "", rev->not_before,
             rev->not_after, rev->key_type, (unsigned)rev->key_bits,
             rev->thumbprint, fp);
    if (objects.lbl_status != NULL) {
        lv_label_set_text(objects.lbl_status, buf);
    }

    set_hidden(objects.btn_close, true);
    set_hidden(objects.btn_accept, false);
    set_hidden(objects.btn_reject, false);
}

// Security/profile screen for Open, WPA-Personal, and the Stage 4 PEAP UI.
// The backend connect path currently remains Open/WPA-Personal; Enterprise
// fields are staged here so PEAP can be wired without another screen change.
static void open_wifi_security_screen(const char *ssid)
{
    app_ensure_screen(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY);
    if (!isScreenCreated(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY)) {
        ESP_LOGE(TAG, "Cannot open Wi-Fi security screen: creation failed");
        return;
    }
    strlcpy(s_wifi_selected_ssid, ssid, sizeof(s_wifi_selected_ssid));
    s_wifi_security_type = UI_WIFI_SEC_WPA_PERSONAL;
    s_wifi_active_field = WIFI_SECURITY_FIELD_NONE;
    // Fresh network selection: the CA dropdown resets to Accept-at-Runtime,
    // so the pick/import lifecycle starts over too.
    s_wifi_ca_state = UI_WIFI_CA_STATE_NONE;
    s_wifi_ca_path[0] = '\0';
    s_wifi_ca_name[0] = '\0';
    s_wifi_ca_error[0] = '\0';
    // Same for the client identity. A previously imported certificate belongs
    // to whichever network it was imported for, so a new selection starts with
    // no certificate chosen.
    s_wifi_pfx_state = UI_WIFI_CA_STATE_NONE;
    s_wifi_pfx_path[0] = '\0';
    s_wifi_pfx_name[0] = '\0';
    s_wifi_pfx_error[0] = '\0';
    wifi_pfx_set_password_pending(false);

    // Profile facts from the current model.
    s_wifi_selected_saved = false;
    bool auto_conn = true; // default for new networks: reconnect enabled
    uint8_t saved_ca_mode = UI_WIFI_CA_ACCEPT_RUNTIME;
    const char *saved_ca_path = NULL;
    for (uint8_t i = 0; i < s_wifi_model.network_count; i++) {
        if (strcmp(s_wifi_model.networks[i].ssid, ssid) == 0) {
            s_wifi_selected_saved = s_wifi_model.networks[i].saved;
            if (s_wifi_selected_saved) {
                auto_conn = s_wifi_model.networks[i].auto_conn;
                saved_ca_mode = s_wifi_model.networks[i].saved_ca_mode;
                saved_ca_path = s_wifi_model.networks[i].saved_ca_path;
            }
            // Preselect the Security dropdown from the saved profile type
            // or the scan hint (AL-FR-154); manual selection stays
            // authoritative.
            uint8_t hint = s_wifi_model.networks[i].security_hint;
            if (hint <= UI_WIFI_SEC_WPA3_ENTERPRISE) {
                s_wifi_security_type = (ui_wifi_security_t)hint;
            }
            break;
        }
    }

    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                            SCREEN_FAMILY_SETTINGS, "WI-FI");
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK));
    set_hidden(objects.wgt_title_bar_wifi_security__wgt_speed_control_titlebar, true);

    wifi_security_reset_dropdown_selections();

    // Saved PEAP profile: present its stored CA handling instead of forcing
    // a re-pick (the import was validated at save time; the worker re-reads
    // the file at connect time). lv_dropdown_set_selected fires no
    // VALUE_CHANGED, so this cannot pop the file picker.
    if (s_wifi_selected_saved &&
        wifi_security_is_enterprise(s_wifi_security_type)) {
        if (saved_ca_mode == UI_WIFI_CA_PICK_FILE && saved_ca_path != NULL &&
            saved_ca_path[0] != '\0') {
            if (objects.ddn_wifi_server_ca != NULL) {
                lv_dropdown_set_selected(
                    objects.ddn_wifi_server_ca,
                    UI_WIFI_CA_PICK_FILE);
            }
            s_wifi_ca_state = UI_WIFI_CA_STATE_VALID;
            strlcpy(s_wifi_ca_path, saved_ca_path, sizeof(s_wifi_ca_path));
            const char *base = strrchr(saved_ca_path, '/');
            strlcpy(s_wifi_ca_name, base != NULL ? base + 1 : saved_ca_path,
                    sizeof(s_wifi_ca_name));
        } else if (saved_ca_mode == UI_WIFI_CA_DO_NOT_VALIDATE) {
            if (objects.ddn_wifi_server_ca != NULL) {
                lv_dropdown_set_selected(
                    objects.ddn_wifi_server_ca,
                    UI_WIFI_CA_DO_NOT_VALIDATE);
            }
        }
    }

    lv_obj_t *txt = objects.txt_entry_wifi_password;
    if (txt != NULL) {
        lv_textarea_set_text(txt, "");
        lv_textarea_set_password_mode(txt, true);
    }
    if (objects.txt_entry_wifi_identity != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_identity, "");
    }
    if (objects.btn_show_wifi_password != NULL) {
        lv_obj_remove_state(objects.btn_show_wifi_password,
                            LV_STATE_CHECKED);
    }

    // "Connect Automatically" switch: at join time it means "remember this
    // network" (OFF = session-only credential).
    if (objects.swt_switch_reconnect_automatically != NULL) {
        if (auto_conn) {
            lv_obj_add_state(
                objects.swt_switch_reconnect_automatically,
                LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(
                objects.swt_switch_reconnect_automatically,
                LV_STATE_CHECKED);
        }
    }
    set_hidden(objects.pnl_switch_reconnect_automatically, false);

    set_hidden(objects.pnl_status, true);
    set_hidden(objects.btn_close, true);
    set_hidden(objects.btn_connect, false);

    wifi_security_apply_layout(false, false);
    wifi_security_set_connecting(false);

    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY);
}

// Connection submission is initiated by btn_connect. The keyboard's confirm
// key only completes field entry (or certificate-password import).
static void wifi_connect_submit(void)
{
    lv_obj_t *txt = objects.txt_entry_wifi_password;
    if (s_wifi_selected_ssid[0] == '\0') {
        return;
    }

    const char *password = txt != NULL ? lv_textarea_get_text(txt) : "";
    bool have_password = password != NULL && password[0] != '\0';
    bool auto_conn =
        objects.swt_switch_reconnect_automatically != NULL &&
        lv_obj_has_state(
            objects.swt_switch_reconnect_automatically,
            LV_STATE_CHECKED);

    bool is_peap = false;
    bool is_tls = false;
    if (s_wifi_security_type == UI_WIFI_SEC_OPEN) {
        password = "";
        have_password = false;
    } else if (wifi_security_is_enterprise(s_wifi_security_type)) {
        // Re-check the gate (AL-FR-120/UI-FR-184): the keyboard Enter key
        // can reach here while btn_connect is disabled.
        wifi_security_update_connect_enabled();
        if (objects.btn_connect != NULL &&
            lv_obj_has_state(objects.btn_connect, LV_STATE_DISABLED)) {
            return;
        }
        if (wifi_security_selected_eap() == UI_WIFI_EAP_TLS) {
            is_tls = true;
        } else {
            is_peap = true;
        }
    } else if (!have_password && !s_wifi_selected_saved) {
        if (objects.lbl_message != NULL) {
            lv_label_set_text(objects.lbl_message, "Password required");
        }
        wifi_security_update_connect_enabled();
        return;
    }

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    if (is_tls) {
        // No password: the certificate is the credential. The outer identity is
        // still the user's to set — see S5-FR-052 and the whitespace rejection
        // that proved it. The identity-store slot is derived from the SSID by
        // the credential store, never guessed here.
        const char *tls_identity =
            objects.txt_entry_wifi_identity != NULL
                ? lv_textarea_get_text(objects.txt_entry_wifi_identity)
                : "";
        action.action = UI_APP_ACTION_WIFI_CONNECT_TLS;
        strlcpy(action.data.wifi_connect_tls.ssid, s_wifi_selected_ssid,
                sizeof(action.data.wifi_connect_tls.ssid));
        if (tls_identity != NULL) {
            strlcpy(action.data.wifi_connect_tls.identity, tls_identity,
                    sizeof(action.data.wifi_connect_tls.identity));
        }
        action.data.wifi_connect_tls.security = s_wifi_security_type;
        action.data.wifi_connect_tls.ca_mode = wifi_security_selected_ca();
        strlcpy(action.data.wifi_connect_tls.ca_path, s_wifi_ca_path,
                sizeof(action.data.wifi_connect_tls.ca_path));
        action.data.wifi_connect_tls.auto_connect = auto_conn;
        s_wifi_ui_attempt_active = true;
        wifi_security_set_connecting(true);
        invoke_action(&action);
        memset(&action, 0, sizeof(action));
        return;
    }
    if (is_peap) {
        const char *identity =
            objects.txt_entry_wifi_identity != NULL
                ? lv_textarea_get_text(objects.txt_entry_wifi_identity)
                : "";
        action.action = UI_APP_ACTION_WIFI_CONNECT_PEAP;
        strlcpy(action.data.wifi_connect_peap.ssid, s_wifi_selected_ssid,
                sizeof(action.data.wifi_connect_peap.ssid));
        if (identity != NULL) {
            strlcpy(action.data.wifi_connect_peap.identity, identity,
                    sizeof(action.data.wifi_connect_peap.identity));
        }
        if (password != NULL) {
            strlcpy(action.data.wifi_connect_peap.password, password,
                    sizeof(action.data.wifi_connect_peap.password));
        }
        action.data.wifi_connect_peap.security = s_wifi_security_type;
        action.data.wifi_connect_peap.ca_mode = wifi_security_selected_ca();
        // Imported /spiflash CA reference; gating guarantees it is set
        // whenever Pick-from-File is selected (UI-FR-184).
        strlcpy(action.data.wifi_connect_peap.ca_path, s_wifi_ca_path,
                sizeof(action.data.wifi_connect_peap.ca_path));
        action.data.wifi_connect_peap.auto_connect = auto_conn;
    } else if (s_wifi_security_type == UI_WIFI_SEC_OPEN || have_password) {
        action.action = UI_APP_ACTION_WIFI_CONNECT;
        if (password != NULL) {
            strlcpy(action.data.wifi_connect.password, password,
                    sizeof(action.data.wifi_connect.password));
        }
        action.data.wifi_connect.auto_connect = auto_conn;
        strlcpy(action.data.wifi_connect.ssid, s_wifi_selected_ssid,
                sizeof(action.data.wifi_connect.ssid));
    } else {
        // Saved network, field left empty: use the stored credential.
        action.action = UI_APP_ACTION_WIFI_CONNECT_SAVED;
        strlcpy(action.data.wifi_connect.ssid, s_wifi_selected_ssid,
                sizeof(action.data.wifi_connect.ssid));
    }
    s_wifi_ui_attempt_active = true;
    wifi_security_set_connecting(true);
    invoke_action(&action);
    memset(&action, 0, sizeof(action));

    wifi_security_hide_keyboard();
    set_hidden(objects.btn_close, true);

    // Personal and Enterprise attempts use the in-layout CONNECTING label and
    // spinner. Keep the modal status panel available for certificate review
    // and errors, but do not cover the controls that communicate progress.
    if (is_peap || wifi_security_is_personal(s_wifi_security_type)) {
        set_hidden(objects.pnl_status, true);
        wifi_conn_anim_stop();
        return;
    }

    set_hidden(objects.pnl_status, false);
    if (objects.pnl_status != NULL) {
        lv_obj_move_foreground(objects.pnl_status);
    }

    char text[UI_WIFI_SSID_LEN + 32];
    snprintf(text, sizeof(text), "Connecting to \"%s\"...",
             s_wifi_selected_ssid);
    if (objects.lbl_status != NULL) {
        lv_label_set_text(objects.lbl_status, text);
    }
    wifi_conn_anim_start();
}

static void sub_item_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (index >= 12U) {
        return;
    }

    switch (s_submenu_actions[index]) {
    case SUB_ACTION_RECEIVE_KOCH:
        open_koch_setup();
        break;
    case SUB_ACTION_RECEIVE_FLASHCARDS:
        open_flashcard_setup();
        break;
    case SUB_ACTION_SEND_PRACTICE:
        open_send_practice(false);
        break;
    case SUB_ACTION_SEND_COPY_ONE:
        open_send_game(UI_SEND_GAME_COPY_ONE, true, true, true, 0U, 0U, 0U, false);
        break;
    case SUB_ACTION_SEND_COPY_TWO:
        open_send_game(UI_SEND_GAME_COPY_TWO, true, true, true, 0U, 0U, 0U, false);
        break;
    case SUB_ACTION_SEND_COPY_WORD:
        open_send_game(UI_SEND_GAME_COPY_WORD, true, true, true, 0U, 0U, 0U, false);
        break;
    case SUB_ACTION_SEND_COPY_ABBREVIATION:
        open_send_game(UI_SEND_GAME_COPY_ABBREVIATION, true, true, true,
                       0U, 0U, 0U, false);
        break;
    case SUB_ACTION_SEND_COPY_Q_CODE:
        open_send_game(UI_SEND_GAME_COPY_Q_CODE, true, true, true,
                       0U, 0U, 0U, false);
        break;
    case SUB_ACTION_SEND_COPY_CALL:
        open_copy_call_setup();
        break;
    case SUB_ACTION_SEND_FIST_CHECK:
        open_fist_check();
        break;
    case SUB_ACTION_SEND_QSO_GAME:
        open_qso_game_setup();
        break;
    case SUB_ACTION_RECEIVE_LETTERS:
        open_receive_letters();
        break;
    case SUB_ACTION_RECEIVE_WORDS:
        open_receive_words_setup();
        break;
    case SUB_ACTION_RECEIVE_BOOK:
        open_receive_book();
        break;
    case SUB_ACTION_RECEIVE_TTS_TEST:
        open_tts_test_screen();
        break;
    case SUB_ACTION_SETTINGS_SPEED:
        open_settings_screen(UI_SETTINGS_SCREEN_SPEED);
        break;
    case SUB_ACTION_SETTINGS_SIDETONE:
        open_settings_screen(UI_SETTINGS_SCREEN_SIDETONE);
        break;
    case SUB_ACTION_SETTINGS_TIME:
        open_settings_screen(UI_SETTINGS_SCREEN_TIME);
        break;
    case SUB_ACTION_SETTINGS_PROSIGNS:
        open_settings_screen(UI_SETTINGS_SCREEN_PROSIGNS);
        break;
    case SUB_ACTION_SETTINGS_KEYER:
        open_settings_screen(UI_SETTINGS_SCREEN_KEYER);
        break;
    case SUB_ACTION_SETTINGS_DEVICE:
        open_settings_screen(UI_SETTINGS_SCREEN_DEVICE);
        break;
    case SUB_ACTION_SETTINGS_APPEARANCE:
        open_settings_screen(UI_SETTINGS_SCREEN_APPEARANCE);
        break;
    case SUB_ACTION_SETTINGS_WIFI:
        open_wifi_networks_screen();
        break;
    case SUB_ACTION_SETTINGS_PERSONALIZATION:
        open_personalization_screen();
        break;
    case SUB_ACTION_SETTINGS_DIAGNOSTICS:
        open_diagnostics_screen();
        break;
    case SUB_ACTION_NONE:
    default:
        ESP_LOGW(TAG, "Submenu item %u has no action in family %d",
                 (unsigned)index, (int)s_current_submenu_family);
        break;
    }
}

static void receive_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        if (s_game_setup_kind == GAME_SETUP_RECEIVE_WORDS) {
            open_receive_words_setup();
            return;
        }
        stop_active_exercise();
        prepare_receive_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void receive_words_back_single_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_receive_words_back_timer = NULL;
    invoke_simple_action(UI_APP_ACTION_RECEIVE_WORDS_RESTART);
}

static void receive_words_back_control_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    if (s_receive_letters_ui_active) {
        invoke_simple_action(UI_APP_ACTION_RECEIVE_LETTERS_PREVIOUS_GROUP);
        return;
    }
    if (!s_receive_words_running || s_receive_words_paused) {
        invoke_simple_action(UI_APP_ACTION_RECEIVE_WORDS_PREVIOUS);
        return;
    }
    if (s_receive_words_back_timer != NULL) {
        lv_timer_delete(s_receive_words_back_timer);
        s_receive_words_back_timer = NULL;
        invoke_simple_action(UI_APP_ACTION_RECEIVE_WORDS_PREVIOUS);
    } else {
        s_receive_words_back_timer = lv_timer_create(
            receive_words_back_single_timer_cb, 300, NULL);
        lv_timer_set_repeat_count(s_receive_words_back_timer, 1);
    }
}

static uint32_t receive_words_seconds_until(int64_t deadline_us);
static void render_receive_words_time_left(uint32_t remaining_seconds);

static void render_receive_letters_elapsed(uint32_t elapsed_seconds)
{
    if (objects.lbl_time_left == NULL ||
        elapsed_seconds == s_receive_letters_displayed_seconds) {
        return;
    }
    s_receive_letters_displayed_seconds = elapsed_seconds;
    lv_label_set_text_fmt(objects.lbl_time_left, "%lu:%02lu",
                          (unsigned long)(elapsed_seconds / 60U),
                          (unsigned long)(elapsed_seconds % 60U));
}

static uint32_t receive_letters_elapsed_seconds(void)
{
    int64_t now_us = s_receive_letters_paused &&
                     s_receive_letters_pause_started_us > 0 ?
                         s_receive_letters_pause_started_us : esp_timer_get_time();
    int64_t elapsed_us = now_us - s_receive_letters_started_us -
                         s_receive_letters_paused_total_us;
    return elapsed_us > 0 ? (uint32_t)(elapsed_us / 1000000LL) : 0U;
}

static void receive_letters_elapsed_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_receive_letters_ui_active || s_receive_letters_paused ||
        s_active_screen != SCREEN_ID_SCR_RECEIVE) {
        return;
    }
    render_receive_letters_elapsed(receive_letters_elapsed_seconds());
}

static void receive_letters_elapsed_stop(void)
{
    s_receive_letters_ui_active = false;
    s_receive_letters_paused = false;
    if (s_receive_letters_elapsed_timer != NULL) {
        lv_timer_delete(s_receive_letters_elapsed_timer);
        s_receive_letters_elapsed_timer = NULL;
    }
}

/* Play/pause follows the state rule: CHECKED means playing (the shared
 * stl_button_play_pause shows icon_pause while CHECKED and icon_play
 * otherwise), the polarity of the title-bar btn_title_play_pause. The button is
 * CHECKABLE, so a tap toggles CHECKED before the VALUE_CHANGED callback;
 * C's paused flag stays the owner and sets CHECKED back from it. */
static void receive_show_play_pause(bool paused)
{
    if (objects.btn_play_pause_receive != NULL) {
        lv_obj_set_state(objects.btn_play_pause_receive, LV_STATE_CHECKED, !paused);
    }
}

static void configure_receive_letters_controls(void)
{
    receive_letters_elapsed_stop();
    s_receive_letters_ui_active = true;
    s_receive_letters_started_us = esp_timer_get_time();
    s_receive_letters_pause_started_us = 0;
    s_receive_letters_paused_total_us = 0;
    s_receive_letters_displayed_seconds = UINT32_MAX;

    set_hidden(objects.btn_back_receive, false);
    set_hidden(objects.btn_play_pause_receive, false);
    set_hidden(objects.ctn_time_receive, false);
    set_hidden(objects.btn_repeat_word_receive, true);
    set_hidden(objects.btn_forward_receive, true);
    set_hidden(objects.btn_say_before, true);
    set_hidden(objects.ctn_stage_1, true);
    set_hidden(objects.ctn_stage_2, true);
    set_hidden(objects.btn_say_after, true);
    set_hidden(objects.ctn_stage_3, true);

    receive_show_play_pause(false);
    if (objects.lbl_time_left != NULL) {
        lv_obj_set_style_text_color(objects.lbl_time_left, ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    render_receive_letters_elapsed(0);
    s_receive_letters_elapsed_timer = lv_timer_create(
        receive_letters_elapsed_timer_cb, 250, NULL);
}

static void configure_receive_words_controls(void)
{
    receive_letters_elapsed_stop();
    set_hidden(objects.btn_back_receive, false);
    set_hidden(objects.btn_play_pause_receive, false);
    set_hidden(objects.ctn_time_receive, false);
    set_hidden(objects.btn_repeat_word_receive, true);
    set_hidden(objects.btn_forward_receive, false);
    set_hidden(objects.btn_say_before, false);
    set_hidden(objects.ctn_stage_1, false);
    set_hidden(objects.ctn_stage_2, false);
    set_hidden(objects.btn_say_after, false);
    set_hidden(objects.ctn_stage_3, false);
    // A session starts playing; progress events keep the look in step after.
    receive_show_play_pause(false);
}

static void receive_words_play_pause_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    if (s_receive_letters_ui_active) {
        bool paused = !s_receive_letters_paused;
        int64_t now_us = esp_timer_get_time();
        if (paused) {
            s_receive_letters_pause_started_us = now_us;
        } else if (s_receive_letters_pause_started_us > 0) {
            s_receive_letters_paused_total_us +=
                now_us - s_receive_letters_pause_started_us;
            s_receive_letters_pause_started_us = 0;
        }
        s_receive_letters_paused = paused;
        receive_show_play_pause(paused);
        if (objects.lbl_time_left != NULL) {
            lv_obj_set_style_text_color(objects.lbl_time_left,
                                        ui_palette_color(paused ? COLOR_ID_DISABLED_TEXT :
                                                                  COLOR_ID_TEXT_PRIMARY),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        invoke_simple_action(paused ? UI_APP_ACTION_RECEIVE_PAUSE :
                                      UI_APP_ACTION_RECEIVE_RESUME);
        return;
    }
    bool paused = !s_receive_words_paused;
    if (paused) {
        render_receive_words_time_left(
            receive_words_seconds_until(s_receive_words_deadline_us));
        s_receive_words_pause_started_us = esp_timer_get_time();
        s_receive_words_paused = true;
        receive_show_play_pause(true);
        if (objects.lbl_time_left != NULL) {
            lv_obj_set_style_text_color(objects.lbl_time_left,
                                        ui_palette_color(COLOR_ID_DISABLED_TEXT),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        invoke_simple_action(UI_APP_ACTION_RECEIVE_PAUSE);
    } else {
        if (s_receive_words_pause_started_us > 0) {
            s_receive_words_deadline_us +=
                esp_timer_get_time() - s_receive_words_pause_started_us;
            s_receive_words_pause_started_us = 0;
        }
        s_receive_words_paused = false;
        receive_show_play_pause(false);
        if (objects.lbl_time_left != NULL) {
            lv_obj_set_style_text_color(objects.lbl_time_left,
                                        ui_palette_color(COLOR_ID_TEXT_PRIMARY),
                                        LV_PART_MAIN | LV_STATE_DEFAULT);
        }
        invoke_simple_action(UI_APP_ACTION_RECEIVE_RESUME);
    }
}

static void receive_words_forward_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_RECEIVE_WORDS_NEXT);
    }
}

/* The speech controls follow the state rule: CHECKED means that speech is on
 * (the shared stl_button_talk holds both icons), and the stage highlight is
 * the child style variant stl_button_talk_stage_active. Both buttons are
 * CHECKABLE, so a tap toggles CHECKED before the VALUE_CHANGED callback. */
static void receive_words_show_speech_options(void)
{
    if (objects.btn_say_before != NULL) {
        lv_obj_set_state(objects.btn_say_before, LV_STATE_CHECKED,
                         s_receive_words_say_before);
    }
    if (objects.btn_say_after != NULL) {
        lv_obj_set_state(objects.btn_say_after, LV_STATE_CHECKED,
                         s_receive_words_say_after);
    }
}

// Swaps the button's named style between stl_button_talk and its stage
// variant. *applied tracks the swap, because the progress events that call
// this arrive several times a second and a style swap refreshes the button.
// Screens are never deleted, so the tracking stays valid.
static void receive_words_set_speech_stage_active(lv_obj_t *button, bool *applied,
                                                  bool active)
{
    if (button == NULL || *applied == active) return;
    if (active) {
        remove_style_stl_button_talk(button);
        add_style_stl_button_talk_stage_active(button);
    } else {
        remove_style_stl_button_talk_stage_active(button);
        add_style_stl_button_talk(button);
    }
    *applied = active;
}

static void receive_words_set_speech_option(bool before, bool enabled)
{
    ui_app_action_event_t action = {
        .action = before ? UI_APP_ACTION_RECEIVE_WORDS_SAY_BEFORE :
                           UI_APP_ACTION_RECEIVE_WORDS_SAY_AFTER,
    };
    if (before) {
        s_receive_words_say_before = enabled;
        action.data.receive_words.say_before = enabled;
    } else {
        s_receive_words_say_after = enabled;
        action.data.receive_words.say_after = enabled;
    }
    receive_words_show_speech_options();
    invoke_action(&action);
}

static void receive_words_say_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    lv_obj_t *target = lv_event_get_target_obj(event);
    bool enabled = lv_obj_has_state(target, LV_STATE_CHECKED);
    if (target == objects.btn_say_before) {
        receive_words_set_speech_option(true, enabled);
    } else if (target == objects.btn_say_after) {
        receive_words_set_speech_option(false, enabled);
    }
}

static uint32_t receive_words_seconds_until(int64_t deadline_us)
{
    int64_t remaining_us = deadline_us - esp_timer_get_time();
    return remaining_us > 0 ?
        (uint32_t)((remaining_us + 999999LL) / 1000000LL) : 0U;
}

static void render_receive_words_time_left(uint32_t remaining_seconds)
{
    if (objects.lbl_time_left == NULL ||
        remaining_seconds == s_receive_words_displayed_seconds) {
        return;
    }
    s_receive_words_displayed_seconds = remaining_seconds;
    uint32_t minutes = remaining_seconds / 60U;
    uint32_t seconds = remaining_seconds % 60U;
    lv_label_set_text_fmt(objects.lbl_time_left, "%lu:%02lu",
                          (unsigned long)minutes, (unsigned long)seconds);
}

static void receive_words_countdown_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_receive_words_paused || s_receive_words_deadline_us <= 0 ||
        s_active_screen != SCREEN_ID_SCR_RECEIVE ||
        s_game_setup_kind != GAME_SETUP_RECEIVE_WORDS) {
        return;
    }
    render_receive_words_time_left(
        receive_words_seconds_until(s_receive_words_deadline_us));
}

static void render_receive_words_progress(const ui_receive_words_progress_t *progress)
{
    if (progress == NULL) return;
    if (progress->stage == UI_RECEIVE_WORDS_STAGE_IDLE) {
        s_receive_words_deadline_us = 0;
        if (s_receive_words_countdown_timer != NULL) {
            lv_timer_delete(s_receive_words_countdown_timer);
            s_receive_words_countdown_timer = NULL;
        }
    } else {
        s_receive_words_deadline_us = progress->deadline_us;
        if (s_receive_words_countdown_timer == NULL) {
            s_receive_words_countdown_timer = lv_timer_create(
                receive_words_countdown_timer_cb, 250, NULL);
        }
    }
    // The stage containers show the active stage with CHECKED. The speech
    // buttons use CHECKED for speech on, so their stage look is a style variant.
    lv_obj_t *stages[] = {
        objects.ctn_stage_1, objects.ctn_stage_2, objects.ctn_stage_3,
    };
    for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
        if (stages[i] != NULL) lv_obj_remove_state(stages[i], LV_STATE_CHECKED);
    }
    lv_obj_t *active = NULL;
    switch (progress->stage) {
    case UI_RECEIVE_WORDS_STAGE_MORSE_FIRST: active = objects.ctn_stage_1; break;
    case UI_RECEIVE_WORDS_STAGE_COPY: active = objects.ctn_stage_2; break;
    case UI_RECEIVE_WORDS_STAGE_MORSE_REPEAT: active = objects.ctn_stage_3; break;
    default: break;
    }
    if (active != NULL) lv_obj_add_state(active, LV_STATE_CHECKED);
    receive_words_set_speech_stage_active(
        objects.btn_say_before, &s_receive_words_say_before_stage_styled,
        progress->stage == UI_RECEIVE_WORDS_STAGE_SAY_BEFORE);
    receive_words_set_speech_stage_active(
        objects.btn_say_after, &s_receive_words_say_after_stage_styled,
        progress->stage == UI_RECEIVE_WORDS_STAGE_SAY_AFTER);
    if (progress->paused != s_receive_words_paused) {
        s_receive_words_pause_started_us = progress->paused ?
            esp_timer_get_time() : 0;
    }
    s_receive_words_paused = progress->paused;
    s_receive_words_say_before = progress->say_before;
    s_receive_words_say_after = progress->say_after;
    receive_show_play_pause(progress->paused);
    if (objects.lbl_time_left != NULL) {
        lv_obj_set_style_text_color(objects.lbl_time_left,
                                    ui_palette_color(progress->paused ?
                                                     COLOR_ID_DISABLED_TEXT :
                                                     COLOR_ID_TEXT_PRIMARY),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    receive_words_show_speech_options();
    if (objects.sld_copy_timer != NULL) {
        lv_slider_set_value(objects.sld_copy_timer, progress->copy_percent, LV_ANIM_OFF);
    }
    s_receive_words_displayed_seconds = UINT32_MAX;
    render_receive_words_time_left(progress->remaining_seconds);
}

static void receive_book_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    receive_book_close_page_editor(false);
    invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_STOP);
    prepare_receive_submenu();
    app_load_screen(SCREEN_ID_SCR_MENU_SUB);
}

static void receive_book_open_event_cb(lv_event_t *event)
{
    static const char *const book_exts[] = { ".txt", NULL };
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    // Always enqueue Pause so a just-started playback state cannot race the
    // most recent UI snapshot while the picker is being opened.
    invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_PAUSE);
    receive_book_close_page_editor(false);
    file_manager_open_picker(NULL, book_exts, receive_book_picker_done);
}

static void receive_book_play_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(s_receive_book_state.playing ?
                             UI_APP_ACTION_RECEIVE_BOOK_PAUSE :
                             UI_APP_ACTION_RECEIVE_BOOK_PLAY);
    }
}

static void receive_book_delta_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    intptr_t packed = (intptr_t)lv_event_get_user_data(event);
    bool word = (packed & 0x10) != 0;
    int32_t delta = (packed & 1) ? 1 : -1;
    ui_app_action_event_t action = {
        .action = word ? UI_APP_ACTION_RECEIVE_BOOK_WORD_DELTA :
                         UI_APP_ACTION_RECEIVE_BOOK_PAGE_DELTA,
        .data.receive_book.value = delta,
    };
    invoke_action(&action);
}

static void tts_test_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    invoke_simple_action(UI_APP_ACTION_TTS_TEST_STOP);
    prepare_receive_submenu();
    app_load_screen(SCREEN_ID_SCR_MENU_SUB);
}

static void tts_test_start_from_sdcard(void)
{
    ui_app_action_event_t action = { .action = UI_APP_ACTION_TTS_TEST_START };
    invoke_action(&action);
}

static void tts_test_start_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        tts_test_start_from_sdcard();
    }
}

static void open_tts_test_screen(void)
{
    app_ensure_screen(SCREEN_ID_SCR_TTS_TEST);
    if (!isScreenCreated(SCREEN_ID_SCR_TTS_TEST)) {
        ESP_LOGE(TAG, "Cannot open TTS Test screen: creation failed");
        return;
    }
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_tts_test),
                            SCREEN_FAMILY_RECEIVE, "TTS TEST");
    app_load_screen(SCREEN_ID_SCR_TTS_TEST);
    tts_test_start_from_sdcard();
}

static void diagnostics_set_state(lv_obj_t *obj, lv_state_t state, bool enabled)
{
    if (obj == NULL) return;
    if (enabled) lv_obj_add_state(obj, state);
    else lv_obj_remove_state(obj, state);
}

static bool diagnostics_calibration_valid(void)
{
    int32_t span = s_diagnostics_max_raw - s_diagnostics_min_raw;
    if (span < 0) span = -span;
    return s_diagnostics_min_captured && s_diagnostics_max_captured &&
           span >= 256;
}

static bool diagnostics_test_complete(void)
{
    if (!diagnostics_calibration_valid() ||
        !s_diagnostics_snapshot.encoder_passed ||
        !s_diagnostics_snapshot.digital[6].passed) return false;
    for (unsigned i = 0; i < 6U; i++) {
        if (!s_diagnostics_snapshot.digital[i].passed) return false;
    }
    return true;
}

static uint8_t diagnostics_staged_percent(void)
{
    if (!diagnostics_calibration_valid())
        return s_diagnostics_snapshot.potentiometer_current;
    int32_t span = s_diagnostics_max_raw - s_diagnostics_min_raw;
    int32_t value = ((s_diagnostics_snapshot.potentiometer_raw -
                      s_diagnostics_min_raw) * 100) / span;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    return (uint8_t)value;
}

static void diagnostics_update_instruction(void)
{
    const char *text;
    if (!s_diagnostics_min_captured) {
        text = "STEP 1: Rotate potentiometer to minimum, then press MIN";
    } else if (!s_diagnostics_max_captured) {
        text = "STEP 2: Rotate potentiometer to maximum, then press MAX";
    } else if (!diagnostics_calibration_valid()) {
        text = "CALIBRATION RANGE TOO SMALL: Reposition and press MIN or MAX";
    } else if (!s_diagnostics_snapshot.digital[0].passed ||
               !s_diagnostics_snapshot.digital[1].passed) {
        text = "STEP 3: Press and release Key 1 tip and ring";
    } else if (!s_diagnostics_snapshot.digital[2].passed ||
               !s_diagnostics_snapshot.digital[3].passed) {
        text = "STEP 4: Press and release Key 2 tip and ring";
    } else if (!s_diagnostics_snapshot.digital[4].passed ||
               !s_diagnostics_snapshot.digital[5].passed) {
        text = "STEP 5: Press and release Key 3 tip and ring";
    } else if (!s_diagnostics_snapshot.encoder_passed) {
        text = "STEP 6: Rotate encoder both ways, then press and release it";
    } else if (!s_diagnostics_snapshot.digital[6].passed) {
        text = "STEP 7: Press and release the Sleep/Wake button";
    } else {
        text = "TEST PASSED: Press Accept to save calibration, or Cancel";
    }
    if (objects.lbl_task != NULL) lv_label_set_text(objects.lbl_task, text);
}

static void diagnostics_render(void)
{
    if (!s_diagnostics_screen) return;
#if CONFIG_APP_BOARD_ELECROW
    set_hidden(objects.btn_update_c6_firmware,
               !s_c6_identity_checked || (s_c6_identity_matches && !s_c6_status.issue));
    if (objects.lbl_firmware_label != NULL) {
        char text[256];
        char c6_line[96];
        char color[UI_PALETTE_MARKUP_SIZE];
        if (!s_c6_identity_checked) {
            snprintf(c6_line, sizeof(c6_line), "CHECKING...");
        } else if (!s_c6_identity_available) {
            snprintf(c6_line, sizeof(c6_line), "%sUNAVAILABLE, CHECK CONNECTION.#",
                     ui_palette_markup(COLOR_ID_YELLOW_TEXT, color));
        } else if (s_c6_identity_matches) {
            snprintf(c6_line, sizeof(c6_line), "%s%s, OK#",
                     ui_palette_markup(COLOR_ID_GREEN, color), s_c6_identity_version);
        } else {
            snprintf(c6_line, sizeof(c6_line), "%sNOT RECOGNIZED, UPDATE REQUIRED.#",
                     ui_palette_markup(COLOR_ID_RED, color));
        }
        snprintf(text, sizeof(text),
                 "FIRMWARE VERSIONS:\nESP32-P4 (MAIN):\n%s\nESP32-C6 (COPROCESSOR):\n%s",
                 FIRMWARE_DISPLAY_VERSION, c6_line);
        lv_label_set_recolor(objects.lbl_firmware_label, true);
        lv_label_set_text(objects.lbl_firmware_label, text);
    }
#endif
    bool rtc_present = board_rtc_external_present();
    diagnostics_set_state(objects.pnl_rtc_module_label, LV_STATE_CHECKED, rtc_present);
    lv_label_set_text(objects.lbl_rtc_module, rtc_present ?
                      "RTC MODULE\nDETECTED" : "RTC MODULE\nNOT DETECTED");
    bool sd_present = board_sdcard_present();
    diagnostics_set_state(objects.pnl_sd_card_module_label, LV_STATE_CHECKED, sd_present);
    lv_label_set_text(objects.lbl_sd_card, sd_present ?
                      "SD CARD\nDETECTED" : "SD CARD\nNOT DETECTED");
    lv_obj_t *contacts[6] = {
        objects.pnl_tip_key_1, objects.pnl_ring_key_1,
        objects.pnl_tip_key_2, objects.pnl_ring_key_2,
        objects.pnl_tip_key_3, objects.pnl_ring_key_3,
    };
    lv_obj_t *contact_labels[6] = {
        objects.lbl_tip_key_1, objects.lbl_ring_key_1,
        objects.lbl_tip_key_2, objects.lbl_ring_key_2,
        objects.lbl_tip_key_3, objects.lbl_ring_key_3,
    };
    lv_obj_t *key_groups[3] = {
        objects.pnl_key_label_1, objects.pnl_key_label_2,
        objects.pnl_key_label_3,
    };
    lv_obj_t *key_labels[3] = {
        objects.lbl_key_1, objects.lbl_key_2, objects.lbl_key_3,
    };
    for (unsigned i = 0; i < 6U; i++) {
        diagnostics_set_state(contacts[i], LV_STATE_PRESSED,
                              s_diagnostics_snapshot.digital[i].current_active);
        diagnostics_set_state(contacts[i], LV_STATE_CHECKED,
                              s_diagnostics_snapshot.digital[i].passed);
        diagnostics_set_state(contact_labels[i], LV_STATE_CHECKED,
                              s_diagnostics_snapshot.digital[i].passed);
    }
    for (unsigned i = 0; i < 3U; i++) {
        bool passed = s_diagnostics_snapshot.digital[i * 2U].passed &&
                      s_diagnostics_snapshot.digital[i * 2U + 1U].passed;
        diagnostics_set_state(key_groups[i], LV_STATE_CHECKED, passed);
        diagnostics_set_state(key_labels[i], LV_STATE_CHECKED, passed);
        static const char *const waiting_text[3] = {
            "KEY 1", "KEY 2", "KEY 3"
        };
        static const char *const passed_text[3] = {
            "KEY 1\nPASSED", "KEY 2\nPASSED", "KEY 3\nPASSED"
        };
        lv_label_set_text(key_labels[i], passed ? passed_text[i] : waiting_text[i]);
    }

    bool pot_ok = diagnostics_calibration_valid();
    diagnostics_set_state(objects.pnl_potentiometer, LV_STATE_CHECKED, pot_ok);
    diagnostics_set_state(objects.pnl_potentiometer_label, LV_STATE_CHECKED, pot_ok);
    diagnostics_set_state(objects.lbl_potentiometer, LV_STATE_CHECKED, pot_ok);
    char pot_text[48];
    snprintf(pot_text, sizeof(pot_text), pot_ok ? "POTENTIOMETER\nPASSED\n%u%%" :
             "POTENTIOMETER\n%u%%", diagnostics_staged_percent());
    lv_label_set_text(objects.lbl_potentiometer, pot_text);

    bool encoder_button = s_diagnostics_snapshot.encoder_button_current;
    diagnostics_set_state(objects.pnl_encoder, LV_STATE_PRESSED, encoder_button);
    diagnostics_set_state(objects.pnl_encoder, LV_STATE_CHECKED,
                          s_diagnostics_snapshot.encoder_passed);
    diagnostics_set_state(objects.pnl_encoder_label, LV_STATE_CHECKED,
                          s_diagnostics_snapshot.encoder_passed);
    diagnostics_set_state(objects.lbl_encoder, LV_STATE_CHECKED,
                          s_diagnostics_snapshot.encoder_passed);
    lv_label_set_text(objects.lbl_encoder,
                      s_diagnostics_snapshot.encoder_passed ?
                          "ENCODER\nPASSED" : "ENCODER");
    uint32_t now = lv_tick_get();
    diagnostics_set_state(objects.pnl_potentiometer, LV_STATE_PRESSED,
                          now - s_diagnostics_pot_activity_tick < 1000U);
    bool cw_recent = now - s_diagnostics_cw_activity_tick < 1000U;
    bool ccw_recent = now - s_diagnostics_ccw_activity_tick < 1000U;
    lv_image_set_src(objects.img_arrow_cw,
        cw_recent ? &img_icon_arrow_cw_yellow :
        s_diagnostics_snapshot.encoder_cw ? &img_icon_arrow_cw_green :
                                            &img_icon_arrow_cw_grey);
    lv_image_set_src(objects.img_arrow_ccw,
        ccw_recent ? &img_icon_arrow_ccw_yellow :
        s_diagnostics_snapshot.encoder_ccw ? &img_icon_arrow_ccw_green :
                                             &img_icon_arrow_ccw_grey);

    bool sleep_passed = s_diagnostics_snapshot.digital[6].passed;
    diagnostics_set_state(objects.pnl_button, LV_STATE_PRESSED,
                          s_diagnostics_snapshot.digital[6].current_active);
    diagnostics_set_state(objects.pnl_button, LV_STATE_CHECKED, sleep_passed);
    diagnostics_set_state(objects.pnl_button_label, LV_STATE_CHECKED, sleep_passed);
    diagnostics_set_state(objects.lbl_button, LV_STATE_CHECKED, sleep_passed);
    lv_label_set_text(objects.lbl_button,
                      sleep_passed ? "BUTTON\nPASSED" : "BUTTON");
    diagnostics_set_state(objects.wgt_title_bar_diagnostics__btn_title_yes,
                          LV_STATE_DISABLED, !diagnostics_test_complete());
    diagnostics_set_state(objects.btn_potentiometer_min, LV_STATE_DISABLED,
                          !s_diagnostics_snapshot.potentiometer_sampled);
    diagnostics_set_state(objects.btn_potentiometer_max, LV_STATE_DISABLED,
                          !s_diagnostics_snapshot.potentiometer_sampled);
    diagnostics_update_instruction();
}

static void diagnostics_speaker_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED && s_diagnostics_screen)
        invoke_simple_action(UI_APP_ACTION_DIAGNOSTICS_SPEAKER);
}

static void diagnostics_capture_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || !s_diagnostics_screen ||
        !s_diagnostics_snapshot.potentiometer_sampled) return;
    bool maximum = lv_event_get_user_data(event) != NULL;
    if (maximum) {
        s_diagnostics_max_raw = s_diagnostics_snapshot.potentiometer_raw;
        s_diagnostics_max_captured = true;
    } else {
        s_diagnostics_min_raw = s_diagnostics_snapshot.potentiometer_raw;
        s_diagnostics_min_captured = true;
    }
    diagnostics_render();
}

static void c6_command(c6_update_command_t command, bool usb_confirmed)
{
    ui_app_action_event_t action = {.action = UI_APP_ACTION_C6_COMMAND};
    action.data.c6.command = command;
    action.data.c6.usb_confirmed = usb_confirmed;
    invoke_action(&action);
}

static void c6_render(void)
{
    if (s_active_screen != SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE) return;
    char versions[160];
    snprintf(versions, sizeof(versions), "INSTALLED VERSION: %s\nREQUIRED VERSION: %s",
             s_c6_status.installed[0] ? s_c6_status.installed : "UNAVAILABLE",
             s_c6_status.required[0] ? s_c6_status.required : "CHECKING...");
    bool progress = s_c6_status.busy;
    bool success = s_c6_status.verified;
    bool failed = s_c6_status.phase == UI_C6_FAILED || s_c6_status.phase == UI_C6_UNAVAILABLE;
    bool cancel_available = !progress && !success && (!failed || s_c6_usb_confirmation);
    set_hidden(objects.wgt_title_bar_c6_upgrade__btn_title_no, !cancel_available);
    set_hidden(objects.ctn_c6_update_progress, !progress);
    set_hidden(objects.wgt_c6_update_message, progress);
    if (progress) {
        lv_label_set_text(objects.lbl_c6_update_status,
            s_c6_status.phase == UI_C6_WRITING ? "Installing Wi-Fi radio firmware..." :
            s_c6_status.phase == UI_C6_VERIFY_PENDING ? "Restarting to verify the Wi-Fi radio firmware..." :
            s_c6_status.message);
        lv_bar_set_value(objects.bar_c6_update_progress, s_c6_status.percent, LV_ANIM_OFF);
        char percent[16];
        snprintf(percent, sizeof(percent), "%u%%", s_c6_status.percent);
        lv_label_set_text(objects.lbl_c6_update_percent, percent);
        set_hidden(objects.bar_c6_update_progress, s_c6_status.phase != UI_C6_WRITING);
        set_hidden(objects.lbl_c6_update_percent, s_c6_status.phase != UI_C6_WRITING);
        lv_label_set_text(objects.lbl_c6_update_notice, "Keep USB power connected. Do not turn off the device.");
        return;
    }
    char message[1024];
    if (s_c6_usb_confirmation) {
        snprintf(message, sizeof(message),
            "Connect USB power before updating the Wi-Fi radio.\n\n%s\n\n"
            "Keep USB connected until the update and verification finish. "
            "Do not turn off the device.\n\n"
            "Tap CONFIRM only when USB power is connected, or CANCEL to go back.", versions);
    } else if (success) {
        snprintf(message, sizeof(message),
            "The Wi-Fi radio firmware has been verified and supports all MorseScout features.\n\n%s\n\n"
            "Tap CONTINUE to return to the main menu.", versions);
    } else if (failed) {
        snprintf(message, sizeof(message), "%s\n\n%s\n\n%s", s_c6_status.message, versions,
            s_c6_status.reset_before_retry ?
            "RETRY restarts the device to prepare a clean connection. You will then confirm USB power before starting a new update." :
            s_c6_status.phase == UI_C6_UNAVAILABLE ?
            "RETRY checks the radio connection without installing firmware. CONTINUE lets you use the device with the available features." :
            "RETRY starts a new update after USB confirmation. You can also CONTINUE and update later from Settings -> Diagnostics.");
    } else {
        snprintf(message, sizeof(message),
            "The Wi-Fi radio (ESP32-C6 co-processor) needs a firmware update to support all MorseScout features.\n\n%s\n\n"
            "Connect USB power before updating and keep it connected until the update finishes.\n\n"
            "You can cancel now and update later from Settings -> Diagnostics.\n\n"
            "Update the Wi-Fi radio firmware now?", versions);
    }
    lv_label_set_text(objects.wgt_c6_update_message__lbl_message_actions, message);
    set_hidden(objects.wgt_c6_update_message__btn_action_green, success);
    set_hidden(objects.wgt_c6_update_message__btn_action_red, success || (failed && !s_c6_usb_confirmation));
    set_hidden(objects.wgt_c6_update_message__btn_action_yellow, s_c6_usb_confirmation || (!success && !failed));
    lv_label_set_text(objects.wgt_c6_update_message__lbl_action_green,
        s_c6_usb_confirmation ? "CONFIRM" : failed ? "RETRY" : "UPDATE");
    lv_label_set_text(objects.wgt_c6_update_message__lbl_action_red, "CANCEL");
    lv_label_set_text(objects.wgt_c6_update_message__lbl_action_yellow, "CONTINUE");
}

static void c6_open(bool automatic)
{
    s_c6_prompt_shown = true;
    s_c6_origin = s_active_screen;
    s_c6_automatic = automatic;
    s_c6_usb_confirmation = false;
    if (s_diagnostics_screen) {
        s_diagnostics_screen = false;
        invoke_simple_action(UI_APP_ACTION_CONNECTIVITY_FINALIZE);
    }
    app_load_screen(SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE);
    c6_render();
}

static void c6_open_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED &&
        s_active_screen == SCREEN_ID_SCR_DIAGNOSTICS) c6_open(false);
}

static void c6_action_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || s_c6_status.busy ||
        s_active_screen != SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE) return;
    uintptr_t button = (uintptr_t)lv_event_get_user_data(event);
    if (button == 0) {
        if (s_c6_status.phase == UI_C6_UNAVAILABLE || s_c6_status.phase == UI_C6_CHECKING) {
            s_c6_status.busy = true;
            s_c6_status.phase = UI_C6_PREPARING;
            snprintf(s_c6_status.message, sizeof(s_c6_status.message), "Retrying C6 connection...");
            c6_command(C6_UPDATE_CHECK, false);
        } else if (s_c6_status.reset_before_retry) {
            s_c6_status.busy = true;
            snprintf(s_c6_status.message, sizeof(s_c6_status.message), "Restarting to prepare a clean retry...");
            c6_command(C6_UPDATE_RESET_RETRY, false);
        } else if (!s_c6_usb_confirmation) {
            s_c6_usb_confirmation = true;
        } else {
            s_c6_usb_confirmation = false;
            s_c6_status.busy = true;
            s_c6_status.phase = UI_C6_PREPARING;
            snprintf(s_c6_status.message, sizeof(s_c6_status.message), "Preparing C6 update...");
            c6_command(C6_UPDATE_INSTALL, true);
        }
        c6_render();
        return;
    }
    if (button == 1 && s_c6_usb_confirmation) {
        s_c6_usb_confirmation = false;
        c6_render();
        return;
    }
    if (s_c6_status.verified) c6_command(C6_UPDATE_ACK_SUCCESS, false);
    else if (s_c6_automatic) c6_command(s_c6_status.recovery_prompt ?
        C6_UPDATE_DISMISS_RECOVERY : C6_UPDATE_DISMISS_MISMATCH, false);
    else if (button == 2) c6_command(C6_UPDATE_CONTINUE, false);
    s_c6_usb_confirmation = false;
    s_c6_status.automatic_prompt = false;
    if (button == 1 && s_c6_origin == SCREEN_ID_SCR_DIAGNOSTICS) open_diagnostics_screen();
    else app_load_screen(button == 1 ? s_c6_origin : SCREEN_ID_SCR_MENU_MAIN);
}

static void c6_maybe_prompt(void)
{
#if CONFIG_APP_BOARD_ELECROW
    if (!s_c6_prompt_shown && s_c6_status.automatic_prompt &&
        !ui_startup_animation_pending() &&
        s_active_screen == SCREEN_ID_SCR_MENU_MAIN) {
        s_c6_prompt_shown = true;
        c6_open(true);
    }
#endif
}

static void diagnostics_cancel_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || !s_diagnostics_screen) return;
    lv_obj_add_state(objects.wgt_title_bar_diagnostics__btn_title_no,
                     LV_STATE_DISABLED);
    lv_obj_add_state(objects.wgt_title_bar_diagnostics__btn_title_yes,
                     LV_STATE_DISABLED);
    invoke_simple_action(UI_APP_ACTION_DIAGNOSTICS_CANCEL);
}

static void diagnostics_accept_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        !s_diagnostics_screen || !diagnostics_test_complete()) return;
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_DIAGNOSTICS_ACCEPT,
        .data.pot_calibration = {
            .minimum_raw = s_diagnostics_min_raw,
            .maximum_raw = s_diagnostics_max_raw,
        },
    };
    lv_obj_add_state(objects.wgt_title_bar_diagnostics__btn_title_no,
                     LV_STATE_DISABLED);
    lv_obj_add_state(objects.wgt_title_bar_diagnostics__btn_title_yes,
                     LV_STATE_DISABLED);
    invoke_action(&action);
}

static void open_diagnostics_screen(void)
{
    app_ensure_screen(SCREEN_ID_SCR_DIAGNOSTICS);
    if (!isScreenCreated(SCREEN_ID_SCR_DIAGNOSTICS)) {
        ESP_LOGE(TAG, "Cannot open Diagnostics screen: creation failed");
        return;
    }
    s_diagnostics_screen = true;
    s_diagnostics_min_captured = false;
    s_diagnostics_max_captured = false;
    s_diagnostics_result_pending = false;
    s_diagnostics_last_cw = 0U;
    s_diagnostics_last_ccw = 0U;
    s_diagnostics_cw_activity_tick = 0U;
    s_diagnostics_ccw_activity_tick = 0U;
    s_diagnostics_last_pot = 0U;
    s_diagnostics_pot_activity_tick = 0U;
    s_diagnostics_had_pot_sample = false;
    memset(&s_diagnostics_snapshot, 0, sizeof(s_diagnostics_snapshot));
    set_hidden(objects.pnl_result_diagnostics, true);
    lv_obj_remove_state(objects.wgt_title_bar_diagnostics__btn_title_no,
                        LV_STATE_DISABLED);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_diagnostics),
                            SCREEN_FAMILY_SETTINGS, "DIAGNOSTICS");
    diagnostics_render();
    app_load_screen(SCREEN_ID_SCR_DIAGNOSTICS);
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_CONNECTIVITY_START,
    };
    invoke_action(&action);
}

static void render_connectivity_snapshot(const ui_connectivity_snapshot_t *s)
{
    if (s == NULL || !s_diagnostics_screen) return;
    if (s->encoder_cw != s_diagnostics_last_cw) {
        s_diagnostics_cw_activity_tick = lv_tick_get();
        s_diagnostics_last_cw = s->encoder_cw;
    }
    if (s->encoder_ccw != s_diagnostics_last_ccw) {
        s_diagnostics_ccw_activity_tick = lv_tick_get();
        s_diagnostics_last_ccw = s->encoder_ccw;
    }
    if (s->potentiometer_sampled) {
        if (s_diagnostics_had_pot_sample &&
            s->potentiometer_current != s_diagnostics_last_pot) {
            s_diagnostics_pot_activity_tick = lv_tick_get();
        }
        s_diagnostics_last_pot = s->potentiometer_current;
        s_diagnostics_had_pot_sample = true;
    }
    s_diagnostics_snapshot = *s;
    diagnostics_render();
    if (s->state == 0U && s_diagnostics_result_pending) {
        show_diagnostics_result(&s_diagnostics_pending_result);
        s_diagnostics_result_pending = false;
    }
}

static void receive_book_page_number_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    // Always enqueue Pause so a just-started playback state cannot race the
    // most recent UI snapshot.
    invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_PAUSE);
    if (!s_receive_book_page_editor) {
        receive_book_open_page_editor();
    } else {
        receive_book_close_page_editor(s_receive_book_page_changed);
    }
}

static void receive_book_numeric_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        !s_receive_book_page_editor) return;
    int digit = (int)(intptr_t)lv_event_get_user_data(event);
    size_t len = strlen(s_receive_book_page_input);
    char total_text[12];
    snprintf(total_text, sizeof(total_text), "%u",
             (unsigned)s_receive_book_state.total_pages);
    if (digit == 0 && len == 0U) return;
    if (len >= strlen(total_text) || len + 1U >= sizeof(s_receive_book_page_input)) {
        return;
    }
    s_receive_book_page_input[len] = (char)('0' + digit);
    s_receive_book_page_input[len + 1U] = '\0';
    s_receive_book_page_changed = true;
    s_receive_book_cursor_visible = true;
    receive_book_update_page_label();
}

static void receive_book_delete_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        !s_receive_book_page_editor) return;
    size_t len = strlen(s_receive_book_page_input);
    if (len == 0U) return;
    s_receive_book_page_input[len - 1U] = '\0';
    s_receive_book_page_changed = true;
    s_receive_book_cursor_visible = true;
    receive_book_update_page_label();
}

static void receive_book_go_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        receive_book_close_page_editor(true);
    }
}

static void receive_book_drag_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        s_receive_book_drag_was_playing = s_receive_book_state.playing;
        if (s_receive_book_drag_was_playing) {
            invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_PAUSE);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (s_receive_book_drag_was_playing) {
            invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_PLAY);
        }
        s_receive_book_drag_was_playing = false;
    }
}

static void send_practice_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
#if MORSESCOUT_USB_LINK
        send_practice_online_panel_close();
#endif
        stop_active_exercise();
        prepare_send_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void send_practice_preset_panel_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        objects.pnl_preset == NULL) {
        return;
    }

    bool show = lv_obj_has_flag(objects.pnl_preset, LV_OBJ_FLAG_HIDDEN);
#if MORSESCOUT_USB_LINK
    if (show) {
        send_practice_online_panel_close();
    }
#endif
    set_hidden(objects.pnl_preset, !show);
    if (objects.wgt_title_bar_send_practice__btn_title_wrench != NULL) {
        if (show) {
            lv_obj_add_state(objects.wgt_title_bar_send_practice__btn_title_wrench,
                             LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(objects.wgt_title_bar_send_practice__btn_title_wrench,
                                LV_STATE_CHECKED);
        }
    }
    if (show) {
        set_hidden(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        lv_obj_move_foreground(objects.pnl_preset);
    }
}


#if MORSESCOUT_USB_LINK
// Computer Link online panel (Elecrow, UI-FR-057A). The title-bar button
// opens pnl_online; Yes applies the switches and No discards them. Keyboard
// and MIDI are not saved and are off whenever Send Practice starts (D64); the
// Vail group's switches are saved preferences (D61, ADR 0007).

static lv_timer_t *s_online_status_timer;
static int s_online_status_shown = -1;
static bool s_online_status_off_color_saved;
static lv_color_t s_online_status_off_color;

static void online_set_switch(lv_obj_t *sw, bool on)
{
    if (sw == NULL) {
        return;
    }
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    }
}

static bool online_switch_on(lv_obj_t *sw)
{
    return sw != NULL && lv_obj_has_state(sw, LV_STATE_CHECKED);
}

static void online_set_disabled(lv_obj_t *obj, bool disabled)
{
    if (obj == NULL) {
        return;
    }
    if (disabled) {
        lv_obj_add_state(obj, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(obj, LV_STATE_DISABLED);
    }
}

// The Vail panel follows the switches at once (D61): DISABLED while MIDI is
// off (states do not propagate, so the panel, label and switch each get it;
// the Vail switch keeps its value), expanded to the four options while MIDI
// and Vail are both on. ctn_vail_options is the only flag; pnl_vail is
// content-sized, so it returns to 80 px when collapsed.
static void send_practice_online_vail_panel_update(void)
{
    const bool midi = online_switch_on(objects.swt_enable_midi);
    const bool vail = online_switch_on(objects.swt_enable_vail);
    online_set_disabled(objects.pnl_vail, !midi);
    online_set_disabled(objects.lbl_enable_vail, !midi);
    online_set_disabled(objects.swt_enable_vail, !midi);
    set_hidden(objects.ctn_vail_options, !(midi && vail));
}

static void send_practice_online_switch_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        send_practice_online_vail_panel_update();
    }
}

static void send_practice_online_status_update(void)
{
    lv_obj_t *status = objects.wgt_title_bar_send_practice__pnl_online_status;
    if (status == NULL) {
        return;
    }
    if (!s_online_status_off_color_saved) {
        // The EEZ design colour, shown while every output is off.
        s_online_status_off_color = lv_obj_get_style_bg_color(status, LV_PART_MAIN);
        s_online_status_off_color_saved = true;
    }
    usb_link_status_t link_status = usb_link_get_status();
    if ((int)link_status == s_online_status_shown) {
        return;
    }
    s_online_status_shown = (int)link_status;

    lv_color_t color = s_online_status_off_color;
    switch (link_status) {
    case USB_LINK_STATUS_READY:
        color = ui_palette_color(COLOR_ID_BLUE);
        break;
    case USB_LINK_STATUS_CONNECTED:
        color = ui_palette_color(COLOR_ID_GREEN);
        break;
    case USB_LINK_STATUS_ERROR:
        color = ui_palette_color(COLOR_ID_RED);
        break;
    case USB_LINK_STATUS_OFF:
    default:
        break;
    }
    lv_obj_set_style_bg_color(status, color, LV_PART_MAIN | LV_STATE_DEFAULT);
}

static void online_status_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    send_practice_online_status_update();
}

static bool send_practice_online_panel_is_open(void)
{
    return objects.pnl_online != NULL &&
           !lv_obj_has_flag(objects.pnl_online, LV_OBJ_FLAG_HIDDEN);
}

// Restore the Send title bar of Send Practice: Back, the online button,
// the speed control and, with Advanced Features, the wrench.
static void send_practice_title_bar_restore(void)
{
    s_send_practice_title_editing = false;
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_send_practice),
                            SCREEN_FAMILY_SEND, "PRACTICE");
    set_hidden(objects.wgt_title_bar_send_practice__btn_title_online, false);
    set_hidden(objects.wgt_title_bar_send_practice__btn_title_wrench,
               !s_advanced_controls_enabled);
}

// Close the panel. Yes (apply) hands the switches to usb_link; No discards
// them, leaving the outputs as they were.
static void send_practice_online_panel_finish(bool apply)
{
    if (!send_practice_online_panel_is_open()) {
        return;
    }
    if (apply) {
        // Preferences first, so MIDI starts with the Vail group as shown.
        usb_link_vail_prefs_t prefs = {
            .vail = online_switch_on(objects.swt_enable_vail),
            .room_audio = online_switch_on(objects.swt_enable_room_audio),
            .local_sidetone = online_switch_on(objects.swt_local_sidetone),
            .sets_speed = online_switch_on(objects.swt_vail_sets_speed),
            .sets_pitch = online_switch_on(objects.swt_vail_sets_pitch),
        };
        usb_link_set_vail_prefs(&prefs);
        usb_link_outputs_t outputs = {
            .keyboard = online_switch_on(objects.swt_emulate_keyboard),
            .midi = online_switch_on(objects.swt_enable_midi),
        };
        usb_link_set_outputs(&outputs);
    }
    set_hidden(objects.pnl_online, true);
    send_practice_title_bar_restore();
    send_practice_online_status_update();
}

static void send_practice_online_panel_close(void)
{
    send_practice_online_panel_finish(false);
}

// While the panel is open the title bar takes the Settings look with only
// No and Yes, the standard way to confirm or cancel changes (UI-FR-057A).
static void send_practice_online_panel_open(void)
{
    usb_link_outputs_t outputs = usb_link_get_outputs();
    online_set_switch(objects.swt_emulate_keyboard, outputs.keyboard);
    online_set_switch(objects.swt_enable_midi, outputs.midi);
    usb_link_vail_prefs_t prefs = usb_link_get_vail_prefs();
    online_set_switch(objects.swt_enable_vail, prefs.vail);
    online_set_switch(objects.swt_enable_room_audio, prefs.room_audio);
    online_set_switch(objects.swt_local_sidetone, prefs.local_sidetone);
    online_set_switch(objects.swt_vail_sets_speed, prefs.sets_speed);
    online_set_switch(objects.swt_vail_sets_pitch, prefs.sets_pitch);
    send_practice_online_vail_panel_update();

    // One panel at a time.
    if (objects.pnl_preset != NULL &&
        !lv_obj_has_flag(objects.pnl_preset, LV_OBJ_FLAG_HIDDEN)) {
        set_hidden(objects.pnl_preset, true);
        if (objects.wgt_title_bar_send_practice__btn_title_wrench != NULL) {
            lv_obj_remove_state(objects.wgt_title_bar_send_practice__btn_title_wrench,
                                LV_STATE_CHECKED);
        }
    }
    s_send_practice_title_editing = true;
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_send_practice),
                            SCREEN_FAMILY_SETTINGS, "COMPUTER LINK");
    set_hidden(objects.wgt_title_bar_send_practice__btn_title_online, true);
    set_hidden(objects.pnl_online, false);
    lv_obj_move_foreground(objects.pnl_online);
}

static void send_practice_online_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || objects.pnl_online == NULL ||
        send_practice_online_panel_is_open()) {
        return;
    }
    send_practice_online_panel_open();
}

static void send_practice_online_no_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        send_practice_online_panel_finish(false);
    }
}

static void send_practice_online_yes_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        send_practice_online_panel_finish(true);
    }
}
#endif // MORSESCOUT_USB_LINK

static void send_practice_select_preset(size_t index, bool allow_clear)
{
    if (!s_adv_preset_model_valid || index >= UI_ADV_PRESET_COUNT ||
        index >= s_adv_preset_model.count ||
        !s_adv_preset_model.presets[index].available) {
        return;
    }

    lv_obj_t *button = send_preset_button(index);
    if (button == NULL) {
        return;
    }

    if (s_adv_preset_selected == (int8_t)index) {
        if (!allow_clear) {
            return;
        }
        lv_obj_remove_state(button, LV_STATE_CHECKED);
        s_adv_preset_selected = -1;
        invoke_simple_action(UI_APP_ACTION_SEND_PRESET_CLEAR);
        return;
    }

    send_preset_clear_checked_state();
    lv_obj_add_state(button, LV_STATE_CHECKED);
    s_adv_preset_selected = (int8_t)index;

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SEND_PRESET_SELECT,
        .data.send_preset_id = s_adv_preset_model.presets[index].id,
    };
    invoke_action(&action);
}

static void send_practice_preset_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    send_practice_select_preset(index, true);
}

static void send_practice_shuffle_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        !s_adv_preset_model_valid) {
        return;
    }

    size_t candidates[UI_ADV_PRESET_COUNT];
    size_t candidate_count = 0;
    for (size_t i = 0; i < UI_ADV_PRESET_COUNT &&
                       i < s_adv_preset_model.count; i++) {
        if (s_adv_preset_model.presets[i].available &&
            s_adv_preset_selected != (int8_t)i) {
            candidates[candidate_count++] = i;
        }
    }

    if (candidate_count == 0U) {
        if (s_adv_preset_selected >= 0) {
            return;
        }
        for (size_t i = 0; i < UI_ADV_PRESET_COUNT &&
                           i < s_adv_preset_model.count; i++) {
            if (s_adv_preset_model.presets[i].available) {
                candidates[candidate_count++] = i;
            }
        }
    }

    if (candidate_count > 0U) {
        size_t selected = candidates[esp_random() % candidate_count];
        send_practice_select_preset(selected, false);
    }
}

// A slider's value as a percentage on its EEZ label (UI-FR-148: the label
// text belongs to C, the slider range to EEZ).
static void set_percentage_label(lv_obj_t *label, lv_obj_t *slider)
{
    if (label != NULL && slider != NULL) {
        lv_label_set_text_fmt(label, "%d%%", (int)lv_slider_get_value(slider));
    }
}

static void send_practice_render_percentages(void)
{
    set_percentage_label(objects.lbl_qsb_percentage, objects.sld_qsb);
    set_percentage_label(objects.lbl_qrn_percentage, objects.sld_qrn);
    set_percentage_label(objects.lbl_qrm_percentage, objects.sld_qrm);
}

static bool send_effect_checked(lv_obj_t *checkbox)
{
    return checkbox != NULL &&
           lv_obj_has_state(checkbox, LV_STATE_CHECKED);
}

static void set_send_effect_checked(lv_obj_t *checkbox, bool checked)
{
    if (checkbox == NULL) {
        return;
    }
    if (checked) {
        lv_obj_add_state(checkbox, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(checkbox, LV_STATE_CHECKED);
    }
}

static void send_practice_publish_qsb_state(bool force)
{
    if (s_qsb_ui_initializing || objects.cbx_qsb == NULL ||
        objects.sld_qsb == NULL) {
        return;
    }

    bool enabled = send_effect_checked(objects.cbx_qsb) &&
                   !s_send_effects_muted;
    int32_t intensity = lv_slider_get_value(objects.sld_qsb);
    if (intensity < 0) {
        intensity = 0;
    } else if (intensity > 100) {
        intensity = 100;
    }

    uint32_t now = lv_tick_get();
    if (!force && s_qsb_last_publish_valid &&
        lv_tick_elaps(s_qsb_last_publish_tick) < 40U) {
        return;
    }
    if (!force && s_qsb_last_publish_valid &&
        enabled == s_qsb_last_published_enabled &&
        intensity == s_qsb_last_published_intensity) {
        return;
    }

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SEND_QSB_UPDATE,
        .data.send_qsb = {
            .enabled = enabled,
            .intensity = (uint8_t)intensity,
        },
    };
    invoke_action(&action);

    s_qsb_last_publish_valid = true;
    s_qsb_last_published_enabled = enabled;
    s_qsb_last_published_intensity = (int8_t)intensity;
    s_qsb_last_publish_tick = now;
}

static void send_practice_qsb_checkbox_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        if (s_send_effects_muted) {
            s_mute_restore_qsb = send_effect_checked(objects.cbx_qsb);
        }
        send_practice_publish_qsb_state(false);
    }
}

static void send_practice_qsb_slider_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    set_percentage_label(objects.lbl_qsb_percentage, objects.sld_qsb);
    if (code == LV_EVENT_VALUE_CHANGED) {
        send_practice_publish_qsb_state(false);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        send_practice_publish_qsb_state(true);
    }
}

static void send_practice_publish_qrn_state(bool force)
{
    if (s_qrn_ui_initializing || objects.cbx_qrn == NULL ||
        objects.sld_qrn == NULL) {
        return;
    }

    bool enabled = send_effect_checked(objects.cbx_qrn) &&
                   !s_send_effects_muted;
    int32_t intensity = lv_slider_get_value(objects.sld_qrn);
    if (intensity < 0) {
        intensity = 0;
    } else if (intensity > 100) {
        intensity = 100;
    }

    uint32_t now = lv_tick_get();
    if (!force && s_qrn_last_publish_valid &&
        lv_tick_elaps(s_qrn_last_publish_tick) < 40U) {
        return;
    }
    if (!force && s_qrn_last_publish_valid &&
        enabled == s_qrn_last_published_enabled &&
        intensity == s_qrn_last_published_intensity) {
        return;
    }

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SEND_QRN_UPDATE,
        .data.send_qrn = {
            .enabled = enabled,
            .intensity = (uint8_t)intensity,
        },
    };
    invoke_action(&action);

    s_qrn_last_publish_valid = true;
    s_qrn_last_published_enabled = enabled;
    s_qrn_last_published_intensity = (int8_t)intensity;
    s_qrn_last_publish_tick = now;
}

static void send_practice_qrn_checkbox_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        if (s_send_effects_muted) {
            s_mute_restore_qrn = send_effect_checked(objects.cbx_qrn);
        }
        send_practice_publish_qrn_state(false);
    }
}

static void send_practice_qrn_slider_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    set_percentage_label(objects.lbl_qrn_percentage, objects.sld_qrn);
    if (code == LV_EVENT_VALUE_CHANGED) {
        /* Bound queue traffic to 25 live updates per second. */
        send_practice_publish_qrn_state(false);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        /* Always deliver the final position even inside the throttle window. */
        send_practice_publish_qrn_state(true);
    }
}

static void send_practice_publish_qrm_state(bool force)
{
    if (s_qrm_ui_initializing || objects.cbx_qrm == NULL ||
        objects.sld_qrm == NULL) {
        return;
    }

    bool enabled = send_effect_checked(objects.cbx_qrm) &&
                   !s_send_effects_muted;
    int32_t intensity = lv_slider_get_value(objects.sld_qrm);
    if (intensity < 0) {
        intensity = 0;
    } else if (intensity > 100) {
        intensity = 100;
    }

    uint32_t now = lv_tick_get();
    if (!force && s_qrm_last_publish_valid &&
        lv_tick_elaps(s_qrm_last_publish_tick) < 40U) {
        return;
    }
    if (!force && s_qrm_last_publish_valid &&
        enabled == s_qrm_last_published_enabled &&
        intensity == s_qrm_last_published_intensity) {
        return;
    }

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SEND_QRM_UPDATE,
        .data.send_qrm = {
            .enabled = enabled,
            .intensity = (uint8_t)intensity,
        },
    };
    invoke_action(&action);

    s_qrm_last_publish_valid = true;
    s_qrm_last_published_enabled = enabled;
    s_qrm_last_published_intensity = (int8_t)intensity;
    s_qrm_last_publish_tick = now;
}

static void send_practice_qrm_checkbox_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        if (s_send_effects_muted) {
            s_mute_restore_qrm = send_effect_checked(objects.cbx_qrm);
        }
        send_practice_publish_qrm_state(false);
    }
}

static void send_practice_qrm_slider_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    set_percentage_label(objects.lbl_qrm_percentage, objects.sld_qrm);
    if (code == LV_EVENT_VALUE_CHANGED) {
        send_practice_publish_qrm_state(false);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        send_practice_publish_qrm_state(true);
    }
}

static void send_practice_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    toggle_speed_popup(
        objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed,
        objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls);
}

static void send_practice_speed_up_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_UP);
    }
}

static void send_practice_speed_down_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_DOWN);
    }
}

static void game_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        if (s_game_is_koch) {
            s_game_is_koch = false;
            open_koch_setup();
        } else if (s_last_send_game_mode == UI_SEND_GAME_COPY_CALL) {
            open_copy_call_setup();
        } else {
            prepare_send_submenu();
            app_load_screen(SCREEN_ID_SCR_MENU_SUB);
        }
    }
}

static void game_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    toggle_speed_popup(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed,
                       objects.wgt_title_bar_game__wgt_speed_control_titlebar__pnl_speed_controls);
}

static void game_speed_up_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_UP);
    }
}

static void game_speed_down_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_DOWN);
    }
}

static void fist_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        stop_active_exercise();
        prepare_send_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void fist_character_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        bool hidden = lv_obj_has_flag(objects.pnl_keyboard, LV_OBJ_FLAG_HIDDEN);
        set_hidden(objects.pnl_keyboard, !hidden);
    }
}

static void fist_repeat_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_FIST_CHECK_PLAY_TARGET);
    }
}

static void fist_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        toggle_speed_popup(
            objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed,
            objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__pnl_speed_controls);
    }
}

static void fist_speed_up_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_UP);
    }
}

static void fist_speed_down_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SEND_SPEED_DOWN);
    }
}

static void fist_key_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    char target = (char)(uintptr_t)lv_event_get_user_data(event);
    s_fist_target = target;
    set_fist_keyboard_selection(target);
    set_hidden(objects.pnl_keyboard, true);
    if (objects.lbl_sent_letter != NULL) {
        char text[2] = {target, '\0'};
        lv_label_set_text(objects.lbl_sent_letter, text);
    }
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_FIST_CHECK_SET_TARGET,
        .data = {
            .fist_check_target = target,
        },
    };
    invoke_action(&action);
}

static void fist_repeat_received_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED &&
        !lv_obj_has_state(objects.btn_repeat_receive, LV_STATE_DISABLED)) {
        invoke_simple_action(UI_APP_ACTION_FIST_CHECK_PLAY_RECEIVED);
    }
}

static void fist_keyer_settings_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    stop_active_exercise();
    s_settings_return_to_fist_check = true;
    open_settings_screen(UI_SETTINGS_SCREEN_KEYER);
}

static void receive_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    toggle_speed_popup(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed,
                       objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls);
}

static void tts_test_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    toggle_speed_popup(
        objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed,
        objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__pnl_speed_controls);
}

static void receive_speed_up_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_RECEIVE_SPEED_UP);
    }
}

static void receive_speed_down_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_RECEIVE_SPEED_DOWN);
    }
}

static void send_practice_mute_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED ||
        objects.btn_mute == NULL) {
        return;
    }

    bool muted = lv_obj_has_state(objects.btn_mute, LV_STATE_CHECKED);
    if (muted == s_send_effects_muted) {
        return;
    }

    if (muted) {
        s_mute_restore_qsb = send_effect_checked(objects.cbx_qsb);
        s_mute_restore_qrn = send_effect_checked(objects.cbx_qrn);
        s_mute_restore_qrm = send_effect_checked(objects.cbx_qrm);
        s_send_effects_muted = true;

        s_qsb_ui_initializing = true;
        s_qrn_ui_initializing = true;
        s_qrm_ui_initializing = true;
        set_send_effect_checked(objects.cbx_qsb, false);
        set_send_effect_checked(objects.cbx_qrn, false);
        set_send_effect_checked(objects.cbx_qrm, false);
        s_qsb_ui_initializing = false;
        s_qrn_ui_initializing = false;
        s_qrm_ui_initializing = false;
    } else {
        s_send_effects_muted = false;

        s_qsb_ui_initializing = true;
        s_qrn_ui_initializing = true;
        s_qrm_ui_initializing = true;
        set_send_effect_checked(objects.cbx_qsb, s_mute_restore_qsb);
        set_send_effect_checked(objects.cbx_qrn, s_mute_restore_qrn);
        set_send_effect_checked(objects.cbx_qrm, s_mute_restore_qrm);
        s_qsb_ui_initializing = false;
        s_qrn_ui_initializing = false;
        s_qrm_ui_initializing = false;
    }

    send_practice_publish_qsb_state(true);
    send_practice_publish_qrn_state(true);
    send_practice_publish_qrm_state(true);
}

static void receive_book_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        toggle_speed_popup(
            objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed,
            objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__pnl_speed_controls);
    }
}

static void append_receive_text(const char *text)
{
    if (text == NULL || text[0] == '\0') {
        return;
    }

    receive_append_paged_text(text);
}

static bool ensure_send_practice_text_buffer(void)
{
    if (s_send_practice_text != NULL && s_send_practice_display_text != NULL) {
        return true;
    }

    s_send_practice_text =
        (char *)heap_caps_calloc(1U, SEND_PRACTICE_TEXT_LIMIT + 1U,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_send_practice_text == NULL) {
        ESP_LOGE(TAG, "No PSRAM for Send Practice text buffer (%u bytes)",
                 (unsigned)(SEND_PRACTICE_TEXT_LIMIT + 1U));
        return false;
    }

    s_send_practice_display_text =
        (char *)heap_caps_calloc(1U, SEND_PRACTICE_TEXT_LIMIT + 1U,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_send_practice_display_text == NULL) {
        ESP_LOGE(TAG, "No PSRAM for Send Practice display buffer (%u bytes)",
                 (unsigned)(SEND_PRACTICE_TEXT_LIMIT + 1U));
        heap_caps_free(s_send_practice_text);
        s_send_practice_text = NULL;
        return false;
    }

    return true;
}

static void clear_send_practice_text(void)
{
    if (ensure_send_practice_text_buffer()) {
        s_send_practice_text[0] = '\0';
    }
    s_send_practice_text_len = 0;

    if (objects.txt_send_practice != NULL) {
        prosign_textarea_set_text(objects.txt_send_practice, "",
                                  s_send_practice_display_text,
                                  SEND_PRACTICE_TEXT_LIMIT + 1U);
    }
}

static size_t send_practice_trim_start(size_t overflow)
{
    if (s_send_practice_text == NULL) {
        return 0;
    }

    if (overflow >= s_send_practice_text_len) {
        return s_send_practice_text_len;
    }

    size_t trim = overflow;
    bool inside_recolor = false;
    for (size_t i = 0; i < trim && i < s_send_practice_text_len; i++) {
        if (s_send_practice_text[i] == '#') {
            inside_recolor = !inside_recolor;
        }
    }

    if (inside_recolor) {
        while (trim < s_send_practice_text_len &&
               s_send_practice_text[trim] != '#') {
            trim++;
        }
        if (trim < s_send_practice_text_len) {
            trim++;
        }
    }

    return trim;
}

static bool send_practice_text_contains_prosign(const char *text)
{
    if (text == NULL) {
        return false;
    }

    for (size_t index = 0; text[index] != '\0'; index++) {
        if (text[index] == '<' && prosign_token_length(&text[index], NULL)) {
            return true;
        }
    }
    return false;
}

static void append_send_text(const char *text)
{
    if (objects.txt_send_practice == NULL || text == NULL || text[0] == '\0') {
        return;
    }
    if (!ensure_send_practice_text_buffer()) {
        return;
    }

    size_t text_len = strlen(text);
    if (text_len == 0U) {
        return;
    }

    if (text_len > SEND_PRACTICE_TEXT_LIMIT) {
        text += text_len - SEND_PRACTICE_TEXT_LIMIT;
        text_len = SEND_PRACTICE_TEXT_LIMIT;
    }

    bool trimmed = false;
    if (s_send_practice_text_len + text_len > SEND_PRACTICE_TEXT_LIMIT) {
        size_t overflow =
            s_send_practice_text_len + text_len - SEND_PRACTICE_TEXT_LIMIT;
        size_t trim = send_practice_trim_start(overflow);
        if (trim >= s_send_practice_text_len) {
            s_send_practice_text[0] = '\0';
            s_send_practice_text_len = 0;
        } else {
            memmove(s_send_practice_text,
                    &s_send_practice_text[trim],
                    s_send_practice_text_len - trim + 1U);
            s_send_practice_text_len -= trim;
        }
        trimmed = true;
    }

    memcpy(&s_send_practice_text[s_send_practice_text_len], text, text_len);
    s_send_practice_text_len += text_len;
    s_send_practice_text[s_send_practice_text_len] = '\0';

    // The cursor may have been pinned in a manually reviewed page. New Morse
    // input ends that peek and returns the viewport to the live input tail.
    lv_textarea_set_cursor_pos(objects.txt_send_practice,
                               LV_TEXTAREA_CURSOR_LAST);

    // A history trim changes every displayed character index, and an overline
    // prosign needs a new range in the label's custom draw context. Rebuild in
    // those uncommon cases. Ordinary keyed characters do not affect existing
    // ranges, so append them directly instead of making LVGL lay out the whole
    // Practice history for every character.
    bool rebuild_display = trimmed ||
        (s_prosign_display_mode == 1U &&
         send_practice_text_contains_prosign(text));
    if (rebuild_display) {
        prosign_textarea_set_text(objects.txt_send_practice,
                                  s_send_practice_text,
                                  s_send_practice_display_text,
                                  SEND_PRACTICE_TEXT_LIMIT + 1U);
    } else {
        size_t display_len = strlen(s_send_practice_display_text);
        if (display_len + text_len <= SEND_PRACTICE_TEXT_LIMIT) {
            memcpy(&s_send_practice_display_text[display_len], text,
                   text_len + 1U);
            lv_textarea_add_text(objects.txt_send_practice, text);
        } else {
            // Defensive fallback: the displayed form is never longer than the
            // raw history today, but keep both representations synchronized if
            // a future formatter changes that invariant.
            prosign_textarea_set_text(objects.txt_send_practice,
                                      s_send_practice_text,
                                      s_send_practice_display_text,
                                      SEND_PRACTICE_TEXT_LIMIT + 1U);
        }
    }
    lv_textarea_set_cursor_pos(objects.txt_send_practice, LV_TEXTAREA_CURSOR_LAST);
    update_scrollbar(&s_scroll_send_practice);
}

static void clear_settings_rows(void)
{
    s_encoder_focus_obj = NULL;

    if (s_setting_rows_runtime_created) {
        for (uint8_t i = 0; i < s_setting_row_count; i++) {
            if (s_setting_rows[i].row != NULL) {
                lv_obj_delete(s_setting_rows[i].row);
            }
        }
    }

    memset(s_setting_rows, 0, sizeof(s_setting_rows));
    s_setting_row_count = 0;
    s_setting_rows_runtime_created = false;
    update_scrollbar(&s_scroll_settings);
}

static void hide_settings_templates(void)
{
    set_hidden(objects.wgt_template_drop_down, true);
    set_hidden(objects.wgt_template_numeric_controls, true);
    set_hidden(objects.wgt_template_checkbox, true);
    set_hidden(objects.wgt_template_switch, true);
    set_hidden(objects.wgt_template_switch_1, true);
    set_hidden(objects.wgt_template_time, true);
}

#define OBJECT_SLOT(member) ((int)(offsetof(objects_t, member) / sizeof(lv_obj_t *)))

// Runtime EEZ factories write their child pointers into the generated object table.
// Point them at hidden template child slots, deriving the indices so EEZ regeneration
// cannot shift the writes, and undo the writes with create_runtime_user_widget().
enum {
    SETTINGS_FULL_ROW_WIDTH = 944,
    SETTINGS_HALF_ROW_WIDTH = 468,
    SCRATCH_NUMERIC =
        OBJECT_SLOT(wgt_template_numeric_controls__pnl_numeric_controls),
    SCRATCH_DROPDOWN =
        OBJECT_SLOT(wgt_template_drop_down__pnl_dropdown),
    SCRATCH_CHECKBOX =
        OBJECT_SLOT(wgt_template_checkbox__pnl_checkbox),
    SCRATCH_SWITCH =
        OBJECT_SLOT(wgt_template_switch),
    SCRATCH_SLIDER =
        OBJECT_SLOT(wgt_template_switch),
    SCRATCH_TIME =
        OBJECT_SLOT(wgt_template_time__pnl_time),
    // Slots a factory may write from its start index; the largest generated
    // user widget used at runtime (wgt_time) writes 11. tests/
    // test_generated_object_table.py fails when a factory outgrows it.
    RUNTIME_WIDGET_SLOT_WINDOW = 16,
    OBJECT_SLOT_COUNT = (int)(sizeof(objects_t) / sizeof(lv_obj_t *)),
};

_Static_assert(SCRATCH_NUMERIC + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT &&
               SCRATCH_DROPDOWN + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT &&
               SCRATCH_CHECKBOX + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT &&
               SCRATCH_SWITCH + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT &&
               SCRATCH_SLIDER + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT &&
               SCRATCH_TIME + RUNTIME_WIDGET_SLOT_WINDOW <= OBJECT_SLOT_COUNT,
               "runtime user-widget slot window must stay inside objects_t");

typedef void (*user_widget_factory_t)(lv_obj_t *parent_obj, int startWidgetIndex);

// Creates a runtime instance of an EEZ user widget and returns its root
// (UI-FR-129). The generated factory stores the instance's pointers in
// objects.* from `slot` on; restoring those slots keeps runtime rows out of
// the generated table, so deleting a row cannot leave a dangling slot for
// change_color_theme() to write through, and the templates keep their own
// pointers. Callers reach the row's children with lv_obj_get_child().
static lv_obj_t *create_runtime_user_widget(user_widget_factory_t factory,
                                            lv_obj_t *parent, int slot)
{
    lv_obj_t **slots = (lv_obj_t **)&objects;
    lv_obj_t *saved[RUNTIME_WIDGET_SLOT_WINDOW];

    memcpy(saved, &slots[slot], sizeof(saved));
    factory(parent, slot);
    memcpy(&slots[slot], saved, sizeof(saved));
    return lv_obj_get_child(parent, -1);
}

static void post_setting_row_action(ui_app_action_t action, uint8_t row_id, int32_t value, bool checked)
{
    ui_app_action_event_t event = {
        .action = action,
        .data = {
            .setting = {
                .row_id = row_id,
                .value = value,
                .checked = checked,
            },
        },
    };
    invoke_action(&event);
}

static void setting_numeric_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    uintptr_t encoded = (uintptr_t)lv_event_get_user_data(event);
    uint8_t row_id = (uint8_t)(encoded >> 8U);
    bool increase = (encoded & 0xffU) != 0U;
    post_setting_row_action(increase ? UI_APP_ACTION_SETTINGS_NUMERIC_UP :
                                     UI_APP_ACTION_SETTINGS_NUMERIC_DOWN,
                            row_id, 0, false);
}

static void setting_dropdown_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    lv_obj_t *dropdown = lv_event_get_target_obj(event);
    uint8_t row_id = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    post_setting_row_action(UI_APP_ACTION_SETTINGS_VALUE_CHANGED,
                            row_id,
                            (int32_t)lv_dropdown_get_selected(dropdown),
                            false);
}

static void setting_checked_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    lv_obj_t *target = lv_event_get_target_obj(event);
    uint8_t row_id = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    bool checked = lv_obj_has_state(target, LV_STATE_CHECKED);

    post_setting_row_action(UI_APP_ACTION_SETTINGS_VALUE_CHANGED,
                            row_id, checked ? 1 : 0, checked);
}

static void create_numeric_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_numeric_controls, objects.ctn_settings, SCRATCH_NUMERIC);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, SETTINGS_FULL_ROW_WIDTH);

    lv_obj_t *description_panel = lv_obj_get_child(panel, 0);
    lv_obj_t *label = lv_obj_get_child(description_panel, 0);
    lv_label_set_text(label, row->label);

    lv_obj_t *btn_down = lv_obj_get_child(panel, 1);
    lv_obj_t *value_panel = lv_obj_get_child(panel, 2);
    lv_obj_t *value_label = lv_obj_get_child(value_panel, 0);
    char value_text[24];
    if (row->value.numeric.unit[0] != '\0') {
        snprintf(value_text, sizeof(value_text), "%ld %s",
                 (long)row->value.numeric.value, row->value.numeric.unit);
    } else {
        snprintf(value_text, sizeof(value_text), "%ld", (long)row->value.numeric.value);
    }
    lv_label_set_text(value_label, value_text);

    lv_obj_t *btn_up   = lv_obj_get_child(panel, 3);
    lv_obj_add_event_cb(btn_down, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)((row->id << 8U) | 0U));
    lv_obj_add_event_cb(btn_up, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)((row->id << 8U) | 1U));

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = value_label,
        .type = UI_SETTING_ROW_NUMERIC,
        .row_id = row->id,
    };
}

static void create_dropdown_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_drop_down, objects.ctn_settings, SCRATCH_DROPDOWN);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, SETTINGS_FULL_ROW_WIDTH);

    lv_obj_t *label = lv_obj_get_child(panel, 0);
    lv_label_set_text(label, row->label);

    lv_obj_t *dropdown = lv_obj_get_child(panel, 1);
    lv_dropdown_set_options(dropdown, row->value.dropdown.options);
    lv_dropdown_set_selected(dropdown, row->value.dropdown.selected);
    lv_obj_add_event_cb(dropdown, setting_dropdown_event_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)row->id);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = dropdown,
        .type = UI_SETTING_ROW_DROPDOWN,
        .row_id = row->id,
    };
}

static void clear_game_setup_rows(void)
{
    s_encoder_focus_obj = NULL;

    if (!s_game_setup_rows_are_static) {
        for (uint8_t i = 0; i < s_game_setup_row_count; i++) {
            if (s_game_setup_rows[i] != NULL) {
                lv_obj_delete(s_game_setup_rows[i]);
            }
        }
    }

    memset(s_game_setup_rows, 0, sizeof(s_game_setup_rows));
    memset(s_game_setup_controls, 0, sizeof(s_game_setup_controls));
    memset(s_game_setup_row_types, 0, sizeof(s_game_setup_row_types));
    s_game_setup_row_count = 0;
    s_game_setup_rows_are_static = false;
    s_receive_words_list_dropdown = NULL;
    s_receive_words_key_dropdown = NULL;
    s_receive_words_skill_dropdown = NULL;
    s_receive_words_duration_label = NULL;
    s_receive_words_recognition_label = NULL;
    s_receive_words_explain_abbreviations_switch = NULL;
    s_copy_call_us_checkbox = NULL;
    s_copy_call_canada_checkbox = NULL;
    s_copy_call_international_checkbox = NULL;
    s_copy_call_show_info_checkbox = NULL;
    update_scrollbar(&s_scroll_game_setup);
    update_scrollbar(&s_scroll_words_game_setup);
}

static void receive_words_recognition_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    intptr_t delta = (intptr_t)lv_event_get_user_data(event);
    int value = (int)s_receive_words_recognition_s + (int)delta;
    if (value < 0) value = 0;
    if (value > 10) value = 10;
    s_receive_words_recognition_s = (uint8_t)value;
    if (s_receive_words_recognition_label != NULL) {
        lv_label_set_text_fmt(s_receive_words_recognition_label, "%u",
                              (unsigned)s_receive_words_recognition_s);
    }
}

static void receive_words_duration_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    intptr_t delta = (intptr_t)lv_event_get_user_data(event);
    int value = (int)s_receive_words_duration_min + (int)delta;
    if (value < 1) value = 1;
    if (value > 60) value = 60;
    s_receive_words_duration_min = (uint8_t)value;
    if (s_receive_words_duration_label != NULL) {
        lv_label_set_text_fmt(s_receive_words_duration_label, "%u",
                              (unsigned)s_receive_words_duration_min);
    }
}

static void load_receive_words_setup_state(void)
{
    if (s_receive_words_setup_loaded) return;
    s_receive_words_setup_loaded = true;

    nvs_handle_t handle;
    esp_err_t ret = nvs_open("recv_words", NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) return;
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot load Words setup settings (%s)",
                 esp_err_to_name(ret));
        return;
    }

    uint8_t value;
    if (nvs_get_u8(handle, "list", &value) == ESP_OK)
        s_receive_words_list_index = value;
    size_t filename_size = sizeof(s_receive_words_list_filename);
    if (nvs_get_str(handle, "list_file", s_receive_words_list_filename,
                    &filename_size) != ESP_OK) {
        s_receive_words_list_filename[0] = '\0';
    }
    if (nvs_get_u8(handle, "key", &value) == ESP_OK && value < 3U)
        s_receive_words_key_index = value;
    if (nvs_get_u8(handle, "skill", &value) == ESP_OK && value < 4U)
        s_receive_words_skill_index = value;
    if (nvs_get_u8(handle, "duration", &value) == ESP_OK &&
        value >= 1U && value <= 60U)
        s_receive_words_duration_min = value;
    if (nvs_get_u8(handle, "recognition", &value) == ESP_OK && value <= 10U)
        s_receive_words_recognition_s = value;
    if (nvs_get_u8(handle, "explain", &value) == ESP_OK)
        s_receive_words_explain_abbreviations = value != 0U;
    nvs_close(handle);
}

static void persist_receive_words_setup_state(void)
{
    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open("recv_words", NVS_READWRITE, &handle);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "list", (uint8_t)s_receive_words_list_index);
    if (ret == ESP_OK)
        ret = nvs_set_str(handle, "list_file", s_receive_words_list_filename);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "key", (uint8_t)s_receive_words_key_index);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "skill", (uint8_t)s_receive_words_skill_index);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "duration", s_receive_words_duration_min);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "recognition", s_receive_words_recognition_s);
    if (ret == ESP_OK)
        ret = nvs_set_u8(handle, "explain",
                         s_receive_words_explain_abbreviations ? 1U : 0U);
    if (ret == ESP_OK) ret = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot save Words setup settings (%s)",
                 esp_err_to_name(ret));
    }
}

static void save_receive_words_setup_state(void)
{
    if (s_receive_words_list_dropdown != NULL) {
        s_receive_words_list_index =
            lv_dropdown_get_selected(s_receive_words_list_dropdown);
        const char *filename =
            receive_words_lists_filename(s_receive_words_list_index);
        strlcpy(s_receive_words_list_filename,
                filename != NULL ? filename : "",
                sizeof(s_receive_words_list_filename));
    }
    if (s_receive_words_key_dropdown != NULL) {
        s_receive_words_key_index =
            lv_dropdown_get_selected(s_receive_words_key_dropdown);
    }
    if (s_receive_words_skill_dropdown != NULL) {
        s_receive_words_skill_index =
            lv_dropdown_get_selected(s_receive_words_skill_dropdown);
    }
    if (s_receive_words_explain_abbreviations_switch != NULL) {
        s_receive_words_explain_abbreviations = lv_obj_has_state(
            s_receive_words_explain_abbreviations_switch, LV_STATE_CHECKED);
    }
    persist_receive_words_setup_state();
}

static void refresh_receive_words_list_options(void)
{
    esp_err_t ret = receive_words_lists_refresh();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot refresh Words source lists (%s)",
                 esp_err_to_name(ret));
    }

    size_t list_count = receive_words_lists_count();
    if (s_receive_words_list_filename[0] != '\0') {
        bool saved_list_found = false;
        for (size_t i = 0; i < list_count; i++) {
            const char *filename = receive_words_lists_filename(i);
            if (filename != NULL &&
                strcasecmp(filename, s_receive_words_list_filename) == 0) {
                s_receive_words_list_index = (uint16_t)i;
                saved_list_found = true;
                break;
            }
        }
        if (!saved_list_found) s_receive_words_list_index = 0;
    }
    if (s_receive_words_list_index >= list_count) {
        s_receive_words_list_index = 0;
    }

    size_t used = 0U;
    s_receive_words_list_options[0] = '\0';
    for (size_t i = 0; i < list_count; i++) {
        const char *name = receive_words_lists_name(i);
        int written = snprintf(s_receive_words_list_options + used,
                               sizeof(s_receive_words_list_options) - used,
                               "%s%s", i > 0U ? "\n" : "",
                               name != NULL ? name : "Unnamed List");
        if (written < 0 || (size_t)written >=
                           sizeof(s_receive_words_list_options) - used) {
            ESP_LOGW(TAG, "Words source-list dropdown options were truncated");
            break;
        }
        used += (size_t)written;
    }
}

static void open_receive_words_setup(void)
{
    stop_active_exercise();
    load_receive_words_setup_state();
    refresh_receive_words_list_options();
    app_ensure_screen(SCREEN_ID_SCR_WORDS_GAME_SETUP);
    if (!isScreenCreated(SCREEN_ID_SCR_WORDS_GAME_SETUP)) {
        ESP_LOGE(TAG, "Cannot open Receive Words setup: screen creation failed");
        return;
    }
    s_game_setup_kind = GAME_SETUP_RECEIVE_WORDS;
    s_game_setup_encoder_index = 0;
    clear_game_setup_rows();

    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_words_game_setup),
                            SCREEN_FAMILY_RECEIVE, "WORDS SETUP");
    set_hidden(objects.wgt_title_bar_words_game_setup__wgt_speed_control_titlebar,
               true);

    s_receive_words_list_dropdown = objects.ddn_words_source_list;
    s_receive_words_key_dropdown = objects.ddn_sender_key_words_game;
    s_receive_words_skill_dropdown = objects.ddn_sender_skill_words_game;
    s_receive_words_duration_label = objects.lbl_value_words_game_duration;
    s_receive_words_recognition_label = objects.lbl_value_words_game_recognition_time;
    s_receive_words_explain_abbreviations_switch =
        objects.swt_explain_abbreviations_words_game;

    lv_dropdown_set_options(s_receive_words_list_dropdown,
                            s_receive_words_list_options);
    lv_dropdown_set_selected(s_receive_words_list_dropdown,
                             s_receive_words_list_index);
    lv_dropdown_set_selected(s_receive_words_key_dropdown,
                             s_receive_words_key_index);
    lv_dropdown_set_selected(s_receive_words_skill_dropdown,
                             s_receive_words_skill_index);
    lv_label_set_text_fmt(s_receive_words_duration_label, "%u",
                          (unsigned)s_receive_words_duration_min);
    lv_label_set_text_fmt(s_receive_words_recognition_label, "%u",
                          (unsigned)s_receive_words_recognition_s);
    if (s_receive_words_explain_abbreviations) {
        lv_obj_add_state(s_receive_words_explain_abbreviations_switch,
                         LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(s_receive_words_explain_abbreviations_switch,
                            LV_STATE_CHECKED);
    }

    s_game_setup_rows[0] = objects.pnl_dropdown_words_source_list;
    s_game_setup_controls[0] = s_receive_words_list_dropdown;
    s_game_setup_row_types[0] = GAME_SETUP_ROW_DROPDOWN;
    s_game_setup_rows[1] = objects.pnl_numeric_control_words_game_duration;
    s_game_setup_controls[1] = s_receive_words_duration_label;
    s_game_setup_row_types[1] = GAME_SETUP_ROW_NUMERIC;
    s_game_setup_rows[2] = objects.pnl_numeric_control_words_game_recognition_time;
    s_game_setup_controls[2] = s_receive_words_recognition_label;
    s_game_setup_row_types[2] = GAME_SETUP_ROW_NUMERIC;
    s_game_setup_rows[3] = objects.pnl_dropdown_sender_key_words_game;
    s_game_setup_controls[3] = s_receive_words_key_dropdown;
    s_game_setup_row_types[3] = GAME_SETUP_ROW_DROPDOWN;
    s_game_setup_rows[4] = objects.pnl_dropdown_sender_skill_words_game;
    s_game_setup_controls[4] = s_receive_words_skill_dropdown;
    s_game_setup_row_types[4] = GAME_SETUP_ROW_DROPDOWN;
    s_game_setup_rows[5] = objects.pnl_switch_explain_abbreviations_words_game;
    s_game_setup_controls[5] = s_receive_words_explain_abbreviations_switch;
    s_game_setup_row_types[5] = GAME_SETUP_ROW_SWITCH;
    s_game_setup_row_count = 6U;
    s_game_setup_rows_are_static = true;

    lv_obj_scroll_to_y(objects.ctn_widgets_list_settings_words_game_setup,
                       0, LV_ANIM_OFF);
    update_scrollbar(&s_scroll_words_game_setup);
    app_load_screen(SCREEN_ID_SCR_WORDS_GAME_SETUP);
    encoder_set_focus(s_game_setup_rows[0]);
}

static void create_checkbox_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_checkbox, objects.ctn_settings, SCRATCH_CHECKBOX);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, SETTINGS_HALF_ROW_WIDTH);

    lv_obj_t *checkbox = lv_obj_get_child(panel, 0);
    lv_checkbox_set_text(checkbox, row->label);
    if (row->value.checked) {
        lv_obj_add_state(checkbox, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(checkbox, setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)row->id);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = checkbox,
        .type = UI_SETTING_ROW_CHECKBOX,
        .row_id = row->id,
    };
}

static void create_switch_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_switch, objects.ctn_settings, SCRATCH_SWITCH);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, row->full_width ? SETTINGS_FULL_ROW_WIDTH :
                                                SETTINGS_HALF_ROW_WIDTH);

    lv_obj_t *label = lv_obj_get_child(panel, 0);
    lv_label_set_text(label, row->label);

    lv_obj_t *sw = lv_obj_get_child(panel, 1);
    if (row->value.checked) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)row->id);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = sw,
        .type = UI_SETTING_ROW_SWITCH,
        .row_id = row->id,
    };
}

// Brightness above this percentage shortens battery runtime (UI-FR-099G).
#define BRIGHTNESS_WARNING_PERCENT 75

// Show the warning label while the brightness is above the threshold, on
// battery or external power alike.
static void brightness_warning_update(int32_t value)
{
    set_hidden(objects.lbl_brightness_battery_warning,
               value <= BRIGHTNESS_WARNING_PERCENT);
}

// Colour the part of the brightness slider above the threshold red: the
// track in the soft red, the filled indicator in red. The indicator's
// horizontal gradient spans the whole track (LVGL masks it to the value), so
// its stop is a fixed fraction of the track; the track's own background spans
// the slider including its side padding, so that stop is computed.
static void brightness_slider_style_warning_zone(void)
{
    lv_obj_t *slider = objects.sld_brightness;
    if (slider == NULL) {
        return;
    }
    lv_obj_update_layout(slider);
    int32_t width = lv_obj_get_width(slider);
    int32_t pad_left = lv_obj_get_style_pad_left(slider, LV_PART_MAIN);
    int32_t pad_right = lv_obj_get_style_pad_right(slider, LV_PART_MAIN);
    int32_t track = width - pad_left - pad_right;
    if (width <= 0 || track <= 0) {
        return;
    }
    int32_t zone_x = pad_left + track * BRIGHTNESS_WARNING_PERCENT / 100;
    uint8_t track_stop = (uint8_t)(zone_x * 255 / width);
    uint8_t indicator_stop = (uint8_t)(255 * BRIGHTNESS_WARNING_PERCENT / 100);

    lv_obj_set_style_bg_grad_dir(slider, LV_GRAD_DIR_HOR, LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(slider, ui_palette_color(COLOR_ID_RED_BORDER_SUNKEN),
                                   LV_PART_MAIN);
    lv_obj_set_style_bg_main_stop(slider, track_stop, LV_PART_MAIN);
    lv_obj_set_style_bg_grad_stop(slider, track_stop, LV_PART_MAIN);

    lv_obj_set_style_bg_grad_dir(slider, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(slider, ui_palette_color(COLOR_ID_RED),
                                   LV_PART_INDICATOR);
    lv_obj_set_style_bg_main_stop(slider, indicator_stop, LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_stop(slider, indicator_stop, LV_PART_INDICATOR);
}

static void setting_slider_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    lv_obj_t *slider = lv_event_get_target_obj(event);
    uint8_t row_id = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    if (row_id == UI_SETTINGS_ROW_DEVICE_VOLUME &&
        board_volume_pot_is_present()) {
        return;
    }
    int32_t value = (int32_t)lv_slider_get_value(slider);
    lv_obj_t *value_label = NULL;
    switch (row_id) {
    case UI_SETTINGS_ROW_DEVICE_BRIGHTNESS:
        value_label = objects.lbl_brightness_value;
        brightness_warning_update(value);
        break;
    case UI_SETTINGS_ROW_DEVICE_VOLUME:
        value_label = objects.lbl_master_volume_value;
        break;
    case UI_SETTINGS_ROW_DEVICE_MORSE_VOLUME:
        value_label = objects.lbl_morse_volume_value;
        break;
    case UI_SETTINGS_ROW_DEVICE_SPEECH_VOLUME:
        value_label = objects.lbl_speech_volume_value;
        break;
    default:
        break;
    }
    if (value_label != NULL) {
        lv_label_set_text_fmt(value_label, "%ld%%", (long)value);
    }
    post_setting_row_action(UI_APP_ACTION_SETTINGS_SLIDER_CHANGED,
                            row_id,
                            value,
                            false);
}

static void create_time_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_time, objects.ctn_settings, SCRATCH_TIME);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, SETTINGS_FULL_ROW_WIDTH);

    lv_obj_t *btn_hours_up = lv_obj_get_child(panel, 1);
    lv_obj_t *hours_panel = lv_obj_get_child(panel, 2);
    lv_obj_t *btn_hours_down = lv_obj_get_child(panel, 3);
    lv_obj_t *btn_minutes_up = lv_obj_get_child(panel, 5);
    lv_obj_t *minutes_panel = lv_obj_get_child(panel, 6);
    lv_obj_t *btn_minutes_down = lv_obj_get_child(panel, 7);
    lv_obj_t *hours_label = lv_obj_get_child(hours_panel, 0);
    lv_obj_t *minutes_label = lv_obj_get_child(minutes_panel, 0);
    ui_color_theme_apply_time_arrows(btn_hours_up, btn_hours_down);
    ui_color_theme_apply_time_arrows(btn_minutes_up, btn_minutes_down);

    char text[4];
    snprintf(text, sizeof(text), "%02u", row->value.time.hour);
    lv_label_set_text(hours_label, text);
    snprintf(text, sizeof(text), "%02u", row->value.time.minute);
    lv_label_set_text(minutes_label, text);

    lv_obj_add_event_cb(btn_hours_up, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)((UI_SETTINGS_ROW_DEVICE_TIME_HOUR << 8U) | 1U));
    lv_obj_add_event_cb(btn_hours_down, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)(UI_SETTINGS_ROW_DEVICE_TIME_HOUR << 8U));
    lv_obj_add_event_cb(btn_minutes_up, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)((UI_SETTINGS_ROW_DEVICE_TIME_MINUTE << 8U) | 1U));
    lv_obj_add_event_cb(btn_minutes_down, setting_numeric_event_cb, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)(UI_SETTINGS_ROW_DEVICE_TIME_MINUTE << 8U));

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = hours_label,
        .secondary_value = minutes_label,
        .hour_parts = { hours_panel, btn_hours_up, btn_hours_down },
        .minute_parts = { minutes_panel, btn_minutes_up, btn_minutes_down },
        .type = UI_SETTING_ROW_TIME,
        .row_id = UI_SETTINGS_ROW_DEVICE_TIME_HOUR,
    };
}

static void create_slider_row(const ui_setting_row_t *row, uint8_t row_index)
{
    lv_obj_t *panel = create_runtime_user_widget(
        create_user_widget_wgt_slider, objects.ctn_settings, SCRATCH_SLIDER);
    lv_obj_set_pos(panel, 8, 16 + (int32_t)row_index * 96);
    lv_obj_set_width(panel, SETTINGS_FULL_ROW_WIDTH);

    lv_obj_t *label = lv_obj_get_child(panel, 0);
    lv_label_set_text(label, row->label);

    lv_obj_t *slider = lv_obj_get_child(panel, 1);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, row->value.numeric.value, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, setting_slider_event_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)row->id);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = slider,
        .type = UI_SETTING_ROW_SLIDER,
        .row_id = row->id,
    };
}

static void bind_static_speed_row(const ui_setting_row_t *row,
                                  lv_obj_t *panel,
                                  lv_obj_t *value_label)
{
    if (row == NULL || panel == NULL || value_label == NULL ||
        s_setting_row_count >= UI_SETTINGS_MAX_ROWS) {
        return;
    }

    if (row->value.numeric.unit[0] != '\0') {
        lv_label_set_text_fmt(value_label, "%ld %s",
                              (long)row->value.numeric.value,
                              row->value.numeric.unit);
    } else {
        lv_label_set_text_fmt(value_label, "%ld",
                              (long)row->value.numeric.value);
    }

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = value_label,
        .type = UI_SETTING_ROW_NUMERIC,
        .row_id = row->id,
    };
}

static void bind_static_dropdown_row(const ui_setting_row_t *row,
                                     lv_obj_t *panel,
                                     lv_obj_t *dropdown)
{
    if (row == NULL || panel == NULL || dropdown == NULL ||
        s_setting_row_count >= UI_SETTINGS_MAX_ROWS) {
        return;
    }

    lv_dropdown_set_options(dropdown, row->value.dropdown.options);
    lv_dropdown_set_selected(dropdown, row->value.dropdown.selected);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel,
        .value = dropdown,
        .type = UI_SETTING_ROW_DROPDOWN,
        .row_id = row->id,
    };
}

static void render_settings_speed_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 3U ||
        objects.ctn_widgets_list_settings_speed == NULL) {
        return;
    }

    clear_settings_rows();

    bind_static_speed_row(&model->rows[0],
                          objects.pnl_numeric_control_character_speed,
                          objects.lbl_value_character_speed);
    bind_static_speed_row(&model->rows[1],
                          objects.pnl_numeric_control_farnsworth_speed,
                          objects.lbl_value_farnsworth_speed);
    bind_static_speed_row(&model->rows[2],
                          objects.pnl_numeric_control_extra_word_space,
                          objects.lbl_value_extra_word_space);

    if (s_settings_encoder_index >= s_setting_row_count) {
        s_settings_encoder_index = 0;
    }
    if (s_setting_row_count > 0U) {
        encoder_set_focus(settings_focus_current());
    }
    update_scrollbar(&s_scroll_settings_speed);
}

static void render_settings_sidetone_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 2U ||
        objects.ctn_widgets_list_settings_sidetone == NULL) {
        return;
    }

    clear_settings_rows();

    bind_static_dropdown_row(&model->rows[0],
                             objects.pnl_dropdown_sidetone_preset,
                             objects.ddn_sidetone_preset);
    bind_static_speed_row(&model->rows[1],
                          objects.pnl_numeric_control_sidetone_frequency,
                          objects.lbl_value_sidetone_frequency);

    if (s_settings_encoder_index >= s_setting_row_count) {
        s_settings_encoder_index = 0;
    }
    if (s_setting_row_count > 0U) {
        encoder_set_focus(settings_focus_current());
    }
    update_scrollbar(&s_scroll_settings_sidetone);
}

static void bind_static_time_row(const ui_setting_row_t *row)
{
    if (row == NULL || objects.pnl_manual_time_sync == NULL ||
        objects.lbl_manual_time_sync_hours == NULL ||
        objects.lbl_manual_time_sync_minutes == NULL ||
        s_setting_row_count >= UI_SETTINGS_MAX_ROWS) {
        return;
    }

    lv_label_set_text_fmt(objects.lbl_manual_time_sync_hours, "%02u",
                          (unsigned)row->value.time.hour);
    lv_label_set_text_fmt(objects.lbl_manual_time_sync_minutes, "%02u",
                          (unsigned)row->value.time.minute);

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = objects.pnl_manual_time_sync,
        .value = objects.lbl_manual_time_sync_hours,
        .secondary_value = objects.lbl_manual_time_sync_minutes,
        .hour_parts = { objects.pnl_manual_time_sync_hours,
                        objects.btn_manual_time_sync_hours_up,
                        objects.btn_manual_time_sync_hours_down },
        .minute_parts = { objects.pnl_manual_time_sync_minutes,
                          objects.btn_manual_time_sync_minutes_up,
                          objects.btn_manual_time_sync_minutes_down },
        .type = UI_SETTING_ROW_TIME,
        .row_id = UI_SETTINGS_ROW_DEVICE_TIME_HOUR,
    };
}

static void render_settings_time_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 2U ||
        objects.ctn_widgets_list_settings_time == NULL) {
        return;
    }

    clear_settings_rows();

    bind_static_dropdown_row(&model->rows[0],
                             objects.pnl_dropdown_time_zone,
                             objects.ddn_time_zone);
    bind_static_dropdown_row(&model->rows[1],
                             objects.pnl_dropdown_time_sync_mode,
                             objects.ddn_time_sync_mode);

    bool manual = model->row_count >= 3U &&
                  model->rows[2].type == UI_SETTING_ROW_TIME;
    set_hidden(objects.pnl_manual_time_sync, !manual);
    if (manual) {
        bind_static_time_row(&model->rows[2]);
    } else {
        s_settings_time_minutes_selected = false;
    }

    if (s_settings_encoder_index >= s_setting_row_count) {
        s_settings_encoder_index = 0;
    }
    if (s_setting_row_count > 0U) {
        encoder_set_focus(settings_focus_current());
    }
    update_scrollbar(&s_scroll_settings_time);
}

typedef struct {
    uint8_t row_id;
    const char *angle_text;
    const char *overline_text;
    lv_obj_t *panel;
    lv_obj_t *control;
    lv_obj_t *prosign_label;
    lv_obj_t *punctuation_label;
} prosign_setting_refs_t;

static bool get_prosign_setting_refs(uint8_t index,
                                     prosign_setting_refs_t *refs)
{
    if (refs == NULL || index >= 9U) return false;

    const uint8_t row_ids[] = {
        UI_SETTINGS_ROW_PROSIGN_AR, UI_SETTINGS_ROW_PROSIGN_AS,
        UI_SETTINGS_ROW_PROSIGN_BT, UI_SETTINGS_ROW_PROSIGN_KN,
        UI_SETTINGS_ROW_PROSIGN_SK, UI_SETTINGS_ROW_PROSIGN_KA,
        UI_SETTINGS_ROW_PROSIGN_CL, UI_SETTINGS_ROW_PROSIGN_BK,
        UI_SETTINGS_ROW_PROSIGN_SOS,
    };
    const char *const angle_texts[] = {
        "<AR>", "<AS>", "<BT>", "<KN>", "<SK>",
        "<KA>", "<CL>", "<BK>", "<SOS>",
    };
    const char *const overline_texts[] = {
        "AR", "AS", "BT", "KN", "SK", "KA", "CL", "BK", "SOS",
    };
    lv_obj_t *const panels[] = {
        objects.pnl_switch_enable_prosign_1,
        objects.pnl_switch_enable_prosign_2,
        objects.pnl_switch_enable_prosign_3,
        objects.pnl_switch_enable_prosign_4,
        objects.pnl_switch_enable_prosign_5,
        objects.pnl_switch_enable_prosign_6,
        objects.pnl_switch_enable_prosign_7,
        objects.pnl_switch_enable_prosign_8,
        objects.pnl_switch_enable_prosign_9,
    };
    lv_obj_t *const controls[] = {
        objects.swt_switch_enable_prosign_1,
        objects.swt_switch_enable_prosign_2,
        objects.swt_switch_enable_prosign_3,
        objects.swt_switch_enable_prosign_4,
        objects.swt_switch_enable_prosign_5,
        objects.swt_switch_enable_prosign_6,
        objects.swt_switch_enable_prosign_7,
        objects.swt_switch_enable_prosign_8,
        objects.swt_switch_enable_prosign_9,
    };
    lv_obj_t *const prosign_labels[] = {
        objects.lbl_switch_enable_prosign_1,
        objects.lbl_switch_enable_prosign_2,
        objects.lbl_switch_enable_prosign_3,
        objects.lbl_switch_enable_prosign_4,
        objects.lbl_switch_enable_prosign_5,
        objects.lbl_switch_enable_prosign_6,
        objects.lbl_switch_enable_prosign_7,
        objects.lbl_switch_enable_prosign_8,
        objects.lbl_switch_enable_prosign_9,
    };
    lv_obj_t *const punctuation_labels[] = {
        objects.lbl_switch_enable_punctuation_1,
        objects.lbl_switch_enable_punctuation_2,
        objects.lbl_switch_enable_punctuation_3,
        objects.lbl_switch_enable_punctuation_4,
        NULL, NULL, NULL, NULL, NULL,
    };

    *refs = (prosign_setting_refs_t) {
        .row_id = row_ids[index],
        .angle_text = angle_texts[index],
        .overline_text = overline_texts[index],
        .panel = panels[index],
        .control = controls[index],
        .prosign_label = prosign_labels[index],
        .punctuation_label = punctuation_labels[index],
    };
    return true;
}

static void prosign_preview_draw_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_DRAW_MAIN_END ||
        !s_settings_prosigns_overline_preview) return;

    lv_obj_t *label = lv_event_get_target_obj(event);
    if (label == NULL) return;

    lv_area_t coords;
    lv_obj_get_coords(label, &coords);
    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.color = lv_obj_get_style_text_color(label, LV_PART_MAIN);
    line_dsc.width = 2;
    line_dsc.p1.x = coords.x1;
    line_dsc.p1.y = coords.y1 + 1;
    line_dsc.p2.x = coords.x2;
    line_dsc.p2.y = coords.y1 + 1;
    lv_draw_line(lv_event_get_layer(event), &line_dsc);
}

static void render_settings_prosigns_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 10U ||
        objects.ctn_widgets_list_settings_prosigns == NULL ||
        objects.ddn_prosign_display_mode == NULL) return;

    clear_settings_rows();
    const ui_setting_row_t *display_row = &model->rows[0];
    lv_dropdown_set_options(objects.ddn_prosign_display_mode,
                            display_row->value.dropdown.options);
    lv_dropdown_set_selected(objects.ddn_prosign_display_mode,
                             display_row->value.dropdown.selected);
    s_settings_prosigns_overline_preview =
        display_row->value.dropdown.selected == 1U;
    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = objects.pnl_dropdown_prosign_display_mode,
        .value = objects.ddn_prosign_display_mode,
        .type = UI_SETTING_ROW_DROPDOWN,
        .row_id = UI_SETTINGS_ROW_PROSIGNS_DISPLAY,
    };

    for (uint8_t i = 0; i < 9U; i++) {
        prosign_setting_refs_t refs;
        if (!get_prosign_setting_refs(i, &refs)) continue;
        const ui_setting_row_t *row = NULL;
        for (uint8_t j = 1U; j < model->row_count; j++) {
            if (model->rows[j].id == refs.row_id) {
                row = &model->rows[j];
                break;
            }
        }
        if (row == NULL || refs.panel == NULL || refs.control == NULL ||
            refs.prosign_label == NULL) continue;

        bool enabled = row->value.checked;
        if (enabled) lv_obj_add_state(refs.control, LV_STATE_CHECKED);
        else lv_obj_remove_state(refs.control, LV_STATE_CHECKED);
        if (enabled) lv_obj_add_state(refs.prosign_label, LV_STATE_CHECKED);
        else lv_obj_remove_state(refs.prosign_label, LV_STATE_CHECKED);
        if (refs.punctuation_label != NULL) {
            if (enabled) lv_obj_remove_state(refs.punctuation_label, LV_STATE_CHECKED);
            else lv_obj_add_state(refs.punctuation_label, LV_STATE_CHECKED);
        }
        lv_label_set_text(refs.prosign_label,
                          s_settings_prosigns_overline_preview ?
                          refs.overline_text : refs.angle_text);
        lv_obj_invalidate(refs.prosign_label);

        s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
            .row = refs.panel,
            .value = refs.control,
            .type = UI_SETTING_ROW_SWITCH,
            .row_id = refs.row_id,
        };
    }

    if (s_settings_encoder_index >= s_setting_row_count) s_settings_encoder_index = 0;
    if (s_setting_row_count > 0U) encoder_set_focus(settings_focus_current());
    update_scrollbar(&s_scroll_settings_prosigns);
}

static void bind_static_checked_row(const ui_setting_row_t *row,
                                    lv_obj_t *panel, lv_obj_t *control)
{
    if (row == NULL || panel == NULL || control == NULL ||
        s_setting_row_count >= UI_SETTINGS_MAX_ROWS) return;
    if (row->value.checked) lv_obj_add_state(control, LV_STATE_CHECKED);
    else lv_obj_remove_state(control, LV_STATE_CHECKED);
    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel, .value = control, .type = row->type, .row_id = row->id,
    };
}

static void render_settings_keyer_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 2U ||
        objects.ctn_widgets_list_settings_keyer == NULL) return;

    clear_settings_rows();
    set_hidden(objects.pnl_dropdown_paddle_contact_order, true);
    set_hidden(objects.pnl_dropdown_paddle_iambic_mode, true);
    set_hidden(objects.pnl_switch_enable_bug_debounce, true);
    set_hidden(objects.pnl_numeric_control_bug_debounce_leading, true);
    set_hidden(objects.pnl_numeric_control_bug_debounce_trailing, true);

    for (uint8_t i = 0; i < model->row_count; i++) {
        const ui_setting_row_t *row = &model->rows[i];
        switch (row->id) {
        case UI_SETTINGS_ROW_KEYER_INPUT:
            bind_static_dropdown_row(row, objects.pnl_dropdown_key_input,
                                     objects.ddn_key_input);
            break;
        case UI_SETTINGS_ROW_KEYER_TYPE:
            bind_static_dropdown_row(row, objects.pnl_dropdown_key_type,
                                     objects.ddn_key_type);
            break;
        case UI_SETTINGS_ROW_KEYER_CONTACT_ORDER:
            set_hidden(objects.pnl_dropdown_paddle_contact_order, false);
            bind_static_dropdown_row(row, objects.pnl_dropdown_paddle_contact_order,
                                     objects.ddn_paddle_contact_order);
            break;
        case UI_SETTINGS_ROW_KEYER_MODE:
            set_hidden(objects.pnl_dropdown_paddle_iambic_mode, false);
            bind_static_dropdown_row(row, objects.pnl_dropdown_paddle_iambic_mode,
                                     objects.ddn_paddle_iambic_mode);
            break;
        case UI_SETTINGS_ROW_KEYER_BUG_TWEAKS:
            set_hidden(objects.pnl_switch_enable_bug_debounce, false);
            bind_static_checked_row(row, objects.pnl_switch_enable_bug_debounce,
                                    objects.swt_switch_bug_debounce);
            break;
        case UI_SETTINGS_ROW_KEYER_BUG_LEADING_DIT:
            set_hidden(objects.pnl_numeric_control_bug_debounce_leading, false);
            bind_static_speed_row(row, objects.pnl_numeric_control_bug_debounce_leading,
                                  objects.lbl_value_bug_debounce_leading);
            break;
        case UI_SETTINGS_ROW_KEYER_BUG_TRAILING_DIT:
            set_hidden(objects.pnl_numeric_control_bug_debounce_trailing, false);
            bind_static_speed_row(row, objects.pnl_numeric_control_bug_debounce_trailing,
                                  objects.lbl_value_bug_debounce_trailing);
            break;
        default:
            break;
        }
    }
    if (s_settings_encoder_index >= s_setting_row_count) s_settings_encoder_index = 0;
    if (s_setting_row_count > 0U) encoder_set_focus(settings_focus_current());
    update_scrollbar(&s_scroll_settings_keyer);
}

static void bind_static_slider_row(const ui_setting_row_t *row,
                                   lv_obj_t *panel, lv_obj_t *slider,
                                   lv_obj_t *value_label, bool read_only)
{
    if (row == NULL || panel == NULL || slider == NULL || value_label == NULL ||
        s_setting_row_count >= UI_SETTINGS_MAX_ROWS) return;

    int32_t value = row->value.numeric.value;
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    lv_label_set_text_fmt(value_label, "%ld%%", (long)value);
    if (read_only) {
        lv_obj_add_state(slider, LV_STATE_DISABLED);
        lv_obj_set_style_opa(slider, LV_OPA_TRANSP, LV_PART_KNOB);
    } else {
        lv_obj_remove_state(slider, LV_STATE_DISABLED);
        lv_obj_set_style_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
    }

    s_setting_rows[s_setting_row_count++] = (setting_row_obj_t) {
        .row = panel, .value = slider, .read_only = read_only,
        .type = UI_SETTING_ROW_SLIDER, .row_id = row->id,
    };
}

static void render_settings_device_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 5U ||
        objects.ctn_widgets_list_settings_device == NULL) return;

    clear_settings_rows();
    bool hardware_master = board_volume_pot_is_present();
    bind_static_slider_row(&model->rows[0], objects.pnl_slider_brightness,
                           objects.sld_brightness, objects.lbl_brightness_value,
                           false);
    bind_static_slider_row(&model->rows[1], objects.pnl_slider_master_volume,
                           objects.sld_master_volume,
                           objects.lbl_master_volume_value, hardware_master);
    bind_static_slider_row(&model->rows[2], objects.pnl_slider_morse_volume,
                           objects.sld_morse_volume,
                           objects.lbl_morse_volume_value, false);
    bind_static_slider_row(&model->rows[3], objects.pnl_slider_speech_volume,
                           objects.sld_speech_volume,
                           objects.lbl_speech_volume_value, false);
    bind_static_checked_row(&model->rows[4], objects.pnl_switch_advanced_features,
                            objects.swt_switch_advanced_features);
    brightness_slider_style_warning_zone();
    if (objects.sld_brightness != NULL) {
        brightness_warning_update(lv_slider_get_value(objects.sld_brightness));
    }

    if (s_settings_encoder_index >= s_setting_row_count) s_settings_encoder_index = 0;
    if (s_setting_row_count > 0U) encoder_set_focus(settings_focus_current());
    update_scrollbar(&s_scroll_settings_device);
}

static void render_settings_model(const ui_settings_model_t *model)
{
    if (model == NULL || objects.ctn_settings == NULL) {
        return;
    }

    hide_settings_templates();
    clear_settings_rows();
    s_setting_rows_runtime_created = true;

    if (objects.wgt_title_bar_settings__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_settings__lbl_title, model->title);
    }

    uint8_t row_count = model->row_count;
    if (row_count > UI_SETTINGS_MAX_ROWS) {
        row_count = UI_SETTINGS_MAX_ROWS;
    }

    for (uint8_t i = 0; i < row_count; i++) {
        const ui_setting_row_t *row = &model->rows[i];
        switch (row->type) {
        case UI_SETTING_ROW_NUMERIC:
            create_numeric_row(row, i);
            break;
        case UI_SETTING_ROW_DROPDOWN:
            create_dropdown_row(row, i);
            break;
        case UI_SETTING_ROW_CHECKBOX:
            create_checkbox_row(row, i);
            break;
        case UI_SETTING_ROW_SWITCH:
            create_switch_row(row, i);
            break;
        case UI_SETTING_ROW_SLIDER:
            create_slider_row(row, i);
            break;
        case UI_SETTING_ROW_TIME:
            create_time_row(row, i);
            break;
        default:
            break;
        }
    }

    if (s_setting_row_count > 0U) {
        if (s_settings_encoder_index >= s_setting_row_count) {
            s_settings_encoder_index = s_setting_row_count - 1U;
        }
        encoder_set_focus(settings_focus_current());
    }
    update_scrollbar(&s_scroll_settings);
}

static void update_device_volume_slider(uint8_t volume)
{
    if (volume > 100U) {
        volume = 100U;
    }

    for (uint8_t i = 0; i < s_setting_row_count; i++) {
        setting_row_obj_t *row = &s_setting_rows[i];
        if (row->type == UI_SETTING_ROW_SLIDER &&
            row->row_id == UI_SETTINGS_ROW_DEVICE_VOLUME &&
            row->value != NULL) {
            if (board_volume_pot_is_present()) {
                lv_obj_add_state(row->value, LV_STATE_DISABLED);
                lv_obj_set_style_opa(row->value, LV_OPA_TRANSP, LV_PART_KNOB);
            }
            lv_slider_set_value(row->value, volume, LV_ANIM_OFF);
            if (objects.lbl_master_volume_value != NULL) {
                lv_label_set_text_fmt(objects.lbl_master_volume_value, "%u%%",
                                      (unsigned)volume);
            }
            break;
        }
    }
}

static void settings_result_timer_cb(lv_timer_t *timer)
{
    if (timer == s_settings_result_timer) {
        s_settings_result_timer = NULL;
    }

    set_hidden(objects.pnl_result, true);
    set_hidden(objects.pnl_result_settings_speed, true);
    set_hidden(objects.pnl_result_settings_sidetone, true);
    set_hidden(objects.pnl_result_settings_time, true);
    set_hidden(objects.pnl_result_settings_keyer, true);
    set_hidden(objects.pnl_result_settings_device, true);
    set_hidden(objects.pnl_result_settings_prosigns, true);
    set_hidden(objects.pnl_result_settings_personalization, true);
    if (s_settings_return_to_fist_check) {
        s_settings_return_to_fist_check = false;
        open_fist_check();
    } else {
        prepare_settings_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
    lv_timer_delete(timer);
}

static void show_settings_result(const ui_settings_result_t *result)
{
    bool speed_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_SPEED;
    bool sidetone_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_SIDETONE;
    bool time_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_TIME;
    bool keyer_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_KEYER;
    bool device_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_DEVICE;
    bool prosigns_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_PROSIGNS;
    bool personalization_screen = s_active_screen == SCREEN_ID_SCR_SETTINGS_PERSONALIZATION;
    lv_obj_t *panel = speed_screen ? objects.pnl_result_settings_speed :
                      sidetone_screen ? objects.pnl_result_settings_sidetone :
                      time_screen ? objects.pnl_result_settings_time :
                      keyer_screen ? objects.pnl_result_settings_keyer :
                      device_screen ? objects.pnl_result_settings_device :
                      prosigns_screen ? objects.pnl_result_settings_prosigns :
                      personalization_screen ? objects.pnl_result_settings_personalization :
                      objects.pnl_result;
    lv_obj_t *label = speed_screen ? objects.lbl_result_settings_speed :
                      sidetone_screen ? objects.lbl_result_settings_sidetone :
                      time_screen ? objects.lbl_result_settings_time :
                      keyer_screen ? objects.lbl_result_settings_keyer :
                      device_screen ? objects.lbl_result_settings_device :
                      prosigns_screen ? objects.lbl_result_settings_prosigns :
                      personalization_screen ? objects.lbl_result_settings_personalization :
                      objects.lbl_result;
    lv_obj_t *image = speed_screen ? objects.img_result_settings_speed :
                      sidetone_screen ? objects.img_result_settings_sidetone :
                      time_screen ? objects.img_result_settings_time :
                      keyer_screen ? objects.img_result_settings_keyer :
                      device_screen ? objects.img_result_settings_device :
                      prosigns_screen ? objects.img_result_settings_prosigns :
                      personalization_screen ? objects.img_result_settings_personalization :
                      objects.img_result;

    if (panel == NULL || label == NULL || image == NULL) {
        if (s_settings_return_to_fist_check) {
            s_settings_return_to_fist_check = false;
            open_fist_check();
        } else {
            prepare_settings_submenu();
            app_load_screen(SCREEN_ID_SCR_MENU_SUB);
        }
        return;
    }

    if (s_settings_result_timer != NULL) {
        lv_timer_delete(s_settings_result_timer);
        s_settings_result_timer = NULL;
    }

    if (result != NULL && result->saved) {
        lv_label_set_text(label, "SAVED");
        lv_image_set_src(image, &img_icon_yes_48x48);
        lv_obj_set_style_bg_color(panel, ui_palette_color(COLOR_ID_GREEN),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(panel, ui_palette_color(COLOR_ID_GREEN_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    } else if (result != NULL && result->cancelled) {
        lv_label_set_text(label, "CANCELLED");
        lv_image_set_src(image, &img_icon_no);
        lv_obj_set_style_bg_color(panel, ui_palette_color(COLOR_ID_RED),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(panel, ui_palette_color(COLOR_ID_RED_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    } else {
        lv_label_set_text(label, "SAVE FAILED");
        lv_image_set_src(image, &img_icon_no);
        lv_obj_set_style_bg_color(panel, ui_palette_color(COLOR_ID_RED),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(panel, ui_palette_color(COLOR_ID_RED_BORDER_LIGHT),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }

    set_hidden(panel, false);
    lv_obj_move_foreground(panel);

    s_settings_result_owner = s_active_screen;
    s_settings_result_timer = lv_timer_create(settings_result_timer_cb, 900, NULL);
    if (s_settings_result_timer != NULL) {
        lv_timer_set_repeat_count(s_settings_result_timer, 1);
    }
}

static void diagnostics_result_timer_cb(lv_timer_t *timer)
{
    if (timer == s_diagnostics_result_timer) s_diagnostics_result_timer = NULL;
    set_hidden(objects.pnl_result_diagnostics, true);
    s_diagnostics_screen = false;
    prepare_settings_submenu();
    app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    lv_timer_delete(timer);
}

static void show_diagnostics_result(const ui_settings_result_t *result)
{
    if (objects.pnl_result_diagnostics == NULL ||
        objects.lbl_result_diagnostics == NULL ||
        objects.img_result_diagnostics == NULL) {
        s_diagnostics_screen = false;
        prepare_settings_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
        return;
    }
    if (s_diagnostics_result_timer != NULL) {
        lv_timer_delete(s_diagnostics_result_timer);
        s_diagnostics_result_timer = NULL;
    }
    bool saved = result != NULL && result->saved;
    bool cancelled = result != NULL && result->cancelled;
    lv_label_set_text(objects.lbl_result_diagnostics,
                      saved ? "SAVED" : cancelled ? "CANCELLED" : "SAVE FAILED");
    lv_image_set_src(objects.img_result_diagnostics,
                     saved ? &img_icon_yes_48x48 : &img_icon_no);
    lv_obj_set_style_bg_color(objects.pnl_result_diagnostics,
                              ui_palette_color(saved ? COLOR_ID_GREEN : COLOR_ID_RED),
                              LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(objects.pnl_result_diagnostics,
                                  ui_palette_color(saved ? COLOR_ID_GREEN_BORDER_LIGHT :
                                                           COLOR_ID_RED_BORDER_LIGHT),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
    set_hidden(objects.pnl_result_diagnostics, false);
    lv_obj_move_foreground(objects.pnl_result_diagnostics);
    s_diagnostics_result_timer = lv_timer_create(diagnostics_result_timer_cb,
                                                  900, NULL);
    if (s_diagnostics_result_timer != NULL) {
        lv_timer_set_repeat_count(s_diagnostics_result_timer, 1);
    }
}

// ---------------------------------------------------------------------------
// Settings -> Personalization (issue #82, UI-FR-227..236)
//
// Callsign + Name (row 1) and City + State (row 2) are edited on
// kbr_personalization. The screen owns a working copy; nothing reaches NVS
// before Save, which posts the copy to the application worker. Every motion
// target is derived from the EEZ geometry captured when the screen is
// created, so moving a row in EEZ Studio moves its motion with it.
// ---------------------------------------------------------------------------

typedef struct {
    // Rest geometry captured from the EEZ objects (personalization_capture_geometry).
    int32_t row1_y;
    int32_t row2_y;
    int32_t row_height;
    int32_t keyboard_hidden_y;
    int32_t keyboard_shown_y;
    int32_t push_start_y;
    bool geometry_valid;
    // Last valid value of each field; an empty field is allowed while editing.
    station_profile_t working;
    station_field_t active; // STATION_FIELD_COUNT while the keyboard is closed
    bool keyboard_open;
    bool error_shown;
    bool save_after_close;
    bool saving;
    // Set on entry until the worker's stored values arrive; taps wait so an
    // early edit is not overwritten by them.
    bool awaiting_model;
} personalization_state_t;

static personalization_state_t s_personalization = {
    .active = STATION_FIELD_COUNT,
};

static lv_obj_t *personalization_textarea(station_field_t field)
{
    switch (field) {
    case STATION_FIELD_CALLSIGN: return objects.txt_entry_callsign;
    case STATION_FIELD_NAME: return objects.txt_entry_name;
    case STATION_FIELD_CITY: return objects.txt_entry_city;
    case STATION_FIELD_STATE: return objects.txt_entry_state;
    default: return NULL;
    }
}

static station_field_t personalization_field_of(const lv_obj_t *textarea)
{
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        if (textarea != NULL && personalization_textarea((station_field_t)f) == textarea) {
            return (station_field_t)f;
        }
    }
    return STATION_FIELD_COUNT;
}

static bool personalization_in_row_1(station_field_t field)
{
    return field == STATION_FIELD_CALLSIGN || field == STATION_FIELD_NAME;
}

static const char *personalization_prompt(station_field_t field)
{
    switch (field) {
    case STATION_FIELD_CALLSIGN: return "Enter your callsign";
    case STATION_FIELD_NAME: return "Short first name";
    case STATION_FIELD_CITY: return "Enter your city";
    case STATION_FIELD_STATE: return "State, province or country";
    default: return "";
    }
}

// The hint uses built-in Montserrat, which has no en dash, so ranges use '-'.
static const char *personalization_error(station_field_t field)
{
    switch (field) {
    case STATION_FIELD_CALLSIGN: return "Callsign: 3-12 letters, digits";
    case STATION_FIELD_NAME: return "Name: letters only";
    case STATION_FIELD_CITY: return "City: letters, digits";
    case STATION_FIELD_STATE: return "State: 1-6 letters, digits";
    default: return "";
    }
}

static void personalization_set_hint(const char *text, bool error)
{
    lv_obj_t *label = objects.lbl_hint_personalization;
    if (label == NULL) {
        return;
    }
    lv_label_set_text(label, text);
    // The error look is the EEZ child style variant (UI-FR-222); removing it
    // first keeps a single copy in the label's style list.
    remove_style_stl_label_hint_error(label);
    if (error) {
        add_style_stl_label_hint_error(label);
    }
    s_personalization.error_shown = error;
}

// Builds the profile the screen would save from what the fields show now.
// Returns true when all four hold valid values (the Save rule, UI-FR-233).
static bool personalization_live_profile(station_profile_t *out)
{
    memset(out, 0, sizeof(*out));
    bool complete = true;
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        station_field_t field = (station_field_t)f;
        lv_obj_t *textarea = personalization_textarea(field);
        const char *text = textarea != NULL ? lv_textarea_get_text(textarea) : "";
        size_t size = 0U;
        char *target = station_profile_field(out, field, &size);
        char normalized[STATION_NORMALIZE_BUFFER_SIZE];
        if (station_field_normalize(field, text, normalized, sizeof(normalized)) &&
            strlen(normalized) < size) {
            memcpy(target, normalized, strlen(normalized) + 1U);
        } else {
            complete = false;
        }
    }
    return complete;
}

static void personalization_update_save(void)
{
    station_profile_t live;
    bool complete = personalization_live_profile(&live);
    // Save stays in place and shows the disabled look of stl_button_yes while
    // the fields cannot be saved, so the title does not shift as the user
    // types (UI-FR-233). After Save is pressed it keeps its enabled look
    // through the save and the Saved panel; the handlers ignore further taps.
    set_disabled(objects.wgt_title_bar_personalization__btn_title_yes, !complete);
}

static void personalization_show_rest_hint(void)
{
    station_profile_t live;
    personalization_set_hint(personalization_live_profile(&live) ?
                                 "Your station details" :
                                 "Fill in all fields to save",
                             false);
}

// Validates a field when the cursor leaves it (Enter, a tap on the other
// field, the hide key or Save). A valid value enters the working copy in its
// normalized form; an empty field is allowed and only keeps Save disabled. An
// invalid value keeps the last valid one in the working copy and shows the
// field's error in red (UI-FR-232).
static bool personalization_validate(station_field_t field)
{
    lv_obj_t *textarea = personalization_textarea(field);
    size_t size = 0U;
    char *working = station_profile_field(&s_personalization.working, field, &size);
    if (textarea == NULL || working == NULL) {
        return true;
    }
    const char *text = lv_textarea_get_text(textarea);
    char normalized[STATION_NORMALIZE_BUFFER_SIZE];
    bool valid = station_field_normalize(field, text, normalized, sizeof(normalized));
    if (!valid && normalized[0] != '\0') {
        personalization_set_hint(personalization_error(field), true);
        return false;
    }
    if (!valid) {
        normalized[0] = '\0';
    }
    // A valid value never exceeds its field, so this copy is never cut short.
    size_t length = strlen(normalized);
    if (length >= size) {
        length = size - 1U;
    }
    memcpy(working, normalized, length);
    working[length] = '\0';
    if (strcmp(text, normalized) != 0) {
        lv_textarea_set_text(textarea, normalized); // e.g. collapsed City spaces
    }
    return true;
}

static void personalization_capture_geometry(void)
{
    personalization_state_t *s = &s_personalization;
    s->geometry_valid = false;
    if (objects.scr_settings_personalization == NULL ||
        objects.ctn_two_controls_placeholder_settings_personalization_1 == NULL ||
        objects.ctn_two_controls_placeholder_settings_personalization_2 == NULL ||
        objects.kbr_personalization == NULL) {
        return;
    }
    lv_obj_update_layout(objects.scr_settings_personalization);
    s->row1_y = lv_obj_get_y(objects.ctn_two_controls_placeholder_settings_personalization_1);
    s->row2_y = lv_obj_get_y(objects.ctn_two_controls_placeholder_settings_personalization_2);
    s->row_height = lv_obj_get_height(objects.ctn_two_controls_placeholder_settings_personalization_2);
    s->keyboard_hidden_y = lv_obj_get_y(objects.kbr_personalization);
    s->keyboard_shown_y = lv_obj_get_height(objects.scr_settings_personalization) -
                          lv_obj_get_height(objects.kbr_personalization);
    // The keyboard top meets the bottom of row 2 one row gap below it; from
    // there row 2 rides on the keyboard (UI-FR-230).
    int32_t row_gap = s->row2_y - s->row1_y - s->row_height;
    s->push_start_y = s->row2_y + s->row_height + row_gap;
    s->geometry_valid = s->keyboard_hidden_y > s->keyboard_shown_y &&
                        s->push_start_y > s->keyboard_shown_y &&
                        s->push_start_y <= s->keyboard_hidden_y;
    if (!s->geometry_valid) {
        ESP_LOGE(TAG, "Personalization geometry unusable: rows %ld/%ld h %ld, "
                 "keyboard %ld->%ld", (long)s->row1_y, (long)s->row2_y,
                 (long)s->row_height, (long)s->keyboard_hidden_y,
                 (long)s->keyboard_shown_y);
    }
}

// Wi-Fi Security's handoff formula: the time the keyboard takes to travel from
// its hidden Y to the push start, so row 2 then moves at the keyboard's rate.
static uint32_t personalization_handoff_ms(void)
{
    const personalization_state_t *s = &s_personalization;
    return (uint32_t)((PERSONALIZATION_KEYBOARD_ANIM_MS *
                       (s->keyboard_hidden_y - s->push_start_y)) /
                      (s->keyboard_hidden_y - s->keyboard_shown_y));
}

static void personalization_stop_animations(void)
{
    if (objects.kbr_personalization != NULL) {
        lv_anim_delete(objects.kbr_personalization, game_anim_y_cb);
    }
    if (objects.ctn_two_controls_placeholder_settings_personalization_2 != NULL) {
        lv_anim_delete(objects.ctn_two_controls_placeholder_settings_personalization_2, game_anim_y_cb);
    }
}

static void personalization_animate_y(lv_obj_t *obj, int32_t target_y,
                                      uint32_t duration_ms, uint32_t delay_ms,
                                      lv_anim_completed_cb_t completed_cb)
{
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, game_anim_y_cb);
    lv_anim_set_values(&anim, lv_obj_get_y(obj), target_y);
    lv_anim_set_duration(&anim, duration_ms);
    lv_anim_set_delay(&anim, delay_ms);
    if (completed_cb != NULL) {
        lv_anim_set_completed_cb(&anim, completed_cb);
    }
    lv_anim_start(&anim);
}

// The row under the keyboard or under row 2 must not take touches while the
// keyboard is open (UI-FR-231).
static void personalization_set_row_touch(bool row_1, bool enabled)
{
    lv_obj_t *fields[2] = {
        personalization_textarea(row_1 ? STATION_FIELD_CALLSIGN : STATION_FIELD_CITY),
        personalization_textarea(row_1 ? STATION_FIELD_NAME : STATION_FIELD_STATE),
    };
    for (size_t i = 0; i < 2U; i++) {
        if (fields[i] == NULL) {
            continue;
        }
        if (enabled) {
            lv_obj_add_flag(fields[i], LV_OBJ_FLAG_CLICKABLE);
        } else {
            lv_obj_remove_flag(fields[i], LV_OBJ_FLAG_CLICKABLE);
        }
    }
}

// Only the field holding the cursor shows its EEZ focused style and cursor.
static void personalization_focus(station_field_t field)
{
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        lv_obj_t *textarea = personalization_textarea((station_field_t)f);
        if (textarea != NULL && (station_field_t)f != field) {
            lv_obj_remove_state(textarea, LV_STATE_FOCUSED);
        }
    }
    s_personalization.active = field;
    lv_obj_t *textarea = personalization_textarea(field);
    if (objects.kbr_personalization != NULL) {
        lv_keyboard_set_textarea(objects.kbr_personalization, textarea);
    }
    if (textarea != NULL) {
        lv_obj_add_state(textarea, LV_STATE_FOCUSED);
        lv_obj_send_event(textarea, LV_EVENT_FOCUSED, NULL); // restarts the cursor blink
        lv_textarea_set_cursor_pos(textarea, LV_TEXTAREA_CURSOR_LAST);
        personalization_set_hint(personalization_prompt(field), false);
    }
}

static void personalization_post_save(void)
{
    station_profile_t profile;
    if (!personalization_live_profile(&profile)) {
        personalization_update_save();
        return;
    }
    s_personalization.working = profile;
    s_personalization.saving = true;
    personalization_update_save();

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_PERSONALIZATION_SAVE;
    action.data.station = profile;
    invoke_action(&action);
}

static void personalization_keyboard_hidden_cb(lv_anim_t *anim)
{
    (void)anim;
    set_hidden(objects.kbr_personalization, true);
    if (s_personalization.save_after_close) {
        s_personalization.save_after_close = false;
        personalization_post_save();
    }
}

static void personalization_open_keyboard(station_field_t field)
{
    personalization_state_t *s = &s_personalization;
    lv_obj_t *keyboard = objects.kbr_personalization;
    lv_obj_t *row_2 = objects.ctn_two_controls_placeholder_settings_personalization_2;
    if (keyboard == NULL || row_2 == NULL || !s->geometry_valid ||
        field >= STATION_FIELD_COUNT) {
        return;
    }
    bool row_1 = personalization_in_row_1(field);

    personalization_stop_animations();
    s->keyboard_open = true;
    lv_keyboard_set_mode(objects.kbr_personalization, LV_KEYBOARD_MODE_TEXT_UPPER);
    ui_keyboard_set_confirm_highlight(objects.kbr_personalization, true);
    personalization_set_row_touch(!row_1, false);
    personalization_focus(field);

    set_hidden(keyboard, false);
    lv_obj_move_foreground(keyboard);
    personalization_animate_y(keyboard, s->keyboard_shown_y,
                              PERSONALIZATION_KEYBOARD_ANIM_MS, 0U, NULL);
    if (!row_1) {
        // Row 2 is above row 1 in EEZ z-order and slides over it once the
        // keyboard reaches the push start (UI-FR-230).
        uint32_t handoff_ms = personalization_handoff_ms();
        personalization_animate_y(row_2, s->row1_y,
                                  PERSONALIZATION_KEYBOARD_ANIM_MS - handoff_ms,
                                  handoff_ms, NULL);
    }
}

// Closing plays the opening in reverse: row 2 rides back down on the keyboard
// first, then the keyboard continues alone and is hidden when it arrives.
// Without animation (Cancel, screen entry) everything returns to rest at once.
static void personalization_close_keyboard(bool animate)
{
    personalization_state_t *s = &s_personalization;
    lv_obj_t *keyboard = objects.kbr_personalization;
    lv_obj_t *row_2 = objects.ctn_two_controls_placeholder_settings_personalization_2;

    personalization_stop_animations();
    s->keyboard_open = false;
    personalization_focus(STATION_FIELD_COUNT);
    personalization_set_row_touch(true, true);
    personalization_set_row_touch(false, true);
    if (keyboard == NULL || row_2 == NULL || !s->geometry_valid) {
        return;
    }
    if (!animate) {
        lv_obj_set_y(row_2, s->row2_y);
        lv_obj_set_y(keyboard, s->keyboard_hidden_y);
        set_hidden(keyboard, true);
        return;
    }
    personalization_animate_y(row_2, s->row2_y,
                              PERSONALIZATION_KEYBOARD_ANIM_MS - personalization_handoff_ms(),
                              0U, NULL);
    personalization_animate_y(keyboard, s->keyboard_hidden_y,
                              PERSONALIZATION_KEYBOARD_ANIM_MS, 0U,
                              personalization_keyboard_hidden_cb);
}

// Validates the field holding the cursor, if any. Returns false when it is
// invalid; the cursor then stays and the hint shows the red error.
static bool personalization_commit_active_field(void)
{
    if (!s_personalization.keyboard_open) {
        return true;
    }
    return personalization_validate(s_personalization.active);
}

static void personalization_finish_field(bool advance_in_row)
{
    station_field_t field = s_personalization.active;
    if (!personalization_commit_active_field()) {
        return;
    }
    if (advance_in_row && field == STATION_FIELD_CALLSIGN) {
        personalization_focus(STATION_FIELD_NAME);
    } else if (advance_in_row && field == STATION_FIELD_CITY) {
        personalization_focus(STATION_FIELD_STATE);
    } else {
        personalization_close_keyboard(true);
        personalization_show_rest_hint();
    }
    personalization_update_save();
}

static void personalization_text_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *textarea = lv_event_get_target_obj(event);
    station_field_t field = personalization_field_of(textarea);
    personalization_state_t *s = &s_personalization;
    if (field >= STATION_FIELD_COUNT) {
        return;
    }

    if (code == LV_EVENT_INSERT) {
        // Typed text: uppercase it and drop what the field does not accept
        // (UI-FR-232). LVGL inserts the replacement, which passes unchanged.
        // LVGL inserts the replacement through this handler again, so filter
        // into a local buffer and write the static replacement only when it
        // differs: a re-entrant insert never rewrites the text being inserted.
        static char replacement[STATION_CITY_MAX_LEN + 1U];
        char local[sizeof(replacement)];
        const char *typed = lv_event_get_param(event);
        station_field_filter(field, typed, local, sizeof(local));
        if (typed == NULL || strcmp(local, typed) != 0) {
            memcpy(replacement, local, strlen(local) + 1U);
            lv_textarea_set_insert_replace(textarea, replacement);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        if (s->error_shown && field == s->active) {
            personalization_set_hint(personalization_prompt(field), false);
        }
        personalization_update_save();
    } else if (code == LV_EVENT_CLICKED) {
        if (s->saving || s->save_after_close || s->awaiting_model) {
            return;
        }
        if (!s->keyboard_open) {
            personalization_open_keyboard(field);
        } else if (field != s->active) {
            // Only the other field of the open row can be tapped (UI-FR-231).
            if (personalization_commit_active_field()) {
                personalization_focus(field);
            } else {
                personalization_focus(s->active);
                personalization_set_hint(personalization_error(s->active), true);
            }
            personalization_update_save();
        }
    } else if (code == LV_EVENT_READY) {
        // The highlighted check key and the return key both end the field.
        if (field == s->active && s->keyboard_open) {
            personalization_finish_field(true);
        }
    } else if (code == LV_EVENT_CANCEL) {
        // The hide key keeps the typed text and closes after validation.
        if (field == s->active && s->keyboard_open) {
            personalization_finish_field(false);
        }
    }
}

static void personalization_show_result(const ui_settings_result_t *result)
{
    s_personalization.save_after_close = false;
    if (result != NULL && (result->saved || result->cancelled)) {
        // Saved or Cancelled on the screen's result panel, then back to the
        // Settings submenu (UI-FR-098). The screen stays locked meanwhile.
        s_personalization.saving = true;
        personalization_update_save();
        show_settings_result(result);
        return;
    }
    s_personalization.saving = false;
    personalization_set_hint("Save failed", true);
    personalization_update_save();
}

static void personalization_save_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        s_personalization.saving || s_personalization.save_after_close) {
        return;
    }
    if (s_personalization.keyboard_open) {
        // Validate the field holding the cursor, close the keyboard with the
        // reverse motion and save when it has arrived (UI-FR-234).
        if (!personalization_commit_active_field()) {
            return;
        }
        s_personalization.save_after_close = true;
        personalization_update_save();
        personalization_close_keyboard(true);
        return;
    }
    personalization_post_save();
}

static void personalization_cancel_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (s_personalization.saving) {
        // The save is already on the worker; its result leaves the screen.
        return;
    }
    // Always available, also while the keyboard is open: discard the working
    // copy and leave at once, with no reverse motion (UI-FR-235).
    s_personalization.save_after_close = false;
    personalization_close_keyboard(false);
    const ui_settings_result_t cancelled = { .cancelled = true };
    personalization_show_result(&cancelled);
}

// Shows stored values: the working copy restarts from them, so every entry
// (including deep-sleep resume) discards unsaved edits.
static void personalization_render(const station_profile_t *stored)
{
    personalization_state_t *s = &s_personalization;
    s->save_after_close = false;
    s->saving = false;
    s->awaiting_model = false;
    personalization_close_keyboard(false);
    memset(&s->working, 0, sizeof(s->working));
    if (stored != NULL) {
        s->working = *stored;
        station_profile_normalize(&s->working);
    }
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        lv_obj_t *textarea = personalization_textarea((station_field_t)f);
        const char *value = station_profile_field(&s->working, (station_field_t)f, NULL);
        if (textarea != NULL && value != NULL) {
            lv_textarea_set_text(textarea, value);
        }
    }
    personalization_show_rest_hint();
    personalization_update_save();
}

static void personalization_configure_fields(void)
{
    for (int f = 0; f < STATION_FIELD_COUNT; f++) {
        station_field_t field = (station_field_t)f;
        lv_obj_t *textarea = personalization_textarea(field);
        if (textarea == NULL) {
            continue;
        }
        lv_textarea_set_accepted_chars(textarea, station_field_accepted_chars(field));
        lv_textarea_set_max_length(textarea, (uint32_t)station_field_max_len(field));
        // No placeholder: a generic example could look like someone else's
        // station (UI-FR-228).
        lv_textarea_set_placeholder_text(textarea, "");
        lv_obj_add_event_cb(textarea, personalization_text_event_cb, LV_EVENT_INSERT, NULL);
        lv_obj_add_event_cb(textarea, personalization_text_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_add_event_cb(textarea, personalization_text_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(textarea, personalization_text_event_cb, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(textarea, personalization_text_event_cb, LV_EVENT_CANCEL, NULL);
    }
    if (objects.kbr_personalization != NULL) {
        set_hidden(objects.kbr_personalization, true);
    }
    personalization_capture_geometry();
}

static void open_personalization_screen(void)
{
    app_ensure_screen(SCREEN_ID_SCR_SETTINGS_PERSONALIZATION);
    if (!isScreenCreated(SCREEN_ID_SCR_SETTINGS_PERSONALIZATION)) {
        ESP_LOGE(TAG, "Cannot open Personalization: creation failed");
        return;
    }
    // Until the worker answers with the stored values, the fields are empty.
    set_hidden(objects.pnl_result_settings_personalization, true);
    personalization_render(NULL);
    s_personalization.awaiting_model = true;
    app_load_screen(SCREEN_ID_SCR_SETTINGS_PERSONALIZATION);
    invoke_simple_action(UI_APP_ACTION_PERSONALIZATION_OPEN);
}

static uint8_t wrap_index_u8(uint8_t index, int8_t delta, uint8_t count)
{
    if (count == 0U) {
        return 0;
    }

    int value = (int)index + (delta > 0 ? 1 : -1);
    if (value < 0) {
        value = (int)count - 1;
    } else if (value >= count) {
        value = 0;
    }
    return (uint8_t)value;
}

static void encoder_set_focus(lv_obj_t *obj)
{
    if (s_encoder_focus_obj == obj) {
        return;
    }

    if (s_encoder_focus_obj != NULL) {
        lv_obj_remove_state(s_encoder_focus_obj, LV_STATE_FOCUSED);
    }

    s_encoder_focus_obj = obj;
    if (obj == NULL) {
        return;
    }

    lv_obj_add_state(obj, LV_STATE_FOCUSED);
    lv_obj_scroll_to_view(obj, LV_ANIM_OFF);
}

static lv_obj_t *main_encoder_button(uint8_t index)
{
    switch (index) {
    case 0: return objects.btn_nav_send;
    case 1: return objects.btn_nav_receive;
    case 2: return objects.btn_nav_settings;
    default: return NULL;
    }
}

static uint8_t submenu_visible_count(void)
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < 12U; i++) {
        if (s_submenu_actions[i] != SUB_ACTION_NONE && submenu_button(i) != NULL &&
            !lv_obj_has_flag(submenu_button(i), LV_OBJ_FLAG_HIDDEN)) {
            count++;
        }
    }
    return count;
}

static bool speed_controls_visible(lv_obj_t *panel)
{
    return panel != NULL && !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

static void adjust_dropdown(lv_obj_t *dropdown, int8_t delta)
{
    if (dropdown == NULL || delta == 0) {
        return;
    }

    uint32_t count = lv_dropdown_get_option_count(dropdown);
    if (count == 0U) {
        return;
    }

    int selected = (int)lv_dropdown_get_selected(dropdown) + (delta > 0 ? 1 : -1);
    if (selected < 0) {
        selected = (int)count - 1;
    } else if (selected >= (int)count) {
        selected = 0;
    }
    lv_dropdown_set_selected(dropdown, (uint32_t)selected);
    lv_obj_send_event(dropdown, LV_EVENT_VALUE_CHANGED, NULL);
}

static lv_obj_t *game_setup_dropdown(uint8_t index)
{
    if (index >= s_game_setup_row_count ||
        s_game_setup_row_types[index] != GAME_SETUP_ROW_DROPDOWN) {
        return NULL;
    }
    return s_game_setup_controls[index];
}

static lv_obj_t *game_setup_checkbox(uint8_t index)
{
    if (index >= s_game_setup_row_count ||
        s_game_setup_row_types[index] != GAME_SETUP_ROW_CHECKBOX) {
        return NULL;
    }
    return s_game_setup_controls[index];
}

static void handle_main_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->delta != 0) {
        s_main_encoder_index = wrap_index_u8(s_main_encoder_index,
                                             encoder->delta,
                                             3);
    }
    encoder_set_focus(main_encoder_button(s_main_encoder_index));

    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        s_encoder_focus_obj != NULL) {
        lv_obj_send_event(s_encoder_focus_obj, LV_EVENT_CLICKED, NULL);
    }
}

static void handle_submenu_encoder(const ui_encoder_event_t *encoder)
{
    uint8_t count = submenu_visible_count();
    if (count == 0U) {
        return;
    }

    if (encoder->delta != 0) {
        s_submenu_encoder_index = wrap_index_u8(s_submenu_encoder_index,
                                                encoder->delta,
                                                count);
    } else if (s_submenu_encoder_index >= count) {
        s_submenu_encoder_index = 0;
    }

    encoder_set_focus(submenu_button(s_submenu_encoder_index));

    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        s_encoder_focus_obj != NULL) {
        lv_obj_send_event(s_encoder_focus_obj, LV_EVENT_CLICKED, NULL);
    } else if (encoder->button == UI_ENCODER_BUTTON_LONG &&
               objects.wgt_title_bar_menu_sub__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_menu_sub__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
    }
}

static void handle_settings_encoder(const ui_encoder_event_t *encoder)
{
    if (s_setting_row_count == 0U) {
        return;
    }

    lv_obj_t *focus = settings_focus_current();
    if (focus == NULL) {
        return;
    }
    setting_row_obj_t *row = &s_setting_rows[s_settings_encoder_index];
    encoder_set_focus(focus);

    if (encoder->button == UI_ENCODER_BUTTON_SHORT) {
        if (row->type == UI_SETTING_ROW_TIME &&
            !s_settings_time_minutes_selected) {
            s_settings_time_minutes_selected = true;
            encoder_set_focus(settings_focus_current());
            return;
        }
        s_settings_time_minutes_selected = false;
        s_settings_encoder_index = wrap_index_u8(s_settings_encoder_index,
                                                 1,
                                                 s_setting_row_count);
        encoder_set_focus(settings_focus_current());
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG) {
        invoke_simple_action(UI_APP_ACTION_SETTINGS_SAVE);
        return;
    }
    if (encoder->delta == 0) {
        return;
    }

    switch (row->type) {
    case UI_SETTING_ROW_NUMERIC:
        post_setting_row_action(encoder->delta > 0 ?
                                UI_APP_ACTION_SETTINGS_NUMERIC_UP :
                                UI_APP_ACTION_SETTINGS_NUMERIC_DOWN,
                                row->row_id, 0, false);
        break;
    case UI_SETTING_ROW_DROPDOWN:
        adjust_dropdown(row->value, encoder->delta);
        break;
    case UI_SETTING_ROW_CHECKBOX:
    case UI_SETTING_ROW_SWITCH:
        if (row->value != NULL) {
            bool checked = !lv_obj_has_state(row->value, LV_STATE_CHECKED);
            if (checked) {
                lv_obj_add_state(row->value, LV_STATE_CHECKED);
            } else {
                lv_obj_remove_state(row->value, LV_STATE_CHECKED);
            }
            lv_obj_send_event(row->value, LV_EVENT_VALUE_CHANGED, NULL);
        }
        break;
    case UI_SETTING_ROW_SLIDER:
        if (row->value != NULL) {
            // One percent per detent on every Device slider (UI-FR-099G).
            int32_t val = lv_slider_get_value(row->value) + encoder->delta;
            if (val < 0) val = 0;
            if (val > 100) val = 100;
            lv_slider_set_value(row->value, val, LV_ANIM_OFF);
            lv_obj_send_event(row->value, LV_EVENT_VALUE_CHANGED, NULL);
        }
        break;
    case UI_SETTING_ROW_TIME:
        post_setting_row_action(encoder->delta > 0 ?
                                UI_APP_ACTION_SETTINGS_NUMERIC_UP :
                                UI_APP_ACTION_SETTINGS_NUMERIC_DOWN,
                                s_settings_time_minutes_selected ?
                                    UI_SETTINGS_ROW_DEVICE_TIME_MINUTE :
                                    UI_SETTINGS_ROW_DEVICE_TIME_HOUR,
                                0, false);
        break;
    default:
        break;
    }
}

static void handle_wifi_networks_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder == NULL) {
        return;
    }

    encoder_set_focus(objects.swt_switch_enable_wi_fi);

    if (encoder->delta != 0 && s_wifi_model.enabled) {
        scrollbar_page(&s_scroll_wifi_networks, encoder->delta > 0 ? 1 : -1);
    }

    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.swt_switch_enable_wi_fi != NULL) {
        if (lv_obj_has_state(objects.swt_switch_enable_wi_fi,
                             LV_STATE_CHECKED)) {
            lv_obj_remove_state(objects.swt_switch_enable_wi_fi,
                                LV_STATE_CHECKED);
        } else {
            lv_obj_add_state(objects.swt_switch_enable_wi_fi,
                             LV_STATE_CHECKED);
        }
        lv_obj_send_event(objects.swt_switch_enable_wi_fi,
                          LV_EVENT_VALUE_CHANGED, NULL);
    } else if (encoder->button == UI_ENCODER_BUTTON_LONG &&
               objects.wgt_title_bar_wifi_networks__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_wifi_networks__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
    }
}

static void handle_game_setup_encoder(const ui_encoder_event_t *encoder)
{
    if (s_game_setup_row_count == 0U) {
        return;
    }

    if (s_game_setup_encoder_index >= s_game_setup_row_count) {
        s_game_setup_encoder_index = 0;
    }

    if (s_active_screen == SCREEN_ID_SCR_CALLSIGN_GAME_SETUP)
        copy_call_apply_focus(s_game_setup_rows[s_game_setup_encoder_index]);
    else
        encoder_set_focus(s_game_setup_rows[s_game_setup_encoder_index]);

    if (encoder->button == UI_ENCODER_BUTTON_SHORT) {
        s_game_setup_encoder_index = wrap_index_u8(s_game_setup_encoder_index,
                                                   1,
                                                   s_game_setup_row_count);
        if (s_active_screen == SCREEN_ID_SCR_CALLSIGN_GAME_SETUP)
            copy_call_apply_focus(s_game_setup_rows[s_game_setup_encoder_index]);
        else
            encoder_set_focus(s_game_setup_rows[s_game_setup_encoder_index]);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG) {
        lv_obj_t *start_button = s_active_screen == SCREEN_ID_SCR_WORDS_GAME_SETUP ?
                                 objects.btn_start_words_game :
                                 s_active_screen == SCREEN_ID_SCR_CALLSIGN_GAME_SETUP ?
                                 objects.btn_start_callsign_game : objects.btn_start_game;
        if (start_button != NULL) {
            lv_obj_send_event(start_button, LV_EVENT_CLICKED, NULL);
        }
        return;
    }
    if (encoder->delta != 0) {
        game_setup_row_type_t type = s_game_setup_row_types[s_game_setup_encoder_index];
        if (type == GAME_SETUP_ROW_NUMERIC) {
            const int delta = encoder->delta > 0 ? 1 : -1;
            if (s_game_setup_controls[s_game_setup_encoder_index] == s_receive_words_duration_label) {
                int value = (int)s_receive_words_duration_min + delta;
                if (value < 1) value = 1;
                if (value > 60) value = 60;
                s_receive_words_duration_min = (uint8_t)value;
                lv_label_set_text_fmt(s_receive_words_duration_label, "%u", (unsigned)value);
            } else {
                int value = (int)s_receive_words_recognition_s + delta;
                if (value < 0) value = 0;
                if (value > 10) value = 10;
                s_receive_words_recognition_s = (uint8_t)value;
                lv_label_set_text_fmt(s_receive_words_recognition_label, "%u", (unsigned)value);
            }
            return;
        }
        if (type == GAME_SETUP_ROW_SWITCH) {
            lv_obj_t *sw = s_game_setup_controls[s_game_setup_encoder_index];
            if (lv_obj_has_state(sw, LV_STATE_CHECKED)) lv_obj_remove_state(sw, LV_STATE_CHECKED);
            else lv_obj_add_state(sw, LV_STATE_CHECKED);
            lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
        if (type == GAME_SETUP_ROW_BUTTON) {
            lv_obj_send_event(s_game_setup_controls[s_game_setup_encoder_index],
                              LV_EVENT_CLICKED, NULL);
            return;
        }
        if (type == GAME_SETUP_ROW_SLIDER) {
            lv_obj_t *slider = s_game_setup_controls[s_game_setup_encoder_index];
            int32_t value = lv_slider_get_value(slider) +
                            (encoder->delta > 0 ? 1 : -1);
            lv_slider_set_value(slider, value, LV_ANIM_OFF);
            lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
        lv_obj_t *dropdown = game_setup_dropdown(s_game_setup_encoder_index);
        if (dropdown != NULL) {
            adjust_dropdown(dropdown, encoder->delta);
        } else {
            lv_obj_t *checkbox = game_setup_checkbox(s_game_setup_encoder_index);
            if (checkbox != NULL) {
                bool checked = !lv_obj_has_state(checkbox, LV_STATE_CHECKED);
                if (checked) {
                    lv_obj_add_state(checkbox, LV_STATE_CHECKED);
                } else {
                    lv_obj_remove_state(checkbox, LV_STATE_CHECKED);
                }
                lv_obj_send_event(checkbox, LV_EVENT_VALUE_CHANGED, NULL);
            }
        }
    }
}

static void handle_send_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_send_practice__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_send_practice__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta == 0 ||
        !speed_controls_visible(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls)) {
        return;
    }

    invoke_simple_action(encoder->delta > 0 ?
                         UI_APP_ACTION_SEND_SPEED_UP :
                         UI_APP_ACTION_SEND_SPEED_DOWN);
}

static void handle_koch_setup_encoder(const ui_encoder_event_t *encoder)
{
    const uint8_t item_count = 16U;
    if (s_koch_encoder_index >= item_count) s_koch_encoder_index = 0U;

    lv_obj_t *focused = s_koch_encoder_index < 15U
                            ? koch_panel(s_koch_encoder_index)
                            : objects.btn_start_koch_game;
    encoder_set_focus(focused);

    if (encoder->button == UI_ENCODER_BUTTON_LONG) {
        lv_obj_send_event(objects.wgt_title_bar_koch_game_setup__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_SHORT) {
        if (s_koch_encoder_index < 15U) {
            lv_obj_t *checkbox = koch_checkbox(s_koch_encoder_index);
            if (lv_obj_has_state(checkbox, LV_STATE_CHECKED)) {
                lv_obj_remove_state(checkbox, LV_STATE_CHECKED);
            } else {
                lv_obj_add_state(checkbox, LV_STATE_CHECKED);
            }
            lv_obj_send_event(checkbox, LV_EVENT_VALUE_CHANGED, NULL);
        } else if (!lv_obj_has_state(objects.btn_start_koch_game,
                                     LV_STATE_DISABLED)) {
            lv_obj_send_event(objects.btn_start_koch_game, LV_EVENT_CLICKED, NULL);
        }
        return;
    }
    if (encoder->delta != 0) {
        s_koch_encoder_index = wrap_index_u8(s_koch_encoder_index,
                                             encoder->delta > 0 ? 1 : -1,
                                             item_count);
        encoder_set_focus(s_koch_encoder_index < 15U
                              ? koch_panel(s_koch_encoder_index)
                              : objects.btn_start_koch_game);
    }
}

static void handle_receive_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_receive__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_receive__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta == 0) {
        return;
    }

    if (speed_controls_visible(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls)) {
        invoke_simple_action(encoder->delta > 0 ?
                             UI_APP_ACTION_RECEIVE_SPEED_UP :
                             UI_APP_ACTION_RECEIVE_SPEED_DOWN);
    } else {
        scrollbar_page(&s_scroll_receive, encoder->delta > 0 ? 1 : -1);
    }
}

static void handle_game_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_game__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_game__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta == 0 ||
        !speed_controls_visible(objects.wgt_title_bar_game__wgt_speed_control_titlebar__pnl_speed_controls)) {
        return;
    }

    invoke_simple_action(encoder->delta > 0 ?
                         UI_APP_ACTION_SEND_SPEED_UP :
                         UI_APP_ACTION_SEND_SPEED_DOWN);
}

static void handle_fist_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(
            objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed,
            LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_fist_check__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_fist_check__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta != 0 &&
        speed_controls_visible(
            objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__pnl_speed_controls)) {
        invoke_simple_action(encoder->delta > 0 ?
                             UI_APP_ACTION_SEND_SPEED_UP :
                             UI_APP_ACTION_SEND_SPEED_DOWN);
    }
}

static void handle_flashcard_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(
            objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed,
            LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_flashcard_game__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_flashcard_game__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta != 0 &&
        speed_controls_visible(
            objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__pnl_speed_controls)) {
        invoke_simple_action(encoder->delta > 0 ?
                             UI_APP_ACTION_SEND_SPEED_UP :
                             UI_APP_ACTION_SEND_SPEED_DOWN);
    }
}

static void handle_receive_book_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(
            objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed,
            LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_receive_1__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_receive_1__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta == 0) {
        return;
    }

    if (speed_controls_visible(
            objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__pnl_speed_controls)) {
        invoke_simple_action(encoder->delta > 0 ?
                             UI_APP_ACTION_RECEIVE_SPEED_UP :
                             UI_APP_ACTION_RECEIVE_SPEED_DOWN);
    } else {
        scrollbar_page(&s_scroll_receive_book, encoder->delta > 0 ? 1 : -1);
    }
}

static void handle_tts_test_encoder(const ui_encoder_event_t *encoder)
{
    if (encoder->button == UI_ENCODER_BUTTON_SHORT &&
        objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed != NULL) {
        lv_obj_send_event(
            objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed,
            LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->button == UI_ENCODER_BUTTON_LONG &&
        objects.wgt_title_bar_tts_test__btn_title_back != NULL) {
        lv_obj_send_event(objects.wgt_title_bar_tts_test__btn_title_back,
                          LV_EVENT_CLICKED, NULL);
        return;
    }
    if (encoder->delta == 0) {
        return;
    }

    if (speed_controls_visible(
            objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__pnl_speed_controls)) {
        invoke_simple_action(encoder->delta > 0 ?
                             UI_APP_ACTION_RECEIVE_SPEED_UP :
                             UI_APP_ACTION_RECEIVE_SPEED_DOWN);
    } else {
        scrollbar_page(&s_scroll_tts_test, encoder->delta > 0 ? 1 : -1);
    }
}

static void handle_encoder_event(const ui_encoder_event_t *encoder)
{
    if (encoder == NULL ||
        (encoder->delta == 0 && encoder->button == UI_ENCODER_BUTTON_NONE)) {
        return;
    }

    switch (s_active_screen) {
    case SCREEN_ID_SCR_MENU_MAIN:
        handle_main_encoder(encoder);
        break;
    case SCREEN_ID_SCR_MENU_SUB:
        handle_submenu_encoder(encoder);
        break;
    case SCREEN_ID_SCR_SETTINGS:
    case SCREEN_ID_SCR_SETTINGS_SPEED:
    case SCREEN_ID_SCR_SETTINGS_SIDETONE:
    case SCREEN_ID_SCR_SETTINGS_TIME:
    case SCREEN_ID_SCR_SETTINGS_KEYER:
    case SCREEN_ID_SCR_SETTINGS_DEVICE:
    case SCREEN_ID_SCR_SETTINGS_APPEARANCE:
    case SCREEN_ID_SCR_SETTINGS_PROSIGNS:
        handle_settings_encoder(encoder);
        break;
    case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS:
        handle_wifi_networks_encoder(encoder);
        break;
    case SCREEN_ID_SCR_GAME_SETUP:
    case SCREEN_ID_SCR_WORDS_GAME_SETUP:
    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP:
        handle_game_setup_encoder(encoder);
        break;
    case SCREEN_ID_SCR_KOCH_GAME_SETUP:
        handle_koch_setup_encoder(encoder);
        break;
    case SCREEN_ID_SCR_SEND_PRACTICE:
        handle_send_encoder(encoder);
        break;
    case SCREEN_ID_SCR_RECEIVE:
        handle_receive_encoder(encoder);
        break;
    case SCREEN_ID_SCR_GAME:
        handle_game_encoder(encoder);
        break;
    case SCREEN_ID_SCR_FIST_CHECK:
        handle_fist_encoder(encoder);
        break;
    case SCREEN_ID_SCR_FLASHCARD_GAME:
        handle_flashcard_encoder(encoder);
        break;
    case SCREEN_ID_SCR_RECEIVE_BOOK:
        handle_receive_book_encoder(encoder);
        break;
    case SCREEN_ID_SCR_TTS_TEST:
        handle_tts_test_encoder(encoder);
        break;
    default:
        break;
    }
}

static void handle_event(const ui_event_t *evt)
{
    switch (evt->type) {
    case UI_EVENT_STARTUP_NOTE:
        ui_startup_animation_on_note_start(evt->data.startup_note_index);
        break;

    case UI_EVENT_BATTERY_UPDATE:
        update_battery_all_screens(&evt->data.battery);
        break;

    case UI_EVENT_LOW_BATTERY:
        // The periodic battery update carries the visible low-battery state.
        ESP_LOGW(TAG, "Low battery event received");
        break;

    case UI_EVENT_SEND_TEXT_CLEAR:
        clear_send_practice_text();
        update_scrollbar(&s_scroll_send_practice);
        break;

    case UI_EVENT_SEND_TEXT_APPEND:
        append_send_text(evt->data.send_text.text);
        break;

    case UI_EVENT_QSO_SETUP_MODEL:
    case UI_EVENT_QSO_VIEW:
    case UI_EVENT_QSO_LOG_ROW:
        handle_qso_event(evt);
        break;

    case UI_EVENT_SEND_STATUS:
        s_advanced_controls_enabled =
            evt->data.send_status.advanced_controls_enabled;
        set_hidden(objects.wgt_title_bar_send_practice__btn_title_wrench,
                   !s_advanced_controls_enabled);
        update_send_speed_label(evt->data.send_status.wpm);
        break;

    case UI_EVENT_ADVANCED_CONTROLS_UPDATE:
        s_advanced_controls_enabled = evt->data.advanced_controls_enabled;
        set_hidden(objects.wgt_title_bar_send_practice__btn_title_wrench,
                   !s_advanced_controls_enabled);
        break;

    case UI_EVENT_SEND_PRESET_MODEL:
        render_send_preset_model(evt->data.adv_presets);
        break;

    case UI_EVENT_RECEIVE_TEXT_CLEAR:
        receive_reset_pages();
        break;

    case UI_EVENT_RECEIVE_TEXT_APPEND:
        append_receive_text(evt->data.receive_text.text);
        break;

    case UI_EVENT_RECEIVE_RECOLOR_LAST_WORD:
        receive_recolor_last_word();
        break;

    case UI_EVENT_RECEIVE_STATUS:
        s_receive_words_running = evt->data.receive_status.running;
        update_receive_speed_label(evt->data.receive_status.wpm);
        break;
    case UI_EVENT_RECEIVE_WORDS_PROGRESS:
        render_receive_words_progress(&evt->data.receive_words_progress);
        break;
    case UI_EVENT_RECEIVE_BOOK_STATE:
#if MORSESCOUT_POWER_TEST
        power_test_capture_book(evt->data.receive_book);
#endif // MORSESCOUT_POWER_TEST
        receive_book_render(evt->data.receive_book);
        ui_receive_book_state_release(evt->data.receive_book);
        break;
    case UI_EVENT_TTS_TEST_LINE:
        if (objects.txt_tts_test != NULL) {
            char displayed[UI_TTS_TEST_LINE_LEN];
            prosign_textarea_set_text(objects.txt_tts_test,
                                      evt->data.tts_test_line,
                                      displayed, sizeof(displayed));
            lv_textarea_set_cursor_pos(objects.txt_tts_test,
                                       LV_TEXTAREA_CURSOR_LAST);
            update_scrollbar(&s_scroll_tts_test);
        }
        break;

    case UI_EVENT_GAME_STATUS:
        render_game_status(&evt->data.game_status);
        break;

    case UI_EVENT_FLASHCARD_STATUS:
        render_flashcard_status(&evt->data.flashcard);
        break;

    case UI_EVENT_SETTINGS_MODEL:
        if (evt->data.settings_model != NULL &&
            evt->data.settings_model->screen == UI_SETTINGS_SCREEN_SPEED) {
            render_settings_speed_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_SIDETONE) {
            render_settings_sidetone_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_TIME) {
            render_settings_time_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_KEYER) {
            render_settings_keyer_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_DEVICE) {
            render_settings_device_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_PROSIGNS) {
            render_settings_prosigns_model(evt->data.settings_model);
        } else if (evt->data.settings_model != NULL &&
                   evt->data.settings_model->screen == UI_SETTINGS_SCREEN_APPEARANCE) {
            render_settings_appearance_model(evt->data.settings_model);
        } else {
            render_settings_model(evt->data.settings_model);
        }
        break;

    case UI_EVENT_SETTINGS_RESULT:
        if (s_diagnostics_screen) {
            s_diagnostics_pending_result = evt->data.settings_result;
            s_diagnostics_result_pending = true;
            if (s_diagnostics_snapshot.state == 0U) {
                show_diagnostics_result(&s_diagnostics_pending_result);
                s_diagnostics_result_pending = false;
            }
        } else if (s_active_screen == SCREEN_ID_SCR_SETTINGS_PERSONALIZATION) {
            personalization_show_result(&evt->data.settings_result);
        } else {
            show_settings_result(&evt->data.settings_result);
        }
        break;

    case UI_EVENT_PERSONALIZATION_MODEL:
        // Only the reply to this entry's request fills the fields; a late or
        // duplicate one never replaces edits in progress.
        if (isScreenCreated(SCREEN_ID_SCR_SETTINGS_PERSONALIZATION) &&
            s_personalization.awaiting_model) {
            personalization_render(&evt->data.station);
        }
        break;

    case UI_EVENT_PROSIGN_DISPLAY_MODE:
        s_prosign_display_mode = evt->data.prosign_display_mode == 1U ? 1U : 0U;
        if (objects.txt_send_practice != NULL &&
            s_send_practice_text != NULL &&
            s_send_practice_display_text != NULL) {
            prosign_textarea_set_text(objects.txt_send_practice,
                                      s_send_practice_text,
                                      s_send_practice_display_text,
                                      SEND_PRACTICE_TEXT_LIMIT + 1U);
            lv_textarea_set_cursor_pos(objects.txt_send_practice,
                                       LV_TEXTAREA_CURSOR_LAST);
        }
        if (objects.txt_receive != NULL && s_receive_page_count > 0U) {
            receive_display_page(s_receive_visible_page);
        }
        if (s_last_game_status_valid) {
            prosign_label_set_text(objects.lbl_call,
                                   s_last_game_status.prompt);
            prosign_label_set_text(objects.lbl_answer,
                                   s_last_game_status.answer);
            prosign_label_set_text(objects.lbl_info,
                                   s_last_game_status.info);
        }
        if (s_last_flashcard_status_valid) {
            lv_obj_t *labels[] = {
                objects.lbl_answer_1, objects.lbl_answer_2,
                objects.lbl_answer_3, objects.lbl_answer_4,
            };
            for (size_t i = 0; i < 4U; i++) {
                prosign_label_set_text(labels[i],
                                       s_last_flashcard_status.answers[i]);
            }
        }
        break;

    case UI_EVENT_DEVICE_VOLUME_UPDATE:
        update_device_volume_slider(evt->data.device_volume);
        break;

    case UI_EVENT_CLOCK_UPDATE:
        s_time_display = evt->data.time_display == UI_TIME_DISPLAY_UTC ?
                         UI_TIME_DISPLAY_UTC : UI_TIME_DISPLAY_LOCAL;
        update_time_label();
        break;

    case UI_EVENT_ENCODER:
        if (!s_diagnostics_screen)
            handle_encoder_event(&evt->data.encoder);
        break;

    case UI_EVENT_CONNECTIVITY_SNAPSHOT:
        render_connectivity_snapshot(&evt->data.connectivity);
        break;

    case UI_EVENT_C6_IDENTITY:
        s_c6_identity_checked = true;
        s_c6_identity_available = evt->data.c6_identity.available;
        s_c6_identity_matches = evt->data.c6_identity.matches;
        memcpy(s_c6_identity_version, evt->data.c6_identity.version,
               sizeof(s_c6_identity_version));
        s_c6_identity_version[sizeof(s_c6_identity_version) - 1] = 0;
        diagnostics_render();
        break;

    case UI_EVENT_C6_UPDATE:
        if (evt->data.c6_update.phase == UI_C6_FAILED && !evt->data.c6_update.required[0]) {
            // Queue rejection contains no fresh identity; preserve the known
            // versions and retry-session requirement from the last snapshot.
            s_c6_status.phase = UI_C6_FAILED;
            s_c6_status.busy = false;
            s_c6_status.issue = true;
            s_c6_status.recovery_prompt = true;
            snprintf(s_c6_status.message, sizeof(s_c6_status.message), "%s", evt->data.c6_update.message);
        } else s_c6_status = evt->data.c6_update;
        s_c6_identity_matches = s_c6_status.verified;
        if (s_c6_status.phase != UI_C6_PREPARING && s_c6_status.phase != UI_C6_WRITING &&
            s_c6_status.phase != UI_C6_VERIFY_PENDING) s_c6_usb_confirmation = false;
        diagnostics_render();
        c6_render();
        break;

    case UI_EVENT_FIST_CHECK_STATUS:
        render_fist_check_status(&evt->data.fist_check);
        break;

    case UI_EVENT_WIFI_STATUS:
        render_wifi_conn_status(&evt->data.wifi_status);
        break;

    case UI_EVENT_WIFI_MODEL:
        render_wifi_networks_screen(evt->data.wifi_model);
        break;

    case UI_EVENT_WIFI_DETAILS:
        render_wifi_details(&evt->data.wifi_details);
        break;

    case UI_EVENT_WIFI_CERT_REVIEW:
        render_wifi_cert_review(&evt->data.wifi_cert_review);
        break;

    case UI_EVENT_WIFI_CA_STATUS:
        render_wifi_ca_status(&evt->data.wifi_ca);
        break;

    case UI_EVENT_AUDIO_LEVEL:
        // TODO: drive an audio level meter widget when added to EEZ Studio project
        break;

    case UI_EVENT_CAN_MESSAGE:
        // TODO: append CAN frame to a scrollable log widget
        break;

    case UI_EVENT_RS485_DATA:
        // TODO: append RS485 bytes to a terminal widget
        break;

    default:
        ESP_LOGW(TAG, "Unhandled UI event type: %d", (int)evt->type);
        break;
    }
}

static void update_time_label(void)
{
    lv_obj_t *time_containers[] = {
        objects.wgt_title_bar_menu_main__ctn_time,
        objects.wgt_title_bar_settings__ctn_time,
        objects.wgt_title_bar_settings_keyer__ctn_time,
        objects.wgt_title_bar_settings_speed__ctn_time,
        objects.wgt_title_bar_settings_sidetone__ctn_time,
        objects.wgt_title_bar_settings_time__ctn_time,
        objects.wgt_title_bar_personalization__ctn_time,
        objects.wgt_title_bar_settings_device__ctn_time,
        objects.wgt_title_bar_settings_appearance__ctn_time,
        objects.wgt_title_bar_settings_prosigns__ctn_time,
        objects.wgt_title_bar_send_practice__ctn_time,
        objects.wgt_title_bar_game__ctn_time,
        objects.wgt_title_bar_receive__ctn_time,
        objects.wgt_title_bar_menu_sub__ctn_time,
        objects.wgt_title_bar_game_setup__ctn_time,
        objects.wgt_title_bar_words_game_setup__ctn_time,
        objects.wgt_title_bar_qso_game_setup__ctn_time,
        objects.wgt_title_bar_qso_game__ctn_time,
        objects.wgt_title_bar_callsign_setup__ctn_time,
        objects.wgt_title_bar_koch_game_setup__ctn_time,
        objects.wgt_title_bar_flashcard_game_setup__ctn_time,
        objects.wgt_title_bar_flashcard_game__ctn_time,
        objects.wgt_title_bar_fist_check__ctn_time,
        objects.wgt_title_bar_wifi_networks__ctn_time,
        objects.wgt_title_bar_wifi_security__ctn_time,
        objects.wgt_title_bar_wifi_details__ctn_time,
        objects.wgt_title_bar_file_manager__ctn_time,
        objects.wgt_title_bar_receive_1__ctn_time,
        objects.wgt_title_bar_diagnostics__ctn_time,
        objects.wgt_title_bar_c6_upgrade__ctn_time,
        objects.wgt_title_bar_tts_test__ctn_time,
    };
    lv_obj_t *time_labels[] = {
        objects.wgt_title_bar_menu_main__lbl_time,
        objects.wgt_title_bar_settings__lbl_time,
        objects.wgt_title_bar_settings_keyer__lbl_time,
        objects.wgt_title_bar_settings_speed__lbl_time,
        objects.wgt_title_bar_settings_sidetone__lbl_time,
        objects.wgt_title_bar_settings_time__lbl_time,
        objects.wgt_title_bar_personalization__lbl_time,
        objects.wgt_title_bar_settings_device__lbl_time,
        objects.wgt_title_bar_settings_appearance__lbl_time,
        objects.wgt_title_bar_settings_prosigns__lbl_time,
        objects.wgt_title_bar_send_practice__lbl_time,
        objects.wgt_title_bar_game__lbl_time,
        objects.wgt_title_bar_receive__lbl_time,
        objects.wgt_title_bar_menu_sub__lbl_time,
        objects.wgt_title_bar_game_setup__lbl_time,
        objects.wgt_title_bar_words_game_setup__lbl_time,
        objects.wgt_title_bar_qso_game_setup__lbl_time,
        objects.wgt_title_bar_qso_game__lbl_time,
        objects.wgt_title_bar_callsign_setup__lbl_time,
        objects.wgt_title_bar_koch_game_setup__lbl_time,
        objects.wgt_title_bar_flashcard_game_setup__lbl_time,
        objects.wgt_title_bar_flashcard_game__lbl_time,
        objects.wgt_title_bar_fist_check__lbl_time,
        objects.wgt_title_bar_wifi_networks__lbl_time,
        objects.wgt_title_bar_wifi_security__lbl_time,
        objects.wgt_title_bar_wifi_details__lbl_time,
        objects.wgt_title_bar_file_manager__lbl_time,
        objects.wgt_title_bar_receive_1__lbl_time,
        objects.wgt_title_bar_diagnostics__lbl_time,
        objects.wgt_title_bar_c6_upgrade__lbl_time,
        objects.wgt_title_bar_tts_test__lbl_time,
    };
    bool valid = board_rtc_time_is_valid();
    for (size_t i = 0;
         i < sizeof(time_containers) / sizeof(time_containers[0]); i++) {
        set_hidden(time_containers[i], false);
        set_hidden(time_labels[i], !valid);
    }
    if (!valid) {
        return;
    }

    time_t now = time(NULL);
    struct tm local;
    struct tm utc;
    if (localtime_r(&now, &local) == NULL || gmtime_r(&now, &utc) == NULL) {
        for (size_t i = 0;
             i < sizeof(time_labels) / sizeof(time_labels[0]); i++) {
            set_hidden(time_labels[i], true);
        }
        return;
    }

    char buf[16];
#if MORSESCOUT_POWER_TEST
    if (s_power_test_active) {
        // TF-FR-013: UTC with seconds and no suffix while a power test runs.
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d",
                 utc.tm_hour, utc.tm_min, utc.tm_sec);
    } else
#endif // MORSESCOUT_POWER_TEST
    if (s_time_display == UI_TIME_DISPLAY_UTC) {
        snprintf(buf, sizeof(buf), "%02d:%02d UTC", utc.tm_hour, utc.tm_min);
    } else {
        int hour = local.tm_hour % 12;
        if (hour == 0) hour = 12;
        snprintf(buf, sizeof(buf), "%d:%02d %s",
                 hour, local.tm_min, local.tm_hour < 12 ? "AM" : "PM");
    }
    for (size_t i = 0; i < sizeof(time_labels) / sizeof(time_labels[0]); i++) {
        if (time_labels[i] != NULL) {
            lv_label_set_text(time_labels[i], buf);
        }
    }
}

static void clock_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    update_time_label();
}

static void time_display_toggle_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_TIME_DISPLAY_TOGGLE);
    }
}

static void attach_time_toggle_cb(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(obj, time_display_toggle_event_cb,
                        LV_EVENT_CLICKED, NULL);
}

static void configure_time_display_toggles(void)
{
    lv_obj_t *time_objects[] = {
        objects.wgt_title_bar_menu_main__ctn_time,
        objects.wgt_title_bar_menu_main__lbl_time,
        objects.wgt_title_bar_settings__ctn_time,
        objects.wgt_title_bar_settings__lbl_time,
        objects.wgt_title_bar_settings_keyer__ctn_time,
        objects.wgt_title_bar_settings_keyer__lbl_time,
        objects.wgt_title_bar_settings_speed__ctn_time,
        objects.wgt_title_bar_settings_speed__lbl_time,
        objects.wgt_title_bar_settings_sidetone__ctn_time,
        objects.wgt_title_bar_settings_sidetone__lbl_time,
        objects.wgt_title_bar_settings_time__ctn_time,
        objects.wgt_title_bar_settings_time__lbl_time,
        objects.wgt_title_bar_personalization__ctn_time,
        objects.wgt_title_bar_personalization__lbl_time,
        objects.wgt_title_bar_send_practice__ctn_time,
        objects.wgt_title_bar_send_practice__lbl_time,
        objects.wgt_title_bar_game__ctn_time,
        objects.wgt_title_bar_game__lbl_time,
        objects.wgt_title_bar_receive__ctn_time,
        objects.wgt_title_bar_receive__lbl_time,
        objects.wgt_title_bar_menu_sub__ctn_time,
        objects.wgt_title_bar_menu_sub__lbl_time,
        objects.wgt_title_bar_game_setup__ctn_time,
        objects.wgt_title_bar_game_setup__lbl_time,
        objects.wgt_title_bar_words_game_setup__ctn_time,
        objects.wgt_title_bar_qso_game_setup__ctn_time,
        objects.wgt_title_bar_qso_game__ctn_time,
        objects.wgt_title_bar_words_game_setup__lbl_time,
        objects.wgt_title_bar_qso_game_setup__lbl_time,
        objects.wgt_title_bar_qso_game__lbl_time,
        objects.wgt_title_bar_callsign_setup__ctn_time,
        objects.wgt_title_bar_callsign_setup__lbl_time,
        objects.wgt_title_bar_fist_check__ctn_time,
        objects.wgt_title_bar_fist_check__lbl_time,
        objects.wgt_title_bar_wifi_networks__ctn_time,
        objects.wgt_title_bar_wifi_networks__lbl_time,
        objects.wgt_title_bar_wifi_security__ctn_time,
        objects.wgt_title_bar_wifi_security__lbl_time,
        objects.wgt_title_bar_wifi_details__ctn_time,
        objects.wgt_title_bar_wifi_details__lbl_time,
        objects.wgt_title_bar_file_manager__ctn_time,
        objects.wgt_title_bar_file_manager__lbl_time,
        objects.wgt_title_bar_receive_1__ctn_time,
        objects.wgt_title_bar_receive_1__lbl_time,
        objects.wgt_title_bar_diagnostics__ctn_time,
        objects.wgt_title_bar_diagnostics__lbl_time,
        objects.wgt_title_bar_c6_upgrade__ctn_time,
        objects.wgt_title_bar_c6_upgrade__lbl_time,
        objects.wgt_title_bar_tts_test__ctn_time,
        objects.wgt_title_bar_tts_test__lbl_time,
    };

    for (size_t i = 0; i < sizeof(time_objects) / sizeof(time_objects[0]); i++) {
        attach_time_toggle_cb(time_objects[i]);
    }
}

static ui_resume_screen_t resume_screen_from_runtime(ui_resume_activity_t activity)
{
    switch (s_active_screen) {
    case SCREEN_ID_SCR_MENU_SUB: return UI_RESUME_SCREEN_SUBMENU;
    case SCREEN_ID_SCR_SETTINGS_KEYER: return UI_RESUME_SCREEN_SETTINGS_KEYER;
    case SCREEN_ID_SCR_SETTINGS_SPEED: return UI_RESUME_SCREEN_SETTINGS_SPEED;
    case SCREEN_ID_SCR_SETTINGS_SIDETONE: return UI_RESUME_SCREEN_SETTINGS_SIDETONE;
    case SCREEN_ID_SCR_SETTINGS_DEVICE: return UI_RESUME_SCREEN_SETTINGS_DEVICE;
    case SCREEN_ID_SCR_SETTINGS_APPEARANCE: return UI_RESUME_SCREEN_SETTINGS_APPEARANCE;
    case SCREEN_ID_SCR_SETTINGS_TIME: return UI_RESUME_SCREEN_SETTINGS_TIME;
    case SCREEN_ID_SCR_SETTINGS_PROSIGNS: return UI_RESUME_SCREEN_SETTINGS_PROSIGNS;
    case SCREEN_ID_SCR_SETTINGS_PERSONALIZATION: return UI_RESUME_SCREEN_SETTINGS_PERSONALIZATION;
    case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS:
    case SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY:
    case SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS:
        return UI_RESUME_SCREEN_WIFI_NETWORKS;
    case SCREEN_ID_SCR_DIAGNOSTICS: return UI_RESUME_SCREEN_DIAGNOSTICS;
    case SCREEN_ID_SCR_TTS_TEST: return UI_RESUME_SCREEN_TTS_TEST;
    case SCREEN_ID_SCR_FILE_MANAGER: return UI_RESUME_SCREEN_FILE_MANAGER;
    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP: return UI_RESUME_SCREEN_COPY_CALL_SETUP;
    case SCREEN_ID_SCR_WORDS_GAME_SETUP: return UI_RESUME_SCREEN_RECEIVE_WORDS_SETUP;
    case SCREEN_ID_SCR_KOCH_GAME_SETUP: return UI_RESUME_SCREEN_KOCH_SETUP;
    case SCREEN_ID_SCR_FLASHCARD_GAME_SETUP: return UI_RESUME_SCREEN_FLASHCARD_SETUP;
    case SCREEN_ID_SCR_SEND_PRACTICE: return UI_RESUME_SCREEN_SEND_PRACTICE;
    case SCREEN_ID_SCR_RECEIVE_BOOK: return UI_RESUME_SCREEN_RECEIVE_BOOK;
    case SCREEN_ID_SCR_FIST_CHECK: return UI_RESUME_SCREEN_FIST_CHECK;
    case SCREEN_ID_SCR_FLASHCARD_GAME: return UI_RESUME_SCREEN_FLASHCARD_GAME;
    case SCREEN_ID_SCR_RECEIVE: return UI_RESUME_SCREEN_RECEIVE;
    case SCREEN_ID_SCR_GAME:
        return activity == UI_RESUME_ACTIVITY_KOCH_GAME ?
            UI_RESUME_SCREEN_KOCH_GAME : UI_RESUME_SCREEN_SEND_GAME;
    case SCREEN_ID_SCR_SETTINGS:
    case SCREEN_ID_SCR_MENU_MAIN:
    default:
        return UI_RESUME_SCREEN_MAIN;
    }
}

// The resume record keeps its own submenu numbering; map it explicitly so the
// screen-family enum order never changes the stored value.
static ui_resume_submenu_t resume_submenu_from_family(ui_screen_family_t family)
{
    switch (family) {
    case SCREEN_FAMILY_RECEIVE: return UI_RESUME_SUBMENU_RECEIVE;
    case SCREEN_FAMILY_SEND: return UI_RESUME_SUBMENU_SEND;
    case SCREEN_FAMILY_SETTINGS: return UI_RESUME_SUBMENU_SETTINGS;
    case SCREEN_FAMILY_HOME:
    default:
        return UI_RESUME_SUBMENU_HOME;
    }
}

esp_err_t ui_app_capture_resume_state(ui_resume_activity_t activity,
                                      ui_resume_state_t *out_state)
{
    if (out_state == NULL || activity >= UI_RESUME_ACTIVITY_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out_state, 0, sizeof(*out_state));
    out_state->screen = (uint8_t)resume_screen_from_runtime(activity);
    out_state->submenu = (uint8_t)resume_submenu_from_family(s_current_submenu_family);
    out_state->activity = (uint8_t)activity;
    out_state->main_index = s_main_encoder_index;
    out_state->submenu_index = s_submenu_encoder_index;
    out_state->settings_index = s_settings_encoder_index;
    out_state->game_setup_index = s_game_setup_encoder_index;
    out_state->koch_index = s_koch_encoder_index;
    out_state->fist_target = s_fist_target;
    out_state->receive_words_list_index = (uint8_t)s_receive_words_list_index;
    out_state->receive_words_key = (uint8_t)s_receive_words_key_index;
    out_state->receive_words_skill = (uint8_t)s_receive_words_skill_index;
    out_state->receive_words_duration_min = s_receive_words_duration_min;
    out_state->receive_words_recognition_s = s_receive_words_recognition_s;
    out_state->receive_words_explain_abbreviations =
        s_receive_words_explain_abbreviations ? 1U : 0U;
    out_state->send_game_mode = s_last_send_game_mode;
    out_state->send_game_flags = s_last_send_game_flags;
    out_state->koch_lesson_mask = s_koch_lesson_mask;
    out_state->flashcard_set = s_flashcard_set;
    memcpy(out_state->flashcard_masks, s_flashcard_masks,
           sizeof(out_state->flashcard_masks));
    if (out_state->screen == UI_RESUME_SCREEN_SEND_PRACTICE &&
        s_send_practice_text != NULL) {
        size_t length = s_send_practice_text_len;
        if (length >= UI_RESUME_SEND_PRACTICE_TEXT_CAPACITY)
            length = UI_RESUME_SEND_PRACTICE_TEXT_CAPACITY - 1U;
        memcpy(out_state->send_practice_text, s_send_practice_text, length);
        out_state->send_practice_text[length] = '\0';
        out_state->send_practice_text_len = (uint16_t)length;
    }
    return ESP_OK;
}

static void restore_submenu(const ui_resume_state_t *state)
{
    if (state->submenu == UI_RESUME_SUBMENU_SEND) prepare_send_submenu();
    else if (state->submenu == UI_RESUME_SUBMENU_RECEIVE) prepare_receive_submenu();
    else if (state->submenu == UI_RESUME_SUBMENU_SETTINGS) prepare_settings_submenu();
    else {
        app_load_screen(SCREEN_ID_SCR_MENU_MAIN);
        return;
    }
    app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    uint8_t count = submenu_visible_count();
    s_submenu_encoder_index = state->submenu_index < count ?
        state->submenu_index : 0U;
    encoder_set_focus(submenu_button(s_submenu_encoder_index));
}

static void restore_receive_words(const ui_resume_state_t *state)
{
    app_ensure_screen(SCREEN_ID_SCR_RECEIVE);
    if (!isScreenCreated(SCREEN_ID_SCR_RECEIVE)) return;
    s_receive_words_list_index = state->receive_words_list_index;
    s_receive_words_key_index = state->receive_words_key;
    s_receive_words_skill_index = state->receive_words_skill;
    s_receive_words_duration_min = state->receive_words_duration_min;
    s_receive_words_recognition_s = state->receive_words_recognition_s;
    s_receive_words_explain_abbreviations =
        state->receive_words_explain_abbreviations != 0U;
    receive_reset_pages();
    s_game_setup_kind = GAME_SETUP_RECEIVE_WORDS;
    configure_receive_words_controls();
    if (objects.wgt_title_bar_receive__lbl_title != NULL)
        lv_label_set_text(objects.wgt_title_bar_receive__lbl_title, "WORDS");
    app_load_screen(SCREEN_ID_SCR_RECEIVE);
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_WORDS_START,
        .data.receive_words = {
            .list_index = state->receive_words_list_index,
            .sender_key = (ui_receive_words_key_t)state->receive_words_key,
            .sender_skill = (ui_receive_words_skill_t)state->receive_words_skill,
            .duration_minutes = state->receive_words_duration_min,
            .recognition_time_s = state->receive_words_recognition_s,
            .explain_abbreviations = state->receive_words_explain_abbreviations != 0U,
            .say_before = false,
            .say_after = true,
        },
    };
    invoke_action(&action);
    invoke_simple_action(UI_APP_ACTION_RECEIVE_PAUSE);
}

esp_err_t ui_app_restore_resume_state(const ui_resume_state_t *state)
{
    if (state == NULL || state->screen >= UI_RESUME_SCREEN_COUNT ||
        state->activity >= UI_RESUME_ACTIVITY_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    s_main_encoder_index = state->main_index < 3U ? state->main_index : 0U;
    s_fist_target = state->fist_target;
    s_koch_lesson_mask = state->koch_lesson_mask != 0U ?
        state->koch_lesson_mask : UINT16_C(0x0001);
    s_flashcard_set = state->flashcard_set;
    memcpy(s_flashcard_masks, state->flashcard_masks, sizeof(s_flashcard_masks));

    switch ((ui_resume_screen_t)state->screen) {
    case UI_RESUME_SCREEN_SUBMENU:
        restore_submenu(state);
        break;
    case UI_RESUME_SCREEN_SETTINGS_KEYER:
        open_settings_screen(UI_SETTINGS_SCREEN_KEYER);
        break;
    case UI_RESUME_SCREEN_SETTINGS_SPEED:
        open_settings_screen(UI_SETTINGS_SCREEN_SPEED);
        break;
    case UI_RESUME_SCREEN_SETTINGS_SIDETONE:
        open_settings_screen(UI_SETTINGS_SCREEN_SIDETONE);
        break;
    case UI_RESUME_SCREEN_SETTINGS_DEVICE:
        open_settings_screen(UI_SETTINGS_SCREEN_DEVICE);
        break;
    case UI_RESUME_SCREEN_SETTINGS_APPEARANCE:
        // Startup already applied the stored theme, so an unsaved theme or
        // startup-animation change is discarded (UI-FR-226).
        open_settings_screen(UI_SETTINGS_SCREEN_APPEARANCE);
        break;
    case UI_RESUME_SCREEN_SETTINGS_TIME:
        open_settings_screen(UI_SETTINGS_SCREEN_TIME);
        break;
    case UI_RESUME_SCREEN_SETTINGS_PROSIGNS:
        open_settings_screen(UI_SETTINGS_SCREEN_PROSIGNS);
        break;
    case UI_RESUME_SCREEN_SETTINGS_PERSONALIZATION:
        // An ordinary settings page: reopen from stored values; unsaved
        // edits are discarded (deep-sleep UI resume, section 10).
        open_personalization_screen();
        break;
    case UI_RESUME_SCREEN_WIFI_NETWORKS:
        open_wifi_networks_screen();
        break;
    case UI_RESUME_SCREEN_DIAGNOSTICS:
        open_diagnostics_screen();
        break;
    case UI_RESUME_SCREEN_TTS_TEST:
        open_tts_test_screen();
        break;
    case UI_RESUME_SCREEN_FILE_MANAGER:
        prepare_file_manager_screen();
        app_load_screen(SCREEN_ID_SCR_FILE_MANAGER);
        break;
    case UI_RESUME_SCREEN_COPY_CALL_SETUP:
        open_copy_call_setup();
        break;
    case UI_RESUME_SCREEN_RECEIVE_WORDS_SETUP:
        open_receive_words_setup();
        break;
    case UI_RESUME_SCREEN_KOCH_SETUP:
        open_koch_setup();
        break;
    case UI_RESUME_SCREEN_FLASHCARD_SETUP:
        open_flashcard_setup();
        break;
    case UI_RESUME_SCREEN_SEND_PRACTICE:
        open_send_practice(true);
        if (ensure_send_practice_text_buffer()) {
            size_t length = state->send_practice_text_len;
            memcpy(s_send_practice_text, state->send_practice_text, length + 1U);
            s_send_practice_text_len = length;
            prosign_textarea_set_text(objects.txt_send_practice,
                                      s_send_practice_text,
                                      s_send_practice_display_text,
                                      SEND_PRACTICE_TEXT_LIMIT + 1U);
            lv_textarea_set_cursor_pos(objects.txt_send_practice,
                                       LV_TEXTAREA_CURSOR_LAST);
            update_scrollbar(&s_scroll_send_practice);
        }
        break;
    case UI_RESUME_SCREEN_RECEIVE:
        if (state->activity == UI_RESUME_ACTIVITY_RECEIVE_WORDS)
            restore_receive_words(state);
        else
            open_receive_letters();
        break;
    case UI_RESUME_SCREEN_RECEIVE_BOOK:
        open_receive_book();
        break;
    case UI_RESUME_SCREEN_FIST_CHECK:
        open_fist_check();
        break;
    case UI_RESUME_SCREEN_SEND_GAME:
        open_send_game((ui_send_game_mode_t)state->send_game_mode,
                       (state->send_game_flags & UINT8_C(0x01)) != 0U,
                       (state->send_game_flags & UINT8_C(0x02)) != 0U,
                       (state->send_game_flags & UINT8_C(0x04)) != 0U,
                       0U, 0U, 0U,
                       (state->send_game_flags & UINT8_C(0x08)) != 0U);
        break;
    case UI_RESUME_SCREEN_KOCH_GAME:
        start_koch_game(s_koch_lesson_mask);
        break;
    case UI_RESUME_SCREEN_FLASHCARD_GAME: {
        open_flashcard_setup();
        uint16_t mask = state->flashcard_set < 3U ?
            state->flashcard_masks[state->flashcard_set] : 0U;
        if (state->flashcard_set >= 3U || mask != 0U) {
            s_flashcard_set = state->flashcard_set;
            app_ensure_screen(SCREEN_ID_SCR_FLASHCARD_GAME);
            if (isScreenCreated(SCREEN_ID_SCR_FLASHCARD_GAME)) {
                app_load_screen(SCREEN_ID_SCR_FLASHCARD_GAME);
                ui_app_action_event_t action = {
                    .action = UI_APP_ACTION_FLASHCARD_GAME_START,
                    .data.flashcard_game = {
                        .set = state->flashcard_set,
                        .selection_mask = mask,
                    },
                };
                invoke_action(&action);
            }
        }
        break;
    }
    case UI_RESUME_SCREEN_MAIN:
    default:
        app_load_screen(SCREEN_ID_SCR_MENU_MAIN);
        encoder_set_focus(main_encoder_button(s_main_encoder_index));
        break;
    }
    return ESP_OK;
}

esp_err_t ui_app_init(bool startup_animation_enabled, uint8_t color_theme,
                      const ui_copy_call_setup_t *copy_call_setup)
{
    // Called from app_main while holding the display lock.
    // ui_init() creates and loads only the main screen. Other screens are
    // created and initialized on first navigation.
    if (copy_call_setup != NULL) {
        s_copy_call_draft = (copy_call_setup_draft_t){
            .include_us = copy_call_setup->include_us,
            .include_canada = copy_call_setup->include_canada,
            .include_international = copy_call_setup->include_international,
            .show_country = copy_call_setup->show_country,
            .advanced_options = copy_call_setup->advanced_options,
            .us_weight = copy_call_setup->us_weight,
            .canada_weight = copy_call_setup->canada_weight,
            .international_weight = copy_call_setup->international_weight,
            .remembered_weight = {copy_call_setup->remembered_weight[0],
                                  copy_call_setup->remembered_weight[1],
                                  copy_call_setup->remembered_weight[2]},
            .locked_origin = copy_call_setup->locked_origin,
        };
    }
    change_color_theme(color_theme == 1U
                           ? THEME_ID_LIGHT : THEME_ID_DARK);
    ui_color_theme_apply_style_bitmaps();
    ui_init();
    attach_speed_popup_pointer_handlers();
    attach_row_tap_focus_handlers();
    app_ensure_screen(SCREEN_ID_SCR_MENU_MAIN);
    set_battery_percent_unknown_all_screens();
    ui_startup_animation_prepare(startup_animation_enabled);
    ESP_LOGI(TAG, "EEZ Studio UI initialized (%dx%d, %d screens)",
             LV_HOR_RES, LV_VER_RES, _SCREEN_ID_LAST);
    lv_timer_create(clock_timer_cb, 10000, NULL);
    update_time_label();
    return ESP_OK;
}

esp_err_t ui_app_change_color_theme(uint32_t theme_id)
{
    if (theme_id != THEME_ID_DARK && theme_id != THEME_ID_LIGHT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_active_screen != SCREEN_ID_SCR_SETTINGS_APPEARANCE ||
        !isScreenCreated(SCREEN_ID_SCR_SETTINGS_APPEARANCE) ||
        lv_screen_active() != objects.scr_settings_appearance) {
        return ESP_ERR_INVALID_STATE;
    }
    if (active_theme_index == theme_id) {
        return ESP_OK;
    }

    // Generated EEZ styles are recolored first, while every built screen is
    // still valid. The appearance screen remains live throughout the switch.
    change_color_theme(theme_id);
    ui_color_theme_apply_style_bitmaps();
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_appearance),
                            SCREEN_FAMILY_SETTINGS, "APPEARANCE");
    ui_color_theme_apply_screen_bitmaps(SCREEN_ID_SCR_SETTINGS_APPEARANCE);

    lv_display_t *display = lv_display_get_default();
    lv_theme_t *theme = lv_theme_default_init(
        display, ui_palette_color(COLOR_ID_YELLOW),
        ui_palette_color(COLOR_ID_BLUE), false, LV_FONT_DEFAULT);
    if (theme == NULL) {
        return ESP_ERR_NO_MEM;
    }
    lv_display_set_theme(display, theme);

    for (int screen_id = _SCREEN_ID_FIRST; screen_id <= _SCREEN_ID_LAST; screen_id++) {
        if ((enum ScreensEnum)screen_id != SCREEN_ID_SCR_SETTINGS_APPEARANCE) {
            (void)ui_app_request_screen_teardown((enum ScreensEnum)screen_id);
        }
    }
    return ESP_OK;
}

// The theme switch shows the active color theme: unchecked with the moon
// for Dark, checked with the sun for Light (UI-FR-226). The switch is
// CHECKABLE like every EEZ switch, so a tap toggles CHECKED before
// VALUE_CHANGED; this function then sets CHECKED, the icon and the text
// from the active theme, so the switch never shows a theme that is not active.
static void appearance_render(uint32_t theme)
{
    const bool light = theme == THEME_ID_LIGHT;

    if (objects.swt_switch_theme != NULL) {
        if (light) lv_obj_add_state(objects.swt_switch_theme, LV_STATE_CHECKED);
        else lv_obj_remove_state(objects.swt_switch_theme, LV_STATE_CHECKED);
    }
    if (objects.img_theme != NULL) {
        lv_image_set_src(objects.img_theme,
                         light ? &img_icon_sun_dark : &img_icon_moon_stars);
    }
    if (objects.lbl_theme != NULL) {
        lv_label_set_text_static(objects.lbl_theme, light ? "Light" : "Dark");
    }
}

static void render_settings_appearance_model(const ui_settings_model_t *model)
{
    if (model == NULL || model->row_count < 2U ||
        objects.ctn_widgets_list_settings_appearance == NULL) return;

    clear_settings_rows();
    bind_static_checked_row(&model->rows[0], objects.pnl_switch_theme,
                            objects.swt_switch_theme);
    bind_static_checked_row(&model->rows[1], objects.pnl_switch_startup_animation,
                            objects.swt_switch_startup_animation);
    // The active theme, not the draft, decides the switch (UI-FR-226).
    appearance_render(active_theme_index);

    if (s_settings_encoder_index >= s_setting_row_count) s_settings_encoder_index = 0;
    if (s_setting_row_count > 0U) encoder_set_focus(settings_focus_current());
    update_scrollbar(&s_scroll_settings_appearance);
}

// A tap (LVGL toggles the CHECKABLE switch) and the encoder
// (handle_settings_encoder() toggles CHECKED) both send VALUE_CHANGED; the
// switch then asks for the theme it shows.
static void appearance_theme_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }
    uint32_t theme_id =
        lv_obj_has_state(lv_event_get_target_obj(event), LV_STATE_CHECKED)
            ? THEME_ID_LIGHT
            : THEME_ID_DARK;

    esp_err_t ret = ui_app_change_color_theme(theme_id);
    // On failure the switch returns to the theme that is still active.
    appearance_render(active_theme_index);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Unable to apply color theme %lu (%s)",
                 (unsigned long)theme_id, esp_err_to_name(ret));
        return;
    }

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_SETTINGS_VALUE_CHANGED,
        .data = {
            .setting = {
                .row_id = UI_SETTINGS_ROW_COLOR_THEME,
                .value = (int32_t)theme_id,
            },
        },
    };
    invoke_action(&action);
}

static void appearance_cancel_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (active_theme_index != s_appearance_open_theme) {
        esp_err_t ret = ui_app_change_color_theme(s_appearance_open_theme);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Unable to restore opening color theme (%s)",
                     esp_err_to_name(ret));
            return;
        }
        appearance_render(s_appearance_open_theme);
    }
    invoke_simple_action(UI_APP_ACTION_SETTINGS_CANCEL);
}

void ui_app_set_resume_cover(bool visible)
{
    if (visible) {
        if (s_resume_cover != NULL) return;
        s_resume_cover = lv_obj_create(lv_layer_top());
        if (s_resume_cover == NULL) return;
        lv_obj_remove_style_all(s_resume_cover);
        lv_obj_set_pos(s_resume_cover, 0, 0);
        lv_obj_set_size(s_resume_cover, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(s_resume_cover, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_resume_cover, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_resume_cover, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(s_resume_cover, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_move_foreground(s_resume_cover);
        lv_obj_invalidate(s_resume_cover);
        return;
    }

    if (s_resume_cover != NULL) {
        lv_obj_delete(s_resume_cover);
        s_resume_cover = NULL;
        lv_obj_t *screen = lv_screen_active();
        if (screen != NULL) lv_obj_invalidate(screen);
        lv_refr_now(lv_display_get_default());
    }
}

static void settings_cancel_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SETTINGS_CANCEL);
    }
}

static void settings_save_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_SETTINGS_SAVE);
    }
}

static void wifi_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        prepare_settings_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void wifi_switch_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    lv_obj_t *switch_obj = lv_event_get_target_obj(event);
    bool enabled = switch_obj != NULL &&
                   lv_obj_has_state(switch_obj, LV_STATE_CHECKED);
    s_wifi_model.enabled = enabled;
    if (!enabled) {
        s_wifi_model.network_count = 0;
        s_wifi_page_index = 0;
    }
    render_wifi_networks_screen(NULL);

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_WIFI_SET_ENABLED,
        .data = {
            .wifi_enabled = enabled,
        },
    };
    invoke_action(&action);
}

static void wifi_rescan_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_WIFI_REFRESH);
    }
}

static void wifi_row_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    size_t row = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (row >= 5U || !s_wifi_model.enabled || !s_wifi_model.backend_available) {
        return;
    }

    uint8_t index = (uint8_t)(s_wifi_page_index * 5U + row);
    if (index >= s_wifi_model.network_count) {
        return;
    }
    ui_wifi_network_t *network = &s_wifi_model.networks[index];

    // Long press on a saved network reveals its in-row forget button (and
    // hides the status label, whose text no longer applies once forgotten).
    if (code == LV_EVENT_LONG_PRESSED) {
        s_wifi_row_suppress_click = true;
        if (!network->saved) {
            return;
        }
        bool was_open = s_wifi_forget_row == (int8_t)row;
        wifi_render_rows(); // hides all forget buttons, restores statuses
        if (!was_open) {
            set_hidden(wifi_forget_button((uint8_t)row), false);
            set_hidden(wifi_status_container((uint8_t)row), true);
            s_wifi_forget_row = (int8_t)row;
        }
        return;
    }

    if (code != LV_EVENT_CLICKED) {
        return;
    }
    if (s_wifi_row_suppress_click) {
        s_wifi_row_suppress_click = false;
        return;
    }
    // Clicks on the revealed forget button bubble here too; its own
    // callback handles them.
    if (lv_event_get_target_obj(event) == wifi_forget_button((uint8_t)row)) {
        return;
    }
    // A tap on a row with the forget button open just dismisses it.
    if (s_wifi_forget_row >= 0) {
        wifi_render_rows();
        return;
    }

    // Placeholder rows ("No networks found", hidden SSIDs) are not selectable.
    if (network->ssid[0] == '\0' || network->ssid[0] == '<' ||
        strcmp(network->ssid, "No networks found") == 0) {
        return;
    }

    // The connected network's row opens its details screen.
    if (network->connected) {
        open_wifi_details_screen();
        return;
    }

    // Saved network: connect with the stored credential, phone-style. The
    // password screen only appears if the credential is rejected.
    if (network->saved) {
        strlcpy(s_wifi_selected_ssid, network->ssid,
                sizeof(s_wifi_selected_ssid));
        s_wifi_ui_attempt_active = true;
        strlcpy(network->status, "Connecting...", sizeof(network->status));
        wifi_render_rows();

        ui_app_action_event_t action = {
            .action = UI_APP_ACTION_WIFI_CONNECT_SAVED,
        };
        strlcpy(action.data.wifi_connect.ssid, network->ssid,
                sizeof(action.data.wifi_connect.ssid));
        invoke_action(&action);
        return;
    }

    open_wifi_security_screen(network->ssid);
}

static void wifi_forget_btn_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    size_t row = (size_t)(uintptr_t)lv_event_get_user_data(event);
    uint8_t index = (uint8_t)(s_wifi_page_index * 5U + row);
    if (row >= 5U || index >= s_wifi_model.network_count) {
        wifi_hide_forget_buttons();
        return;
    }

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_WIFI_FORGET,
    };
    strlcpy(action.data.wifi_connect.ssid, s_wifi_model.networks[index].ssid,
            sizeof(action.data.wifi_connect.ssid));
    invoke_action(&action);
    // Optimistic local update; the authoritative model event follows.
    s_wifi_model.networks[index].saved = false;
    if (!s_wifi_model.networks[index].connected) {
        int percent = 2 * ((int)s_wifi_model.networks[index].rssi + 100);
        percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
        snprintf(s_wifi_model.networks[index].status,
                 sizeof(s_wifi_model.networks[index].status), "%d%%",
                 percent);
    }
    wifi_render_rows();
}

static void wifi_show_password_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    lv_obj_t *button = lv_event_get_target_obj(event);
    lv_obj_t *txt = objects.txt_entry_wifi_password;
    if (button == NULL || txt == NULL) {
        return;
    }
    // Checked (open eye) = password revealed; stl_button_eye swaps the icon.
    lv_textarea_set_password_mode(txt,
                                  !lv_obj_has_state(button, LV_STATE_CHECKED));
}

static void wifi_connect_btn_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        wifi_connect_submit();
    }
}

static void wifi_security_dropdown_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED ||
        objects.ddn_wifi_security == NULL) {
        return;
    }

    s_wifi_security_type = (ui_wifi_security_t)lv_dropdown_get_selected(
        objects.ddn_wifi_security);
    wifi_security_hide_keyboard();
}

static void wifi_eap_dropdown_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }
    wifi_security_hide_keyboard();
    // The keyboard's bound textarea persists across the method switch. Returning
    // to PEAP from TLS otherwise leaves it on the cert-password field, so the
    // next keystroke lands in Password instead of Identity. Reset focus and
    // rebind to the Identity field (the first field of both enterprise methods).
    s_wifi_active_field = WIFI_SECURITY_FIELD_NONE;
    if (objects.kbr_wifi_keyboard != NULL &&
        objects.txt_entry_wifi_identity != NULL) {
        lv_keyboard_set_textarea(objects.kbr_wifi_keyboard,
                                 objects.txt_entry_wifi_identity);
    }
}

static const char *const k_wifi_ca_exts[] = {
    ".cer", ".crt", ".pem", NULL
};
// PKCS#12 containers hold the client certificate AND its private key.
static const char *const k_wifi_pfx_exts[] = { ".pfx", NULL };

// Picker result for the Server CA Certificate dropdown. Returns to the
// security screen via app_load_screen (NOT open_wifi_security_screen, which
// would wipe the entered identity/password).
static void wifi_ca_picked_cb(const char *path)
{
    if (path == NULL) {
        // Cancelled: leave Pick-from-File so gating reflects reality.
        s_wifi_ca_state = UI_WIFI_CA_STATE_NONE;
        s_wifi_ca_path[0] = '\0';
        s_wifi_ca_name[0] = '\0';
        if (objects.ddn_wifi_server_ca != NULL) {
            lv_dropdown_set_selected(objects.ddn_wifi_server_ca,
                                     UI_WIFI_CA_ACCEPT_RUNTIME);
        }
        app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY);
        wifi_security_apply_layout(false, false);
        return;
    }

    s_wifi_ca_state = UI_WIFI_CA_STATE_SELECTED;
    s_wifi_ca_path[0] = '\0';
    s_wifi_ca_error[0] = '\0';
    const char *base = strrchr(path, '/');
    strlcpy(s_wifi_ca_name, base != NULL ? base + 1 : path,
            sizeof(s_wifi_ca_name));

    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY);
    wifi_security_apply_layout(false, false);

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_CA_VALIDATE;
    strlcpy(action.data.wifi_ca_validate.path, path,
            sizeof(action.data.wifi_ca_validate.path));
    invoke_action(&action);
}

static void wifi_ca_dropdown_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) {
        return;
    }
    if (wifi_security_selected_ca() == UI_WIFI_CA_PICK_FILE) {
        file_manager_open_picker("/sdcard", k_wifi_ca_exts,
                                 wifi_ca_picked_cb);
        return;
    }
    s_wifi_ca_state = UI_WIFI_CA_STATE_NONE;
    s_wifi_ca_path[0] = '\0';
    s_wifi_ca_name[0] = '\0';
    wifi_security_apply_layout(false, false);
}

// --- EAP-TLS client identity (pnl_user_certificate) --------------------------

// Abandon a pending certificate-password entry. The typed container password is
// wiped from the text area, not merely hidden (S5-FR-019).
static void wifi_pfx_cancel_password(void)
{
    wifi_pfx_set_password_pending(false);
    if (objects.txt_entry_wifi_password != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_password, "");
    }
    wifi_security_hide_keyboard();
}

// The user finished typing the .pfx password: hand path + password + SSID to the
// worker. The identity slot is derived from the SSID by the credential store,
// so the UI never picks one.
static void wifi_pfx_submit_password(void)
{
    if (!s_wifi_pfx_await_password || s_wifi_pfx_path[0] == '\0') {
        return;
    }

    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_PFX_IMPORT;
    strlcpy(action.data.wifi_pfx_import.path, s_wifi_pfx_path,
            sizeof(action.data.wifi_pfx_import.path));
    strlcpy(action.data.wifi_pfx_import.ssid, s_wifi_selected_ssid,
            sizeof(action.data.wifi_pfx_import.ssid));
    if (objects.txt_entry_wifi_password != NULL) {
        const char *pw = lv_textarea_get_text(
            objects.txt_entry_wifi_password);
        // An empty container password is legal, so it is passed through rather
        // than rejected.
        strlcpy(action.data.wifi_pfx_import.password, pw != NULL ? pw : "",
                sizeof(action.data.wifi_pfx_import.password));
    }

    wifi_pfx_set_password_pending(false);
    s_wifi_pfx_state = UI_WIFI_CA_STATE_VALIDATING;

    invoke_action(&action);
    // The container password exists nowhere on this screen after this point.
    memset(&action, 0, sizeof(action));
    if (objects.txt_entry_wifi_password != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_password, "");
    }

    wifi_security_hide_keyboard();
    wifi_security_apply_layout(false, false);
    wifi_security_update_connect_enabled();
}

static void wifi_pfx_picked_cb(const char *path)
{
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY);

    if (path == NULL) {
        // Cancelled: no certificate selected, nothing to import.
        s_wifi_pfx_state = UI_WIFI_CA_STATE_NONE;
        s_wifi_pfx_path[0] = '\0';
        s_wifi_pfx_name[0] = '\0';
        wifi_pfx_set_password_pending(false);
        wifi_security_apply_layout(false, false); // restores certificate prompt
        wifi_security_update_connect_enabled();
        return;
    }

    s_wifi_pfx_state = UI_WIFI_CA_STATE_SELECTED;
    s_wifi_pfx_error[0] = '\0';
    strlcpy(s_wifi_pfx_path, path, sizeof(s_wifi_pfx_path));
    const char *base = strrchr(path, '/');
    strlcpy(s_wifi_pfx_name, base != NULL ? base + 1 : path,
            sizeof(s_wifi_pfx_name));

    // The container is encrypted, so nothing can be parsed until the user
    // supplies its password: raise the password row and open the keyboard.
    wifi_pfx_set_password_pending(true);
    if (objects.txt_entry_wifi_password != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_password, "");
    }
    wifi_security_apply_layout(false, false);
    wifi_security_show_keyboard(WIFI_SECURITY_FIELD_PASSWORD);
    wifi_security_update_connect_enabled();
}

static void wifi_user_cert_pick_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    file_manager_open_picker("/sdcard", k_wifi_pfx_exts,
                             wifi_pfx_picked_cb);
}

static void wifi_security_text_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_obj_t *target = lv_event_get_target_obj(event);

    if (code == LV_EVENT_CLICKED || code == LV_EVENT_FOCUSED) {
        if (target == objects.txt_entry_wifi_identity) {
            wifi_security_show_keyboard(WIFI_SECURITY_FIELD_USERNAME);
        } else if (target == objects.txt_entry_wifi_password) {
            wifi_security_show_keyboard(WIFI_SECURITY_FIELD_PASSWORD);
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        wifi_security_update_connect_enabled();
    }
}

static void wifi_keyboard_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY) {
        if (s_wifi_pfx_await_password) {
            // The keyboard's confirm key is what commits the .pfx password and
            // launches the import (S5-FR-074).
            wifi_pfx_submit_password();
        } else {
            // Confirmation completes the current field entry for Personal,
            // PEAP, and TLS. PEAP's left/right keys remain available when the
            // user wants to move directly between Identity and Password.
            wifi_security_hide_keyboard();
        }
    } else if (code == LV_EVENT_CANCEL) {
        if (s_wifi_pfx_await_password) {
            // Backing out of the password leaves no certificate selected: the
            // container cannot be opened without it.
            wifi_pfx_cancel_password();
            s_wifi_pfx_state = UI_WIFI_CA_STATE_NONE;
            s_wifi_pfx_path[0] = '\0';
            s_wifi_pfx_name[0] = '\0';
            wifi_security_apply_layout(false, false); // restores certificate prompt
            wifi_security_update_connect_enabled();
        } else {
            wifi_security_hide_keyboard();
        }
    } else if (code == LV_EVENT_VALUE_CHANGED) {
        lv_obj_t *keyboard = lv_event_get_current_target_obj(event);
        if (keyboard == NULL) {
            keyboard = lv_event_get_target_obj(event);
        }
        if (keyboard == NULL) {
            return;
        }
        uint32_t button_id = lv_keyboard_get_selected_button(keyboard);
        if (button_id == LV_BUTTONMATRIX_BUTTON_NONE) {
            return;
        }
        const char *key_text = lv_keyboard_get_button_text(keyboard, button_id);
        (void)wifi_security_handle_keyboard_nav_key(key_text);
    }
}

static void wifi_conn_close_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    // Failure acknowledged: back to the entry layout for a retry.
    set_hidden(objects.pnl_status, true);
    set_hidden(objects.btn_close, true);
}

// Accept-at-Runtime: the user accepted the reviewed server certificate. Pin it
// and connect for real; the panel switches to the connecting state and the
// normal connection-status events take over from here (S5-FR-077/078).
static void wifi_cert_accept_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_CERT_ACCEPT;
    invoke_action(&action);

    // The review decision is complete. Return to the security layout and use
    // its disabled CONNECTING button plus spinner for the pin-enforced retry.
    set_hidden(objects.pnl_status, true);
    set_hidden(objects.btn_accept, true);
    set_hidden(objects.btn_reject, true);
    s_wifi_ui_attempt_active = true;
    wifi_security_set_connecting(true);
    wifi_conn_anim_stop();
}

// Reject: discard the certificate, no connection. The certificate cannot be
// trusted, so there is nothing to fall back to (S5-FR-077).
static void wifi_cert_reject_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    ui_app_action_event_t action;
    memset(&action, 0, sizeof(action));
    action.action = UI_APP_ACTION_WIFI_CERT_REJECT;
    invoke_action(&action);

    set_hidden(objects.pnl_status, true);
    set_hidden(objects.btn_accept, true);
    set_hidden(objects.btn_reject, true);
    wifi_security_set_connecting(false);
    if (objects.lbl_message != NULL) {
        lv_label_set_text(objects.lbl_message,
                          "Wi-Fi connection is not possible because the "
                          "authentication server certificate was rejected.");
    }
}

static void wifi_security_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (objects.txt_entry_wifi_password != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_password, "");
    }
    if (objects.txt_entry_wifi_identity != NULL) {
        lv_textarea_set_text(objects.txt_entry_wifi_identity, "");
    }
    wifi_security_hide_keyboard();
    render_wifi_networks_screen(NULL);
    app_load_screen(SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS);
    wifi_rescan_timer_start();
}

// Clicks on a Wi-Fi row land on its child widgets (labels, icon, containers);
// bubble them up so the panel's CLICKED callback sees every tap on the row.
static void wifi_enable_row_click_bubbling(lv_obj_t *panel)
{
    if (panel == NULL) {
        return;
    }
    uint32_t child_count = lv_obj_get_child_count(panel);
    for (uint32_t c = 0; c < child_count; c++) {
        lv_obj_t *child = lv_obj_get_child(panel, c);
        lv_obj_add_flag(child, LV_OBJ_FLAG_EVENT_BUBBLE);
        uint32_t grandchild_count = lv_obj_get_child_count(child);
        for (uint32_t g = 0; g < grandchild_count; g++) {
            lv_obj_add_flag(lv_obj_get_child(child, g),
                            LV_OBJ_FLAG_EVENT_BUBBLE);
        }
    }
}

static void game_setup_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        game_setup_kind_t old_kind = s_game_setup_kind;
        if (old_kind == GAME_SETUP_RECEIVE_WORDS) {
            save_receive_words_setup_state();
        }
        stop_active_exercise();
        clear_game_setup_rows();
        s_game_setup_kind = GAME_SETUP_NONE;
        if (old_kind == GAME_SETUP_COPY_CALL) {
            prepare_send_submenu();
        } else {
            prepare_receive_submenu();
        }
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
    }
}

static void copy_call_control_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_CLICKED) return;

    lv_obj_t *control = lv_event_get_target_obj(event);
    for (uint8_t origin = 0U; origin < COPY_CALL_ORIGIN_COUNT; ++origin) {
        if (control == copy_call_lock_button(origin)) {
            copy_call_weights_t model = copy_call_weight_model();
            if (!copy_call_weights_toggle_lock(&model, origin)) {
                if (model.locked_origin == (int8_t)origin)
                    lv_obj_add_state(control, LV_STATE_CHECKED);
                else
                    lv_obj_remove_state(control, LV_STATE_CHECKED);
            }
            copy_call_store_weight_model(&model);
            copy_call_render_weights();
            copy_call_build_focus_order(control);
            return;
        }
        if (control != copy_call_slider(origin)) continue;
        copy_call_weights_t model = copy_call_weight_model();
        if (copy_call_weights_adjust(&model, origin,
                                     (uint8_t)lv_slider_get_value(control))) {
            copy_call_store_weight_model(&model);
            copy_call_render_weights();
        }
        copy_call_build_focus_order(control);
        return;
    }

    bool checked = lv_obj_has_state(control, LV_STATE_CHECKED);
    for (uint8_t origin = 0U; origin < COPY_CALL_ORIGIN_COUNT; ++origin) {
        if (control != copy_call_checkbox(origin)) continue;
        copy_call_weights_t model = copy_call_weight_model();
        if (!copy_call_weights_set_enabled(&model, origin, checked)) {
            checked = model.enabled[origin];
            if (checked) lv_obj_add_state(control, LV_STATE_CHECKED);
            else lv_obj_remove_state(control, LV_STATE_CHECKED);
        }
        copy_call_store_weight_model(&model);
        s_copy_call_draft.include_us = model.enabled[0];
        s_copy_call_draft.include_canada = model.enabled[1];
        s_copy_call_draft.include_international = model.enabled[2];
        copy_call_render_weights();
        copy_call_build_focus_order(control);
        update_scrollbar(&s_scroll_callsign_game_setup);
        return;
    }

    if (control == s_copy_call_show_info_checkbox) s_copy_call_draft.show_country = checked;
    else if (control == objects.swt_advanced_options_callsign_game_setup) {
        s_copy_call_draft.advanced_options = checked;
        copy_call_set_advanced_visible(checked);
        return;
    }

    copy_call_build_focus_order(control);
}

static void game_setup_start_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    if (s_game_setup_kind == GAME_SETUP_COPY_CALL) {
        open_send_game(UI_SEND_GAME_COPY_CALL,
                       s_copy_call_draft.include_us,
                       s_copy_call_draft.include_canada,
                       s_copy_call_draft.include_international,
                       s_copy_call_draft.us_weight,
                       s_copy_call_draft.canada_weight,
                       s_copy_call_draft.international_weight,
                       s_copy_call_draft.show_country);
        clear_game_setup_rows();
        s_game_setup_kind = GAME_SETUP_NONE;
        return;
    }

    if (s_game_setup_kind != GAME_SETUP_RECEIVE_WORDS) {
        ESP_LOGW(TAG, "Start pressed without an active setup kind");
        return;
    }

    save_receive_words_setup_state();

    app_ensure_screen(SCREEN_ID_SCR_RECEIVE);
    if (!isScreenCreated(SCREEN_ID_SCR_RECEIVE)) {
        ESP_LOGE(TAG, "Cannot start Receive Words: screen creation failed");
        return;
    }
    receive_reset_pages();
    configure_receive_words_controls();
    if (objects.wgt_title_bar_receive__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_receive__lbl_title, "WORDS");
    }

    set_hidden(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls, true);
    app_load_screen(SCREEN_ID_SCR_RECEIVE);

    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_WORDS_START,
        .data = {
            .receive_words = {
                .list_index = (uint8_t)s_receive_words_list_index,
                .sender_key = (ui_receive_words_key_t)s_receive_words_key_index,
                .sender_skill = (ui_receive_words_skill_t)s_receive_words_skill_index,
                .duration_minutes = s_receive_words_duration_min,
                .recognition_time_s = s_receive_words_recognition_s,
                .explain_abbreviations = s_receive_words_explain_abbreviations,
                .say_before = false,
                .say_after = true,
            },
        },
    };
    invoke_action(&action);
}

// ---------------------------------------------------------------------------
// Per-screen teardown (ADR 0004). destroyScreen() in ui_screen_compat.h owns
// the generated half; this file owns the hand-written state that points into
// a screen. tests/test_screen_teardown.py keeps the two in step.
// ---------------------------------------------------------------------------

static void stop_screen_timer(lv_timer_t **timer)
{
    if (*timer != NULL) {
        lv_timer_delete(*timer);
        *timer = NULL;
    }
}

static bool obj_on_screen(const lv_obj_t *obj, const lv_obj_t *screen)
{
    return obj != NULL && screen != NULL && lv_obj_get_screen(obj) == screen;
}

#define FORGET_ON_SCREEN(ptr, screen) do { \
    if (obj_on_screen((ptr), (screen))) (ptr) = NULL; \
} while (0)

// Keep the binding's configuration (callbacks, hide_when_unused); a rebuild
// re-runs configure_scrollbar_binding() from initialize_lazy_screen().
static void release_scrollbar_binding(ui_scrollbar_binding_t *bar)
{
    bar->content = NULL;
    bar->container = NULL;
    bar->page_up = NULL;
    bar->page_down = NULL;
    bar->track = NULL;
    bar->knob = NULL;
    bar->drag_pointer_offset_y = 0;
    bar->knob_pause_active = false;
}

static bool setting_rows_on_screen(const lv_obj_t *screen)
{
    for (uint8_t i = 0; i < s_setting_row_count && i < UI_SETTINGS_MAX_ROWS; i++) {
        if (obj_on_screen(s_setting_rows[i].row, screen) ||
            obj_on_screen(s_setting_rows[i].value, screen)) {
            return true;
        }
    }
    return false;
}

static bool game_setup_rows_on_screen(const lv_obj_t *screen)
{
    for (uint8_t i = 0; i < s_game_setup_row_count &&
                        i < sizeof(s_game_setup_rows) / sizeof(s_game_setup_rows[0]); i++) {
        if (obj_on_screen(s_game_setup_rows[i], screen) ||
            obj_on_screen(s_game_setup_controls[i], screen)) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// QSO Practice Setup and Game screens (work/ideas/online-qso/spec.md QG-1..QG-16).
// Geometry belongs to EEZ and ui/contracts/screens/qso-practice*.json; this code
// only binds values, events and virtual log paging.

enum {
    QSO_LOG_ROWS_PER_PAGE = 4,
    QSO_LOG_ROWS_MAX = 100,      // QG-15
};

static qso_game_settings_t s_qso_setup;
static bool s_qso_setup_valid = false;
EXT_RAM_BSS_ATTR static ui_qso_log_row_t s_qso_log[QSO_LOG_ROWS_MAX];
static uint16_t s_qso_log_count = 0;
static uint8_t s_qso_log_page = 0;
static ui_qso_view_t s_qso_view;
// The score tile colors as EEZ created them (its local styles), read when the
// screen is built; a theme change rebuilds the screen, so they stay current.
static struct {
    lv_color_t bg;
    lv_color_t border;
} s_qso_score_design;
static bool s_qso_score_success = false;
// QG-90..QG-93: the title-bar Pause, the Wrench panel and its Mute. The
// worker's session follows them through UI_APP_ACTION_QSO_LIVE.
static bool s_qso_paused = false;
static bool s_qso_settings_open = false;
static bool s_qso_muted = false;
// The panel was opened over a pause: Mute starts selected there and closing
// restores the session's Mute from before (QG-91).
static bool s_qso_settings_over_pause = false;
static bool s_qso_muted_before_settings = false;
static bool s_qso_live_publish_valid = false;
static uint32_t s_qso_live_publish_tick = 0;
// QG-13A: the sending field shows the engine's history from this offset, so
// that it can clear before a unit that would need a third line.
static size_t s_qso_sending_offset = 0;
static char s_qso_sending_shown[UI_QSO_SENDING_LEN];
EXT_RAM_BSS_ATTR static char s_qso_sending_markup[UI_QSO_SENDING_LEN * 4];
EXT_RAM_BSS_ATTR static char s_qso_sending_display[UI_QSO_SENDING_LEN * 4];
typedef enum {
    QSO_SETUP_FIELD_MIN = 0,
    QSO_SETUP_FIELD_MAX,
    QSO_SETUP_FIELD_CALLERS,
} qso_setup_field_t;

#define QSO_SETUP_STEP(field, delta) ((void *)(intptr_t)((int)(field) * 4 + 2 + (delta)))

static void qso_setup_render(void)
{
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME_SETUP)) return;
    const qso_game_settings_t *s = &s_qso_setup;
    bool activator = s->role == QSO_GAME_ROLE_ACTIVATOR;
    lv_dropdown_set_selected(objects.ddn_qso_category, (uint32_t)s->qso_type);
    if (activator) lv_obj_add_state(objects.swt_switch_role, LV_STATE_CHECKED);
    else lv_obj_remove_state(objects.swt_switch_role, LV_STATE_CHECKED);
    lv_label_set_text_static(objects.lbl_role, activator ? "Activator" : "Hunter");
    // LVGL does not pass the switch's CHECKED state to its children, so EEZ
    // cannot style them for it. Checked (Activator) sits on the yellow track:
    // the dark icon and text_on_accent, the color of the checked knob.
    // Unchecked keeps stl_label_base's text_primary; the Light track is light,
    // so the icon is dark there, as on the title bars (UI-FR-224).
    if (activator) {
        lv_image_set_src(objects.img_role, &img_icon_title_send_dark);
        lv_obj_set_style_text_color(objects.lbl_role, ui_palette_color(COLOR_ID_TEXT_ON_ACCENT),
                                    LV_PART_MAIN | LV_STATE_DEFAULT);
    } else {
        lv_image_set_src(objects.img_role, ui_color_theme_is_light() ?
                                           &img_icon_title_receive_dark :
                                           &img_icon_title_receive);
        lv_obj_remove_local_style_prop(objects.lbl_role, LV_STYLE_TEXT_COLOR,
                                       LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    lv_label_set_text_fmt(objects.lbl_value_qso_game_minimum_speed, "%u", (unsigned)s->min_wpm);
    lv_label_set_text_fmt(objects.lbl_value_qso_game_maximum_speed, "%u", (unsigned)s->max_wpm);
    lv_label_set_text_fmt(objects.lbl_value_qso_game_setup_active_callers, "%u",
                          (unsigned)s->active_callers);
    // The same on/off values as the Wrench panel's checkboxes (QG-91).
    lv_obj_set_state(objects.swt_qrn_qso_game_setup, LV_STATE_CHECKED, s->qrn);
    lv_obj_set_state(objects.swt_qrm_qso_game_setup, LV_STATE_CHECKED, s->qrm);
    lv_obj_set_state(objects.swt_qsb_qso_game_setup, LV_STATE_CHECKED, s->qsb);
}

static void qso_setup_collect(void)
{
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME_SETUP)) return;
    s_qso_setup.qso_type = QSO_GAME_TYPE_POTA;  // the only V1 profile
    s_qso_setup.role = lv_obj_has_state(objects.swt_switch_role, LV_STATE_CHECKED) ?
                       QSO_GAME_ROLE_ACTIVATOR : QSO_GAME_ROLE_HUNTER;
    s_qso_setup.qrn = lv_obj_has_state(objects.swt_qrn_qso_game_setup, LV_STATE_CHECKED);
    s_qso_setup.qrm = lv_obj_has_state(objects.swt_qrm_qso_game_setup, LV_STATE_CHECKED);
    s_qso_setup.qsb = lv_obj_has_state(objects.swt_qsb_qso_game_setup, LV_STATE_CHECKED);
}

static void qso_setup_step_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    int code = (int)(intptr_t)lv_event_get_user_data(event);
    qso_setup_field_t field = (qso_setup_field_t)(code / 4);
    int delta = code % 4 - 2;
    qso_setup_collect();
    switch (field) {
    case QSO_SETUP_FIELD_MIN:
        qso_game_settings_set_min_wpm(&s_qso_setup, (int)s_qso_setup.min_wpm + delta);
        break;
    case QSO_SETUP_FIELD_MAX:
        qso_game_settings_set_max_wpm(&s_qso_setup, (int)s_qso_setup.max_wpm + delta);
        break;
    case QSO_SETUP_FIELD_CALLERS:
    default:
        qso_game_settings_set_active_callers(&s_qso_setup,
                                             (int)s_qso_setup.active_callers + delta);
        break;
    }
    qso_setup_render();
}

// The role switch is CHECKABLE (UI-FR-237): a tap toggles CHECKED and sends
// VALUE_CHANGED, and the role is the one the switch then shows.
static void qso_setup_role_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    qso_setup_collect();
    qso_setup_render();
}

static void qso_live_publish(bool save, bool force);
static void qso_settings_collect(void);
static void qso_settings_set_open(bool open);

static void open_qso_game_setup(void)
{
    // Leaving with the Wrench panel open keeps its values, as closing it
    // would (QG-91).
    if (s_qso_settings_open) {
        qso_settings_collect();
        s_qso_settings_open = false;
        qso_live_publish(true, true);
    }
    invoke_simple_action(UI_APP_ACTION_QSO_GAME_STOP);
    stop_active_exercise();
    app_ensure_screen(SCREEN_ID_SCR_QSO_GAME_SETUP);
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME_SETUP)) {
        ESP_LOGE(TAG, "Cannot open QSO Practice setup: screen creation failed");
        return;
    }
    if (!s_qso_setup_valid) qso_game_settings_defaults(&s_qso_setup);
    qso_setup_render();
    // The worker reads NVS and answers with UI_EVENT_QSO_SETUP_MODEL (QG-3).
    invoke_simple_action(UI_APP_ACTION_QSO_SETUP_OPEN);
    lv_obj_scroll_to_y(objects.ctn_widgets_list_settings_qso_game_setup, 0, LV_ANIM_OFF);
    update_scrollbar(&s_scroll_qso_game_setup);
    app_load_screen(SCREEN_ID_SCR_QSO_GAME_SETUP);
}

static void qso_setup_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    qso_setup_collect();
    ui_app_action_event_t action = { .action = UI_APP_ACTION_QSO_SETUP_SAVE };
    action.data.qso_setup = s_qso_setup;
    invoke_action(&action);
    prepare_send_submenu();
    app_load_screen(SCREEN_ID_SCR_MENU_SUB);
}

// --- Game screen

static int32_t qso_log_virtual_max(void)
{
    if (s_qso_log_count == 0U) return 0;
    return (int32_t)((s_qso_log_count - 1U) / QSO_LOG_ROWS_PER_PAGE);
}

static int32_t qso_log_virtual_pos(void)
{
    return (int32_t)s_qso_log_page;
}

static void qso_log_render(void)
{
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME)) return;
    struct {
        lv_obj_t *row, *time, *call, *sent, *received, *state, *comment;
    } const rows[QSO_LOG_ROWS_PER_PAGE] = {
        { objects.wgt_qso_game_log_entry_1, objects.wgt_qso_game_log_entry_1__lbl_log_entry_time,
          objects.wgt_qso_game_log_entry_1__lbl_log_entry_callsign,
          objects.wgt_qso_game_log_entry_1__lbl_log_entry_rst_sent,
          objects.wgt_qso_game_log_entry_1__lbl_log_entry_rst_received,
          objects.wgt_qso_game_log_entry_1__lbl_log_entry_state,
          objects.wgt_qso_game_log_entry_1__lbl_log_entry_comment },
        { objects.wgt_qso_game_log_entry_2, objects.wgt_qso_game_log_entry_2__lbl_log_entry_time,
          objects.wgt_qso_game_log_entry_2__lbl_log_entry_callsign,
          objects.wgt_qso_game_log_entry_2__lbl_log_entry_rst_sent,
          objects.wgt_qso_game_log_entry_2__lbl_log_entry_rst_received,
          objects.wgt_qso_game_log_entry_2__lbl_log_entry_state,
          objects.wgt_qso_game_log_entry_2__lbl_log_entry_comment },
        { objects.wgt_qso_game_log_entry_3, objects.wgt_qso_game_log_entry_3__lbl_log_entry_time,
          objects.wgt_qso_game_log_entry_3__lbl_log_entry_callsign,
          objects.wgt_qso_game_log_entry_3__lbl_log_entry_rst_sent,
          objects.wgt_qso_game_log_entry_3__lbl_log_entry_rst_received,
          objects.wgt_qso_game_log_entry_3__lbl_log_entry_state,
          objects.wgt_qso_game_log_entry_3__lbl_log_entry_comment },
        { objects.wgt_qso_game_log_entry_4, objects.wgt_qso_game_log_entry_4__lbl_log_entry_time,
          objects.wgt_qso_game_log_entry_4__lbl_log_entry_callsign,
          objects.wgt_qso_game_log_entry_4__lbl_log_entry_rst_sent,
          objects.wgt_qso_game_log_entry_4__lbl_log_entry_rst_received,
          objects.wgt_qso_game_log_entry_4__lbl_log_entry_state,
          objects.wgt_qso_game_log_entry_4__lbl_log_entry_comment },
    };
    for (size_t i = 0; i < QSO_LOG_ROWS_PER_PAGE; ++i) {
        size_t index = (size_t)s_qso_log_page * QSO_LOG_ROWS_PER_PAGE + i;
        bool used = index < s_qso_log_count;
        set_hidden(rows[i].row, !used);
        if (!used) continue;
        const ui_qso_log_row_t *r = &s_qso_log[index];
        lv_label_set_text(rows[i].time, r->time);
        lv_label_set_text(rows[i].call, r->callsign);
        lv_label_set_text(rows[i].sent, r->rst_sent);
        lv_label_set_text(rows[i].received, r->rst_received);
        lv_label_set_text(rows[i].state, r->state);
        lv_label_set_text(rows[i].comment, r->comment);
    }
    update_scrollbar(&s_scroll_qso_game);
}

static void qso_log_set_virtual_pos(int32_t pos)
{
    int32_t max = qso_log_virtual_max();
    s_qso_log_page = (uint8_t)(pos < 0 ? 0 : (pos > max ? max : pos));
    qso_log_render();
}

static void qso_log_add(const ui_qso_log_row_t *row)
{
    // Newest first; the oldest row drops at 100 (QG-15).
    size_t keep = s_qso_log_count < QSO_LOG_ROWS_MAX ? s_qso_log_count : QSO_LOG_ROWS_MAX - 1U;
    memmove(&s_qso_log[1], &s_qso_log[0], keep * sizeof(s_qso_log[0]));
    s_qso_log[0] = *row;
    s_qso_log_count = (uint16_t)(keep + 1U);
    s_qso_log_page = 0;
    qso_log_render();
}

// Two lines at most fit the field; it never scrolls (QG-13A).
static bool qso_sending_fits(void)
{
    lv_obj_t *label = lv_textarea_get_label(objects.txt_input_qso_game);
    if (label == NULL) return true;
    lv_obj_update_layout(objects.txt_input_qso_game);
    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    int32_t line = lv_font_get_line_height(font) +
                   lv_obj_get_style_text_line_space(label, LV_PART_MAIN);
    return lv_obj_get_height(label) < 3 * line;
}

// As Send Practice shows its text (UI-FR-054): an undecoded character, which
// the engine keeps as '*', is a red '?', and prosigns follow the Prosigns
// display setting (angle brackets or an overline).
static void qso_sending_show(const char *text)
{
    size_t out = 0;
    char red[UI_PALETTE_MARKUP_SIZE];
    ui_palette_markup(COLOR_ID_RED, red);
    for (size_t i = 0; text[i] != '\0'; ++i) {
        if (text[i] == '*') {
            int n = snprintf(&s_qso_sending_markup[out], sizeof(s_qso_sending_markup) - out,
                             "%s?#", red);
            if (n < 0 || (size_t)n >= sizeof(s_qso_sending_markup) - out) break;
            out += (size_t)n;
        } else {
            if (out + 1U >= sizeof(s_qso_sending_markup)) break;
            s_qso_sending_markup[out++] = text[i];
        }
    }
    s_qso_sending_markup[out] = '\0';
    prosign_textarea_set_text(objects.txt_input_qso_game, s_qso_sending_markup,
                              s_qso_sending_display, sizeof(s_qso_sending_display));
}

static void qso_sending_render(const char *sending)
{
    size_t shown = strlen(s_qso_sending_shown);
    size_t length = strlen(sending);
    // The engine cleared its history or erased a word below the offset.
    if (s_qso_sending_offset > length ||
        strncmp(sending, s_qso_sending_shown, s_qso_sending_offset) != 0) {
        s_qso_sending_offset = 0;
    }
    qso_sending_show(&sending[s_qso_sending_offset]);
    if (!qso_sending_fits()) {
        // Clear the field before the newest unit, which then starts it.
        bool appended = length > shown && strncmp(sending, s_qso_sending_shown, shown) == 0;
        s_qso_sending_offset = appended ? shown : length;
        while (s_qso_sending_offset > 0U && sending[s_qso_sending_offset] == ' ') {
            s_qso_sending_offset++;
            if (sending[s_qso_sending_offset] == '\0') break;
        }
        qso_sending_show(&sending[s_qso_sending_offset]);
    }
    strlcpy(s_qso_sending_shown, sending, sizeof(s_qso_sending_shown));
}

static void qso_view_render(void)
{
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME)) return;
    const ui_qso_view_t *v = &s_qso_view;
    static const char *const STAGES[] = { "SETUP", "SEND", "COPY" };
    lv_label_set_text(objects.wgt_title_bar_qso_game__lbl_title, v->title);
    lv_label_set_text_static(objects.lbl_coaching_stage,
                             STAGES[v->stage <= UI_QSO_STAGE_COPY ? v->stage : 0]);
    lv_obj_set_style_bg_color(objects.pnl_coaching_stage,
                              ui_palette_color(v->stage == UI_QSO_STAGE_COPY ?
                                               COLOR_ID_TEAL : COLOR_ID_PURPLE),
                              LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_label_set_text(objects.lbl_coaching_message, v->message);
    lv_label_set_text(objects.lbl_keyer_text, v->keyer);
    qso_sending_render(v->sending);
    lv_label_set_text_fmt(objects.lbl_score_qso_game, "%u", (unsigned)v->score);
    if (v->activation_complete) {
        // QG-14: the success treatment stays for the rest of the session.
        lv_obj_set_style_bg_color(objects.pnl_score_qso_game, ui_palette_color(COLOR_ID_GREEN),
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(objects.pnl_score_qso_game,
                                      ui_palette_color(COLOR_ID_GREEN_BORDER),
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    } else if (s_qso_score_success) {
        // A new session (QG-80): back to the tile colors EEZ designed.
        lv_obj_set_style_bg_color(objects.pnl_score_qso_game, s_qso_score_design.bg,
                                  LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_border_color(objects.pnl_score_qso_game, s_qso_score_design.border,
                                      LV_PART_MAIN | LV_STATE_DEFAULT);
    }
    s_qso_score_success = v->activation_complete;
}

static void open_qso_game_screen(void)
{
    app_ensure_screen(SCREEN_ID_SCR_QSO_GAME);
    if (!isScreenCreated(SCREEN_ID_SCR_QSO_GAME)) {
        ESP_LOGE(TAG, "Cannot open QSO Practice: screen creation failed");
        return;
    }
    // A new session: empty log, score 0 (QG-80). The engine's first view
    // replaces this placeholder within one tick.
    s_qso_log_count = 0;
    s_qso_log_page = 0;
    s_qso_sending_offset = 0;
    s_qso_sending_shown[0] = '\0';
    // A new session runs, unmuted, with the Wrench panel closed (QG-90).
    s_qso_paused = false;
    s_qso_muted = false;
    s_qso_settings_over_pause = false;
    s_qso_live_publish_valid = false;
    qso_settings_set_open(false);
    lv_obj_add_state(objects.wgt_title_bar_qso_game__btn_title_play_pause, LV_STATE_CHECKED);
    lv_obj_remove_state(objects.btn_mute_qso_game, LV_STATE_CHECKED);
    memset(&s_qso_view, 0, sizeof(s_qso_view));
    strlcpy(s_qso_view.title,
            s_qso_setup.role == QSO_GAME_ROLE_ACTIVATOR ? "ACTIVATING" : "HUNTING",
            sizeof(s_qso_view.title));
    qso_view_render();
    qso_log_render();
    app_load_screen(SCREEN_ID_SCR_QSO_GAME);
}

static void qso_setup_start_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    qso_setup_collect();
    open_qso_game_screen();
    // QG-3 and QG-5: the worker saves the setup, then starts the session.
    ui_app_action_event_t action = { .action = UI_APP_ACTION_QSO_GAME_START };
    action.data.qso_setup = s_qso_setup;
    invoke_action(&action);
}

static void qso_game_back_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    // QG-16: Back leaves without confirmation and discards the session.
    open_qso_game_setup();
}

static void qso_game_keyer_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        invoke_simple_action(UI_APP_ACTION_QSO_MEMORY_PRESS);
    }
}

// --- Pause and the Wrench panel (QG-90..QG-93)

static void qso_live_publish(bool save, bool force)
{
    // Slider drags send at most 25 updates a second; the release always sends.
    uint32_t now = lv_tick_get();
    if (!force && s_qso_live_publish_valid && lv_tick_elaps(s_qso_live_publish_tick) < 40U) {
        return;
    }
    ui_app_action_event_t action = { .action = UI_APP_ACTION_QSO_LIVE };
    action.data.qso_live.paused = s_qso_paused;
    action.data.qso_live.settings_open = s_qso_settings_open;
    action.data.qso_live.muted = s_qso_muted;
    action.data.qso_live.save = save;
    action.data.qso_live.settings = s_qso_setup;
    invoke_action(&action);
    s_qso_live_publish_valid = true;
    s_qso_live_publish_tick = now;
}

static void qso_settings_render(void)
{
    const qso_game_settings_t *s = &s_qso_setup;
    lv_obj_set_state(objects.cbx_qrn_qso_game, LV_STATE_CHECKED, s->qrn);
    lv_obj_set_state(objects.cbx_qrm_qso_game, LV_STATE_CHECKED, s->qrm);
    lv_obj_set_state(objects.cbx_qsb_qso_game, LV_STATE_CHECKED, s->qsb);
    lv_slider_set_value(objects.sld_qrn_qso_game, s->qrn_level, LV_ANIM_OFF);
    lv_slider_set_value(objects.sld_qrm_qso_game, s->qrm_level, LV_ANIM_OFF);
    lv_slider_set_value(objects.sld_qsb_qso_game, s->qsb_level, LV_ANIM_OFF);
    set_percentage_label(objects.lbl_qrn_percentage_qso_game, objects.sld_qrn_qso_game);
    set_percentage_label(objects.lbl_qrm_percentage_qso_game, objects.sld_qrm_qso_game);
    set_percentage_label(objects.lbl_qsb_percentage_qso_game, objects.sld_qsb_qso_game);
    lv_label_set_text_fmt(objects.lbl_value_qso_game_active_callers, "%u",
                          (unsigned)s->active_callers);
}

static void qso_settings_collect(void)
{
    s_qso_setup.qrn = lv_obj_has_state(objects.cbx_qrn_qso_game, LV_STATE_CHECKED);
    s_qso_setup.qrm = lv_obj_has_state(objects.cbx_qrm_qso_game, LV_STATE_CHECKED);
    s_qso_setup.qsb = lv_obj_has_state(objects.cbx_qsb_qso_game, LV_STATE_CHECKED);
    s_qso_setup.qrn_level = qso_game_settings_level(lv_slider_get_value(objects.sld_qrn_qso_game));
    s_qso_setup.qrm_level = qso_game_settings_level(lv_slider_get_value(objects.sld_qrm_qso_game));
    s_qso_setup.qsb_level = qso_game_settings_level(lv_slider_get_value(objects.sld_qsb_qso_game));
}

static void qso_settings_set_open(bool open)
{
    s_qso_settings_open = open;
    set_hidden(objects.pnl_settings_qso_game, !open);
    lv_obj_set_state(objects.wgt_title_bar_qso_game__btn_title_wrench, LV_STATE_CHECKED, open);
    // Pause cannot change while the panel is open (QG-91).
    set_hidden(objects.wgt_title_bar_qso_game__btn_title_play_pause, open);
    if (open) {
        set_hidden(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        lv_obj_move_foreground(objects.pnl_settings_qso_game);
    }
}

// The Pause control is CHECKABLE and CHECKED while the session runs (the
// shared stl_button_play_pause shows icon_pause then, icon_play otherwise).
static void qso_game_play_pause_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    s_qso_paused = !lv_obj_has_state(objects.wgt_title_bar_qso_game__btn_title_play_pause,
                                     LV_STATE_CHECKED);
    qso_live_publish(false, true);
}

// Opening pauses the session while QRN and QRM keep playing; closing saves
// the values and resumes unless Pause was selected (QG-91). Opened over a
// pause, the panel starts with Mute selected, as the pause is silent: Mute off
// lets the learner hear the noise, and closing restores the earlier Mute.
static void qso_game_wrench_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    bool open = !s_qso_settings_open;
    if (open) {
        qso_settings_render();
        s_qso_settings_over_pause = s_qso_paused;
        if (s_qso_paused) {
            s_qso_muted_before_settings = s_qso_muted;
            s_qso_muted = true;
        }
    } else {
        qso_settings_collect();
        if (s_qso_settings_over_pause) s_qso_muted = s_qso_muted_before_settings;
        s_qso_settings_over_pause = false;
    }
    lv_obj_set_state(objects.btn_mute_qso_game, LV_STATE_CHECKED, s_qso_muted);
    qso_settings_set_open(open);
    qso_live_publish(!open, true);
}

static void qso_game_effect_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED &&
        code != LV_EVENT_PRESS_LOST) {
        return;
    }
    set_percentage_label(objects.lbl_qrn_percentage_qso_game, objects.sld_qrn_qso_game);
    set_percentage_label(objects.lbl_qrm_percentage_qso_game, objects.sld_qrm_qso_game);
    set_percentage_label(objects.lbl_qsb_percentage_qso_game, objects.sld_qsb_qso_game);
    qso_settings_collect();
    // A checkbox change, or the slider's final position, is always sent.
    bool slider_drag = code == LV_EVENT_VALUE_CHANGED &&
                       lv_obj_check_type(lv_event_get_target_obj(event), &lv_slider_class);
    qso_live_publish(false, !slider_drag);
}

static void qso_game_mute_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED) return;
    // The checkboxes and levels are kept; Mute only silences them (QG-91).
    s_qso_muted = lv_obj_has_state(objects.btn_mute_qso_game, LV_STATE_CHECKED);
    qso_live_publish(false, true);
}

// Active Callers applies when the panel closes (QG-92).
static void qso_game_callers_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    int delta = (int)(intptr_t)lv_event_get_user_data(event);
    qso_game_settings_set_active_callers(&s_qso_setup,
                                         (int)s_qso_setup.active_callers + delta);
    lv_label_set_text_fmt(objects.lbl_value_qso_game_active_callers, "%u",
                          (unsigned)s_qso_setup.active_callers);
}

static void qso_game_speed_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    toggle_speed_popup(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__btn_speed,
                       objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__pnl_speed_controls);
}

static void handle_qso_event(const ui_event_t *evt)
{
    switch (evt->type) {
    case UI_EVENT_QSO_SETUP_MODEL:
        s_qso_setup = evt->data.qso_setup;
        s_qso_setup_valid = true;
        qso_setup_render();
        break;
    case UI_EVENT_QSO_VIEW:
        s_qso_view = evt->data.qso_view;
        qso_view_render();
        if (s_qso_view.ended && lv_screen_active() == objects.scr_qso_game) {
            // QG-16: the second QRT returns to Setup.
            open_qso_game_setup();
        }
        break;
    case UI_EVENT_QSO_LOG_ROW:
        qso_log_add(&evt->data.qso_log_row);
        break;
    default:
        break;
    }
}

static void initialize_qso_game_setup_screen(void)
{
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game_setup__btn_title_back,
                        qso_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.btn_start_qso_game, qso_setup_start_event_cb,
                        LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.swt_switch_role, qso_setup_role_event_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    const struct { lv_obj_t *button; qso_setup_field_t field; int delta; } steps[] = {
        { objects.btn_down_qso_game_minimum_speed, QSO_SETUP_FIELD_MIN, -1 },
        { objects.btn_up_qso_game_minimum_speed, QSO_SETUP_FIELD_MIN, 1 },
        { objects.btn_down_qso_game_maximum_speed, QSO_SETUP_FIELD_MAX, -1 },
        { objects.btn_up_qso_game_maximum_speed, QSO_SETUP_FIELD_MAX, 1 },
        { objects.btn_down_qso_game_setup_active_callers, QSO_SETUP_FIELD_CALLERS, -1 },
        { objects.btn_up_qso_game_setup_active_callers, QSO_SETUP_FIELD_CALLERS, 1 },
    };
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        lv_obj_add_event_cb(steps[i].button, qso_setup_step_event_cb, LV_EVENT_CLICKED,
                            QSO_SETUP_STEP(steps[i].field, steps[i].delta));
    }
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_qso_game_setup),
                            SCREEN_FAMILY_SEND, "QSO PRACTICE SETUP");
    set_hidden(objects.wgt_title_bar_qso_game_setup__wgt_speed_control_titlebar, true);
    configure_scrollbar_binding(&s_scroll_qso_game_setup,
                                objects.ctn_widgets_list_settings_qso_game_setup,
                                objects.wgt_scroll_bar_qso_game_setup__ctn_scroll_bar,
                                objects.wgt_scroll_bar_qso_game_setup__btn_page_up,
                                objects.wgt_scroll_bar_qso_game_setup__btn_page_down,
                                objects.wgt_scroll_bar_qso_game_setup__pnl_scroll_track,
                                objects.wgt_scroll_bar_qso_game_setup__btn_knob,
                                false, NULL, NULL, NULL);
    s_scroll_qso_game_setup.hide_when_unused = true;
    update_scrollbar(&s_scroll_qso_game_setup);
    attach_time_toggle_cb(objects.wgt_title_bar_qso_game_setup__ctn_time);
    attach_time_toggle_cb(objects.wgt_title_bar_qso_game_setup__lbl_time);
}

static void initialize_qso_game_screen(void)
{
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__btn_title_back,
                        qso_game_back_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.btn_keyer_qso_game, qso_game_keyer_event_cb,
                        LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__btn_speed,
                        qso_game_speed_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__btn_speed_up,
                        game_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__wgt_speed_control_titlebar__btn_speed_down,
                        game_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_qso_game), SCREEN_FAMILY_SEND,
                            "ACTIVATING");
    // QG-90, QG-91: Pause and the Wrench beside Back.
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_qso_game),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK) |
                           TITLE_BUTTONS(TITLE_BUTTON_PLAY_PAUSE) |
                           TITLE_BUTTONS(TITLE_BUTTON_WRENCH));
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__btn_title_play_pause,
                        qso_game_play_pause_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(objects.wgt_title_bar_qso_game__btn_title_wrench,
                        qso_game_wrench_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *const effects[] = {
        objects.cbx_qrn_qso_game, objects.cbx_qrm_qso_game, objects.cbx_qsb_qso_game,
        objects.sld_qrn_qso_game, objects.sld_qrm_qso_game, objects.sld_qsb_qso_game,
    };
    for (size_t i = 0; i < sizeof(effects) / sizeof(effects[0]); ++i) {
        lv_obj_add_event_cb(effects[i], qso_game_effect_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        if (i >= 3U) {
            lv_obj_add_event_cb(effects[i], qso_game_effect_event_cb, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(effects[i], qso_game_effect_event_cb, LV_EVENT_PRESS_LOST,
                                NULL);
        }
    }
    lv_obj_add_event_cb(objects.btn_mute_qso_game, qso_game_mute_event_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(objects.btn_down_qso_game_active_callers, qso_game_callers_event_cb,
                        LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_add_event_cb(objects.btn_up_qso_game_active_callers, qso_game_callers_event_cb,
                        LV_EVENT_CLICKED, (void *)(intptr_t)1);
    // QG-13A: red '?' and prosign markup, as in Send Practice.
    lv_obj_t *sending_label = lv_textarea_get_label(objects.txt_input_qso_game);
    if (sending_label != NULL) lv_label_set_recolor(sending_label, true);
    // The log is paged virtually (QG-15): its EEZ list and rows never scroll.
    lv_obj_remove_flag(objects.ctn_log_list_qso_game, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *const rows[QSO_LOG_ROWS_PER_PAGE] = {
        objects.wgt_qso_game_log_entry_1, objects.wgt_qso_game_log_entry_2,
        objects.wgt_qso_game_log_entry_3, objects.wgt_qso_game_log_entry_4,
    };
    for (size_t i = 0; i < QSO_LOG_ROWS_PER_PAGE; ++i) {
        lv_obj_remove_flag(rows[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    configure_scrollbar_binding(&s_scroll_qso_game,
                                objects.ctn_log_list_qso_game,
                                objects.wgt_scroll_bar_qso_game__ctn_scroll_bar,
                                objects.wgt_scroll_bar_qso_game__btn_page_up,
                                objects.wgt_scroll_bar_qso_game__btn_page_down,
                                objects.wgt_scroll_bar_qso_game__pnl_scroll_track,
                                objects.wgt_scroll_bar_qso_game__btn_knob,
                                false, qso_log_virtual_max, qso_log_virtual_pos,
                                qso_log_set_virtual_pos);
    attach_time_toggle_cb(objects.wgt_title_bar_qso_game__ctn_time);
    attach_time_toggle_cb(objects.wgt_title_bar_qso_game__lbl_time);
    s_qso_score_design.bg = lv_obj_get_style_bg_color(objects.pnl_score_qso_game, LV_PART_MAIN);
    s_qso_score_design.border =
        lv_obj_get_style_border_color(objects.pnl_score_qso_game, LV_PART_MAIN);
    s_qso_score_success = false;
}

// Stops the screen's timers and forgets every hand-written pointer into it.
// Runs before destroyScreen() while the screen's objects are still valid.
static void release_screen_state(enum ScreensEnum screen_id,
                                 lv_obj_t *screen)
{
    switch (screen_id) {
    case SCREEN_ID_SCR_MENU_MAIN:
        s_main_encoder_index = 0;
        break;

    case SCREEN_ID_SCR_MENU_SUB:
        s_submenu_encoder_index = 0;
        break;

    case SCREEN_ID_SCR_SETTINGS:
    case SCREEN_ID_SCR_SETTINGS_SPEED:
    case SCREEN_ID_SCR_SETTINGS_SIDETONE:
    case SCREEN_ID_SCR_SETTINGS_TIME:
    case SCREEN_ID_SCR_SETTINGS_KEYER:
    case SCREEN_ID_SCR_SETTINGS_DEVICE:
    case SCREEN_ID_SCR_SETTINGS_APPEARANCE:
    case SCREEN_ID_SCR_SETTINGS_PROSIGNS:
        if (s_settings_result_owner == screen_id) {
            stop_screen_timer(&s_settings_result_timer);
        }
        release_scrollbar_binding(
            screen_id == SCREEN_ID_SCR_SETTINGS ? &s_scroll_settings :
            screen_id == SCREEN_ID_SCR_SETTINGS_SPEED ? &s_scroll_settings_speed :
            screen_id == SCREEN_ID_SCR_SETTINGS_SIDETONE ? &s_scroll_settings_sidetone :
            screen_id == SCREEN_ID_SCR_SETTINGS_TIME ? &s_scroll_settings_time :
            screen_id == SCREEN_ID_SCR_SETTINGS_KEYER ? &s_scroll_settings_keyer :
            screen_id == SCREEN_ID_SCR_SETTINGS_DEVICE ? &s_scroll_settings_device :
            screen_id == SCREEN_ID_SCR_SETTINGS_APPEARANCE ? &s_scroll_settings_appearance :
            &s_scroll_settings_prosigns);
        break;

    case SCREEN_ID_SCR_SETTINGS_PERSONALIZATION:
        if (s_settings_result_owner == screen_id) {
            stop_screen_timer(&s_settings_result_timer);
        }
        personalization_stop_animations();
        s_personalization.keyboard_open = false;
        s_personalization.active = STATION_FIELD_COUNT;
        s_personalization.save_after_close = false;
        s_personalization.saving = false;
        s_personalization.awaiting_model = false;
        s_personalization.error_shown = false;
        s_personalization.geometry_valid = false;
        break;

    case SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY:
        stop_screen_timer(&s_wifi_conn_anim_timer);
        stop_screen_timer(&s_wifi_security_success_timer);
        break;

    case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS:
        stop_screen_timer(&s_wifi_rescan_timer);
        release_scrollbar_binding(&s_scroll_wifi_networks);
        s_wifi_forget_row = -1;
        break;

    case SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS:
        release_scrollbar_binding(&s_scroll_wifi_details);
        break;

    case SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE:
        break;

    case SCREEN_ID_SCR_RECEIVE:
        stop_screen_timer(&s_receive_words_back_timer);
        stop_screen_timer(&s_receive_words_countdown_timer);
        stop_screen_timer(&s_receive_letters_elapsed_timer);
        release_scrollbar_binding(&s_scroll_receive);
        break;

    case SCREEN_ID_SCR_SEND_PRACTICE:
        release_scrollbar_binding(&s_scroll_send_practice);
#if MORSESCOUT_USB_LINK
        // The rebuilt screen gets a new status panel; colour it afresh.
        stop_screen_timer(&s_online_status_timer);
        s_online_status_shown = -1;
        s_online_status_off_color_saved = false;
#endif
        s_send_practice_title_editing = false;
        break;

    case SCREEN_ID_SCR_GAME_SETUP:
        release_scrollbar_binding(&s_scroll_game_setup);
        break;

    case SCREEN_ID_SCR_WORDS_GAME_SETUP:
        release_scrollbar_binding(&s_scroll_words_game_setup);
        break;

    case SCREEN_ID_SCR_QSO_GAME_SETUP:
        release_scrollbar_binding(&s_scroll_qso_game_setup);
        break;

    case SCREEN_ID_SCR_QSO_GAME:
        release_scrollbar_binding(&s_scroll_qso_game);
        break;

    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP:
        release_scrollbar_binding(&s_scroll_callsign_game_setup);
        s_game_setup_encoder_index = 0;
        break;

    case SCREEN_ID_SCR_GAME:
        stop_screen_timer(&s_game_score_timer);
        stop_screen_timer(&s_game_result_timer);
        break;

    case SCREEN_ID_SCR_FIST_CHECK:
        stop_screen_timer(&s_fist_target_timer);
        stop_screen_timer(&s_fist_user_timer);
        s_fist_target_animation_active = false;
        s_fist_user_animation_active = false;
        memset(s_fist_target_segments, 0, sizeof(s_fist_target_segments));
        memset(s_fist_user_segments, 0, sizeof(s_fist_user_segments));
        s_fist_graphs_initialized = false;
        break;

    case SCREEN_ID_SCR_FILE_MANAGER:
        stop_screen_timer(&s_file_result_timer);
        release_scrollbar_binding(&s_scroll_file_manager);
        break;

    case SCREEN_ID_SCR_RECEIVE_BOOK:
        stop_screen_timer(&s_receive_book_cursor_timer);
        s_receive_book_page_editor = false;
        s_receive_book_cursor_visible = false;
        s_receive_book_spans = NULL;
        s_receive_book_sent_span = NULL;
        s_receive_book_unsent_span = NULL;
        release_scrollbar_binding(&s_scroll_receive_book);
        break;

    case SCREEN_ID_SCR_DIAGNOSTICS:
        stop_screen_timer(&s_diagnostics_result_timer);
        break;

    case SCREEN_ID_SCR_TTS_TEST:
        release_scrollbar_binding(&s_scroll_tts_test);
        break;

    case SCREEN_ID_SCR_KOCH_GAME_SETUP:
        s_koch_encoder_index = 0;
        break;

    case SCREEN_ID_SCR_FLASHCARD_GAME_SETUP:
        break;

    case SCREEN_ID_SCR_FLASHCARD_GAME:
        stop_screen_timer(&s_flashcard_score_timer);
        stop_screen_timer(&s_flashcard_result_timer);
        break;

    default:
        break;
    }

    // Tables and pointers shared by several screens: forget them only when
    // they currently point into the screen being torn down.
    if (setting_rows_on_screen(screen)) {
        memset(s_setting_rows, 0, sizeof(s_setting_rows));
        s_setting_row_count = 0;
        s_setting_rows_runtime_created = false;
        s_settings_encoder_index = 0;
    }
    if (game_setup_rows_on_screen(screen)) {
        memset(s_game_setup_rows, 0, sizeof(s_game_setup_rows));
        memset(s_game_setup_controls, 0, sizeof(s_game_setup_controls));
        memset(s_game_setup_row_types, 0, sizeof(s_game_setup_row_types));
        s_game_setup_row_count = 0;
        s_game_setup_rows_are_static = false;
        s_game_setup_encoder_index = 0;
    }
    FORGET_ON_SCREEN(s_receive_words_list_dropdown, screen);
    FORGET_ON_SCREEN(s_receive_words_key_dropdown, screen);
    FORGET_ON_SCREEN(s_receive_words_skill_dropdown, screen);
    FORGET_ON_SCREEN(s_receive_words_duration_label, screen);
    FORGET_ON_SCREEN(s_receive_words_recognition_label, screen);
    FORGET_ON_SCREEN(s_receive_words_explain_abbreviations_switch, screen);
    FORGET_ON_SCREEN(s_copy_call_us_checkbox, screen);
    FORGET_ON_SCREEN(s_copy_call_canada_checkbox, screen);
    FORGET_ON_SCREEN(s_copy_call_international_checkbox, screen);
    FORGET_ON_SCREEN(s_copy_call_show_info_checkbox, screen);
    if (obj_on_screen(s_open_speed_button, screen) ||
        obj_on_screen(s_open_speed_popup, screen)) {
        s_open_speed_button = NULL;
        s_open_speed_popup = NULL;
    }
    FORGET_ON_SCREEN(s_encoder_focus_obj, screen);
}

// Synchronous teardown. Only screen_teardown_async_cb() calls it, so it never
// runs inside one of the screen's own widget event callbacks.
static bool teardown_screen_now(enum ScreensEnum screen_id)
{
    lv_obj_t *screen = ui_app_screen_object(screen_id);
    if (screen == NULL || screen == lv_screen_active()) {
        return false;
    }

    release_screen_state(screen_id, screen);
    return destroyScreen(screen_id);
}

static void screen_teardown_async_cb(void *user_data)
{
    enum ScreensEnum screen_id = (enum ScreensEnum)(uintptr_t)user_data;
    if (!teardown_screen_now(screen_id)) {
        ESP_LOGW(TAG, "Teardown of UI screen %d skipped (active or not built)",
                 (int)screen_id);
    }
}

bool ui_app_request_screen_teardown(enum ScreensEnum screen_id)
{
    if (screen_id < _SCREEN_ID_FIRST || screen_id > _SCREEN_ID_LAST) {
        return false;
    }
    lv_obj_t *screen = ui_app_screen_object(screen_id);
    if (screen == NULL || screen == lv_screen_active()) {
        return false;
    }
    return lv_async_call(screen_teardown_async_cb,
                         (void *)(uintptr_t)screen_id) == LV_RESULT_OK;
}

static void initialize_lazy_screen(enum ScreensEnum screen_id)
{
#define ADD_LAZY_EVENT(obj, cb, code, data) do { \
    if ((obj) != NULL) { \
        lv_obj_add_event_cb((obj), (cb), (code), (data)); \
    } \
} while (0)

    switch (screen_id) {
    case SCREEN_ID_SCR_MENU_MAIN:
        ADD_LAZY_EVENT(objects.btn_nav_send, send_nav_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_nav_receive, receive_nav_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_nav_settings, settings_nav_event_cb,
                       LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_menu_main),
                                SCREEN_FAMILY_HOME, NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_menu_main__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_menu_main__lbl_time);
        break;

    case SCREEN_ID_SCR_MENU_SUB:
        ADD_LAZY_EVENT(objects.wgt_title_bar_menu_sub__btn_title_back,
                       submenu_home_event_cb, LV_EVENT_CLICKED, NULL);
        for (size_t i = 0; i < 12U; i++) {
            ADD_LAZY_EVENT(submenu_button(i), sub_item_event_cb,
                           LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        attach_time_toggle_cb(objects.wgt_title_bar_menu_sub__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_menu_sub__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings),
                                SCREEN_FAMILY_SETTINGS, NULL);
        hide_settings_templates();
        configure_scrollbar_binding(&s_scroll_settings,
                                    objects.ctn_settings,
                                    objects.wgt_scroll_bar_settings__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_settings__btn_page_up,
                                    objects.wgt_scroll_bar_settings__btn_page_down,
                                    objects.wgt_scroll_bar_settings__pnl_scroll_track,
                                    objects.wgt_scroll_bar_settings__btn_knob,
                                    false, NULL, NULL, NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_settings__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_SPEED:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_speed__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_speed__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_down_character_speed,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_SPEED_CHARACTER << 8U));
        ADD_LAZY_EVENT(objects.btn_up_character_speed,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_SPEED_CHARACTER << 8U) | 1U));
        ADD_LAZY_EVENT(objects.btn_down_farnsworth_speed,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_SPEED_FARNSWORTH << 8U));
        ADD_LAZY_EVENT(objects.btn_up_farnsworth_speed,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_SPEED_FARNSWORTH << 8U) | 1U));
        ADD_LAZY_EVENT(objects.btn_down_extra_word_space,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_SPEED_WORD_SPACE << 8U));
        ADD_LAZY_EVENT(objects.btn_up_extra_word_space,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_SPEED_WORD_SPACE << 8U) | 1U));
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_speed),
                                SCREEN_FAMILY_SETTINGS, "SPEED");
        set_hidden(objects.wgt_title_bar_settings_speed__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_speed,
            objects.ctn_widgets_list_settings_speed,
            objects.wgt_scroll_bar_settings_speed,
            objects.wgt_scroll_bar_settings_speed__btn_page_up,
            objects.wgt_scroll_bar_settings_speed__btn_page_down,
            objects.wgt_scroll_bar_settings_speed__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_speed__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_speed.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_speed);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_speed__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_speed__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_SIDETONE:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_sidetone__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_sidetone__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_sidetone_preset,
                       setting_dropdown_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_SIDETONE_PRESET);
        ADD_LAZY_EVENT(objects.btn_down_sidetone_frequency,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_SIDETONE_FREQUENCY << 8U));
        ADD_LAZY_EVENT(objects.btn_up_sidetone_frequency,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_SIDETONE_FREQUENCY << 8U) | 1U));
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_sidetone),
                                SCREEN_FAMILY_SETTINGS, "SIDETONE");
        set_hidden(objects.wgt_title_bar_settings_sidetone__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_sidetone,
            objects.ctn_widgets_list_settings_sidetone,
            objects.wgt_scroll_bar_settings_sidetone,
            objects.wgt_scroll_bar_settings_sidetone__btn_page_up,
            objects.wgt_scroll_bar_settings_sidetone__btn_page_down,
            objects.wgt_scroll_bar_settings_sidetone__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_sidetone__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_sidetone.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_sidetone);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_sidetone__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_sidetone__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_TIME:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_time__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_time__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_time_zone,
                       setting_dropdown_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_TIME_ZONE);
        ADD_LAZY_EVENT(objects.ddn_time_sync_mode,
                       setting_dropdown_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_TIME_SYNC);
        ADD_LAZY_EVENT(objects.btn_manual_time_sync_hours_up,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_DEVICE_TIME_HOUR << 8U) | 1U));
        ADD_LAZY_EVENT(objects.btn_manual_time_sync_hours_down,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_DEVICE_TIME_HOUR << 8U));
        ADD_LAZY_EVENT(objects.btn_manual_time_sync_minutes_up,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_DEVICE_TIME_MINUTE << 8U) | 1U));
        ADD_LAZY_EVENT(objects.btn_manual_time_sync_minutes_down,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_DEVICE_TIME_MINUTE << 8U));
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_time),
                                SCREEN_FAMILY_SETTINGS, "TIME");
        set_hidden(objects.wgt_title_bar_settings_time__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_time,
            objects.ctn_widgets_list_settings_time,
            objects.wgt_scroll_bar_settings_time,
            objects.wgt_scroll_bar_settings_time__btn_page_up,
            objects.wgt_scroll_bar_settings_time__btn_page_down,
            objects.wgt_scroll_bar_settings_time__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_time__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_time.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_time__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_time__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_PERSONALIZATION:
        ADD_LAZY_EVENT(objects.wgt_title_bar_personalization__btn_title_no,
                       personalization_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_personalization__btn_title_yes,
                       personalization_save_event_cb, LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_personalization),
                                SCREEN_FAMILY_SETTINGS, "PERSONALIZATION");
        set_hidden(objects.wgt_title_bar_personalization__wgt_speed_control_titlebar,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_personalization__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_personalization__lbl_time);
        personalization_configure_fields();
        break;

    case SCREEN_ID_SCR_SETTINGS_KEYER:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_keyer__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_keyer__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_key_input, setting_dropdown_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_KEYER_INPUT);
        ADD_LAZY_EVENT(objects.ddn_key_type, setting_dropdown_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_KEYER_TYPE);
        ADD_LAZY_EVENT(objects.ddn_paddle_contact_order, setting_dropdown_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_KEYER_CONTACT_ORDER);
        ADD_LAZY_EVENT(objects.ddn_paddle_iambic_mode, setting_dropdown_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_KEYER_MODE);
        ADD_LAZY_EVENT(objects.swt_switch_bug_debounce, setting_checked_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_KEYER_BUG_TWEAKS);
        ADD_LAZY_EVENT(objects.btn_down_bug_debounce_leading,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_KEYER_BUG_LEADING_DIT << 8U));
        ADD_LAZY_EVENT(objects.btn_up_bug_debounce_leading,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_KEYER_BUG_LEADING_DIT << 8U) | 1U));
        ADD_LAZY_EVENT(objects.btn_down_bug_debounce_trailing,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)(UI_SETTINGS_ROW_KEYER_BUG_TRAILING_DIT << 8U));
        ADD_LAZY_EVENT(objects.btn_up_bug_debounce_trailing,
                       setting_numeric_event_cb, LV_EVENT_CLICKED,
                       (void *)(uintptr_t)((UI_SETTINGS_ROW_KEYER_BUG_TRAILING_DIT << 8U) | 1U));
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_keyer),
                                SCREEN_FAMILY_SETTINGS, "KEYER");
        set_hidden(objects.wgt_title_bar_settings_keyer__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_keyer,
            objects.ctn_widgets_list_settings_keyer,
            objects.wgt_scroll_bar_settings_keyer,
            objects.wgt_scroll_bar_settings_keyer__btn_page_up,
            objects.wgt_scroll_bar_settings_keyer__btn_page_down,
            objects.wgt_scroll_bar_settings_keyer__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_keyer__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_keyer.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_keyer);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_keyer__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_keyer__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_DEVICE:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_device__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_device__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.sld_brightness, setting_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_BRIGHTNESS);
        ADD_LAZY_EVENT(objects.sld_master_volume, setting_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_VOLUME);
        ADD_LAZY_EVENT(objects.sld_morse_volume, setting_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_MORSE_VOLUME);
        ADD_LAZY_EVENT(objects.sld_speech_volume, setting_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_SPEECH_VOLUME);
        ADD_LAZY_EVENT(objects.swt_switch_advanced_features,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_ADVANCED_FEATURES);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_device),
                                SCREEN_FAMILY_SETTINGS, "DEVICE");
        set_hidden(objects.wgt_title_bar_settings_device__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_device,
            objects.ctn_widgets_list_settings_device,
            objects.wgt_scroll_bar_settings_device,
            objects.wgt_scroll_bar_settings_device__btn_page_up,
            objects.wgt_scroll_bar_settings_device__btn_page_down,
            objects.wgt_scroll_bar_settings_device__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_device__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_device.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_device);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_device__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_device__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_APPEARANCE:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_appearance__btn_title_no,
                       appearance_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_appearance__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.swt_switch_theme, appearance_theme_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.swt_switch_startup_animation,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_DEVICE_STARTUP_ANIMATION);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_appearance),
                                SCREEN_FAMILY_SETTINGS, "APPEARANCE");
        set_hidden(objects.wgt_title_bar_settings_appearance__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_appearance,
            objects.ctn_widgets_list_settings_appearance,
            objects.wgt_scroll_bar_settings_appearance,
            objects.wgt_scroll_bar_settings_appearance__btn_page_up,
            objects.wgt_scroll_bar_settings_appearance__btn_page_down,
            objects.wgt_scroll_bar_settings_appearance__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_appearance__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_appearance.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_appearance);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_appearance__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_appearance__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_PROSIGNS:
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_prosigns__btn_title_no,
                       settings_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_settings_prosigns__btn_title_yes,
                       settings_save_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_prosign_display_mode,
                       setting_dropdown_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGNS_DISPLAY);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_1,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_AR);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_2,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_AS);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_3,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_BT);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_4,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_KN);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_5,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_SK);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_6,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_KA);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_7,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_CL);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_8,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_BK);
        ADD_LAZY_EVENT(objects.swt_switch_enable_prosign_9,
                       setting_checked_event_cb, LV_EVENT_VALUE_CHANGED,
                       (void *)(uintptr_t)UI_SETTINGS_ROW_PROSIGN_SOS);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_1,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_2,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_3,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_4,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_5,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_6,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_7,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_8,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        ADD_LAZY_EVENT(objects.lbl_switch_enable_prosign_9,
                       prosign_preview_draw_event_cb, LV_EVENT_DRAW_MAIN_END, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings_prosigns),
                                SCREEN_FAMILY_SETTINGS, "PROSIGNS");
        set_hidden(objects.wgt_title_bar_settings_prosigns__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_settings_prosigns,
            objects.ctn_widgets_list_settings_prosigns,
            objects.wgt_scroll_bar_settings_prosigns__ctn_scroll_bar,
            objects.wgt_scroll_bar_settings_prosigns__btn_page_up,
            objects.wgt_scroll_bar_settings_prosigns__btn_page_down,
            objects.wgt_scroll_bar_settings_prosigns__pnl_scroll_track,
            objects.wgt_scroll_bar_settings_prosigns__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_settings_prosigns.hide_when_unused = true;
        update_scrollbar(&s_scroll_settings_prosigns);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_prosigns__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_settings_prosigns__lbl_time);
        break;

    case SCREEN_ID_SCR_RECEIVE:
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive__btn_title_back,
                       receive_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed,
                       receive_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_up,
                       receive_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_down,
                       receive_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_back_receive, receive_words_back_control_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_play_pause_receive, receive_words_play_pause_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_forward_receive, receive_words_forward_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_say_before, receive_words_say_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_say_after, receive_words_say_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        receive_words_show_speech_options();
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_receive),
                                SCREEN_FAMILY_RECEIVE, "LETTERS");
        configure_scrollbar_binding(&s_scroll_receive,
                                    objects.txt_receive,
                                    objects.wgt_scroll_bar_receive__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_receive__btn_page_up,
                                    objects.wgt_scroll_bar_receive__btn_page_down,
                                    objects.wgt_scroll_bar_receive__pnl_scroll_track,
                                    objects.wgt_scroll_bar_receive__btn_knob,
                                    true,
                                    receive_virtual_max, receive_virtual_pos,
                                    receive_set_virtual_pos);
        configure_receive_textarea();
        set_hidden(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_receive__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_receive__lbl_time);
        break;

    case SCREEN_ID_SCR_GAME_SETUP:
        ADD_LAZY_EVENT(objects.wgt_title_bar_game_setup__btn_title_back,
                       game_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_start_game, game_setup_start_event_cb,
                       LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game_setup),
                                SCREEN_FAMILY_RECEIVE, "WORDS SETUP");
        set_hidden(objects.wgt_title_bar_game_setup__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(&s_scroll_game_setup,
                                    objects.ctn_game_settings,
                                    objects.wgt_scroll_bar_game_setup__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_game_setup__btn_page_up,
                                    objects.wgt_scroll_bar_game_setup__btn_page_down,
                                    objects.wgt_scroll_bar_game_setup__pnl_scroll_track,
                                    objects.wgt_scroll_bar_game_setup__btn_knob,
                                    false, NULL, NULL, NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_game_setup__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_game_setup__lbl_time);
        break;

    case SCREEN_ID_SCR_WORDS_GAME_SETUP:
        ADD_LAZY_EVENT(objects.wgt_title_bar_words_game_setup__btn_title_back,
                       game_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_start_words_game,
                       game_setup_start_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_down_words_game_duration,
                       receive_words_duration_event_cb, LV_EVENT_CLICKED,
                       (void *)(intptr_t)-1);
        ADD_LAZY_EVENT(objects.btn_up_words_game_duration,
                       receive_words_duration_event_cb, LV_EVENT_CLICKED,
                       (void *)(intptr_t)1);
        ADD_LAZY_EVENT(objects.btn_down_words_game_recognition_time,
                       receive_words_recognition_event_cb, LV_EVENT_CLICKED,
                       (void *)(intptr_t)-1);
        ADD_LAZY_EVENT(objects.btn_up_words_game_recognition_time,
                       receive_words_recognition_event_cb, LV_EVENT_CLICKED,
                       (void *)(intptr_t)1);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_words_game_setup),
                                SCREEN_FAMILY_RECEIVE, "WORDS SETUP");
        set_hidden(objects.wgt_title_bar_words_game_setup__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(
            &s_scroll_words_game_setup,
            objects.ctn_widgets_list_settings_words_game_setup,
            objects.wgt_scroll_bar_words_game_setup__ctn_scroll_bar,
            objects.wgt_scroll_bar_words_game_setup__btn_page_up,
            objects.wgt_scroll_bar_words_game_setup__btn_page_down,
            objects.wgt_scroll_bar_words_game_setup__pnl_scroll_track,
            objects.wgt_scroll_bar_words_game_setup__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_words_game_setup.hide_when_unused = true;
        update_scrollbar(&s_scroll_words_game_setup);
        attach_time_toggle_cb(objects.wgt_title_bar_words_game_setup__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_words_game_setup__lbl_time);
        break;

    case SCREEN_ID_SCR_QSO_GAME_SETUP:
        initialize_qso_game_setup_screen();
        break;

    case SCREEN_ID_SCR_QSO_GAME:
        initialize_qso_game_screen();
        break;

    case SCREEN_ID_SCR_CALLSIGN_GAME_SETUP:
        ADD_LAZY_EVENT(objects.wgt_title_bar_callsign_setup__btn_title_back,
                       game_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_start_callsign_game,
                       game_setup_start_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.cbx_callsigns_us, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.cbx_callsigns_canada, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.cbx_callsigns_international, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.cbx_show_country, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.swt_advanced_options_callsign_game_setup, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_callsign_percentage_us, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_callsign_percentage_canada, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_callsign_percentage_international, copy_call_control_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_lock_callsign_percentage_us, copy_call_control_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_lock_callsign_percentage_canada, copy_call_control_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_lock_callsign_percentage_international, copy_call_control_event_cb, LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_callsign_setup),
                                SCREEN_FAMILY_SEND, "CALL SETUP");
        set_hidden(objects.wgt_title_bar_callsign_setup__wgt_speed_control_titlebar, true);
        configure_scrollbar_binding(&s_scroll_callsign_game_setup,
            objects.ctn_widgets_list_settings_callsign_game_setup,
            objects.wgt_scroll_bar_callsign_game_setup__ctn_scroll_bar,
            objects.wgt_scroll_bar_callsign_game_setup__btn_page_up,
            objects.wgt_scroll_bar_callsign_game_setup__btn_page_down,
            objects.wgt_scroll_bar_callsign_game_setup__pnl_scroll_track,
            objects.wgt_scroll_bar_callsign_game_setup__btn_knob,
            false, NULL, NULL, NULL);
        s_scroll_callsign_game_setup.hide_when_unused = true;
        update_scrollbar(&s_scroll_callsign_game_setup);
        attach_time_toggle_cb(objects.wgt_title_bar_callsign_setup__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_callsign_setup__lbl_time);
        break;

    case SCREEN_ID_SCR_KOCH_GAME_SETUP:
        ADD_LAZY_EVENT(objects.wgt_title_bar_koch_game_setup__btn_title_back,
                       koch_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_start_koch_game,
                       koch_start_event_cb, LV_EVENT_CLICKED, NULL);
        for (size_t i = 0; i < 15U; i++) {
            ADD_LAZY_EVENT(koch_checkbox(i), koch_checkbox_event_cb,
                           LV_EVENT_VALUE_CHANGED, NULL);
        }
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_koch_game_setup),
                                SCREEN_FAMILY_RECEIVE, "KOCH METHOD");
        set_hidden(objects.wgt_title_bar_koch_game_setup__wgt_speed_control_titlebar,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_koch_game_setup__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_koch_game_setup__lbl_time);
        koch_load_selection();
        break;

    case SCREEN_ID_SCR_FLASHCARD_GAME_SETUP:
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game_setup__btn_title_back,
                       flashcard_setup_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_flashcard_category,
                       flashcard_category_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_start_flashcard_game,
                       flashcard_start_event_cb, LV_EVENT_CLICKED, NULL);
        for (uint8_t set = 0; set < 3U; set++) {
            for (size_t i = 0; i < flashcard_checkbox_count(set); i++) {
                ADD_LAZY_EVENT(flashcard_checkbox(set, i),
                               flashcard_selection_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
            }
        }
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_flashcard_game_setup),
                                SCREEN_FAMILY_RECEIVE, "PICK FLASHCARDS");
        set_hidden(objects.wgt_title_bar_flashcard_game_setup__wgt_speed_control_titlebar,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_flashcard_game_setup__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_flashcard_game_setup__lbl_time);
        update_time_label();
        flashcard_update_setup();
        break;

    case SCREEN_ID_SCR_FLASHCARD_GAME:
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game__btn_title_back,
                       flashcard_game_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game__btn_title_replay,
                       flashcard_replay_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed,
                       flashcard_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed_up,
                       game_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__btn_speed_down,
                       game_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *flash_buttons[4] = {
            objects.btn_flashcard_answer_1, objects.btn_flashcard_answer_2,
            objects.btn_flashcard_answer_3, objects.btn_flashcard_answer_4,
        };
        for (size_t i = 0; i < 4U; i++) {
            ADD_LAZY_EVENT(flash_buttons[i], flashcard_answer_event_cb,
                           LV_EVENT_CLICKED, (void *)(uintptr_t)i);
            if (flash_buttons[i] != NULL) {
                lv_obj_remove_flag(flash_buttons[i], LV_OBJ_FLAG_CLICK_FOCUSABLE);
            }
        }
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_flashcard_game),
                                SCREEN_FAMILY_RECEIVE, "FLASHCARDS");
        show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_flashcard_game),
                               TITLE_BUTTONS(TITLE_BUTTON_BACK) |
                               TITLE_BUTTONS(TITLE_BUTTON_REPLAY));
        set_hidden(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar, false);
        set_hidden(objects.wgt_title_bar_flashcard_game__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_flashcard_game__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_flashcard_game__lbl_time);
        update_time_label();
        break;

    case SCREEN_ID_SCR_GAME:
        ADD_LAZY_EVENT(objects.wgt_title_bar_game__btn_title_back,
                       game_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed,
                       game_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_up,
                       game_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_down,
                       game_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game),
                                SCREEN_FAMILY_SEND, "COPY ONE");
        set_hidden(objects.wgt_title_bar_game__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_game__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_game__lbl_time);
        break;

    case SCREEN_ID_SCR_SEND_PRACTICE:
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_send_practice),
                                SCREEN_FAMILY_SEND, "PRACTICE");
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__btn_title_back,
                       send_practice_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__btn_title_wrench,
                       send_practice_preset_panel_event_cb, LV_EVENT_CLICKED, NULL);
#if MORSESCOUT_USB_LINK
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__btn_title_online,
                       send_practice_online_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__btn_title_no,
                       send_practice_online_no_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__btn_title_yes,
                       send_practice_online_yes_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.swt_enable_midi, send_practice_online_switch_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.swt_enable_vail, send_practice_online_switch_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        if (s_online_status_timer == NULL) {
            s_online_status_timer = lv_timer_create(online_status_timer_cb, 250, NULL);
        }
#endif
        ADD_LAZY_EVENT(objects.btn_shuffle, send_practice_shuffle_event_cb,
                       LV_EVENT_CLICKED, NULL);
        for (size_t i = 0; i < UI_ADV_PRESET_COUNT; i++) {
            ADD_LAZY_EVENT(send_preset_button(i), send_practice_preset_event_cb,
                           LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        }
        ADD_LAZY_EVENT(objects.btn_mute, send_practice_mute_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.cbx_qsb, send_practice_qsb_checkbox_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qsb, send_practice_qsb_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qsb, send_practice_qsb_slider_event_cb,
                       LV_EVENT_RELEASED, NULL);
        ADD_LAZY_EVENT(objects.sld_qsb, send_practice_qsb_slider_event_cb,
                       LV_EVENT_PRESS_LOST, NULL);
        ADD_LAZY_EVENT(objects.cbx_qrn, send_practice_qrn_checkbox_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrn, send_practice_qrn_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrn, send_practice_qrn_slider_event_cb,
                       LV_EVENT_RELEASED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrn, send_practice_qrn_slider_event_cb,
                       LV_EVENT_PRESS_LOST, NULL);
        ADD_LAZY_EVENT(objects.cbx_qrm, send_practice_qrm_checkbox_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrm, send_practice_qrm_slider_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrm, send_practice_qrm_slider_event_cb,
                       LV_EVENT_RELEASED, NULL);
        ADD_LAZY_EVENT(objects.sld_qrm, send_practice_qrm_slider_event_cb,
                       LV_EVENT_PRESS_LOST, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed,
                       send_practice_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_up,
                       send_practice_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_down,
                       send_practice_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        configure_scrollbar_binding(&s_scroll_send_practice,
                                    objects.txt_send_practice,
                                    objects.wgt_scroll_bar_send_practice__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_send_practice__btn_page_up,
                                    objects.wgt_scroll_bar_send_practice__btn_page_down,
                                    objects.wgt_scroll_bar_send_practice__pnl_scroll_track,
                                    objects.wgt_scroll_bar_send_practice__btn_knob,
                                    false, NULL, NULL, NULL);
        configure_send_practice_textarea();
        attach_time_toggle_cb(objects.wgt_title_bar_send_practice__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_send_practice__lbl_time);
        set_hidden(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        break;

    case SCREEN_ID_SCR_FIST_CHECK: {
        ADD_LAZY_EVENT(objects.wgt_title_bar_fist_check__btn_title_back,
                       fist_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_sent_letter, fist_character_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_repeat_sent, fist_repeat_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_repeat_receive, fist_repeat_received_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed,
                       fist_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_up,
                       fist_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_down,
                       fist_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_keyer_settings, fist_keyer_settings_event_cb,
                       LV_EVENT_CLICKED, NULL);
        fist_key_binding_t bindings[42];
        size_t binding_count = get_fist_key_bindings(bindings, 42);
        for (size_t i = 0; i < binding_count; i++) {
            ADD_LAZY_EVENT(bindings[i].button, fist_key_event_cb,
                           LV_EVENT_CLICKED,
                           (void *)(uintptr_t)(uint8_t)bindings[i].value);
        }
        initialize_fist_graphs();
        attach_time_toggle_cb(objects.wgt_title_bar_fist_check__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_fist_check__lbl_time);
        break;
    }

    case SCREEN_ID_SCR_SETTINGS_WIFI_NETWORKS: {
        ADD_LAZY_EVENT(objects.wgt_title_bar_wifi_networks__btn_title_back,
                       wifi_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.swt_switch_enable_wi_fi,
                       wifi_switch_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_t *wifi_row_panels[5] = {
            objects.wgt_ssid_1__pnl_wifi_network,
            objects.wgt_ssid_2__pnl_wifi_network,
            objects.wgt_ssid_3__pnl_wifi_network,
            objects.wgt_ssid_4__pnl_wifi_network,
            objects.wgt_ssid_5__pnl_wifi_network,
        };
        for (size_t i = 0; i < 5U; i++) {
            if (wifi_row_panels[i] != NULL) {
                wifi_enable_row_click_bubbling(wifi_row_panels[i]);
                ADD_LAZY_EVENT(wifi_row_panels[i], wifi_row_event_cb,
                               LV_EVENT_CLICKED, (void *)(uintptr_t)i);
                ADD_LAZY_EVENT(wifi_row_panels[i], wifi_row_event_cb,
                               LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)i);
            }
            ADD_LAZY_EVENT(wifi_forget_button((uint8_t)i),
                           wifi_forget_btn_event_cb, LV_EVENT_CLICKED,
                           (void *)(uintptr_t)i);
        }
        ADD_LAZY_EVENT(objects.btn_rescan, wifi_rescan_event_cb,
                       LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                                SCREEN_FAMILY_SETTINGS, "WI-FI");
        show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                               TITLE_BUTTONS(TITLE_BUTTON_BACK));
        set_hidden(objects.wgt_title_bar_wifi_networks__wgt_speed_control_titlebar,
                   true);
        configure_scrollbar_binding(&s_scroll_wifi_networks,
                                    objects.ctn_ssids,
                                    objects.wgt_scroll_bar_wifi_networks__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_wifi_networks__btn_page_up,
                                    objects.wgt_scroll_bar_wifi_networks__btn_page_down,
                                    objects.wgt_scroll_bar_wifi_networks__pnl_scroll_track,
                                    objects.wgt_scroll_bar_wifi_networks__btn_knob,
                                    false,
                                    wifi_virtual_max,
                                    wifi_virtual_pos,
                                    wifi_set_virtual_pos);
        render_wifi_networks_screen(NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_networks__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_networks__lbl_time);
        break;
    }

    case SCREEN_ID_SCR_SETTINGS_WIFI_SECURITY:
        ADD_LAZY_EVENT(objects.btn_show_wifi_password,
                       wifi_show_password_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_connect, wifi_connect_btn_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_wifi_security,
                       wifi_security_dropdown_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.ddn_wifi_eap_method,
                       wifi_eap_dropdown_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_pick_certificate, wifi_user_cert_pick_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.ddn_wifi_server_ca,
                       wifi_ca_dropdown_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        if (objects.kbr_wifi_keyboard != NULL) {
            ui_keyboard_style_init(objects.kbr_wifi_keyboard);
        }
        ADD_LAZY_EVENT(objects.kbr_wifi_keyboard, wifi_keyboard_event_cb,
                       LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.kbr_wifi_keyboard, wifi_keyboard_event_cb,
                       LV_EVENT_READY, NULL);
        ADD_LAZY_EVENT(objects.kbr_wifi_keyboard, wifi_keyboard_event_cb,
                       LV_EVENT_CANCEL, NULL);
        ADD_LAZY_EVENT(objects.btn_close, wifi_conn_close_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_accept, wifi_cert_accept_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_reject, wifi_cert_reject_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_identity,
                       wifi_security_text_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_identity,
                       wifi_security_text_event_cb, LV_EVENT_FOCUSED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_identity,
                       wifi_security_text_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_password,
                       wifi_security_text_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_password,
                       wifi_security_text_event_cb, LV_EVENT_FOCUSED, NULL);
        ADD_LAZY_EVENT(objects.txt_entry_wifi_password,
                       wifi_security_text_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_wifi_security__btn_title_back,
                       wifi_security_back_event_cb, LV_EVENT_CLICKED, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                                SCREEN_FAMILY_SETTINGS, "WI-FI SECURITY");
        set_hidden(objects.wgt_title_bar_wifi_security__wgt_speed_control_titlebar,
                   true);
        show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                               TITLE_BUTTONS(TITLE_BUTTON_BACK));
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_security__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_security__lbl_time);
        break;

    case SCREEN_ID_SCR_SETTINGS_WIFI_DETAILS:
        ADD_LAZY_EVENT(objects.wgt_title_bar_wifi_details__btn_title_back,
                       wifi_details_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.txt_wifi_details, wifi_details_scroll_event_cb,
                       LV_EVENT_SCROLL, NULL);
        ADD_LAZY_EVENT(objects.swt_switch_reconnect_automatically_wifi_details,
                       wifi_details_switch_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        ADD_LAZY_EVENT(objects.btn_forget_network_1, wifi_details_forget_event_cb,
                       LV_EVENT_CLICKED, NULL);
        configure_scrollbar_binding(&s_scroll_wifi_details,
                                    objects.txt_wifi_details,
                                    objects.wgt_scroll_bar_wifi_details__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_wifi_details__btn_page_up,
                                    objects.wgt_scroll_bar_wifi_details__btn_page_down,
                                    objects.wgt_scroll_bar_wifi_details__pnl_scroll_track,
                                    objects.wgt_scroll_bar_wifi_details__btn_knob,
                                    false, NULL, NULL, NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_details__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_wifi_details__lbl_time);
        break;

    case SCREEN_ID_SCR_FILE_MANAGER:
        ADD_LAZY_EVENT(objects.wgt_title_bar_file_manager__btn_title_no,
                       file_manager_no_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_file_manager__btn_title_yes,
                       file_manager_yes_event_cb, LV_EVENT_CLICKED, NULL);
        file_manager_attach_row_callbacks();
        prepare_file_manager_screen();
        configure_file_manager_scrollbar();
        attach_time_toggle_cb(objects.wgt_title_bar_file_manager__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_file_manager__lbl_time);
        break;

    case SCREEN_ID_SCR_RECEIVE_BOOK: {
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive_1__btn_title_back,
                       receive_book_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_open, receive_book_open_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_play_pause, receive_book_play_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_back_page, receive_book_delta_event_cb,
                       LV_EVENT_CLICKED, (void *)(intptr_t)0);
        ADD_LAZY_EVENT(objects.btn_forward_page, receive_book_delta_event_cb,
                       LV_EVENT_CLICKED, (void *)(intptr_t)1);
        ADD_LAZY_EVENT(objects.btn_back_word, receive_book_delta_event_cb,
                       LV_EVENT_CLICKED, (void *)(intptr_t)0x10);
        ADD_LAZY_EVENT(objects.btn_forward_word, receive_book_delta_event_cb,
                       LV_EVENT_CLICKED, (void *)(intptr_t)0x11);
        ADD_LAZY_EVENT(objects.btn_page_number, receive_book_page_number_event_cb,
                       LV_EVENT_CLICKED, NULL);
        lv_obj_t *digits[10] = {
            objects.btn_numeric_zero, objects.btn_numeric_one,
            objects.btn_numeric_two, objects.btn_numeric_three,
            objects.btn_numeric_four, objects.btn_numeric_five,
            objects.btn_numeric_six, objects.btn_numeric_seven,
            objects.btn_numeric_eight, objects.btn_numeric_nine,
        };
        for (intptr_t digit = 0; digit < 10; digit++) {
            ADD_LAZY_EVENT(digits[digit], receive_book_numeric_event_cb,
                           LV_EVENT_CLICKED, (void *)digit);
        }
        ADD_LAZY_EVENT(objects.btn_numeric_delete_left,
                       receive_book_delete_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_numeric_go, receive_book_go_event_cb,
                       LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed,
                       receive_book_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_up,
                       receive_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_down,
                       receive_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        configure_scrollbar_binding(&s_scroll_receive_book,
                                    objects.txt_receive_book,
                                    objects.wgt_scroll_bar_receive_book__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_receive_book__btn_page_up,
                                    objects.wgt_scroll_bar_receive_book__btn_page_down,
                                    objects.wgt_scroll_bar_receive_book__pnl_scroll_track,
                                    objects.wgt_scroll_bar_receive_book__btn_knob,
                                    false,
                                    receive_book_virtual_max,
                                    receive_book_virtual_pos,
                                    receive_book_set_virtual_pos);
        ADD_LAZY_EVENT(objects.wgt_scroll_bar_receive_book__btn_knob,
                       receive_book_drag_event_cb, LV_EVENT_PRESSED, NULL);
        ADD_LAZY_EVENT(objects.wgt_scroll_bar_receive_book__btn_knob,
                       receive_book_drag_event_cb, LV_EVENT_RELEASED, NULL);
        ADD_LAZY_EVENT(objects.wgt_scroll_bar_receive_book__btn_knob,
                       receive_book_drag_event_cb, LV_EVENT_PRESS_LOST, NULL);
        attach_time_toggle_cb(objects.wgt_title_bar_receive_1__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_receive_1__lbl_time);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_receive_1),
                                SCREEN_FAMILY_RECEIVE, "BOOK");
        receive_book_prepare_screen();
        break;
    }

    case SCREEN_ID_SCR_C6_FIRMWARE_UPGRADE:
        ADD_LAZY_EVENT(objects.wgt_c6_update_message__btn_action_green,
                       c6_action_event_cb, LV_EVENT_CLICKED, (void *)0);
        ADD_LAZY_EVENT(objects.wgt_c6_update_message__btn_action_red,
                       c6_action_event_cb, LV_EVENT_CLICKED, (void *)1);
        ADD_LAZY_EVENT(objects.wgt_c6_update_message__btn_action_yellow,
                       c6_action_event_cb, LV_EVENT_CLICKED, (void *)2);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_c6_upgrade),
                                SCREEN_FAMILY_SETTINGS, "WI-FI RADIO FIRMWARE UPDATE");
        ADD_LAZY_EVENT(objects.wgt_title_bar_c6_upgrade__btn_title_no,
                       c6_action_event_cb, LV_EVENT_CLICKED, (void *)1);
        attach_time_toggle_cb(objects.wgt_title_bar_c6_upgrade__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_c6_upgrade__lbl_time);
        if (!s_battery_status_valid)
            lv_label_set_text_static(objects.wgt_title_bar_c6_upgrade__lbl_battery_percent, "--%");
        show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_c6_upgrade),
                               TITLE_BUTTONS(TITLE_BUTTON_NO));
        set_hidden(objects.wgt_title_bar_c6_upgrade__wgt_speed_control_titlebar, true);
        break;

    case SCREEN_ID_SCR_DIAGNOSTICS:
        ADD_LAZY_EVENT(objects.btn_update_c6_firmware, c6_open_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_speaker,
                       diagnostics_speaker_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_diagnostics__btn_title_no,
                       diagnostics_cancel_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_diagnostics__btn_title_yes,
                       diagnostics_accept_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_potentiometer_min,
                       diagnostics_capture_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.btn_potentiometer_max,
                       diagnostics_capture_event_cb, LV_EVENT_CLICKED, (void *)1);
        attach_time_toggle_cb(objects.wgt_title_bar_diagnostics__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_diagnostics__lbl_time);
        break;

    case SCREEN_ID_SCR_TTS_TEST:
        ADD_LAZY_EVENT(objects.wgt_title_bar_tts_test__btn_title_back,
                       tts_test_back_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_tts_test__btn_title_yes,
                       tts_test_start_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed,
                       tts_test_speed_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed_up,
                       receive_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        ADD_LAZY_EVENT(objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__btn_speed_down,
                       receive_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        configure_scrollbar_binding(&s_scroll_tts_test,
                                    objects.txt_tts_test,
                                    objects.wgt_scroll_bar_tts_test__ctn_scroll_bar,
                                    objects.wgt_scroll_bar_tts_test__btn_page_up,
                                    objects.wgt_scroll_bar_tts_test__btn_page_down,
                                    objects.wgt_scroll_bar_tts_test__pnl_scroll_track,
                                    objects.wgt_scroll_bar_tts_test__btn_knob,
                                    false, NULL, NULL, NULL);
        apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_tts_test),
                                SCREEN_FAMILY_RECEIVE, "TTS TEST");
        set_hidden(objects.wgt_title_bar_tts_test__wgt_speed_control_titlebar__pnl_speed_controls,
                   true);
        attach_time_toggle_cb(objects.wgt_title_bar_tts_test__ctn_time);
        attach_time_toggle_cb(objects.wgt_title_bar_tts_test__lbl_time);
        break;

    default:
        break;
    }

    if (s_battery_status_valid) {
        update_battery_all_screens(&s_battery_status);
    }
    update_wifi_all_screens(s_wifi_connected);
    update_time_label();
#undef ADD_LAZY_EVENT
}

esp_err_t ui_app_set_action_handler(ui_app_action_cb_t callback, void *ctx)
{
    s_action_cb = callback;
    s_action_ctx = ctx;

    // Each screen now attaches its own callbacks exactly once from
    // initialize_lazy_screen(). The main screen was initialized by
    // ui_app_init(); later screens are initialized on first navigation.
    s_action_handlers_attached = true;
    ESP_LOGI(TAG, "UI action handler installed; screen callbacks are lazy");
    return ESP_OK;

    if (!s_action_handlers_attached) {
        if (objects.btn_nav_send != NULL) {
            lv_obj_add_event_cb(objects.btn_nav_send, send_nav_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_nav_receive != NULL) {
            lv_obj_add_event_cb(objects.btn_nav_receive, receive_nav_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_nav_settings != NULL) {
            lv_obj_add_event_cb(objects.btn_nav_settings, settings_nav_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_send_practice__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_send_practice__btn_title_back,
                                send_practice_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_send_practice__btn_title_wrench != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_send_practice__btn_title_wrench,
                                send_practice_preset_panel_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_shuffle != NULL) {
            lv_obj_add_event_cb(objects.btn_shuffle,
                                send_practice_shuffle_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        for (size_t i = 0; i < UI_ADV_PRESET_COUNT; i++) {
            lv_obj_t *button = send_preset_button(i);
            if (button != NULL) {
                lv_obj_add_event_cb(button, send_practice_preset_event_cb,
                                    LV_EVENT_CLICKED,
                                    (void *)(uintptr_t)i);
            }
        }
        if (objects.btn_mute != NULL) {
            lv_obj_add_event_cb(objects.btn_mute,
                                send_practice_mute_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.cbx_qsb != NULL) {
            lv_obj_add_event_cb(objects.cbx_qsb,
                                send_practice_qsb_checkbox_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.sld_qsb != NULL) {
            lv_obj_add_event_cb(objects.sld_qsb,
                                send_practice_qsb_slider_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_add_event_cb(objects.sld_qsb,
                                send_practice_qsb_slider_event_cb,
                                LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(objects.sld_qsb,
                                send_practice_qsb_slider_event_cb,
                                LV_EVENT_PRESS_LOST, NULL);
        }
        if (objects.cbx_qrn != NULL) {
            lv_obj_add_event_cb(objects.cbx_qrn,
                                send_practice_qrn_checkbox_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.sld_qrn != NULL) {
            lv_obj_add_event_cb(objects.sld_qrn,
                                send_practice_qrn_slider_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_add_event_cb(objects.sld_qrn,
                                send_practice_qrn_slider_event_cb,
                                LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(objects.sld_qrn,
                                send_practice_qrn_slider_event_cb,
                                LV_EVENT_PRESS_LOST, NULL);
        }
        if (objects.cbx_qrm != NULL) {
            lv_obj_add_event_cb(objects.cbx_qrm,
                                send_practice_qrm_checkbox_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.sld_qrm != NULL) {
            lv_obj_add_event_cb(objects.sld_qrm,
                                send_practice_qrm_slider_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_add_event_cb(objects.sld_qrm,
                                send_practice_qrm_slider_event_cb,
                                LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(objects.sld_qrm,
                                send_practice_qrm_slider_event_cb,
                                LV_EVENT_PRESS_LOST, NULL);
        }
        if (objects.wgt_title_bar_game__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_game__btn_title_back,
                                game_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_menu_sub__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_menu_sub__btn_title_back,
                                submenu_home_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        for (size_t i = 0; i < 12U; i++) {
            lv_obj_t *button = submenu_button(i);
            if (button != NULL) {
                lv_obj_add_event_cb(button, sub_item_event_cb, LV_EVENT_CLICKED,
                                    (void *)(uintptr_t)i);
            }
        }
        if (objects.wgt_title_bar_receive__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_receive__btn_title_back,
                                receive_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive_1__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_receive_1__btn_title_back,
                                receive_book_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_open != NULL) {
            lv_obj_add_event_cb(objects.btn_open, receive_book_open_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_play_pause != NULL) {
            lv_obj_add_event_cb(objects.btn_play_pause,
                                receive_book_play_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_back_page != NULL) {
            lv_obj_add_event_cb(objects.btn_back_page,
                                receive_book_delta_event_cb,
                                LV_EVENT_CLICKED, (void *)(intptr_t)0);
        }
        if (objects.btn_forward_page != NULL) {
            lv_obj_add_event_cb(objects.btn_forward_page,
                                receive_book_delta_event_cb,
                                LV_EVENT_CLICKED, (void *)(intptr_t)1);
        }
        if (objects.btn_back_word != NULL) {
            lv_obj_add_event_cb(objects.btn_back_word,
                                receive_book_delta_event_cb,
                                LV_EVENT_CLICKED, (void *)(intptr_t)0x10);
        }
        if (objects.btn_forward_word != NULL) {
            lv_obj_add_event_cb(objects.btn_forward_word,
                                receive_book_delta_event_cb,
                                LV_EVENT_CLICKED, (void *)(intptr_t)0x11);
        }
        if (objects.btn_page_number != NULL) {
            lv_obj_add_event_cb(objects.btn_page_number,
                                receive_book_page_number_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        {
            lv_obj_t *digits[10] = {
                objects.btn_numeric_zero, objects.btn_numeric_one,
                objects.btn_numeric_two, objects.btn_numeric_three,
                objects.btn_numeric_four, objects.btn_numeric_five,
                objects.btn_numeric_six, objects.btn_numeric_seven,
                objects.btn_numeric_eight, objects.btn_numeric_nine,
            };
            for (intptr_t digit = 0; digit < 10; digit++) {
                if (digits[digit] != NULL) {
                    lv_obj_add_event_cb(digits[digit],
                                        receive_book_numeric_event_cb,
                                        LV_EVENT_CLICKED,
                                        (void *)digit);
                }
            }
        }
        if (objects.btn_numeric_delete_left != NULL) {
            lv_obj_add_event_cb(objects.btn_numeric_delete_left,
                                receive_book_delete_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_numeric_go != NULL) {
            lv_obj_add_event_cb(objects.btn_numeric_go,
                                receive_book_go_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_settings__btn_title_no != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_settings__btn_title_no,
                                settings_cancel_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_settings__btn_title_yes != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_settings__btn_title_yes,
                                settings_save_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_wifi_networks__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_wifi_networks__btn_title_back,
                                wifi_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.swt_switch_enable_wi_fi != NULL) {
            lv_obj_add_event_cb(objects.swt_switch_enable_wi_fi,
                                wifi_switch_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        {
            lv_obj_t *wifi_row_panels[5] = {
                objects.wgt_ssid_1__pnl_wifi_network,
                objects.wgt_ssid_2__pnl_wifi_network,
                objects.wgt_ssid_3__pnl_wifi_network,
                objects.wgt_ssid_4__pnl_wifi_network,
                objects.wgt_ssid_5__pnl_wifi_network,
            };
            for (size_t i = 0; i < 5U; i++) {
                if (wifi_row_panels[i] != NULL) {
                    wifi_enable_row_click_bubbling(wifi_row_panels[i]);
                    lv_obj_add_event_cb(wifi_row_panels[i], wifi_row_event_cb,
                                        LV_EVENT_CLICKED,
                                        (void *)(uintptr_t)i);
                    lv_obj_add_event_cb(wifi_row_panels[i], wifi_row_event_cb,
                                        LV_EVENT_LONG_PRESSED,
                                        (void *)(uintptr_t)i);
                }
                lv_obj_t *forget = wifi_forget_button((uint8_t)i);
                if (forget != NULL) {
                    lv_obj_add_event_cb(forget, wifi_forget_btn_event_cb,
                                        LV_EVENT_CLICKED,
                                        (void *)(uintptr_t)i);
                }
            }
        }
        if (objects.btn_rescan != NULL) {
            lv_obj_add_event_cb(objects.btn_rescan, wifi_rescan_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_show_wifi_password != NULL) {
            lv_obj_add_event_cb(objects.btn_show_wifi_password,
                                wifi_show_password_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.btn_connect != NULL) {
            lv_obj_add_event_cb(objects.btn_connect, wifi_connect_btn_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.ddn_wifi_security != NULL) {
            lv_obj_add_event_cb(objects.ddn_wifi_security,
                                wifi_security_dropdown_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.ddn_wifi_eap_method != NULL) {
            lv_obj_add_event_cb(objects.ddn_wifi_eap_method,
                                wifi_eap_dropdown_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.btn_pick_certificate != NULL) {
            lv_obj_add_event_cb(objects.btn_pick_certificate,
                                wifi_user_cert_pick_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.ddn_wifi_server_ca != NULL) {
            lv_obj_add_event_cb(objects.ddn_wifi_server_ca,
                                wifi_ca_dropdown_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.kbr_wifi_keyboard != NULL) {
            ui_keyboard_style_init(objects.kbr_wifi_keyboard);
            lv_obj_add_event_cb(objects.kbr_wifi_keyboard,
                                wifi_keyboard_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_add_event_cb(objects.kbr_wifi_keyboard,
                                wifi_keyboard_event_cb, LV_EVENT_READY, NULL);
            lv_obj_add_event_cb(objects.kbr_wifi_keyboard,
                                wifi_keyboard_event_cb, LV_EVENT_CANCEL, NULL);
        }
        if (objects.btn_close != NULL) {
            lv_obj_add_event_cb(objects.btn_close, wifi_conn_close_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_accept != NULL) {
            lv_obj_add_event_cb(objects.btn_accept, wifi_cert_accept_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_reject != NULL) {
            lv_obj_add_event_cb(objects.btn_reject, wifi_cert_reject_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.txt_entry_wifi_identity != NULL) {
            lv_obj_add_event_cb(objects.txt_entry_wifi_identity,
                                wifi_security_text_event_cb,
                                LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(objects.txt_entry_wifi_identity,
                                wifi_security_text_event_cb,
                                LV_EVENT_FOCUSED, NULL);
            lv_obj_add_event_cb(objects.txt_entry_wifi_identity,
                                wifi_security_text_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.txt_entry_wifi_password != NULL) {
            lv_obj_add_event_cb(objects.txt_entry_wifi_password,
                                wifi_security_text_event_cb,
                                LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(objects.txt_entry_wifi_password,
                                wifi_security_text_event_cb,
                                LV_EVENT_FOCUSED, NULL);
            lv_obj_add_event_cb(objects.txt_entry_wifi_password,
                                wifi_security_text_event_cb,
                                LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.wgt_title_bar_wifi_security__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_wifi_security__btn_title_back,
                                wifi_security_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_wifi_details__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_wifi_details__btn_title_back,
                                wifi_details_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.txt_wifi_details != NULL) {
            lv_obj_add_event_cb(objects.txt_wifi_details,
                                wifi_details_scroll_event_cb,
                                LV_EVENT_SCROLL, NULL);
        }
        lv_obj_t *wifi_details_switch =
            objects.swt_switch_reconnect_automatically_wifi_details;
        if (wifi_details_switch != NULL) {
            lv_obj_add_event_cb(
                wifi_details_switch,
                wifi_details_switch_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
        }
        if (objects.btn_forget_network_1 != NULL) {
            lv_obj_add_event_cb(objects.btn_forget_network_1,
                                wifi_details_forget_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_file_manager__btn_title_no != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_file_manager__btn_title_no,
                                file_manager_no_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_file_manager__btn_title_yes != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_file_manager__btn_title_yes,
                                file_manager_yes_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        file_manager_attach_row_callbacks();
        if (objects.wgt_title_bar_game_setup__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_game_setup__btn_title_back,
                                game_setup_back_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_start_game != NULL) {
            lv_obj_add_event_cb(objects.btn_start_game, game_setup_start_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed,
                                receive_speed_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_up != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_up,
                                receive_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_down != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__btn_speed_down,
                                receive_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_diagnostics__btn_title_no != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_diagnostics__btn_title_no,
                                diagnostics_cancel_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_diagnostics__btn_title_yes != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_diagnostics__btn_title_yes,
                                diagnostics_accept_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_potentiometer_min != NULL) {
            lv_obj_add_event_cb(objects.btn_potentiometer_min,
                                diagnostics_capture_event_cb,
                                LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_potentiometer_max != NULL) {
            lv_obj_add_event_cb(objects.btn_potentiometer_max,
                                diagnostics_capture_event_cb,
                                LV_EVENT_CLICKED, (void *)1);
        }
        if (objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed,
                receive_book_speed_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_up != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_up,
                receive_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_down != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_receive_1__wgt_speed_control_titlebar__btn_speed_down,
                receive_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed,
                                send_practice_speed_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_up != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_up,
                                send_practice_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_down != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__btn_speed_down,
                                send_practice_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed,
                                game_speed_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_up != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_up,
                                game_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_down != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_game__wgt_speed_control_titlebar__btn_speed_down,
                                game_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_fist_check__btn_title_back != NULL) {
            lv_obj_add_event_cb(objects.wgt_title_bar_fist_check__btn_title_back,
                                fist_back_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_sent_letter != NULL) {
            lv_obj_add_event_cb(objects.btn_sent_letter,
                                fist_character_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_repeat_sent != NULL) {
            lv_obj_add_event_cb(objects.btn_repeat_sent,
                                fist_repeat_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_repeat_receive != NULL) {
            lv_obj_add_event_cb(objects.btn_repeat_receive,
                                fist_repeat_received_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed,
                fist_speed_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_up != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_up,
                fist_speed_up_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_down != NULL) {
            lv_obj_add_event_cb(
                objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__btn_speed_down,
                fist_speed_down_event_cb, LV_EVENT_CLICKED, NULL);
        }
        if (objects.btn_keyer_settings != NULL) {
            lv_obj_add_event_cb(objects.btn_keyer_settings,
                                fist_keyer_settings_event_cb, LV_EVENT_CLICKED, NULL);
        }
        fist_key_binding_t bindings[42];
        size_t binding_count = get_fist_key_bindings(bindings, 42);
        for (size_t i = 0; i < binding_count; i++) {
            if (bindings[i].button != NULL) {
                lv_obj_add_event_cb(bindings[i].button, fist_key_event_cb,
                                    LV_EVENT_CLICKED,
                                    (void *)(uintptr_t)(uint8_t)bindings[i].value);
            }
        }

        if (objects.wgt_scroll_bar_receive_book__btn_knob != NULL) {
            lv_obj_add_event_cb(objects.wgt_scroll_bar_receive_book__btn_knob,
                                receive_book_drag_event_cb,
                                LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(objects.wgt_scroll_bar_receive_book__btn_knob,
                                receive_book_drag_event_cb,
                                LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(objects.wgt_scroll_bar_receive_book__btn_knob,
                                receive_book_drag_event_cb,
                                LV_EVENT_PRESS_LOST, NULL);
        }
        configure_send_practice_textarea();
        configure_receive_textarea();
        configure_time_display_toggles();
        initialize_fist_graphs();
        s_action_handlers_attached = true;
    }

    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_menu_main),
                            SCREEN_FAMILY_HOME, NULL);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_settings),
                            SCREEN_FAMILY_SETTINGS, NULL);
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_send_practice),
                            SCREEN_FAMILY_SEND, "PRACTICE");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game),
                            SCREEN_FAMILY_SEND, "COPY ONE");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_receive),
                            SCREEN_FAMILY_RECEIVE, "LETTERS");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_receive_1),
                            SCREEN_FAMILY_RECEIVE, "BOOK");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_game_setup),
                            SCREEN_FAMILY_RECEIVE, "WORDS SETUP");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_fist_check),
                            SCREEN_FAMILY_SEND, "TIMING CHECK");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                            SCREEN_FAMILY_SETTINGS, "WI-FI");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                            SCREEN_FAMILY_SETTINGS, "WI-FI SECURITY");
    apply_title_bar_profile(TITLE_BAR_REFS(wgt_title_bar_diagnostics),
                            SCREEN_FAMILY_SETTINGS, "DIAGNOSTICS");
    prepare_file_manager_screen();
    receive_book_prepare_screen();
    set_hidden(objects.wgt_title_bar_game_setup__wgt_speed_control_titlebar, true);
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_networks),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK));
    show_title_bar_buttons(TITLE_BAR_REFS(wgt_title_bar_wifi_security),
                           TITLE_BUTTONS(TITLE_BUTTON_BACK));
    set_hidden(objects.wgt_title_bar_wifi_networks__wgt_speed_control_titlebar, true);
    set_hidden(objects.wgt_title_bar_wifi_security__wgt_speed_control_titlebar, true);
    render_wifi_networks_screen(NULL);
    hide_settings_templates();
    set_hidden(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls, true);
    set_hidden(objects.wgt_title_bar_send_practice__wgt_speed_control_titlebar__pnl_speed_controls, true);
    set_hidden(objects.wgt_title_bar_game__wgt_speed_control_titlebar__pnl_speed_controls, true);
    set_hidden(objects.wgt_title_bar_fist_check__wgt_speed_control_titlebar__pnl_speed_controls,
               true);
    update_all_scrollbars();
    ESP_LOGI(TAG, "UI action handlers attached");
    return ESP_OK;
}

void ui_app_task(void *arg)
{
    QueueHandle_t q = ui_events_get_queue();
    ui_event_t evt;

    ui_events_set_consumer_task(xTaskGetCurrentTaskHandle());

    for (;;) {
        uint8_t events_handled = 0;

        // Process a bounded event batch before ticking/yielding. LVGL text
        // layout can be expensive on receive screens; an unbounded drain can
        // starve IDLE0 long enough to trip the task watchdog.
        while (events_handled < UI_EVENTS_PER_LOOP_MAX &&
               xQueueReceive(q, &evt, 0) == pdTRUE) {
            while (!board_display_lock(1000)) {
                ESP_LOGE(TAG, "LVGL lock timeout while handling event type %d; retrying",
                         (int)evt.type);
            }
            handle_event(&evt);
            board_display_unlock();
            events_handled++;
        }

        // Tick EEZ Studio state machine: handles screen animations and flow updates.
        if (board_display_lock(10)) {
            ui_tick();
            c6_maybe_prompt();
            board_display_unlock();
        }

        if (events_handled >= UI_EVENTS_PER_LOOP_MAX) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
    }
}

// ---------------------------------------------------------------------------
// Development self-test for per-screen teardown (#40, ADR 0004). Builds,
// shows and tears down every screen `cycles` times through the normal
// navigation and teardown paths, logging free internal heap, the largest
// internal block, free PSRAM and per-screen build time. It runs as an LVGL
// timer so the display keeps rendering between steps. Compiled out unless
// CONFIG_APP_DEVELOPMENT_SELF_TESTS; main.c also requires the diagnostics
// master and diagnostics.selfTests.screenTeardown.
// ---------------------------------------------------------------------------
#if defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) && CONFIG_APP_DEVELOPMENT_SELF_TESTS

#define SCREEN_TEARDOWN_TEST_TAG "ui_teardown_test"
#define SCREEN_TEARDOWN_TEST_PERIOD_MS 20U
#define SCREEN_TEARDOWN_TEST_WAIT_TICKS 50U
// Boot-time Wi-Fi join, SNTP and similar allocate internal heap for tens of
// seconds after boot and showed up as false heap loss on the first screen
// (#40, first device run: Wi-Fi stopped at 45 s). Start after they settle.
#define SCREEN_TEARDOWN_TEST_START_AFTER_US (90LL * 1000000LL)
// Unrelated tasks (Wi-Fi, audio, logging) allocate concurrently, so a
// screen fails the "no net heap loss" check only beyond this tolerance.
#define SCREEN_TEARDOWN_TEST_LEAK_TOLERANCE 1024L

typedef enum {
    SCREEN_TEARDOWN_TEST_WAIT_READY = 0,
    SCREEN_TEARDOWN_TEST_PREPARE,
    SCREEN_TEARDOWN_TEST_BUILD,
    SCREEN_TEARDOWN_TEST_LEAVE,
    SCREEN_TEARDOWN_TEST_CHECK,
} screen_teardown_test_phase_t;

typedef struct {
    size_t internal_free;
    size_t internal_largest;
    size_t psram_free;
} screen_teardown_heap_t;

static struct {
    lv_timer_t *timer;
    screen_teardown_test_phase_t phase;
    enum ScreensEnum screen;
    uint16_t cycles;
    uint16_t cycle;
    uint16_t wait_ticks;
    int64_t build_us_total;
    int64_t build_us_max;
    screen_teardown_heap_t baseline;
    screen_teardown_heap_t run_start;
    uint32_t screens_failed;
    uint32_t screens_passed;
    bool screen_failed;
} s_teardown_test;

static screen_teardown_heap_t screen_teardown_heap_now(void)
{
    return (screen_teardown_heap_t){
        .internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        .internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        .psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
    };
}

static enum ScreensEnum screen_teardown_test_home(enum ScreensEnum screen)
{
    return screen == SCREEN_ID_SCR_MENU_MAIN ? SCREEN_ID_SCR_MENU_SUB :
                                               SCREEN_ID_SCR_MENU_MAIN;
}

static void screen_teardown_test_fail(const char *what)
{
    s_teardown_test.screen_failed = true;
    ESP_LOGE(SCREEN_TEARDOWN_TEST_TAG, "screen %d cycle %u: %s",
             (int)s_teardown_test.screen, (unsigned)s_teardown_test.cycle, what);
}

static void screen_teardown_test_report_screen(void)
{
    screen_teardown_heap_t now = screen_teardown_heap_now();
    long internal_delta = (long)now.internal_free -
                          (long)s_teardown_test.baseline.internal_free;
    long psram_delta = (long)now.psram_free -
                       (long)s_teardown_test.baseline.psram_free;
    bool leaked = internal_delta < -SCREEN_TEARDOWN_TEST_LEAK_TOLERANCE ||
                  psram_delta < -SCREEN_TEARDOWN_TEST_LEAK_TOLERANCE;
    bool passed = !s_teardown_test.screen_failed && !leaked;
    uint16_t built = s_teardown_test.cycles;

    ESP_LOGW(SCREEN_TEARDOWN_TEST_TAG,
             "screen %2d %s: %u cycles, build avg %lld us max %lld us; "
             "internal free %u -> %u (%+ld), largest %u -> %u; "
             "PSRAM free %u -> %u (%+ld)",
             (int)s_teardown_test.screen, passed ? "PASS" : "FAIL",
             (unsigned)built,
             (long long)(s_teardown_test.build_us_total / (built ? built : 1U)),
             (long long)s_teardown_test.build_us_max,
             (unsigned)s_teardown_test.baseline.internal_free,
             (unsigned)now.internal_free, internal_delta,
             (unsigned)s_teardown_test.baseline.internal_largest,
             (unsigned)now.internal_largest,
             (unsigned)s_teardown_test.baseline.psram_free,
             (unsigned)now.psram_free, psram_delta);
    if (passed) {
        s_teardown_test.screens_passed++;
    } else {
        s_teardown_test.screens_failed++;
    }
}

static void screen_teardown_test_finish(void)
{
    app_load_screen(SCREEN_ID_SCR_MENU_MAIN);
    screen_teardown_heap_t now = screen_teardown_heap_now();
    esp_log_level_set(TAG, ESP_LOG_INFO);
    ESP_LOGW(SCREEN_TEARDOWN_TEST_TAG,
             "--- screen teardown self-test %s: %u passed, %u failed; "
             "internal free %u -> %u, largest %u -> %u, PSRAM free %u -> %u ---",
             s_teardown_test.screens_failed == 0U ? "PASS" : "FAIL",
             (unsigned)s_teardown_test.screens_passed,
             (unsigned)s_teardown_test.screens_failed,
             (unsigned)s_teardown_test.run_start.internal_free,
             (unsigned)now.internal_free,
             (unsigned)s_teardown_test.run_start.internal_largest,
             (unsigned)now.internal_largest,
             (unsigned)s_teardown_test.run_start.psram_free,
             (unsigned)now.psram_free);
    lv_timer_delete(s_teardown_test.timer);
    s_teardown_test.timer = NULL;
}

static void screen_teardown_test_next_screen(void)
{
    if (s_teardown_test.screen >= _SCREEN_ID_LAST) {
        screen_teardown_test_finish();
        return;
    }
    s_teardown_test.screen = (enum ScreensEnum)(s_teardown_test.screen + 1);
    s_teardown_test.cycle = 0;
    s_teardown_test.build_us_total = 0;
    s_teardown_test.build_us_max = 0;
    s_teardown_test.screen_failed = false;
    s_teardown_test.phase = SCREEN_TEARDOWN_TEST_PREPARE;
}

static void screen_teardown_test_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    enum ScreensEnum screen = s_teardown_test.screen;
    enum ScreensEnum home = screen_teardown_test_home(screen);

    switch (s_teardown_test.phase) {
    case SCREEN_TEARDOWN_TEST_WAIT_READY:
        if (ui_startup_animation_pending() ||
            esp_timer_get_time() < SCREEN_TEARDOWN_TEST_START_AFTER_US) {
            return;
        }
        // The per-build "Lazy UI screen created" lines would swamp the log.
        esp_log_level_set(TAG, ESP_LOG_WARN);
        s_teardown_test.run_start = screen_teardown_heap_now();
        ESP_LOGW(SCREEN_TEARDOWN_TEST_TAG,
                 "--- screen teardown self-test: %u screens x %u cycles ---",
                 (unsigned)(_SCREEN_ID_LAST - _SCREEN_ID_FIRST + 1),
                 (unsigned)s_teardown_test.cycles);
        s_teardown_test.screen = (enum ScreensEnum)(_SCREEN_ID_FIRST - 1);
        screen_teardown_test_next_screen();
        return;

    case SCREEN_TEARDOWN_TEST_PREPARE:
        // Start every screen from "not built": show a home screen and tear
        // down a copy left over from normal use.
        app_load_screen(home);
        if (ui_app_screen_object(screen) != NULL &&
            !ui_app_request_screen_teardown(screen)) {
            screen_teardown_test_fail("initial teardown request refused");
        }
        s_teardown_test.wait_ticks = 0;
        s_teardown_test.phase = SCREEN_TEARDOWN_TEST_CHECK;
        return;

    case SCREEN_TEARDOWN_TEST_BUILD: {
        int64_t started = esp_timer_get_time();
        app_ensure_screen(screen);
        int64_t elapsed = esp_timer_get_time() - started;
        if (!isScreenCreated(screen)) {
            screen_teardown_test_fail("build failed");
            screen_teardown_test_report_screen();
            screen_teardown_test_next_screen();
            return;
        }
        s_teardown_test.build_us_total += elapsed;
        if (elapsed > s_teardown_test.build_us_max) {
            s_teardown_test.build_us_max = elapsed;
        }
        app_load_screen(screen);
        if (lv_screen_active() != ui_app_screen_object(screen)) {
            screen_teardown_test_fail("screen not shown");
        }
        s_teardown_test.phase = SCREEN_TEARDOWN_TEST_LEAVE;
        return;
    }

    case SCREEN_TEARDOWN_TEST_LEAVE:
        // The screen has rendered for one period. Teardown of the active
        // screen must be refused; after navigating away it must be accepted.
        if (ui_app_request_screen_teardown(screen)) {
            screen_teardown_test_fail("teardown of the active screen accepted");
        }
        app_load_screen(home);
        if (!ui_app_request_screen_teardown(screen)) {
            screen_teardown_test_fail("teardown request refused");
        }
        s_teardown_test.wait_ticks = 0;
        s_teardown_test.phase = SCREEN_TEARDOWN_TEST_CHECK;
        return;

    case SCREEN_TEARDOWN_TEST_CHECK:
        if (isScreenCreated(screen) || ui_app_screen_object(screen) != NULL) {
            if (++s_teardown_test.wait_ticks < SCREEN_TEARDOWN_TEST_WAIT_TICKS) {
                return;
            }
            screen_teardown_test_fail("screen still built after teardown");
            screen_teardown_test_report_screen();
            screen_teardown_test_next_screen();
            return;
        }
        // Cycle 1 is the warm-up (first-use caches); measure from there.
        if (s_teardown_test.cycle == 1U) {
            s_teardown_test.baseline = screen_teardown_heap_now();
            s_teardown_test.build_us_total = 0;
            s_teardown_test.build_us_max = 0;
        }
        if (s_teardown_test.cycle > s_teardown_test.cycles) {
            screen_teardown_test_report_screen();
            screen_teardown_test_next_screen();
            return;
        }
        s_teardown_test.cycle++;
        s_teardown_test.phase = SCREEN_TEARDOWN_TEST_BUILD;
        return;
    }
}

#endif

void ui_app_start_screen_teardown_selftest(uint16_t cycles)
{
#if !defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) || !CONFIG_APP_DEVELOPMENT_SELF_TESTS
    (void)cycles;
#else
    if (s_teardown_test.timer != NULL || cycles == 0U) {
        return;
    }
    memset(&s_teardown_test, 0, sizeof(s_teardown_test));
    s_teardown_test.cycles = cycles;
    s_teardown_test.phase = SCREEN_TEARDOWN_TEST_WAIT_READY;
    s_teardown_test.timer = lv_timer_create(screen_teardown_test_timer_cb,
                                            SCREEN_TEARDOWN_TEST_PERIOD_MS,
                                            NULL);
#endif
}

#if MORSESCOUT_POWER_TEST
// ---------------------------------------------------------------------------
// Battery-calibration power test harness: UI driver (test builds only).
// work/ideas/elecrow-battery-soc-estimator/spec.md, increment 1.
//
// The harness task calls these with the display lock held. Navigation reuses
// the same internal functions the menu buttons call, so screens, actions and
// the router run their normal paths (TF-FR-005, TF-FR-007).
// ---------------------------------------------------------------------------

// The marker's right edge lines up with the right edge of the home title
// ("... Discover the Code"), so it covers "the Code" and leaves the Wi-Fi,
// battery percentage, battery and clock group visible (TF-FR-012, amended
// 2026-11-17). The edge is read from the home title once that screen is
// shown; until then the fallback inset clears the status group.
enum {
    POWER_TEST_MARKER_RIGHT_INSET_PX = 360,
    POWER_TEST_MARKER_TOP_PX = 10,
    POWER_TEST_CLOCK_POLL_MS = 100,
    POWER_TEST_SENSORS_INSET_PX = 16,
};

static lv_obj_t *s_power_test_marker;
// INA219 bench readout that replaces the serial console check. Hidden during
// runs so it adds no render load to measured phases.
static lv_obj_t *s_power_test_sensors;
static lv_timer_t *s_power_test_clock_timer;
static time_t s_power_test_last_second;
static uint32_t s_power_test_started_tick;
static uint32_t s_power_test_last_elapsed_s;
static char s_power_test_marker_code[16];
static ui_power_test_book_t s_power_test_book;

static void power_test_capture_book(const ui_receive_book_state_t *state)
{
    if (state == NULL) return;
    s_power_test_book.valid = true;
    s_power_test_book.indexing = state->indexing;
    s_power_test_book.playing = state->playing;
    s_power_test_book.current_page = state->current_page;
    s_power_test_book.total_pages = state->total_pages;
    snprintf(s_power_test_book.error, sizeof(s_power_test_book.error), "%s",
             state->error);
}

static int32_t s_power_test_marker_right_x = -1;

static void power_test_place_marker(void)
{
    if (s_power_test_marker == NULL) return;
    lv_obj_t *title = objects.wgt_title_bar_menu_main__lbl_title;
    if (s_power_test_marker_right_x < 0 && title != NULL &&
        lv_obj_get_screen(title) == lv_screen_active()) {
        lv_obj_update_layout(title);
        lv_area_t area;
        lv_obj_get_coords(title, &area);
        if (area.x2 > area.x1) s_power_test_marker_right_x = area.x2;
    }
    if (s_power_test_marker_right_x < 0) {
        lv_obj_align(s_power_test_marker, LV_ALIGN_TOP_RIGHT,
                     -POWER_TEST_MARKER_RIGHT_INSET_PX, POWER_TEST_MARKER_TOP_PX);
        return;
    }
    lv_obj_update_layout(s_power_test_marker);
    int32_t width = lv_obj_get_width(s_power_test_marker);
    lv_obj_set_pos(s_power_test_marker, s_power_test_marker_right_x + 1 - width,
                   POWER_TEST_MARKER_TOP_PX);
}

static void power_test_clock_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    if (now != s_power_test_last_second) {
        s_power_test_last_second = now;
        update_time_label();
    }
    uint32_t elapsed_s = lv_tick_elaps(s_power_test_started_tick) / 1000U;
    if (elapsed_s != s_power_test_last_elapsed_s && s_power_test_marker != NULL) {
        s_power_test_last_elapsed_s = elapsed_s;
        lv_label_set_text_fmt(s_power_test_marker, "%s %05lu",
                              s_power_test_marker_code, (unsigned long)elapsed_s);
        power_test_place_marker();
    }
}

void ui_app_power_test_set_active(bool active)
{
    if (active == s_power_test_active) return;
    s_power_test_active = active;
    if (active) {
        s_power_test_marker = lv_label_create(lv_layer_top());
        lv_obj_set_style_text_font(s_power_test_marker,
                                   &ui_font_roboto_mono_bold_28, 0);
        lv_obj_set_style_text_color(s_power_test_marker,
                                    ui_palette_color(COLOR_ID_TEXT_PRIMARY), 0);
        lv_obj_set_style_bg_color(s_power_test_marker,
                                  ui_palette_color(COLOR_ID_SCREEN_BG), 0);
        lv_obj_set_style_bg_opa(s_power_test_marker, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_power_test_marker,
                                      ui_palette_color(COLOR_ID_BORDER_FOCUS), 0);
        lv_obj_set_style_border_width(s_power_test_marker, 2, 0);
        lv_obj_set_style_radius(s_power_test_marker, 8, 0);
        lv_obj_set_style_pad_hor(s_power_test_marker, 8, 0);
        lv_obj_set_style_pad_ver(s_power_test_marker, 2, 0);
        lv_obj_set_style_text_align(s_power_test_marker, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_remove_flag(s_power_test_marker, LV_OBJ_FLAG_CLICKABLE);
        lv_label_set_text(s_power_test_marker, "");
        power_test_place_marker();
        s_power_test_last_second = 0;
        s_power_test_started_tick = lv_tick_get();
        s_power_test_last_elapsed_s = UINT32_MAX;
        s_power_test_marker_code[0] = '\0';
        s_power_test_clock_timer = lv_timer_create(power_test_clock_timer_cb,
                                                   POWER_TEST_CLOCK_POLL_MS, NULL);
    } else {
        if (s_power_test_clock_timer != NULL) {
            lv_timer_delete(s_power_test_clock_timer);
            s_power_test_clock_timer = NULL;
        }
        if (s_power_test_marker != NULL) {
            lv_obj_delete(s_power_test_marker);
            s_power_test_marker = NULL;
        }
    }
    if (s_power_test_sensors != NULL) {
        if (active) lv_obj_add_flag(s_power_test_sensors, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(s_power_test_sensors, LV_OBJ_FLAG_HIDDEN);
    }
    update_time_label();
}

void ui_app_power_test_set_sensor_text(const char *text)
{
    if (text == NULL || text[0] == '\0') {
        if (s_power_test_sensors != NULL) {
            lv_obj_delete(s_power_test_sensors);
            s_power_test_sensors = NULL;
        }
        return;
    }
    if (s_power_test_sensors == NULL) {
        s_power_test_sensors = lv_label_create(lv_layer_top());
        lv_obj_set_style_text_font(s_power_test_sensors, &ui_font_roboto_mono_bold_28, 0);
        lv_obj_set_style_text_color(s_power_test_sensors,
                                    ui_palette_color(COLOR_ID_TEXT_PRIMARY), 0);
        lv_obj_set_style_bg_color(s_power_test_sensors,
                                  ui_palette_color(COLOR_ID_SCREEN_BG), 0);
        lv_obj_set_style_bg_opa(s_power_test_sensors, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_power_test_sensors,
                                      ui_palette_color(COLOR_ID_BORDER_FOCUS), 0);
        lv_obj_set_style_border_width(s_power_test_sensors, 2, 0);
        lv_obj_set_style_radius(s_power_test_sensors, 8, 0);
        lv_obj_set_style_pad_hor(s_power_test_sensors, 8, 0);
        lv_obj_set_style_pad_ver(s_power_test_sensors, 2, 0);
        lv_obj_set_style_text_align(s_power_test_sensors, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_remove_flag(s_power_test_sensors, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_label_set_text(s_power_test_sensors, text);
    lv_obj_align(s_power_test_sensors, LV_ALIGN_BOTTOM_LEFT, POWER_TEST_SENSORS_INSET_PX,
                 -POWER_TEST_SENSORS_INSET_PX);
    if (s_power_test_active) lv_obj_add_flag(s_power_test_sensors, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_power_test_sensors, LV_OBJ_FLAG_HIDDEN);
}

bool ui_app_power_test_set_marker(const char *code)
{
    if (s_power_test_marker == NULL) return false;
    snprintf(s_power_test_marker_code, sizeof(s_power_test_marker_code), "%s",
             code != NULL ? code : "");
    uint32_t elapsed_s = lv_tick_elaps(s_power_test_started_tick) / 1000U;
    s_power_test_last_elapsed_s = elapsed_s;
    lv_label_set_text_fmt(s_power_test_marker, "%s %05lu", s_power_test_marker_code,
                          (unsigned long)elapsed_s);
    power_test_place_marker();
    // Redraw now so the marker change and the PHASE_START record share a UTC
    // second.
    lv_refr_now(NULL);
    return strcmp(s_power_test_marker_code, code != NULL ? code : "") == 0;
}

// Leaves the current activity the way its Back button does.
static void power_test_leave_activity(void)
{
    if (s_active_screen == SCREEN_ID_SCR_RECEIVE_BOOK) {
        receive_book_close_page_editor(false);
        invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_STOP);
    }
    stop_active_exercise();
}

static void power_test_start_receive_words(void)
{
    // Fixed options (TF-FR-005). Unlike the setup screen's Start button this
    // saves nothing to the Words setup preferences.
    app_ensure_screen(SCREEN_ID_SCR_RECEIVE);
    if (!isScreenCreated(SCREEN_ID_SCR_RECEIVE)) return;
    refresh_receive_words_list_options();
    s_receive_words_list_index = 0;
    s_receive_words_key_index = UI_RECEIVE_WORDS_KEY_PADDLE;
    s_receive_words_skill_index = UI_RECEIVE_WORDS_SKILL_AVERAGE;
    s_receive_words_duration_min = 2;
    s_receive_words_recognition_s = 2;
    s_receive_words_explain_abbreviations = false;
    receive_reset_pages();
    s_game_setup_kind = GAME_SETUP_RECEIVE_WORDS;
    configure_receive_words_controls();
    if (objects.wgt_title_bar_receive__lbl_title != NULL) {
        lv_label_set_text(objects.wgt_title_bar_receive__lbl_title, "WORDS");
    }
    set_hidden(objects.wgt_title_bar_receive__wgt_speed_control_titlebar__pnl_speed_controls, true);
    app_load_screen(SCREEN_ID_SCR_RECEIVE);
    ui_app_action_event_t action = {
        .action = UI_APP_ACTION_RECEIVE_WORDS_START,
        .data.receive_words = {
            .list_index = 0,
            .sender_key = UI_RECEIVE_WORDS_KEY_PADDLE,
            .sender_skill = UI_RECEIVE_WORDS_SKILL_AVERAGE,
            .duration_minutes = 2,
            .recognition_time_s = 2,
            .explain_abbreviations = false,
            .say_before = false,
            .say_after = true,
        },
    };
    invoke_action(&action);
}

bool ui_app_power_test_navigate(ui_power_test_nav_t target)
{
    switch (target) {
    case UI_POWER_TEST_NAV_HOME:
        power_test_leave_activity();
        app_load_screen(SCREEN_ID_SCR_MENU_MAIN);
        return s_active_screen == SCREEN_ID_SCR_MENU_MAIN;
    case UI_POWER_TEST_NAV_RECEIVE_LETTERS:
        power_test_leave_activity();
        prepare_receive_submenu();
        open_receive_letters();
        return s_active_screen == SCREEN_ID_SCR_RECEIVE;
    case UI_POWER_TEST_NAV_RECEIVE_WORDS:
        power_test_leave_activity();
        prepare_receive_submenu();
        power_test_start_receive_words();
        return s_active_screen == SCREEN_ID_SCR_RECEIVE;
    case UI_POWER_TEST_NAV_RECEIVE_BOOK:
        power_test_leave_activity();
        prepare_receive_submenu();
        memset(&s_power_test_book, 0, sizeof(s_power_test_book));
        open_receive_book();
        return s_active_screen == SCREEN_ID_SCR_RECEIVE_BOOK;
    case UI_POWER_TEST_NAV_RECEIVE_BOOK_PLAY:
        invoke_simple_action(UI_APP_ACTION_RECEIVE_BOOK_PLAY);
        return true;
    case UI_POWER_TEST_NAV_SEND_PRACTICE:
        power_test_leave_activity();
        prepare_send_submenu();
        open_send_practice(false);
        return s_active_screen == SCREEN_ID_SCR_SEND_PRACTICE;
    case UI_POWER_TEST_NAV_SETTINGS_MENU:
        power_test_leave_activity();
        prepare_settings_submenu();
        app_load_screen(SCREEN_ID_SCR_MENU_SUB);
        return s_active_screen == SCREEN_ID_SCR_MENU_SUB;
    }
    return false;
}

bool ui_app_power_test_open_settings(ui_settings_screen_t screen)
{
    open_settings_screen(screen);
    return s_active_screen != SCREEN_ID_SCR_MENU_SUB;
}

void ui_app_power_test_cancel_settings(void)
{
    // The same action as the title-bar No button: the draft is discarded and
    // nothing is written to NVS.
    invoke_simple_action(UI_APP_ACTION_SETTINGS_CANCEL);
}

void ui_app_power_test_book_status(ui_power_test_book_t *out)
{
    if (out != NULL) *out = s_power_test_book;
}

int ui_app_power_test_active_screen(void)
{
    return (int)s_active_screen;
}
#endif // MORSESCOUT_POWER_TEST

uint32_t ui_app_input_inactive_ms(void)
{
    lv_display_t *display = lv_display_get_default();
    return display != NULL ? lv_display_get_inactive_time(display) : 0;
}
