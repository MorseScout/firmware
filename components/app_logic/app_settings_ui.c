#include "app_settings_ui.h"
#include "app_settings.h"
#include "backlight_rules.h"
#include "board_rtc.h"
#include "board_support.h"
#include "morse_input.h"
#include "time_sync.h"
#include "receive_letters.h"
#include "receive_words.h"
#include "ui_events.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "app_settings_ui";

typedef enum {
    ROW_SPEED_CHAR_WPM = UI_SETTINGS_ROW_SPEED_CHARACTER,
    ROW_SPEED_FARNSWORTH_WPM = UI_SETTINGS_ROW_SPEED_FARNSWORTH,
    ROW_SPEED_EXTRA_WORD_SPACES = UI_SETTINGS_ROW_SPEED_WORD_SPACE,
    ROW_SIDETONE_PRESET = UI_SETTINGS_ROW_SIDETONE_PRESET,
    ROW_SIDETONE_FREQUENCY = UI_SETTINGS_ROW_SIDETONE_FREQUENCY,
    ROW_SIDETONE_VOLUME = 6,
    ROW_PROSIGNS_DISPLAY = UI_SETTINGS_ROW_PROSIGNS_DISPLAY,
    ROW_PROSIGN_AR = UI_SETTINGS_ROW_PROSIGN_AR,
    ROW_PROSIGN_AS = UI_SETTINGS_ROW_PROSIGN_AS,
    ROW_PROSIGN_BT = UI_SETTINGS_ROW_PROSIGN_BT,
    ROW_PROSIGN_KN = UI_SETTINGS_ROW_PROSIGN_KN,
    ROW_PROSIGN_SK = UI_SETTINGS_ROW_PROSIGN_SK,
    ROW_PROSIGN_KA = UI_SETTINGS_ROW_PROSIGN_KA,
    ROW_PROSIGN_CL = UI_SETTINGS_ROW_PROSIGN_CL,
    ROW_PROSIGN_BK = UI_SETTINGS_ROW_PROSIGN_BK,
    ROW_PROSIGN_SOS = UI_SETTINGS_ROW_PROSIGN_SOS,
    ROW_KEYER_INPUT = UI_SETTINGS_ROW_KEYER_INPUT,
    ROW_KEYER_TYPE = UI_SETTINGS_ROW_KEYER_TYPE,
    ROW_KEYER_CONTACT_ORDER = UI_SETTINGS_ROW_KEYER_CONTACT_ORDER,
    ROW_KEYER_MODE = UI_SETTINGS_ROW_KEYER_MODE,
    ROW_KEYER_BUG_TWEAKS = UI_SETTINGS_ROW_KEYER_BUG_TWEAKS,
    ROW_KEYER_BUG_LEADING_DIT = UI_SETTINGS_ROW_KEYER_BUG_LEADING_DIT,
    ROW_KEYER_BUG_TRAILING_DIT = UI_SETTINGS_ROW_KEYER_BUG_TRAILING_DIT,
    ROW_DEVICE_BRIGHTNESS = UI_SETTINGS_ROW_DEVICE_BRIGHTNESS,
    ROW_DEVICE_VOLUME = UI_SETTINGS_ROW_DEVICE_VOLUME,
    ROW_DEVICE_MORSE_VOLUME = UI_SETTINGS_ROW_DEVICE_MORSE_VOLUME,
    ROW_DEVICE_SPEECH_VOLUME = UI_SETTINGS_ROW_DEVICE_SPEECH_VOLUME,
    ROW_DEVICE_TIME_HOUR = UI_SETTINGS_ROW_DEVICE_TIME_HOUR,
    ROW_DEVICE_TIME_MINUTE = UI_SETTINGS_ROW_DEVICE_TIME_MINUTE,
    ROW_DEVICE_TIME_SYNC = UI_SETTINGS_ROW_DEVICE_TIME_SYNC,
    ROW_DEVICE_TIME_ZONE = UI_SETTINGS_ROW_DEVICE_TIME_ZONE,
    ROW_DEVICE_ADVANCED_FEATURES = UI_SETTINGS_ROW_DEVICE_ADVANCED_FEATURES,
    ROW_DEVICE_STARTUP_ANIMATION = UI_SETTINGS_ROW_DEVICE_STARTUP_ANIMATION,
    ROW_COLOR_THEME = UI_SETTINGS_ROW_COLOR_THEME,
} app_setting_row_id_t;

static app_settings_t s_draft;
static app_settings_t s_original;
static ui_settings_screen_t s_current_screen = UI_SETTINGS_SCREEN_NONE;
static ui_settings_model_t s_model;
static uint8_t s_draft_time_hour;
static uint8_t s_draft_time_minute;
static uint8_t s_draft_key_input;

static bool settings_preview_active(void)
{
    return s_current_screen == UI_SETTINGS_SCREEN_SIDETONE ||
           s_current_screen == UI_SETTINGS_SCREEN_KEYER;
}

static void apply_settings_preview(void)
{
    if (!settings_preview_active()) return;

    esp_err_t ret = app_settings_apply(&s_draft, false);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Unable to apply settings preview (%s)",
                 esp_err_to_name(ret));
    }
}

static app_key_input_settings_t *draft_key_input(void)
{
    if (s_draft_key_input >= APP_SETTINGS_KEY_INPUT_COUNT) {
        s_draft_key_input = 0;
    }
    return &s_draft.keyer.inputs[s_draft_key_input];
}

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    if (src == NULL) {
        src = "";
    }

    strncpy(dst, src, dst_size - 1U);
    dst[dst_size - 1U] = '\0';
}

static ui_setting_row_t *append_row(ui_settings_model_t *model,
                                    uint8_t id,
                                    ui_setting_row_type_t type,
                                    const char *label)
{
    if (model == NULL || model->row_count >= UI_SETTINGS_MAX_ROWS) {
        return NULL;
    }

    ui_setting_row_t *row = &model->rows[model->row_count++];
    memset(row, 0, sizeof(*row));
    row->id = id;
    row->type = type;
    copy_text(row->label, sizeof(row->label), label);
    return row;
}

static void add_numeric(ui_settings_model_t *model,
                        uint8_t id,
                        const char *label,
                        int32_t value,
                        int32_t min_value,
                        int32_t max_value,
                        int32_t step,
                        const char *unit)
{
    ui_setting_row_t *row = append_row(model, id, UI_SETTING_ROW_NUMERIC, label);
    if (row == NULL) {
        return;
    }

    row->value.numeric.value = value;
    row->value.numeric.min_value = min_value;
    row->value.numeric.max_value = max_value;
    row->value.numeric.step = step;
    copy_text(row->value.numeric.unit, sizeof(row->value.numeric.unit), unit);
}

static void add_dropdown(ui_settings_model_t *model,
                         uint8_t id,
                         const char *label,
                         const char *options,
                         uint16_t selected)
{
    ui_setting_row_t *row = append_row(model, id, UI_SETTING_ROW_DROPDOWN, label);
    if (row == NULL) {
        return;
    }

    row->value.dropdown.selected = selected;
    copy_text(row->value.dropdown.options, sizeof(row->value.dropdown.options), options);
}

static void add_slider(ui_settings_model_t *model,
                       uint8_t id,
                       const char *label,
                       int32_t value)
{
    ui_setting_row_t *row = append_row(model, id, UI_SETTING_ROW_SLIDER, label);
    if (row == NULL) {
        return;
    }
    row->value.numeric.value = value;
}

static void add_time(ui_settings_model_t *model, uint8_t hour, uint8_t minute)
{
    ui_setting_row_t *row =
        append_row(model, ROW_DEVICE_TIME_HOUR, UI_SETTING_ROW_TIME, "Set Time");
    if (row == NULL) {
        return;
    }
    row->value.time.hour = hour;
    row->value.time.minute = minute;
}

static void add_checked(ui_settings_model_t *model,
                        uint8_t id,
                        ui_setting_row_type_t type,
                        const char *label,
                        bool checked,
                        bool full_width)
{
    ui_setting_row_t *row = append_row(model, id, type, label);
    if (row == NULL) {
        return;
    }

    row->value.checked = checked;
    row->full_width = full_width;
}

static void post_settings_model(void)
{
    memset(&s_model, 0, sizeof(s_model));
    s_model.screen = s_current_screen;

    app_settings_normalize(&s_draft);

    switch (s_current_screen) {
    case UI_SETTINGS_SCREEN_SPEED:
        copy_text(s_model.title, sizeof(s_model.title), "SPEED");
        add_numeric(&s_model, ROW_SPEED_CHAR_WPM, "Character Speed",
                    s_draft.speed.char_wpm,
                    APP_SETTINGS_SPEED_MIN_WPM,
                    APP_SETTINGS_SPEED_MAX_WPM,
                    1,
                    "WPM");
        add_numeric(&s_model, ROW_SPEED_FARNSWORTH_WPM, "Farnsworth Speed",
                    s_draft.speed.farnsworth_wpm,
                    APP_SETTINGS_SPEED_MIN_WPM,
                    s_draft.speed.char_wpm,
                    1,
                    "WPM");
        add_numeric(&s_model, ROW_SPEED_EXTRA_WORD_SPACES, "Extra Word Spaces",
                    s_draft.speed.extra_word_spaces,
                    APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MIN,
                    APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MAX,
                    1,
                    "");
        break;

    case UI_SETTINGS_SCREEN_SIDETONE:
    {
        char options[UI_SETTINGS_OPTIONS_LEN];
        copy_text(s_model.title, sizeof(s_model.title), "SIDETONE");
        app_settings_sidetone_build_options(options, sizeof(options));
        add_dropdown(&s_model, ROW_SIDETONE_PRESET, "Preset",
                     options, s_draft.sidetone.preset_index);
        add_numeric(&s_model, ROW_SIDETONE_FREQUENCY, "Frequency",
                    s_draft.sidetone.frequency_hz,
                    APP_SETTINGS_SIDETONE_FREQ_MIN_HZ,
                    APP_SETTINGS_SIDETONE_FREQ_MAX_HZ,
                    APP_SETTINGS_SIDETONE_FREQ_STEP_HZ,
                    "Hz");
        break;
    }

    case UI_SETTINGS_SCREEN_TIME:
        copy_text(s_model.title, sizeof(s_model.title), "TIME");
        add_dropdown(&s_model, ROW_DEVICE_TIME_ZONE, "Time Zone",
                     time_sync_tz_options(), s_draft.device.time_zone);
        add_dropdown(&s_model, ROW_DEVICE_TIME_SYNC, "Time Synchronization",
                     "Automatic\nManual", s_draft.device.time_sync_mode);
        if (s_draft.device.time_sync_mode == APP_SETTINGS_TIME_SYNC_MANUAL) {
            add_time(&s_model, s_draft_time_hour, s_draft_time_minute);
        }
        break;

    case UI_SETTINGS_SCREEN_PROSIGNS:
        copy_text(s_model.title, sizeof(s_model.title), "PROSIGNS");
        add_dropdown(&s_model, ROW_PROSIGNS_DISPLAY, "Display Mode",
                     "Angle Brackets\nOverline", s_draft.prosigns.display_mode);
#define ADD_PROSIGN_ROW(row_id_, bit_, label_) \
        add_checked(&s_model, (row_id_), UI_SETTING_ROW_SWITCH, (label_), \
                    (s_draft.prosigns.enabled_mask & (bit_)) != 0U, false)
        ADD_PROSIGN_ROW(ROW_PROSIGN_AR, APP_PROSIGN_AR, "AR");
        ADD_PROSIGN_ROW(ROW_PROSIGN_AS, APP_PROSIGN_AS, "AS");
        ADD_PROSIGN_ROW(ROW_PROSIGN_BT, APP_PROSIGN_BT, "BT");
        ADD_PROSIGN_ROW(ROW_PROSIGN_KN, APP_PROSIGN_KN, "KN");
        ADD_PROSIGN_ROW(ROW_PROSIGN_SK, APP_PROSIGN_SK, "SK");
        ADD_PROSIGN_ROW(ROW_PROSIGN_KA, APP_PROSIGN_KA, "KA");
        ADD_PROSIGN_ROW(ROW_PROSIGN_CL, APP_PROSIGN_CL, "CL");
        ADD_PROSIGN_ROW(ROW_PROSIGN_BK, APP_PROSIGN_BK, "BK");
        ADD_PROSIGN_ROW(ROW_PROSIGN_SOS, APP_PROSIGN_SOS, "SOS");
#undef ADD_PROSIGN_ROW
        break;

    case UI_SETTINGS_SCREEN_KEYER:
    {
        app_key_input_settings_t *input = draft_key_input();
        copy_text(s_model.title, sizeof(s_model.title), "KEYER");
        add_dropdown(&s_model, ROW_KEYER_INPUT, "Key Input",
                     "Input 1\nInput 2\nInput 3", s_draft_key_input);
        add_dropdown(&s_model, ROW_KEYER_TYPE, "Key Type",
                     "Not Connected\nStraight Key\nPaddle\nBug", input->key_type);
        if (input->key_type == APP_SETTINGS_KEYER_TYPE_PADDLE) {
            add_dropdown(&s_model, ROW_KEYER_CONTACT_ORDER, "Contact Order",
                         "Tip = Dit\nTip = Dah", input->contact_order);
        }
        if (input->key_type == APP_SETTINGS_KEYER_TYPE_PADDLE) {
            add_dropdown(&s_model, ROW_KEYER_MODE, "Iambic Mode",
                         "Iambic-A\nIambic-B", input->keyer_mode - 1);
        } else if (input->key_type == APP_SETTINGS_KEYER_TYPE_BUG) {
            add_checked(&s_model, ROW_KEYER_BUG_TWEAKS, UI_SETTING_ROW_SWITCH,
                        "Bug Tweaks", input->bug_tweaks_enabled, false);
            if (input->bug_tweaks_enabled) {
                add_numeric(&s_model, ROW_KEYER_BUG_LEADING_DIT, "Leading Dit Debounce",
                            input->bug_leading_dit_debounce_ms,
                            APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                            APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS,
                            1,
                            "ms");
                add_numeric(&s_model, ROW_KEYER_BUG_TRAILING_DIT, "Trailing Dit Debounce",
                            input->bug_trailing_dit_debounce_ms,
                            APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                            APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS,
                            1,
                            "ms");
            }
        }
        break;
    }

    case UI_SETTINGS_SCREEN_DEVICE:
        copy_text(s_model.title, sizeof(s_model.title), "DEVICE");
        add_slider(&s_model, ROW_DEVICE_BRIGHTNESS, "Brightness",
                   s_draft.device.brightness);
        add_slider(&s_model, ROW_DEVICE_VOLUME, "Master Volume",
                   s_draft.device.volume);
        add_slider(&s_model, ROW_DEVICE_MORSE_VOLUME, "Morse Volume",
                   s_draft.sidetone.output_volume);
        add_slider(&s_model, ROW_DEVICE_SPEECH_VOLUME, "Speech Volume",
                   s_draft.device.speech_volume);
        add_checked(&s_model, ROW_DEVICE_ADVANCED_FEATURES, UI_SETTING_ROW_SWITCH,
                    "Enable Advanced Features",
                    s_draft.advanced.advanced_controls, true);
        add_dropdown(&s_model, ROW_DEVICE_TIME_SYNC, "Time Synchronization",
                     "Automatic\nManual", s_draft.device.time_sync_mode);
        add_dropdown(&s_model, ROW_DEVICE_TIME_ZONE, "Time Zone",
                     time_sync_tz_options(), s_draft.device.time_zone);
        // Manual mode only: NTP owns the clock otherwise (keyer-screen
        // conditional-row pattern; the model re-post shows/hides it live).
        if (s_draft.device.time_sync_mode == APP_SETTINGS_TIME_SYNC_MANUAL) {
            add_time(&s_model, s_draft_time_hour, s_draft_time_minute);
        }
        break;

    case UI_SETTINGS_SCREEN_APPEARANCE:
        copy_text(s_model.title, sizeof(s_model.title), "APPEARANCE");
        // The theme switch is checked for Light (UI-FR-226).
        add_checked(&s_model, ROW_COLOR_THEME, UI_SETTING_ROW_SWITCH, "Theme",
                    s_draft.device.color_theme == APP_SETTINGS_COLOR_THEME_LIGHT,
                    false);
        add_checked(&s_model, ROW_DEVICE_STARTUP_ANIMATION, UI_SETTING_ROW_SWITCH,
                    "Enable Startup Animation",
                    s_draft.device.startup_animation_enabled, false);
        break;

    case UI_SETTINGS_SCREEN_NONE:
    default:
        copy_text(s_model.title, sizeof(s_model.title), "SETTINGS");
        break;
    }

    ui_event_t event = {
        .type = UI_EVENT_SETTINGS_MODEL,
        .data = {
            .settings_model = &s_model,
        },
    };
    (void)ui_event_post(&event);
}

static void post_settings_result(bool saved, bool cancelled)
{
    ui_event_t event = {
        .type = UI_EVENT_SETTINGS_RESULT,
        .data = {
            .settings_result = {
                .saved = saved,
                .cancelled = cancelled,
            },
        },
    };
    (void)ui_event_post(&event);
}

void app_settings_ui_post_prosign_display_mode(void)
{
    app_settings_t settings;
    app_settings_get(&settings);
    ui_event_t event = {
        .type = UI_EVENT_PROSIGN_DISPLAY_MODE,
        .data.prosign_display_mode = (uint8_t)settings.prosigns.display_mode,
    };
    (void)ui_event_post(&event);
}

static uint8_t adjust_u8(uint8_t value, int delta, uint8_t min_value, uint8_t max_value)
{
    int adjusted = (int)value + delta;
    if (adjusted < min_value) {
        adjusted = min_value;
    } else if (adjusted > max_value) {
        adjusted = max_value;
    }
    return (uint8_t)adjusted;
}

static uint16_t adjust_u16(uint16_t value, int delta, uint16_t min_value, uint16_t max_value)
{
    int adjusted = (int)value + delta;
    if (adjusted < min_value) {
        adjusted = min_value;
    } else if (adjusted > max_value) {
        adjusted = max_value;
    }
    return (uint16_t)adjusted;
}

static void set_row_value(uint8_t row_id, int32_t value, bool checked)
{
    switch ((app_setting_row_id_t)row_id) {
    case ROW_SIDETONE_PRESET:
        s_draft.sidetone.preset_index = (uint8_t)value;
        s_draft.sidetone.frequency_hz =
            app_settings_sidetone_preset_frequency(s_draft.sidetone.preset_index);
        break;

    case ROW_PROSIGNS_DISPLAY:
        s_draft.prosigns.display_mode = (value == 1) ?
            APP_SETTINGS_PROSIGNS_DISPLAY_OVERLINE :
            APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE;
        break;

#define SET_PROSIGN_BIT(row_id_, bit_) \
    case row_id_: \
        if (checked) s_draft.prosigns.enabled_mask |= (bit_); \
        else s_draft.prosigns.enabled_mask &= (uint16_t)~(bit_); \
        break
    SET_PROSIGN_BIT(ROW_PROSIGN_AR, APP_PROSIGN_AR);
    SET_PROSIGN_BIT(ROW_PROSIGN_AS, APP_PROSIGN_AS);
    SET_PROSIGN_BIT(ROW_PROSIGN_BT, APP_PROSIGN_BT);
    SET_PROSIGN_BIT(ROW_PROSIGN_KN, APP_PROSIGN_KN);
    SET_PROSIGN_BIT(ROW_PROSIGN_SK, APP_PROSIGN_SK);
    SET_PROSIGN_BIT(ROW_PROSIGN_KA, APP_PROSIGN_KA);
    SET_PROSIGN_BIT(ROW_PROSIGN_CL, APP_PROSIGN_CL);
    SET_PROSIGN_BIT(ROW_PROSIGN_BK, APP_PROSIGN_BK);
    SET_PROSIGN_BIT(ROW_PROSIGN_SOS, APP_PROSIGN_SOS);
#undef SET_PROSIGN_BIT

    case ROW_KEYER_INPUT:
        s_draft_key_input = (uint8_t)value;
        break;

    case ROW_KEYER_TYPE:
        draft_key_input()->key_type = (app_settings_keyer_type_t)value;
        break;

    case ROW_KEYER_CONTACT_ORDER:
        draft_key_input()->contact_order = (app_settings_keyer_contact_order_t)value;
        break;

    case ROW_KEYER_MODE:
        draft_key_input()->keyer_mode = (value == 0) ?
            APP_SETTINGS_KEYER_MODE_IAMBIC_A :
            APP_SETTINGS_KEYER_MODE_IAMBIC_B;
        break;

    case ROW_KEYER_BUG_TWEAKS:
        draft_key_input()->bug_tweaks_enabled = checked;
        break;

    case ROW_DEVICE_BRIGHTNESS:
        s_draft.device.brightness = (uint8_t)value;
        break;

    case ROW_DEVICE_VOLUME:
        s_draft.device.volume = (uint8_t)value;
        break;

    case ROW_DEVICE_MORSE_VOLUME:
        s_draft.sidetone.output_volume = (uint8_t)value;
        break;

    case ROW_DEVICE_SPEECH_VOLUME:
        s_draft.device.speech_volume = (uint8_t)value;
        break;

    case ROW_DEVICE_STARTUP_ANIMATION:
        s_draft.device.startup_animation_enabled = checked;
        break;

    case ROW_DEVICE_TIME_HOUR:
        s_draft_time_hour = (uint8_t)value;
        break;

    case ROW_DEVICE_TIME_MINUTE:
        s_draft_time_minute = (uint8_t)value;
        break;

    case ROW_DEVICE_TIME_SYNC:
        s_draft.device.time_sync_mode = (uint8_t)value;
        break;

    case ROW_DEVICE_TIME_ZONE:
        s_draft.device.time_zone = (uint8_t)value;
        break;

    case ROW_DEVICE_ADVANCED_FEATURES:
        s_draft.advanced.advanced_controls = checked;
        break;

    case ROW_COLOR_THEME:
        s_draft.device.color_theme = value == APP_SETTINGS_COLOR_THEME_LIGHT
                                         ? APP_SETTINGS_COLOR_THEME_LIGHT
                                         : APP_SETTINGS_COLOR_THEME_DARK;
        break;

    default:
        break;
    }
}

static void adjust_row(uint8_t row_id, int direction)
{
    switch ((app_setting_row_id_t)row_id) {
    case ROW_SPEED_CHAR_WPM:
        s_draft.speed.char_wpm = adjust_u8(s_draft.speed.char_wpm, direction,
                                           APP_SETTINGS_SPEED_MIN_WPM,
                                           APP_SETTINGS_SPEED_MAX_WPM);
        if (s_draft.speed.farnsworth_wpm > s_draft.speed.char_wpm) {
            s_draft.speed.farnsworth_wpm = s_draft.speed.char_wpm;
        }
        break;

    case ROW_SPEED_FARNSWORTH_WPM:
        s_draft.speed.farnsworth_wpm =
            adjust_u8(s_draft.speed.farnsworth_wpm, direction,
                      APP_SETTINGS_SPEED_MIN_WPM,
                      s_draft.speed.char_wpm);
        break;

    case ROW_SPEED_EXTRA_WORD_SPACES:
        s_draft.speed.extra_word_spaces =
            adjust_u8(s_draft.speed.extra_word_spaces, direction,
                      APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MIN,
                      APP_SETTINGS_SPEED_EXTRA_WORD_SPACES_MAX);
        break;

    case ROW_SIDETONE_FREQUENCY:
        s_draft.sidetone.frequency_hz =
            adjust_u16(s_draft.sidetone.frequency_hz,
                       direction * APP_SETTINGS_SIDETONE_FREQ_STEP_HZ,
                       APP_SETTINGS_SIDETONE_FREQ_MIN_HZ,
                       APP_SETTINGS_SIDETONE_FREQ_MAX_HZ);
        break;

    case ROW_SIDETONE_VOLUME:
        s_draft.sidetone.output_volume = adjust_u8(s_draft.sidetone.output_volume,
                                                   direction * 5, 0, 100);
        break;

    case ROW_KEYER_BUG_LEADING_DIT:
        draft_key_input()->bug_leading_dit_debounce_ms =
            adjust_u8(draft_key_input()->bug_leading_dit_debounce_ms, direction,
                      APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                      APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS);
        break;

    case ROW_KEYER_BUG_TRAILING_DIT:
        draft_key_input()->bug_trailing_dit_debounce_ms =
            adjust_u8(draft_key_input()->bug_trailing_dit_debounce_ms, direction,
                      APP_SETTINGS_KEYER_BUG_DEBOUNCE_MIN_MS,
                      APP_SETTINGS_KEYER_BUG_DEBOUNCE_MAX_MS);
        break;

    case ROW_DEVICE_TIME_HOUR:
        s_draft_time_hour = (uint8_t)((s_draft_time_hour + 24 + direction) % 24);
        break;

    case ROW_DEVICE_TIME_MINUTE:
        s_draft_time_minute = (uint8_t)((s_draft_time_minute + 60 + direction) % 60);
        break;

    default:
        break;
    }
}

static void open_settings_screen(ui_settings_screen_t screen)
{
    s_current_screen = screen;
    app_settings_get(&s_draft);
    s_original = s_draft;
    if (screen == UI_SETTINGS_SCREEN_KEYER) {
        s_draft_key_input = 0;
    }
    if ((screen == UI_SETTINGS_SCREEN_DEVICE ||
         screen == UI_SETTINGS_SCREEN_TIME) &&
        board_rtc_get_local_time(&s_draft_time_hour, &s_draft_time_minute) != ESP_OK) {
        s_draft_time_hour = 0;
        s_draft_time_minute = 0;
        ESP_LOGW(TAG, "Unable to read RTC time for Device settings");
    }
    if (settings_preview_active()) {
        morse_input_set_sidetone_preview(true);
    }
    post_settings_model();
}

static void save_settings_screen(void)
{
    if (settings_preview_active()) {
        morse_input_set_sidetone_preview(false);
    }
    esp_err_t rtc_ret = ESP_OK;
    if (s_current_screen == UI_SETTINGS_SCREEN_DEVICE ||
        s_current_screen == UI_SETTINGS_SCREEN_TIME) {
        app_settings_t current;
        app_settings_get(&current);
        if (board_volume_pot_is_present()) {
            s_draft.device.volume = current.device.volume;
        }
        s_draft.device.time_display = current.device.time_display;
        // Apply the timezone before any clock write or NTP kick so the
        // resulting display is already in the chosen zone.
        time_sync_set_timezone(s_draft.device.time_zone);
        if (s_draft.device.time_sync_mode == APP_SETTINGS_TIME_SYNC_MANUAL) {
            rtc_ret = board_rtc_set_local_time(s_draft_time_hour,
                                               s_draft_time_minute);
        }
        time_sync_set_mode(s_draft.device.time_sync_mode ==
                           APP_SETTINGS_TIME_SYNC_AUTOMATIC);
    }

    // Full brightness adds little on a dark theme: switching to it lowers a
    // brighter setting to 70% once; the user can raise it again (UI-FR-226A).
    s_draft.device.brightness = backlight_rules_for_theme_change(
        s_draft.device.brightness,
        s_original.device.color_theme == APP_SETTINGS_COLOR_THEME_LIGHT,
        s_draft.device.color_theme == APP_SETTINGS_COLOR_THEME_LIGHT);
    app_settings_normalize(&s_draft);
    esp_err_t ret = app_settings_apply(&s_draft, true);
    if (ret == ESP_OK && rtc_ret != ESP_OK) {
        ret = rtc_ret;
    }
    if (ret == ESP_OK) {
        app_settings_ui_post_prosign_display_mode();
        (void)receive_letters_set_wpm(s_draft.speed.char_wpm);
        (void)receive_words_set_wpm(s_draft.speed.char_wpm);
        if (s_current_screen == UI_SETTINGS_SCREEN_DEVICE) {
            ui_event_t event = {
                .type = UI_EVENT_ADVANCED_CONTROLS_UPDATE,
                .data = {
                    .advanced_controls_enabled =
                        s_draft.advanced.advanced_controls,
                },
            };
            (void)ui_event_post(&event);
        }
        if (s_current_screen == UI_SETTINGS_SCREEN_DEVICE ||
            s_current_screen == UI_SETTINGS_SCREEN_TIME) {
            ui_event_t event = {
                .type = UI_EVENT_CLOCK_UPDATE,
                .data = {
                    .time_display = s_draft.device.time_display,
                },
            };
            (void)ui_event_post(&event);
        }
    }

    ESP_LOGI(TAG, "%s settings %s",
             s_model.title[0] != '\0' ? s_model.title : "selected",
             ret == ESP_OK ? "saved" : "save failed");
    post_settings_result(ret == ESP_OK, false);
}

static void cancel_settings_screen(void)
{
    if (settings_preview_active()) {
        morse_input_set_sidetone_preview(false);
    }
    s_draft = s_original;
    app_settings_apply(&s_original, false);
    post_settings_result(false, true);
}

void app_settings_ui_handle_action(const ui_app_action_event_t *event)
{
    if (event == NULL) {
        return;
    }

    switch (event->action) {
    case UI_APP_ACTION_SETTINGS_OPEN:
        open_settings_screen(event->data.settings_screen);
        break;

    case UI_APP_ACTION_SETTINGS_SAVE:
        save_settings_screen();
        break;

    case UI_APP_ACTION_SETTINGS_CANCEL:
        cancel_settings_screen();
        break;

    case UI_APP_ACTION_SETTINGS_NUMERIC_UP:
        adjust_row(event->data.setting.row_id, 1);
        apply_settings_preview();
        post_settings_model();
        break;

    case UI_APP_ACTION_SETTINGS_NUMERIC_DOWN:
        adjust_row(event->data.setting.row_id, -1);
        apply_settings_preview();
        post_settings_model();
        break;

    case UI_APP_ACTION_SETTINGS_VALUE_CHANGED:
        set_row_value(event->data.setting.row_id,
                      event->data.setting.value,
                      event->data.setting.checked);
        apply_settings_preview();
        post_settings_model();
        break;

    case UI_APP_ACTION_SETTINGS_SLIDER_CHANGED:
        set_row_value(event->data.setting.row_id,
                      event->data.setting.value,
                      false);
        app_settings_apply(&s_draft, false);
        break;

    default:
        break;
    }
}
