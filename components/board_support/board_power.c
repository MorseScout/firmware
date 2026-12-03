#include "board_support.h"
#include "system_config.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "hal/pmu_ll.h"
#include "soc/pmu_struct.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_power";
static bool s_sleep_button_ready;
static system_config_digital_input_t s_sleep_button;

#if CONFIG_APP_BOARD_ELECROW
static esp_err_t configure_c6_enable_output(void)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << BOARD_C6_ENABLE_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&config);
}

esp_err_t board_c6_set_enabled(bool enabled)
{
    ESP_RETURN_ON_ERROR(gpio_hold_dis(BOARD_C6_ENABLE_GPIO), TAG,
                        "C6 enable hold release failed");
    ESP_RETURN_ON_ERROR(configure_c6_enable_output(), TAG,
                        "C6 enable GPIO%d configuration failed",
                        BOARD_C6_ENABLE_GPIO);
    ESP_RETURN_ON_ERROR(
        gpio_set_level(BOARD_C6_ENABLE_GPIO,
                       enabled ? BOARD_C6_ENABLE_LEVEL : !BOARD_C6_ENABLE_LEVEL),
        TAG, "C6 enable GPIO%d level failed", BOARD_C6_ENABLE_GPIO);
    ESP_LOGI(TAG, "fmt=1 event=c6_power enabled=%s gpio=%d",
             enabled ? "true" : "false", BOARD_C6_ENABLE_GPIO);
    return ESP_OK;
}

esp_err_t board_c6_prepare_for_deep_sleep(void)
{
#if defined(MORSESCOUT_C6_SLEEP_DIAGNOSTIC_ON)
    // Issue #97 A variant: preserve the full production shutdown path but
    // retain C6_EN high so the current delta isolates the physical C6 load.
    ESP_RETURN_ON_ERROR(board_c6_set_enabled(true), TAG,
                        "diagnostic C6 enable failed");
#else
    ESP_RETURN_ON_ERROR(board_c6_set_enabled(false), TAG, "C6 disable failed");
#endif
    ESP_RETURN_ON_ERROR(gpio_hold_en(BOARD_C6_ENABLE_GPIO), TAG,
                        "C6 enable hold failed");
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    // ESP32-P4 errata DIG-399: GPIO32 is an HP pad whose ordinary hold state
    // is lost in deep sleep on silicon before revision 3. The always-on PMU
    // latch retains this and the display/amplifier inactive levels together.
    pmu_ll_hp_set_hold_all_hp_pad(&PMU, PMU_MODE_HP_SLEEP, true);
#endif
    ESP_LOGI(TAG,
             "fmt=1 event=c6_sleep_hold enabled=true gpio=%d level=%d variant=%s",
             BOARD_C6_ENABLE_GPIO,
#if defined(MORSESCOUT_C6_SLEEP_DIAGNOSTIC_ON)
             BOARD_C6_ENABLE_LEVEL, "C6_ON");
#elif defined(MORSESCOUT_C6_SLEEP_DIAGNOSTIC_OFF)
             !BOARD_C6_ENABLE_LEVEL, "C6_OFF");
#else
             !BOARD_C6_ENABLE_LEVEL, "PRODUCT");
#endif
    return ESP_OK;
}

esp_err_t board_c6_restore_after_sleep_failure(void)
{
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    pmu_ll_hp_set_hold_all_hp_pad(&PMU, PMU_MODE_HP_SLEEP, false);
#endif
    return board_c6_set_enabled(true);
}
#else
esp_err_t board_c6_set_enabled(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

esp_err_t board_c6_prepare_for_deep_sleep(void)
{
    return ESP_OK;
}

esp_err_t board_c6_restore_after_sleep_failure(void)
{
    return ESP_OK;
}
#endif

esp_err_t board_audio_retain_disabled_for_deep_sleep(void)
{
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << BOARD_PA_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG,
                        "amplifier sleep GPIO configuration failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_PA_CTRL_GPIO,
                                       !BOARD_PA_ENABLE_LEVEL),
                        TAG, "amplifier inactive level failed");
    ESP_RETURN_ON_ERROR(gpio_hold_en(BOARD_PA_CTRL_GPIO), TAG,
                        "amplifier sleep hold failed");
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    pmu_ll_hp_set_hold_all_hp_pad(&PMU, PMU_MODE_HP_SLEEP, true);
#endif
    ESP_LOGI(TAG, "fmt=1 event=amplifier_sleep_hold enabled=true gpio=%d level=%d",
             BOARD_PA_CTRL_GPIO, !BOARD_PA_ENABLE_LEVEL);
    return ESP_OK;
}

static bool sleep_button_active(void)
{
    const int level = gpio_get_level((gpio_num_t)s_sleep_button.gpio);
    return s_sleep_button.active_low ? level == 0 : level != 0;
}

enum { EARLY_SLEEP_RELEASE_WAIT_MS = 10000, EARLY_SLEEP_POLL_MS = 20 };

static esp_err_t configure_sleep_button(const system_config_digital_input_t *button)
{
    s_sleep_button = *button;
    gpio_config_t config = {
        .pin_bit_mask = 1ULL << s_sleep_button.gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = s_sleep_button.pull == SYSTEM_CONFIG_PULL_INTERNAL_UP ?
                      GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = s_sleep_button.pull == SYSTEM_CONFIG_PULL_INTERNAL_DOWN ?
                        GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG,
                        "GPIO%d sleep/wake button configuration failed",
                        s_sleep_button.gpio);
    s_sleep_button_ready = true;
    return ESP_OK;
}

esp_err_t board_init_sleep_wake_button(void)
{
    const system_config_hardware_t *hardware = system_config_get_hardware();
    ESP_RETURN_ON_FALSE(hardware != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "hardware descriptor unavailable");
    ESP_RETURN_ON_ERROR(configure_sleep_button(&hardware->sleep_wake), TAG,
                        "sleep/wake button");
    ESP_LOGI(TAG,
             "fmt=1 event=sleep_wake_ready source=%s gpio=%d active_low=%s pull=%d",
             system_config_runtime_pin_overrides_active() ? "spiflash" : "compiled",
             s_sleep_button.gpio, s_sleep_button.active_low ? "true" : "false",
             (int)s_sleep_button.pull);
    return ESP_OK;
}

bool board_sleep_wake_button_pressed(void)
{
    return s_sleep_button_ready && sleep_button_active();
}

esp_err_t board_configure_deep_sleep_wakeup(void)
{
    ESP_RETURN_ON_FALSE(s_sleep_button_ready, ESP_ERR_INVALID_STATE, TAG,
                        "sleep/wake button is not initialized");
    ESP_RETURN_ON_FALSE(!board_sleep_wake_button_pressed(), ESP_ERR_INVALID_STATE,
                        TAG, "sleep/wake button must be released before sleep");

    ESP_RETURN_ON_ERROR(
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL),
        TAG, "failed to clear previous wake sources");
    ESP_RETURN_ON_ERROR(
        esp_sleep_enable_ext1_wakeup_io(1ULL << s_sleep_button.gpio,
                                       s_sleep_button.active_low ?
                                           ESP_EXT1_WAKEUP_ANY_LOW :
                                           ESP_EXT1_WAKEUP_ANY_HIGH),
        TAG, "failed to enable GPIO%d EXT1 wake", s_sleep_button.gpio);
    return ESP_OK;
}

esp_err_t board_deep_sleep_before_display(void)
{
    // System configuration is not loaded this early. Runtime pin overrides
    // are disabled in product builds, so the compiled button is the one in use.
    const system_config_digital_input_t button = system_config_default_sleep_wake();
    ESP_RETURN_ON_ERROR(configure_sleep_button(&button), TAG, "sleep/wake button");

    // The wake press may still be held; sleeping now would wake at once.
    for (int waited = 0; board_sleep_wake_button_pressed() &&
                         waited < EARLY_SLEEP_RELEASE_WAIT_MS;
         waited += EARLY_SLEEP_POLL_MS) {
        vTaskDelay(pdMS_TO_TICKS(EARLY_SLEEP_POLL_MS));
    }
    ESP_RETURN_ON_ERROR(board_configure_deep_sleep_wakeup(), TAG, "wake source");
    ESP_RETURN_ON_ERROR(board_c6_prepare_for_deep_sleep(), TAG,
                        "early C6 shutdown");
    ESP_RETURN_ON_ERROR(board_audio_retain_disabled_for_deep_sleep(), TAG,
                        "early amplifier shutdown");
    ESP_LOGI(TAG, "Entering deep sleep before display start; press P3 GPIO2 button to wake");
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_deep_sleep_start();
    return ESP_FAIL;  // not reached
}
