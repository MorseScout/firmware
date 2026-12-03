#include "ui_resume.h"

#include "app_router.h"
#include "board_support.h"
#include "esp_attr.h"
#include "esp_crc.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "ui_app.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "ui_resume";

enum {
    UI_RESUME_MAGIC = 0x4d535253U, // "MSRS"
    UI_RESUME_VERSION = 1U,
};

typedef struct {
    uint32_t generation;
    ui_resume_state_t ui;
} ui_resume_payload_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t record_size;
    ui_resume_payload_t payload;
    uint32_t payload_crc32;
    uint8_t valid;
    uint8_t reserved[3];
} ui_resume_record_t;

_Static_assert(sizeof(ui_resume_record_t) < (16U * 1024U),
               "deep-sleep resume record exceeds its RTC RAM budget");

static RTC_NOINIT_ATTR ui_resume_record_t s_retained;
static EXT_RAM_BSS_ATTR ui_resume_payload_t s_boot_plan;
static EXT_RAM_BSS_ATTR ui_resume_payload_t s_capture_candidate;
static bool s_boot_plan_valid;

static uint32_t payload_crc(const ui_resume_payload_t *payload)
{
    return esp_crc32_le(UINT32_MAX, (const uint8_t *)payload,
                        sizeof(*payload));
}

static ui_resume_activity_t activity_to_resume(app_mode_t mode)
{
    switch (mode) {
    case APP_MODE_SEND_PRACTICE: return UI_RESUME_ACTIVITY_SEND_PRACTICE;
    case APP_MODE_SEND_GAME: return UI_RESUME_ACTIVITY_SEND_GAME;
    case APP_MODE_RECEIVE: return UI_RESUME_ACTIVITY_RECEIVE_LETTERS;
    case APP_MODE_RECEIVE_WORDS: return UI_RESUME_ACTIVITY_RECEIVE_WORDS;
    case APP_MODE_RECEIVE_BOOK: return UI_RESUME_ACTIVITY_RECEIVE_BOOK;
    case APP_MODE_FIST_CHECK: return UI_RESUME_ACTIVITY_FIST_CHECK;
    case APP_MODE_KOCH_GAME: return UI_RESUME_ACTIVITY_KOCH_GAME;
    case APP_MODE_IDLE:
    default: return UI_RESUME_ACTIVITY_IDLE;
    }
}

static bool payload_ranges_valid(const ui_resume_payload_t *payload)
{
    const ui_resume_state_t *ui = &payload->ui;
    return ui->screen < UI_RESUME_SCREEN_COUNT &&
           ui->submenu <= UI_RESUME_SUBMENU_SETTINGS &&
           ui->activity < UI_RESUME_ACTIVITY_COUNT &&
           ui->main_index < 3U && ui->submenu_index < 12U &&
           ui->settings_index < 12U && ui->game_setup_index < 6U &&
           ui->koch_index < 16U && ui->receive_words_key < 3U &&
           ui->receive_words_skill < 4U &&
           ui->receive_words_duration_min >= 1U &&
           ui->receive_words_duration_min <= 60U &&
           ui->receive_words_recognition_s >= 1U &&
           ui->receive_words_recognition_s <= 30U &&
           ui->receive_words_explain_abbreviations <= 1U &&
           ui->send_game_mode <= UI_SEND_GAME_COPY_Q_CODE &&
           (ui->send_game_flags & UINT8_C(0xf0)) == 0U &&
           (ui->koch_lesson_mask & UINT16_C(0x8000)) == 0U &&
           ui->flashcard_set < 5U &&
           ui->send_practice_text_len < UI_RESUME_SEND_PRACTICE_TEXT_CAPACITY &&
           ui->send_practice_text[ui->send_practice_text_len] == '\0';
}

void ui_resume_discard(const char *reason)
{
    memset(&s_retained, 0, sizeof(s_retained));
    s_boot_plan_valid = false;
    memset(&s_boot_plan, 0, sizeof(s_boot_plan));
    if (reason != NULL) {
        ESP_LOGI(TAG, "fmt=1 event=ui_resume_discard reason=%s", reason);
    }
}

void ui_resume_prepare_boot(void)
{
    s_boot_plan_valid = false;
    memset(&s_boot_plan, 0, sizeof(s_boot_plan));

    uint64_t causes = esp_sleep_get_wakeup_causes();
    if ((causes & (UINT64_C(1) << ESP_SLEEP_WAKEUP_EXT1)) == 0U) {
        ui_resume_discard("not_ext1");
        return;
    }
    if (s_retained.valid != 1U || s_retained.magic != UI_RESUME_MAGIC) {
        ui_resume_discard("empty_or_magic");
        return;
    }
    if (s_retained.version != UI_RESUME_VERSION ||
        s_retained.record_size != sizeof(s_retained)) {
        ui_resume_discard("version_or_size");
        return;
    }
    if (s_retained.payload_crc32 != payload_crc(&s_retained.payload)) {
        ui_resume_discard("crc");
        return;
    }
    if (!payload_ranges_valid(&s_retained.payload)) {
        ui_resume_discard("range");
        return;
    }

    s_boot_plan = s_retained.payload;
    s_boot_plan_valid = true;
    s_retained.valid = 0U; // Consume before any fallible restoration work.
    ESP_LOGI(TAG,
             "fmt=1 event=ui_resume_validate result=ok generation=%lu screen=%u activity=%u",
             (unsigned long)s_boot_plan.generation,
             (unsigned)s_boot_plan.ui.screen,
             (unsigned)s_boot_plan.ui.activity);
}

bool ui_resume_should_skip_startup_animation(void)
{
    return s_boot_plan_valid;
}

esp_err_t ui_resume_capture_before_sleep(void)
{
    memset(&s_capture_candidate, 0, sizeof(s_capture_candidate));
    s_capture_candidate.generation = s_retained.payload.generation + 1U;
    ui_resume_activity_t activity = activity_to_resume(app_router_get_mode());

    if (!board_display_lock(1000)) {
        ui_resume_discard("capture_lock");
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ui_app_capture_resume_state(activity, &s_capture_candidate.ui);
    board_display_unlock();
    if (ret != ESP_OK || !payload_ranges_valid(&s_capture_candidate)) {
        ui_resume_discard("capture_state");
        return ret == ESP_OK ? ESP_ERR_INVALID_STATE : ret;
    }

    memset(&s_retained, 0, sizeof(s_retained));
    s_retained.magic = UI_RESUME_MAGIC;
    s_retained.version = UI_RESUME_VERSION;
    s_retained.record_size = sizeof(s_retained);
    s_retained.payload = s_capture_candidate;
    s_retained.payload_crc32 = payload_crc(&s_retained.payload);
    __asm__ __volatile__("" ::: "memory");
    s_retained.valid = 1U;
    ESP_LOGI(TAG,
             "fmt=1 event=ui_resume_capture result=ok generation=%lu screen=%u activity=%u",
             (unsigned long)s_capture_candidate.generation,
             (unsigned)s_capture_candidate.ui.screen,
             (unsigned)s_capture_candidate.ui.activity);
    return ESP_OK;
}

esp_err_t ui_resume_restore_after_startup(void)
{
    if (!s_boot_plan_valid) return ESP_ERR_NOT_FOUND;
    s_boot_plan_valid = false;

    if (!board_display_lock(2000)) {
        ESP_LOGW(TAG, "fmt=1 event=ui_resume_restore result=fallback reason=lock");
        memset(&s_boot_plan, 0, sizeof(s_boot_plan));
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ui_app_restore_resume_state(&s_boot_plan.ui);
    board_display_unlock();
    if (ret == ESP_OK) {
        ESP_LOGI(TAG,
                 "fmt=1 event=ui_resume_restore result=ok screen=%u activity=%u",
                 (unsigned)s_boot_plan.ui.screen,
                 (unsigned)s_boot_plan.ui.activity);
    } else {
        ESP_LOGW(TAG,
                 "fmt=1 event=ui_resume_restore result=fallback reason=restore error=%s",
                 esp_err_to_name(ret));
    }
    memset(&s_boot_plan, 0, sizeof(s_boot_plan));
    return ret;
}
