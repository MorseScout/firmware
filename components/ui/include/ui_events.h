#pragma once

#include "esp_err.h"
#include "station_profile.h"
#include "qso_game_settings.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_SETTINGS_MAX_ROWS 10
#define UI_SETTINGS_LABEL_LEN 40
#define UI_SETTINGS_OPTIONS_LEN 128
#define UI_SETTINGS_UNIT_LEN 8

#define UI_SETTINGS_ROW_SPEED_CHARACTER   1
#define UI_SETTINGS_ROW_SPEED_FARNSWORTH  2
#define UI_SETTINGS_ROW_SPEED_WORD_SPACE  3
#define UI_SETTINGS_ROW_SIDETONE_PRESET   4
#define UI_SETTINGS_ROW_SIDETONE_FREQUENCY 5
#define UI_SETTINGS_ROW_DEVICE_BRIGHTNESS 14
#define UI_SETTINGS_ROW_DEVICE_VOLUME     15
#define UI_SETTINGS_ROW_DEVICE_TIME_HOUR  16
#define UI_SETTINGS_ROW_DEVICE_TIME_MINUTE 17
#define UI_SETTINGS_ROW_DEVICE_TIME_SYNC  18
#define UI_SETTINGS_ROW_DEVICE_TIME_ZONE  19
#define UI_SETTINGS_ROW_DEVICE_MORSE_VOLUME 27
#define UI_SETTINGS_ROW_DEVICE_SPEECH_VOLUME 28
#define UI_SETTINGS_ROW_DEVICE_ADVANCED_FEATURES 30
#define UI_SETTINGS_ROW_DEVICE_STARTUP_ANIMATION 31
#define UI_SETTINGS_ROW_KEYER_INPUT        20
#define UI_SETTINGS_ROW_KEYER_TYPE         21
#define UI_SETTINGS_ROW_KEYER_CONTACT_ORDER 22
#define UI_SETTINGS_ROW_KEYER_MODE         23
#define UI_SETTINGS_ROW_KEYER_BUG_TWEAKS   24
#define UI_SETTINGS_ROW_KEYER_BUG_LEADING_DIT 25
#define UI_SETTINGS_ROW_KEYER_BUG_TRAILING_DIT 26
#define UI_SETTINGS_ROW_PROSIGNS_DISPLAY     32
#define UI_SETTINGS_ROW_PROSIGN_AR           33
#define UI_SETTINGS_ROW_PROSIGN_AS           34
#define UI_SETTINGS_ROW_PROSIGN_BT           35
#define UI_SETTINGS_ROW_PROSIGN_KN           36
#define UI_SETTINGS_ROW_PROSIGN_SK           37
#define UI_SETTINGS_ROW_PROSIGN_KA           38
#define UI_SETTINGS_ROW_PROSIGN_CL           39
#define UI_SETTINGS_ROW_PROSIGN_BK           40
#define UI_SETTINGS_ROW_PROSIGN_SOS          41
#define UI_SETTINGS_ROW_COLOR_THEME          42
#define UI_FIST_CHECK_MAX_SEGMENTS         15
#define UI_FIST_CHECK_PATTERN_LEN          10
#define UI_FIST_CHECK_SUMMARY_LEN          80
#define UI_ADV_PRESET_COUNT                17
#define UI_ADV_PRESET_NAME_LEN             32
#define UI_WIFI_MAX_NETWORKS               20
#define UI_WIFI_SSID_LEN                   33
#define UI_WIFI_STATUS_LEN                 40
// IDF supplicant caps EAP identity/username at 128 bytes (+ NUL).
#define UI_WIFI_IDENTITY_LEN               129
#define UI_WIFI_CA_PATH_LEN                128
#define UI_RECEIVE_BOOK_TEXT_LEN           2201
#define UI_RECEIVE_BOOK_TITLE_LEN          96
#define UI_RECEIVE_BOOK_ERROR_LEN          64
#define UI_TTS_TEST_LINE_LEN              256

// Security mode selected on scr_settings_wifi_security. Values match the
// option order of wgt_drop_down_security (UI-FR-174A).
typedef enum {
    UI_WIFI_SEC_OPEN = 0,
    UI_WIFI_SEC_WPA_PERSONAL,
    UI_WIFI_SEC_WPA3_PERSONAL,
    UI_WIFI_SEC_WPA_ENTERPRISE,
    UI_WIFI_SEC_WPA3_ENTERPRISE,
} ui_wifi_security_t;

// EAP method dropdown order (wgt_drop_down_eap_type).
typedef enum {
    UI_WIFI_EAP_PEAP = 0,
    UI_WIFI_EAP_TLS,   // Stage 5: certificate authentication
} ui_wifi_eap_t;

// Server CA certificate handling (wgt_ca_certificate, AL-FR-153).
// ACCEPT_RUNTIME stays a blocked placeholder until the hosted stack can
// surface the server certificate before authentication completes.
typedef enum {
    UI_WIFI_CA_ACCEPT_RUNTIME = 0,
    UI_WIFI_CA_PICK_FILE,
    UI_WIFI_CA_DO_NOT_VALIDATE,
} ui_wifi_ca_mode_t;

// Certificate selection/import lifecycle (UI-FR-183).
typedef enum {
    UI_WIFI_CA_STATE_NONE = 0,
    UI_WIFI_CA_STATE_SELECTED,    // picked, validation queued
    UI_WIFI_CA_STATE_VALIDATING,
    UI_WIFI_CA_STATE_VALID,       // parsed + imported
    UI_WIFI_CA_STATE_ERROR,
} ui_wifi_ca_state_t;

// Which certificate a status event is about. EAP-TLS involves two independent
// certificates and the screen shows both, so the UI must never guess: the
// SERVER's CA (the trust anchor for the RADIUS server) and the CLIENT identity
// from the .pfx are usually issued by DIFFERENT CAs (S5-FR-024).
typedef enum {
    UI_WIFI_CERT_CA = 0,      // wgt_ca_certificate — server trust anchor
    UI_WIFI_CERT_IDENTITY,    // wgt_user_certificate — client identity (.pfx)
} ui_wifi_cert_kind_t;

typedef struct {
    ui_wifi_cert_kind_t kind;
    ui_wifi_ca_state_t state;
    char name[64];                    // display basename
    char path[UI_WIFI_CA_PATH_LEN];   // imported path when VALID
    char error[UI_WIFI_STATUS_LEN];   // non-secret, user-readable reason
    // IDENTITY kind, VALID only: a suggested EAP identity pulled from the
    // certificate (subject email or CN) to pre-fill the editable field.
    // Privacy-sensitive; the UI must not log it.
    char identity[UI_WIFI_IDENTITY_LEN];
} ui_wifi_ca_status_t;

// A probed RADIUS server certificate awaiting the user's Accept/Reject
// (Accept-at-Runtime / TOFU). Display-only and non-secret — the accepted
// fingerprint is held by the worker, not echoed back on Accept. When `ok` is
// false the probe failed and `error` explains why (no certificate to review).
typedef struct {
    bool ok;
    char subject[192];                // "Issued to" (holds a full DN)
    char issuer[192];                 // "Issued by"
    char fingerprint[100];            // SHA-256, uppercase colon-hex (the pin)
    char thumbprint[64];              // SHA-1, space-separated hex (display only)
    char not_before[24];
    char not_after[24];
    char key_type[8];                 // "RSA" / "EC"
    uint16_t key_bits;
    bool self_signed;
    char error[UI_WIFI_STATUS_LEN];
} ui_wifi_cert_review_t;

typedef enum {
    UI_SETTINGS_SCREEN_NONE = 0,
    UI_SETTINGS_SCREEN_SPEED,
    UI_SETTINGS_SCREEN_SIDETONE,
    UI_SETTINGS_SCREEN_TIME,
    UI_SETTINGS_SCREEN_PROSIGNS,
    UI_SETTINGS_SCREEN_KEYER,
    UI_SETTINGS_SCREEN_DEVICE,
    UI_SETTINGS_SCREEN_APPEARANCE,
} ui_settings_screen_t;

typedef enum {
    UI_SETTING_ROW_NUMERIC = 0,
    UI_SETTING_ROW_DROPDOWN,
    UI_SETTING_ROW_CHECKBOX,
    UI_SETTING_ROW_SWITCH,
    UI_SETTING_ROW_SLIDER,
    UI_SETTING_ROW_TIME,
} ui_setting_row_type_t;

typedef struct {
    int32_t value;
    int32_t min_value;
    int32_t max_value;
    int32_t step;
    char unit[UI_SETTINGS_UNIT_LEN];
} ui_setting_numeric_t;

typedef struct {
    uint16_t selected;
    char options[UI_SETTINGS_OPTIONS_LEN];
} ui_setting_dropdown_t;

typedef struct {
    uint8_t hour;
    uint8_t minute;
} ui_setting_time_t;

typedef enum {
    UI_TIME_DISPLAY_LOCAL = 0,
    UI_TIME_DISPLAY_UTC = 1,
} ui_time_display_t;

typedef struct {
    uint8_t id;
    ui_setting_row_type_t type;
    bool full_width;
    char label[UI_SETTINGS_LABEL_LEN];
    union {
        ui_setting_numeric_t numeric;
        ui_setting_dropdown_t dropdown;
        ui_setting_time_t time;
        bool checked;
    } value;
} ui_setting_row_t;

typedef struct {
    ui_settings_screen_t screen;
    char title[UI_SETTINGS_LABEL_LEN];
    uint8_t row_count;
    ui_setting_row_t rows[UI_SETTINGS_MAX_ROWS];
} ui_settings_model_t;

// UI event types
// All hardware and worker tasks post events here; the LVGL/UI task consumes them.
// ISRs must NOT call ui_event_post() directly; use an ISR-safe queue first,
// then relay from a task using ui_event_post().

typedef struct {
    uint32_t identifier;
    uint8_t  data[8];
    uint8_t  data_length;
    bool     extd;
    bool     rtr;
} ui_can_msg_t;

typedef struct {
    uint32_t voltage_mv;
    uint8_t  estimated_percent;
    bool     low_battery;
    // Critical low state (Elecrow estimator, SE-FR-010): the battery icon on
    // every title bar flashes once per second.
    bool     critical_battery;
    bool     likely_charging;
} ui_battery_status_t;

typedef struct {
    char text[16];
} ui_receive_text_t;

typedef struct {
    char text[64];
} ui_send_text_t;

typedef struct {
    uint8_t wpm;
    bool running;
} ui_receive_status_t;

typedef enum {
    UI_RECEIVE_WORDS_STAGE_IDLE = 0,
    UI_RECEIVE_WORDS_STAGE_SAY_BEFORE,
    UI_RECEIVE_WORDS_STAGE_MORSE_FIRST,
    UI_RECEIVE_WORDS_STAGE_COPY,
    UI_RECEIVE_WORDS_STAGE_SAY_AFTER,
    UI_RECEIVE_WORDS_STAGE_MORSE_REPEAT,
} ui_receive_words_stage_t;

typedef struct {
    ui_receive_words_stage_t stage;
    uint8_t copy_percent;
    uint32_t remaining_seconds;
    int64_t deadline_us;
    bool paused;
    bool say_before;
    bool say_after;
} ui_receive_words_progress_t;

typedef struct {
    uint32_t generation;
    uint32_t current_page;
    uint32_t total_pages;
    uint32_t current_line;
    uint32_t total_lines;
    uint32_t sent_bytes;
    uint16_t lines_per_page;
    bool loaded;
    bool indexing;
    bool playing;
    bool can_back;
    bool can_forward;
    bool can_play;
    char title[UI_RECEIVE_BOOK_TITLE_LEN];
    char error[UI_RECEIVE_BOOK_ERROR_LEN];
    char text[UI_RECEIVE_BOOK_TEXT_LEN];
} ui_receive_book_state_t;

typedef struct {
    uint8_t wpm;
    bool running;
    bool advanced_controls_enabled;
} ui_send_status_t;

typedef struct {
    uint8_t id;
    uint16_t frequency_hz;
    bool available;
    char name[UI_ADV_PRESET_NAME_LEN];
} ui_adv_preset_t;

typedef struct {
    uint8_t count;
    ui_adv_preset_t presets[UI_ADV_PRESET_COUNT];
} ui_adv_preset_model_t;

typedef enum {
    UI_GAME_RESULT_NONE = 0,
    UI_GAME_RESULT_CORRECT,
    UI_GAME_RESULT_WRONG,
} ui_game_result_t;

typedef enum {
    UI_GAME_PHASE_IDLE = 0,
    UI_GAME_PHASE_SENDING,
    UI_GAME_PHASE_ANSWERING,
    UI_GAME_PHASE_RESULT,
} ui_game_phase_t;

typedef enum {
    UI_GAME_FOCUS_NONE = 0,
    UI_GAME_FOCUS_CALL,
    UI_GAME_FOCUS_ANSWER,
} ui_game_focus_t;

typedef enum {
    UI_GAME_ACTIVITY_IDLE = 0,
    UI_GAME_ACTIVITY_SEND,
    UI_GAME_ACTIVITY_RECEIVE,
    UI_GAME_ACTIVITY_TALK,
    UI_GAME_ACTIVITY_USER_TALK,
    UI_GAME_ACTIVITY_REVEAL_SEND,
    UI_GAME_ACTIVITY_CORRECT,
    UI_GAME_ACTIVITY_WRONG,
    UI_GAME_ACTIVITY_WRONG_TALK,
    UI_GAME_ACTIVITY_WRONG_SEND,
    UI_GAME_ACTIVITY_COPY_SCOUT_SENDS,
    UI_GAME_ACTIVITY_COPY_USER_SENDS,
    UI_GAME_ACTIVITY_COPY_CORRECT,
    UI_GAME_ACTIVITY_COPY_WRONG,
} ui_game_activity_t;

typedef struct {
    char title[25];
    char prompt[96];
    char answer[160];
    char info[64];
    uint16_t score;
    uint8_t wpm;
    bool running;
    ui_game_result_t result;
    ui_game_phase_t phase;
    ui_game_focus_t focus;
    ui_game_activity_t activity;
    uint16_t timer_ms;
} ui_game_status_t;

typedef enum {
    UI_FLASHCARD_PHASE_READY = 0,
    UI_FLASHCARD_PHASE_PLAYING,
    UI_FLASHCARD_PHASE_ANSWERING,
    UI_FLASHCARD_PHASE_RESULT,
} ui_flashcard_phase_t;

typedef struct {
    char answers[4][12];
    uint16_t score;
    uint8_t wpm;
    int8_t selected_index;
    int8_t correct_index;
    ui_game_result_t result;
    ui_flashcard_phase_t phase;
    bool running;
} ui_flashcard_status_t;

typedef struct {
    bool saved;
    bool cancelled;
} ui_settings_result_t;

#define UI_CONNECTIVITY_DIGITAL_COUNT 7
typedef struct {
    bool initial_active;
    bool current_active;
    bool seen_active;
    bool seen_inactive;
    bool passed;
    uint32_t transitions;
} ui_connectivity_digital_t;

typedef struct {
    uint8_t state;
    uint8_t stop_reason;
    uint32_t session;
    uint32_t remaining_ms;
    ui_connectivity_digital_t digital[UI_CONNECTIVITY_DIGITAL_COUNT];
    uint32_t encoder_cw;
    uint32_t encoder_ccw;
    bool encoder_button_current;
    bool encoder_button_initial;
    bool encoder_button_seen_pressed;
    bool encoder_button_seen_released;
    bool encoder_long_seen;
    bool encoder_passed;
    uint8_t potentiometer_current;
    uint8_t potentiometer_min;
    uint8_t potentiometer_max;
    int32_t potentiometer_raw;
    int32_t potentiometer_millivolts;
    bool potentiometer_sampled;
    bool potentiometer_passed;
    bool all_required_passed;
    bool all_neutral;
} ui_connectivity_snapshot_t;

typedef enum {
    UI_ENCODER_BUTTON_NONE = 0,
    UI_ENCODER_BUTTON_SHORT,
    UI_ENCODER_BUTTON_LONG,
} ui_encoder_button_t;

typedef struct {
    int8_t delta;
    ui_encoder_button_t button;
} ui_encoder_event_t;

typedef struct {
    uint16_t duration_ms;
    bool mark;
} ui_fist_check_segment_t;

typedef struct {
    char ssid[UI_WIFI_SSID_LEN];
    char status[UI_WIFI_STATUS_LEN];
    int8_t rssi;
    uint8_t signal_level;
    // BSSID of the strongest AP seen for this SSID (binary). In a multi-AP
    // roaming network the same SSID appears on several BSSIDs; this is the one
    // the connect path pins so the C6 does not associate to a weaker AP.
    uint8_t bssid[6];
    uint8_t channel; // that AP's primary channel; pinned with the BSSID so the
                     // driver associates directly instead of hunting for it
    bool connected;
    bool saved;      // a stored profile exists for this SSID
    bool auto_conn;  // that profile's "Reconnect Automatically" setting
    // ui_wifi_security_t preselection hint (AL-FR-154): the saved profile's
    // type when saved, else derived from the scan authmode. The Security
    // dropdown remains authoritative.
    uint8_t security_hint;
    // Saved PEAP profile's CA handling (ui_wifi_ca_mode_t + imported
    // reference), so the reopened security screen can present the stored
    // certificate as already selected instead of forcing a re-pick.
    uint8_t saved_ca_mode;
    char saved_ca_path[UI_WIFI_CA_PATH_LEN];
} ui_wifi_network_t;

typedef struct {
    bool enabled;
    bool scanning;
    // The persisted Wi-Fi preference remains enabled while the hosted radio
    // is stopped between user/network operations to save power.
    bool radio_sleeping;
    bool backend_available;
    // True once the capability probe proved the C6 firmware accepts
    // enterprise (EAP) RPCs; gates the enterprise UI (AL-FR-120/BS-TC-020).
    bool enterprise_supported;
    uint8_t network_count;
    ui_wifi_network_t networks[UI_WIFI_MAX_NETWORKS];
} ui_wifi_model_t;

typedef enum {
    UI_WIFI_CONN_IDLE = 0,
    UI_WIFI_CONN_CONNECTING,
    UI_WIFI_CONN_CONNECTED,
    UI_WIFI_CONN_FAILED,
    UI_WIFI_CONN_RETRY_WAIT,   // link lost; automatic reconnect scheduled
} ui_wifi_conn_state_t;

typedef struct {
    ui_wifi_conn_state_t state;
    char ssid[UI_WIFI_SSID_LEN];
    char ip[16];                      // dotted quad when CONNECTED
    char error[UI_WIFI_STATUS_LEN];   // non-secret, user-readable failure text
    int8_t rssi;
} ui_wifi_conn_status_t;

// Connection details snapshot for the network-details screen; refreshed by
// the 10 s RSSI poll and on demand (UI_APP_ACTION_WIFI_DETAILS_OPEN).
typedef struct {
    char ssid[UI_WIFI_SSID_LEN];
    char bssid[18];                   // aa:bb:cc:dd:ee:ff
    uint8_t channel;
    int8_t rssi;
    uint8_t signal_percent;           // 0..100 derived from rssi
    char security[20];                // e.g. "WPA2-PSK"
    bool dhcp;
    char ip[16];
    char netmask[16];
    char gateway[16];
    char dns1[16];
    char dns2[16];
} ui_wifi_details_t;

typedef struct {
    char target_char;
    char decoded_char;
    char target_pattern[UI_FIST_CHECK_PATTERN_LEN];
    char summary[UI_FIST_CHECK_SUMMARY_LEN];
    uint8_t target_wpm;
    uint8_t target_segment_count;
    uint8_t user_segment_count;
    uint8_t score;
    uint16_t estimated_wpm_tenths;
    uint32_t target_playback_id;
    uint32_t user_playback_id;
    bool attempt_complete;
    bool replay_available;
    bool manual_key_unavailable;
    ui_fist_check_segment_t target_segments[UI_FIST_CHECK_MAX_SEGMENTS];
    ui_fist_check_segment_t user_segments[UI_FIST_CHECK_MAX_SEGMENTS];
} ui_fist_check_status_t;

typedef enum {
    UI_C6_CHECKING, UI_C6_OFFER, UI_C6_UNAVAILABLE, UI_C6_PREPARING,
    UI_C6_WRITING, UI_C6_VERIFY_PENDING, UI_C6_SUCCESS, UI_C6_FAILED,
} ui_c6_phase_t;

typedef enum {
    C6_UPDATE_CHECK, C6_UPDATE_INSTALL, C6_UPDATE_DISMISS_MISMATCH,
    C6_UPDATE_DISMISS_RECOVERY, C6_UPDATE_ACK_SUCCESS, C6_UPDATE_RESET_RETRY,
    C6_UPDATE_CONTINUE,
} c6_update_command_t;

typedef struct {
    ui_c6_phase_t phase;
    char installed[32];
    char required[32];
    char message[160];
    uint8_t percent;
    bool verified;
    bool issue;
    bool busy;
    bool automatic_prompt;
    bool recovery_prompt;
    bool reset_before_retry;
} ui_c6_status_t;

// QSO Practice (work/ideas/online-qso/spec.md). Sizes match qso_engine.h.
#define UI_QSO_TITLE_LEN    24
#define UI_QSO_MESSAGE_LEN  32
#define UI_QSO_KEYER_LEN    8
#define UI_QSO_SENDING_LEN  160
#define UI_QSO_CALLSIGN_LEN 13
#define UI_QSO_RST_LEN      4
#define UI_QSO_COMMENT_LEN  40
#define UI_QSO_STATE_LEN    3

typedef enum {
    UI_QSO_STAGE_SETUP = 0,  // purple
    UI_QSO_STAGE_SEND,       // purple
    UI_QSO_STAGE_COPY,       // teal
} ui_qso_stage_t;

// Setup values (QG-2), with the rules of qso_game_settings.h.
typedef qso_game_settings_t ui_qso_setup_t;

typedef struct {
    char title[UI_QSO_TITLE_LEN];
    ui_qso_stage_t stage;
    char message[UI_QSO_MESSAGE_LEN];
    char keyer[UI_QSO_KEYER_LEN];
    char sending[UI_QSO_SENDING_LEN];
    uint16_t score;
    bool activation_complete;
    bool ended;
} ui_qso_view_t;

// One log row, already formatted for its six columns (QG-15); comment may
// hold one line break (two lines).
typedef struct {
    char time[6];
    char callsign[UI_QSO_CALLSIGN_LEN];
    char rst_sent[UI_QSO_RST_LEN];
    char rst_received[UI_QSO_RST_LEN];
    char state[UI_QSO_STATE_LEN];
    char comment[UI_QSO_COMMENT_LEN];
} ui_qso_log_row_t;

typedef enum {
    UI_EVENT_C6_UPDATE,
    UI_EVENT_STARTUP_NOTE,      // data.startup_note_index: melody note 0..4
    UI_EVENT_BATTERY_UPDATE,   // data.battery: measured voltage + estimated percentage
    UI_EVENT_WIFI_STATUS,      // data.wifi_status: connection state snapshot
    UI_EVENT_AUDIO_LEVEL,      // data.rms_level: capture RMS (0-65535)
    UI_EVENT_CAN_MESSAGE,      // data.can_msg: received CAN frame
    UI_EVENT_RS485_DATA,       // data.rs485: received RS485 bytes
    UI_EVENT_LOW_BATTERY,      // no payload; posted when voltage <= threshold
    UI_EVENT_SEND_TEXT_CLEAR,
    UI_EVENT_SEND_TEXT_APPEND,    // data.send_text: text to append to Send Practice screen
    UI_EVENT_SEND_STATUS,         // data.send_status: send practice state
    UI_EVENT_SEND_PRESET_MODEL,   // data.adv_presets: quick sidetone overrides
    UI_EVENT_RECEIVE_TEXT_CLEAR,
    UI_EVENT_RECEIVE_TEXT_APPEND, // data.receive_text: text to append to Receive screen
    UI_EVENT_RECEIVE_RECOLOR_LAST_WORD, // recolor the last appended Receive word red
    UI_EVENT_RECEIVE_STATUS,      // data.receive_status: receive playback state
    UI_EVENT_RECEIVE_WORDS_PROGRESS, // data.receive_words_progress: stage/timers
    UI_EVENT_RECEIVE_BOOK_STATE,  // data.receive_book: owned snapshot pointer
    UI_EVENT_TTS_TEST_LINE,       // data.tts_test_line: current SD-card test line
    UI_EVENT_GAME_STATUS,         // data.game_status: Send Game status snapshot
    UI_EVENT_FLASHCARD_STATUS,    // data.flashcard: audio flashcard snapshot
    UI_EVENT_SETTINGS_MODEL,      // data.settings_model: render/update Settings screen
    UI_EVENT_SETTINGS_RESULT,     // data.settings_result: save/cancel feedback
    UI_EVENT_PROSIGN_DISPLAY_MODE, // data.prosign_display_mode: 0=angle, 1=overline
    UI_EVENT_ADVANCED_CONTROLS_UPDATE, // data.advanced_controls_enabled
    UI_EVENT_DEVICE_VOLUME_UPDATE, // data.device_volume: external master-volume update
    UI_EVENT_CLOCK_UPDATE,         // data.time_display: refresh clock labels
    UI_EVENT_ENCODER,             // data.encoder: rotary encoder movement/button release
    UI_EVENT_FIST_CHECK_STATUS,    // data.fist_check: target/capture/evaluation snapshot
    UI_EVENT_WIFI_MODEL,           // data.wifi_model: Wi-Fi networks screen snapshot
    UI_EVENT_WIFI_DETAILS,         // data.wifi_details: connection details snapshot
    UI_EVENT_WIFI_CA_STATUS,       // data.wifi_ca: CA validation/import progress
    UI_EVENT_WIFI_CERT_REVIEW,     // data.wifi_cert_review: probed server cert
                                   // awaiting Accept/Reject (Accept-at-Runtime)
    UI_EVENT_C6_IDENTITY,             // data.c6_identity: live read-only check
    UI_EVENT_CONNECTIVITY_SNAPSHOT,   // data.connectivity
    UI_EVENT_PERSONALIZATION_MODEL,   // data.station: stored station details
    UI_EVENT_QSO_SETUP_MODEL,         // data.qso_setup: stored QSO Practice setup
    UI_EVENT_QSO_VIEW,                // data.qso_view: Game screen view
    UI_EVENT_QSO_LOG_ROW,             // data.qso_log_row: newest log row
} ui_event_type_t;

typedef struct {
    ui_event_type_t type;
    union {
        uint8_t      startup_note_index;
        ui_battery_status_t battery;
        ui_wifi_conn_status_t wifi_status;
        uint16_t     rms_level;
        ui_can_msg_t can_msg;
        ui_send_text_t send_text;
        ui_send_status_t send_status;
        const ui_adv_preset_model_t *adv_presets;
        ui_receive_text_t receive_text;
        ui_receive_status_t receive_status;
        ui_receive_words_progress_t receive_words_progress;
        ui_receive_book_state_t *receive_book;
        char tts_test_line[UI_TTS_TEST_LINE_LEN];
        ui_game_status_t game_status;
        ui_flashcard_status_t flashcard;
        const ui_settings_model_t *settings_model;
        ui_settings_result_t settings_result;
        uint8_t prosign_display_mode;
        bool advanced_controls_enabled;
        uint8_t device_volume;
        uint8_t time_display;
        ui_encoder_event_t encoder;
        ui_fist_check_status_t fist_check;
        const ui_wifi_model_t *wifi_model;
        ui_wifi_details_t wifi_details;
        ui_wifi_ca_status_t wifi_ca;
        ui_wifi_cert_review_t wifi_cert_review;
        ui_c6_status_t c6_update;
        struct {
            char version[32];
            char required_version[32];
            bool available;
            bool matches;
            bool legacy_custom;
        } c6_identity;
        ui_connectivity_snapshot_t connectivity;
        station_profile_t station;
        ui_qso_setup_t qso_setup;
        ui_qso_view_t qso_view;
        ui_qso_log_row_t qso_log_row;
        struct {
            uint8_t len;
            uint8_t buf[64];
        } rs485;
    } data;
} ui_event_t;

// Initialize the UI event queue (call before any ui_event_post calls).
esp_err_t ui_events_init(void);

// Post an event from any task context (non-ISR). Thread-safe.
// Non-blocking; returns ESP_FAIL immediately if the queue is full.
// Copies the event structure, but not memory referenced by pointer fields.
// For owned payloads, the producer retains ownership until post succeeds and
// must release it when post fails.
esp_err_t ui_event_post(const ui_event_t *event);

// Receive Book snapshots use a fixed PSRAM pool. The producer owns an acquired
// snapshot until ui_event_post() succeeds; the UI consumer releases it after
// rendering. This keeps the large text payload out of every task's stack.
ui_receive_book_state_t *ui_receive_book_state_acquire(void);
void ui_receive_book_state_release(ui_receive_book_state_t *state);

// Register the UI consumer task so producers can wake it after posting events.
void ui_events_set_consumer_task(TaskHandle_t task);

#ifdef __cplusplus
}
#endif
