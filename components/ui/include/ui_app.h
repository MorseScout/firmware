#pragma once

#include "esp_err.h"
#include "ui_events.h"
#include "ui_screen_compat.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Product release identifier used by the startup display and update records.
const char *ui_app_firmware_version(void);

typedef enum {
    UI_APP_ACTION_RECEIVE_LETTERS_START = 0,
    UI_APP_ACTION_RECEIVE_LETTERS_PREVIOUS_GROUP,
    UI_APP_ACTION_SEND_PRACTICE_START,
    UI_APP_ACTION_SEND_STOP,
    UI_APP_ACTION_SEND_SPEED_UP,
    UI_APP_ACTION_SEND_SPEED_DOWN,
    UI_APP_ACTION_SEND_PRESET_SELECT,
    UI_APP_ACTION_SEND_PRESET_CLEAR,
    UI_APP_ACTION_SEND_QSB_UPDATE,
    UI_APP_ACTION_SEND_QRN_UPDATE,
    UI_APP_ACTION_SEND_QRM_UPDATE,
    UI_APP_ACTION_SEND_GAME_START,
    UI_APP_ACTION_KOCH_GAME_START,
    UI_APP_ACTION_FLASHCARD_GAME_START,
    UI_APP_ACTION_FLASHCARD_GAME_STOP,
    UI_APP_ACTION_FLASHCARD_PLAY_PAUSE,
    UI_APP_ACTION_FLASHCARD_REPLAY,
    UI_APP_ACTION_FLASHCARD_ANSWER,
    UI_APP_ACTION_RECEIVE_WORDS_START,
    UI_APP_ACTION_RECEIVE_STOP,
    UI_APP_ACTION_RECEIVE_PAUSE,
    UI_APP_ACTION_RECEIVE_RESUME,
    UI_APP_ACTION_RECEIVE_WORDS_RESTART,
    UI_APP_ACTION_RECEIVE_WORDS_PREVIOUS,
    UI_APP_ACTION_RECEIVE_WORDS_NEXT,
    UI_APP_ACTION_RECEIVE_WORDS_SAY_BEFORE,
    UI_APP_ACTION_RECEIVE_WORDS_SAY_AFTER,
    UI_APP_ACTION_RECEIVE_SPEED_UP,
    UI_APP_ACTION_RECEIVE_SPEED_DOWN,
    UI_APP_ACTION_RECEIVE_BOOK_OPEN,
    UI_APP_ACTION_RECEIVE_BOOK_REOPEN_LAST,
    UI_APP_ACTION_RECEIVE_BOOK_STOP,
    UI_APP_ACTION_RECEIVE_BOOK_PLAY,
    UI_APP_ACTION_RECEIVE_BOOK_PAUSE,
    UI_APP_ACTION_RECEIVE_BOOK_PAGE_DELTA,
    UI_APP_ACTION_RECEIVE_BOOK_PEEK_PAGE_DELTA,
    UI_APP_ACTION_RECEIVE_BOOK_WORD_DELTA,
    UI_APP_ACTION_RECEIVE_BOOK_SEEK_PAGE,
    UI_APP_ACTION_RECEIVE_BOOK_PEEK_LINE,
    UI_APP_ACTION_RECEIVE_BOOK_CHECKPOINT,
    UI_APP_ACTION_SETTINGS_OPEN,
    UI_APP_ACTION_SETTINGS_SAVE,
    UI_APP_ACTION_SETTINGS_CANCEL,
    UI_APP_ACTION_SETTINGS_NUMERIC_UP,
    UI_APP_ACTION_SETTINGS_NUMERIC_DOWN,
    UI_APP_ACTION_SETTINGS_VALUE_CHANGED,
    UI_APP_ACTION_SETTINGS_SLIDER_CHANGED,
    UI_APP_ACTION_FIST_CHECK_START,
    UI_APP_ACTION_FIST_CHECK_SET_TARGET,
    UI_APP_ACTION_FIST_CHECK_PLAY_TARGET,
    UI_APP_ACTION_FIST_CHECK_PLAY_RECEIVED,
    UI_APP_ACTION_WIFI_OPEN,
    UI_APP_ACTION_WIFI_SET_ENABLED,
    UI_APP_ACTION_WIFI_REFRESH,
    UI_APP_ACTION_WIFI_CONNECT,
    UI_APP_ACTION_WIFI_CONNECT_SAVED, // data.wifi_connect.ssid only
    UI_APP_ACTION_WIFI_FORGET,        // data.wifi_connect.ssid only
    UI_APP_ACTION_WIFI_DETAILS_OPEN,  // no payload; requests a details snapshot
    UI_APP_ACTION_WIFI_DETAILS_CLOSE, // no payload; releases live-radio hold
    UI_APP_ACTION_WIFI_SET_AUTO,      // data.wifi_connect.ssid + auto_connect
    UI_APP_ACTION_WIFI_CONNECT_PEAP,  // data.wifi_connect_peap (AL-FR-151)
    UI_APP_ACTION_WIFI_CONNECT_TLS,   // data.wifi_connect_tls (S5-FR-050)
    UI_APP_ACTION_WIFI_PFX_IMPORT,    // data.wifi_pfx_import (S5-FR-010)
    UI_APP_ACTION_WIFI_CERT_ACCEPT,   // no payload (Accept-at-Runtime, S5-FR-077)
    UI_APP_ACTION_WIFI_CERT_REJECT,   // no payload
    UI_APP_ACTION_WIFI_CA_VALIDATE,   // data.wifi_ca_validate (AL-FR-125)
    UI_APP_ACTION_TIME_DISPLAY_TOGGLE,
    UI_APP_ACTION_CONNECTIVITY_START,
    UI_APP_ACTION_CONNECTIVITY_STOP,
    UI_APP_ACTION_CONNECTIVITY_FINALIZE,
    UI_APP_ACTION_DIAGNOSTICS_ACCEPT,
    UI_APP_ACTION_DIAGNOSTICS_CANCEL,
    UI_APP_ACTION_DIAGNOSTICS_SPEAKER,
    UI_APP_ACTION_C6_COMMAND,
    UI_APP_ACTION_TTS_TEST_START,
    UI_APP_ACTION_TTS_TEST_STOP,
    UI_APP_ACTION_TTS_PRELOAD,
    UI_APP_ACTION_SLEEP, // physical button request, serialized with activities
    UI_APP_ACTION_PERSONALIZATION_OPEN, // no payload; worker posts UI_EVENT_PERSONALIZATION_MODEL
    UI_APP_ACTION_PERSONALIZATION_SAVE, // data.station: complete, validated working copy
    UI_APP_ACTION_QSO_SETUP_OPEN,   // no payload; worker posts UI_EVENT_QSO_SETUP_MODEL
    UI_APP_ACTION_QSO_SETUP_SAVE,   // data.qso_setup: saved on Back (QG-3)
    UI_APP_ACTION_QSO_GAME_START,   // data.qso_setup: saved, then the session starts
    UI_APP_ACTION_QSO_GAME_STOP,    // no payload; discards the session (QG-16)
    UI_APP_ACTION_QSO_MEMORY_PRESS, // no payload; the memory keyer button
    UI_APP_ACTION_QSO_LIVE,         // data.qso_live: Pause and the Wrench panel (QG-90..QG-93)
    // Posted by Computer Link, not the UI: data.computer_link_wpm is Vail's
    // speed overlay, 0 ends it (#100, D62). Serialized with the speed buttons.
    UI_APP_ACTION_COMPUTER_LINK_SPEED,
} ui_app_action_t;

typedef enum {
    UI_RECEIVE_WORDS_KEY_PADDLE = 0,
    UI_RECEIVE_WORDS_KEY_BUG,
    UI_RECEIVE_WORDS_KEY_STRAIGHT,
} ui_receive_words_key_t;

typedef enum {
    UI_RECEIVE_WORDS_SKILL_EXPERT = 0,
    UI_RECEIVE_WORDS_SKILL_AVERAGE,
    UI_RECEIVE_WORDS_SKILL_NOVICE,
    UI_RECEIVE_WORDS_SKILL_CHALLENGE,
} ui_receive_words_skill_t;

typedef enum {
    UI_SEND_GAME_COPY_ONE = 0,
    UI_SEND_GAME_COPY_TWO,
    UI_SEND_GAME_COPY_WORD,
    UI_SEND_GAME_COPY_CALL,
    UI_SEND_GAME_COPY_ABBREVIATION,
    UI_SEND_GAME_COPY_Q_CODE,
} ui_send_game_mode_t;

#define UI_RECEIVE_BOOK_GLYPH_COUNT 128
#define UI_TTS_TEST_TEXT_MAX 2200

typedef struct {
    bool include_us;
    bool include_canada;
    bool include_international;
    bool show_country;
    bool advanced_options;
    uint8_t us_weight;
    uint8_t canada_weight;
    uint8_t international_weight;
    uint8_t remembered_weight[3];
    int8_t locked_origin;
} ui_copy_call_setup_t;

typedef struct {
    uint16_t width_px;
    uint16_t rows;
    int16_t letter_space_px;
    uint16_t fallback_width_px;
    uint16_t glyph_width_px[UI_RECEIVE_BOOK_GLYPH_COUNT];
} ui_receive_book_layout_t;

typedef struct {
    ui_app_action_t action;
    union {
        ui_settings_screen_t settings_screen;
        struct {
            uint8_t command;
            bool usb_confirmed;
        } c6;
        bool send_practice_preserve_text;
        struct {
            uint8_t mode;
            bool include_us;
            bool include_canada;
            bool include_international;
            uint8_t us_weight;
            uint8_t canada_weight;
            uint8_t international_weight;
            bool show_info;
            bool advanced_options;
            uint8_t remembered_weight[3];
            int8_t locked_origin;
        } send_game;
        struct {
            uint16_t lesson_mask;
        } koch_game;
        struct {
            uint8_t set;
            uint16_t selection_mask;
        } flashcard_game;
        uint8_t flashcard_answer;
        uint8_t send_preset_id;
        uint8_t computer_link_wpm;
        struct {
            bool enabled;
            uint8_t intensity;
        } send_qsb;
        struct {
            bool enabled;
            uint8_t intensity;
        } send_qrn;
        struct {
            bool enabled;
            uint8_t intensity;
        } send_qrm;
        struct {
            uint8_t list_index;
            ui_receive_words_key_t sender_key;
            ui_receive_words_skill_t sender_skill;
            uint8_t duration_minutes;
            uint8_t recognition_time_s;
            bool explain_abbreviations;
            bool say_before;
            bool say_after;
        } receive_words;
        struct {
            char path[256];
            int32_t value;
            ui_receive_book_layout_t layout;
        } receive_book;
        struct {
            uint8_t row_id;
            int32_t value;
            bool checked;
        } setting;
        char fist_check_target;
        bool wifi_enabled;
        uint8_t connectivity_stop_reason;
        struct {
            int32_t minimum_raw;
            int32_t maximum_raw;
        } pot_calibration;
        // Secret-bearing payload: consumers must zero it after use and never
        // log it (app_logic FSD AL-FR-118).
        struct {
            char ssid[33];
            char password[65];
            bool auto_connect; // per-profile "Reconnect Automatically"
        } wifi_connect;
        // PEAP connect request (AL-FR-152). Secret-bearing: identity is
        // privacy-sensitive, password is secret; consumers zero after use
        // and never log either.
        struct {
            char ssid[33];
            char identity[UI_WIFI_IDENTITY_LEN]; // maps to EAP identity AND username
            char password[65];
            ui_wifi_security_t security;   // WPA_ENTERPRISE or WPA3_ENTERPRISE
            ui_wifi_ca_mode_t ca_mode;
            char ca_path[UI_WIFI_CA_PATH_LEN]; // imported CA ref, "" unless PICK_FILE
            bool auto_connect;
        } wifi_connect_peap;
        // EAP-TLS connect (S5-FR-050). Certificate authentication: there is no
        // password, but the outer identity is still required and is
        // privacy-sensitive — consumers zero after use and never log it.
        struct {
            char ssid[33];
            char identity[UI_WIFI_IDENTITY_LEN]; // outer identity only
            ui_wifi_security_t security;   // WPA_ENTERPRISE or WPA3_ENTERPRISE
            // The SERVER's CA — usually a different CA than the one that issued
            // the client certificate inside the .pfx (S5-FR-024).
            ui_wifi_ca_mode_t ca_mode;
            char ca_path[UI_WIFI_CA_PATH_LEN];
            bool auto_connect;
        } wifi_connect_tls;
        // .pfx picked from anywhere under /sdcard; the worker parses,
        // validates and stores the identity, then reports via
        // UI_EVENT_WIFI_CA_STATUS with kind = UI_WIFI_CERT_IDENTITY.
        //
        // SECRET: the PFX password decrypts the container. It is used on this
        // processor only, never stored, never sent to the C6, and consumers
        // zero it after use (S5-FR-019).
        struct {
            char path[UI_WIFI_CA_PATH_LEN];
            char password[65];
            char ssid[33];   // the identity slot is derived from this
        } wifi_pfx_import;
        // CA candidate picked from anywhere under /sdcard; the worker
        // validates and imports it, then reports via UI_EVENT_WIFI_CA_STATUS.
        struct {
            char path[UI_WIFI_CA_PATH_LEN];
        } wifi_ca_validate;
        // Settings -> Personalization Save (#82). Not secret.
        station_profile_t station;
        ui_qso_setup_t qso_setup;
        // QSO Practice live state; save writes the settings to NVS (the
        // Wrench panel closed).
        struct {
            bool paused;
            bool settings_open;
            bool muted;
            bool save;
            ui_qso_setup_t settings;
        } qso_live;
    } data;
} ui_app_action_event_t;

typedef void (*ui_app_action_cb_t)(const ui_app_action_event_t *event, void *ctx);

// Stable, pointer-free state used to reconstruct the UI after deep sleep.
// Values are owned by this API and must not mirror generated ScreensEnum values.
typedef enum {
    UI_RESUME_SCREEN_MAIN = 0,
    UI_RESUME_SCREEN_SUBMENU,
    UI_RESUME_SCREEN_SETTINGS_KEYER,
    UI_RESUME_SCREEN_SETTINGS_SPEED,
    UI_RESUME_SCREEN_SETTINGS_SIDETONE,
    UI_RESUME_SCREEN_SETTINGS_DEVICE,
    UI_RESUME_SCREEN_SETTINGS_TIME,
    UI_RESUME_SCREEN_SETTINGS_PROSIGNS,
    UI_RESUME_SCREEN_WIFI_NETWORKS,
    UI_RESUME_SCREEN_DIAGNOSTICS,
    UI_RESUME_SCREEN_TTS_TEST,
    UI_RESUME_SCREEN_FILE_MANAGER,
    UI_RESUME_SCREEN_SEND_PRACTICE,
    UI_RESUME_SCREEN_RECEIVE,
    UI_RESUME_SCREEN_RECEIVE_BOOK,
    UI_RESUME_SCREEN_FIST_CHECK,
    UI_RESUME_SCREEN_SEND_GAME,
    UI_RESUME_SCREEN_KOCH_GAME,
    UI_RESUME_SCREEN_FLASHCARD_GAME,
    UI_RESUME_SCREEN_COPY_CALL_SETUP,
    UI_RESUME_SCREEN_RECEIVE_WORDS_SETUP,
    UI_RESUME_SCREEN_KOCH_SETUP,
    UI_RESUME_SCREEN_FLASHCARD_SETUP,
    UI_RESUME_SCREEN_SETTINGS_APPEARANCE,
    UI_RESUME_SCREEN_SETTINGS_PERSONALIZATION,
    UI_RESUME_SCREEN_COUNT,
} ui_resume_screen_t;

typedef enum {
    UI_RESUME_SUBMENU_HOME = 0,
    UI_RESUME_SUBMENU_SEND,
    UI_RESUME_SUBMENU_RECEIVE,
    UI_RESUME_SUBMENU_SETTINGS,
} ui_resume_submenu_t;

typedef enum {
    UI_RESUME_ACTIVITY_IDLE = 0,
    UI_RESUME_ACTIVITY_SEND_PRACTICE,
    UI_RESUME_ACTIVITY_SEND_GAME,
    UI_RESUME_ACTIVITY_RECEIVE_LETTERS,
    UI_RESUME_ACTIVITY_RECEIVE_WORDS,
    UI_RESUME_ACTIVITY_RECEIVE_BOOK,
    UI_RESUME_ACTIVITY_FIST_CHECK,
    UI_RESUME_ACTIVITY_KOCH_GAME,
    UI_RESUME_ACTIVITY_FLASHCARD_GAME,
    UI_RESUME_ACTIVITY_COUNT,
} ui_resume_activity_t;

enum {
    UI_RESUME_SEND_PRACTICE_TEXT_CAPACITY = 12289,
};

typedef struct {
    uint8_t screen;
    uint8_t submenu;
    uint8_t activity;
    uint8_t main_index;
    uint8_t submenu_index;
    uint8_t settings_index;
    uint8_t game_setup_index;
    uint8_t koch_index;
    char fist_target;
    uint8_t receive_words_list_index;
    uint8_t receive_words_key;
    uint8_t receive_words_skill;
    uint8_t receive_words_duration_min;
    uint8_t receive_words_recognition_s;
    uint8_t receive_words_explain_abbreviations;
    uint8_t send_game_mode;
    uint8_t send_game_flags;
    uint16_t koch_lesson_mask;
    uint8_t flashcard_set;
    uint8_t reserved0;
    uint16_t flashcard_masks[3];
    uint16_t send_practice_text_len;
    char send_practice_text[UI_RESUME_SEND_PRACTICE_TEXT_CAPACITY];
} ui_resume_state_t;

// Build and display the main LVGL screen.
// Must be called while holding the display lock (board_display_lock).
esp_err_t ui_app_init(bool startup_animation_enabled, uint8_t color_theme,
                      const ui_copy_call_setup_t *copy_call_setup);

// Switch the live color theme while scr_settings_appearance is active. The
// appearance screen is recolored in place and keeps encoder focus; every
// other built screen is deferred to the normal teardown/rebuild path.
// Caller must hold the board display/LVGL lock.
esp_err_t ui_app_change_color_theme(uint32_t theme_id);

// Opaque boot curtain used while a retained deep-sleep screen is rebuilt.
// Caller must hold the display/LVGL lock.
void ui_app_set_resume_cover(bool visible);

// Attach app action callbacks to generated EEZ objects.
// Must be called after ui_app_init() while holding the display lock.
esp_err_t ui_app_set_action_handler(ui_app_action_cb_t callback, void *ctx);

// Caller must hold the board display/LVGL lock. Restore uses normal navigation
// and action paths; supported activities restart at a clean prompt boundary.
esp_err_t ui_app_capture_resume_state(ui_resume_activity_t activity,
                                      ui_resume_state_t *out_state);
esp_err_t ui_app_restore_resume_state(const ui_resume_state_t *state);

// Per-screen teardown (ADR 0004). Queues a deferred teardown of a built screen
// through lv_async_call, so it never runs inside the screen's own event
// callback. Refuses the active screen or a screen that is not built. The
// teardown stops the screen's timers, forgets hand-written pointers into it,
// deletes it and clears its initialized bit; the next visit rebuilds it
// through the normal createScreen() + initialize_lazy_screen() path.
// Caller must hold the display/LVGL lock.
bool ui_app_request_screen_teardown(enum ScreensEnum screen_id);

// Development self-test (#40): builds, shows and tears down every screen
// `cycles` times, logging heap and per-screen build time. Starts once the
// startup animation has finished. A no-op unless the firmware was built with
// CONFIG_APP_DEVELOPMENT_SELF_TESTS. Caller must hold the display/LVGL lock.
void ui_app_start_screen_teardown_selftest(uint16_t cycles);

// UI event dispatch task entry point.
// Consumes UI events from the queue and updates LVGL objects.
// Launch with xTaskCreatePinnedToCore(ui_app_task, "ui_task", 8192, NULL, 5, ...).
void ui_app_task(void *arg);

// Milliseconds since the last touch on the display (0 before LVGL starts).
// Safe without the display lock: it reads one timestamp.
uint32_t ui_app_input_inactive_ms(void);

#if MORSESCOUT_POWER_TEST
// Battery-calibration power test harness UI driver (test builds only). Every
// function requires the display lock except ui_app_power_test_active_screen().
typedef enum {
    UI_POWER_TEST_NAV_HOME = 0,
    UI_POWER_TEST_NAV_RECEIVE_LETTERS,
    UI_POWER_TEST_NAV_RECEIVE_WORDS,
    UI_POWER_TEST_NAV_RECEIVE_BOOK,
    UI_POWER_TEST_NAV_RECEIVE_BOOK_PLAY,
    UI_POWER_TEST_NAV_SEND_PRACTICE,
    UI_POWER_TEST_NAV_SETTINGS_MENU,
} ui_power_test_nav_t;

typedef struct {
    bool valid;            // a book snapshot arrived since the last open
    bool indexing;
    bool playing;
    uint32_t current_page;
    uint32_t total_pages;
    char error[64];
} ui_power_test_book_t;

// Shows the phase marker and the HH:MM:SS UTC clock (TF-FR-012/013).
void ui_app_power_test_set_active(bool active);
// Updates the marker's phase code. The label appends a monotonic elapsed
// heartbeat while active; true confirms that the requested code was stored.
bool ui_app_power_test_set_marker(const char *code);
// Live INA219 readout in the lower-left corner (test builds, outside runs).
// Hidden while the phase marker is active; NULL or "" removes it.
void ui_app_power_test_set_sensor_text(const char *text);
bool ui_app_power_test_navigate(ui_power_test_nav_t target);
bool ui_app_power_test_open_settings(ui_settings_screen_t screen);
void ui_app_power_test_cancel_settings(void);
void ui_app_power_test_book_status(ui_power_test_book_t *out);
int ui_app_power_test_active_screen(void);
#endif // MORSESCOUT_POWER_TEST

#ifdef __cplusplus
}
#endif
