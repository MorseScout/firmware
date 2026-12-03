#include "backlight_policy.h"

#include "app_router.h"
#include "backlight_rules.h"
#include "board_support.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "ui_app.h"

static const char *TAG = "backlight";

// Often enough that a touch on an idle-dimmed display restores it at once.
#define IDLE_CHECK_US (250 * 1000)
#define LEVEL_UNKNOWN 0xFFu

static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_timer;

static backlight_rules_input_t s_in = {
    .user_percent = 80,
    .automatic = true,
};
static bool s_user_known;
static bool s_suspended;
static uint8_t s_applied = LEVEL_UNKNOWN;
static int64_t s_last_key_us;

static void lock(void)
{
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    if (s_lock != NULL) xSemaphoreGive(s_lock);
}

static bool activity_running(void)
{
    app_mode_t mode = app_router_get_mode();
    // Send Practice waits for the learner; every other activity plays or
    // shows something the learner follows without touching the screen.
    return mode != APP_MODE_IDLE && mode != APP_MODE_SEND_PRACTICE;
}

static uint32_t key_inactive_ms(void)
{
    int64_t since = (esp_timer_get_time() - s_last_key_us) / 1000;
    return since > UINT32_MAX ? UINT32_MAX : (uint32_t)since;
}

// Applies the effective level, with the lock held. force writes it even when
// unchanged, as a settings apply always did.
static esp_err_t apply_locked(bool force, const char *why)
{
    if (s_suspended || !s_user_known) return ESP_OK;
    uint8_t level = backlight_rules_effective(&s_in);
    if (!force && level == s_applied) return ESP_OK;
    esp_err_t ret = board_set_backlight(level);
    if (ret == ESP_OK) {
        if (level != s_applied) {
            ESP_LOGI(TAG, "fmt=1 event=backlight level=%u user=%u why=%s battery_cap=%d "
                          "low_voltage=%d idle=%d automatic=%d",
                     (unsigned)level, (unsigned)s_in.user_percent, why,
                     (int)s_in.battery_cap, (int)s_in.low_voltage, (int)s_in.idle,
                     (int)s_in.automatic);
        }
        s_applied = level;
    }
    return ret;
}

static void idle_check(void *arg)
{
    (void)arg;
    bool idle = backlight_rules_idle(activity_running(), ui_app_input_inactive_ms(),
                                     key_inactive_ms());
    lock();
    s_in.idle = idle;
    (void)apply_locked(false, idle ? "idle" : "active");
    unlock();
}

void backlight_policy_init(void)
{
    if (s_lock != NULL) return;
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
    s_last_key_us = esp_timer_get_time();
    const esp_timer_create_args_t args = {
        .callback = idle_check,
        .name = "backlight",
        .skip_unhandled_events = true,
    };
    esp_err_t ret = esp_timer_create(&args, &s_timer);
    if (ret == ESP_OK) ret = esp_timer_start_periodic(s_timer, IDLE_CHECK_US);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "idle timer not started (%s); no idle dimming",
                 esp_err_to_name(ret));
    }
}

esp_err_t backlight_policy_set_user(uint8_t percent)
{
    lock();
    s_in.user_percent = percent > 100 ? 100 : percent;
    s_user_known = true;
    esp_err_t ret = apply_locked(true, "setting");
    unlock();
    return ret;
}

void backlight_policy_set_battery(bool on_battery, bool percent_known, uint8_t percent)
{
    lock();
    s_in.battery_cap = backlight_rules_battery_cap(s_in.battery_cap, on_battery,
                                                   percent_known, percent);
    if (!on_battery) s_in.low_voltage = false;
    (void)apply_locked(false, "battery");
    unlock();
}

void backlight_policy_set_low_voltage(bool low_voltage)
{
    lock();
    s_in.low_voltage = low_voltage;
    (void)apply_locked(false, "low_voltage");
    unlock();
}

void backlight_policy_set_safety_off(bool off)
{
    lock();
    s_in.safety_off = off;
    (void)apply_locked(false, "safety");
    unlock();
}

void backlight_policy_set_automatic(bool automatic)
{
    lock();
    s_in.automatic = automatic;
    (void)apply_locked(false, "automatic");
    unlock();
}

void backlight_policy_note_key(void)
{
    lock();
    s_last_key_us = esp_timer_get_time();
    if (s_in.idle) {
        s_in.idle = false;
        (void)apply_locked(false, "key");
    }
    unlock();
}

void backlight_policy_suspend(bool suspended)
{
    lock();
    s_suspended = suspended;
    // Whatever the sleep path wrote is unknown to the policy now.
    s_applied = LEVEL_UNKNOWN;
    if (!suspended) (void)apply_locked(false, "resume");
    unlock();
}

uint8_t backlight_policy_effective(void)
{
    lock();
    uint8_t level = backlight_rules_effective(&s_in);
    unlock();
    return level;
}

uint8_t backlight_policy_startup_percent(uint8_t requested)
{
    lock();
    backlight_rules_input_t in = s_in;
    unlock();
    in.user_percent = requested;
    in.idle = false;
    return backlight_rules_effective(&in);
}
