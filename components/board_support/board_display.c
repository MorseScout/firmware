#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "hal/pmu_ll.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_disp";
/* The BSP owns the display, LVGL task and draw buffers. Application tasks must
 * use board_display_lock/unlock around LVGL access; keeping a display pointer
 * does not grant exclusive access. Deep-sleep preparation also changes the
 * physical backlight pad, whose retained hold is released on the next boot. */
static lv_display_t *s_disp = NULL;

static void release_backlight_sleep_hold(void)
{
    gpio_config_t io_config = {
        .pin_bit_mask = 1ULL << BSP_LCD_BACKLIGHT,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    // Prepare the inactive level before releasing a hold retained by deep sleep.
    (void)gpio_config(&io_config);
    (void)gpio_set_level(BSP_LCD_BACKLIGHT, 1);
    (void)gpio_hold_dis(BSP_LCD_BACKLIGHT);
}

esp_err_t board_init_display_lvgl(void)
{
    release_backlight_sleep_hold();

    ESP_LOGI(TAG, "Initializing MIPI-DSI EK79007 (%dx%d) + LVGL v9 via BSP",
             BSP_LCD_H_RES, BSP_LCD_V_RES);

    // Draw buffers in PSRAM (DMA-capable on ESP32-P4 via CONFIG_SOC_PSRAM_DMA_CAPABLE).
    // Double buffering costs one extra ~100 KB PSRAM buffer and lets render/flush overlap.
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size   = BSP_LCD_H_RES * 50,
        .double_buffer = true,
        .flags = {
            .buff_dma    = true,
            .buff_spiram = true,
            .sw_rotate   = true,
        },
    };

    s_disp = bsp_display_start_with_config(&cfg);
    if (s_disp == NULL) {
        ESP_LOGE(TAG, "bsp_display_start_with_config() failed - check BSP version and DSI bus");
        return ESP_FAIL;
    }

    bsp_display_lock(0);
    lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_180);
    bsp_display_unlock();

    ESP_LOGI(TAG, "Display initialized: %dx%d", BSP_LCD_H_RES, BSP_LCD_V_RES);
    return ESP_OK;
}

esp_err_t board_set_backlight(uint8_t percent)
{
    uint8_t clamped = (percent > 100) ? 100 : percent;
    ESP_LOGI(TAG, "Backlight: %d%%", clamped);
    return bsp_display_brightness_set((int)clamped);
}

esp_err_t board_finish_display_startup(uint8_t percent)
{
    ESP_RETURN_ON_FALSE(s_disp != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "display not initialized");
    ESP_RETURN_ON_ERROR(board_set_backlight(0), TAG, "startup backlight off");
    ESP_RETURN_ON_FALSE(board_display_lock(1000), ESP_ERR_TIMEOUT, TAG,
                        "LVGL startup lock");
    lv_obj_t *screen = lv_screen_active();
    if (screen != NULL) {
        lv_obj_invalidate(screen);
    }
    lv_refr_now(s_disp);
    board_display_unlock();
    vTaskDelay(pdMS_TO_TICKS(100));
    return board_set_backlight(percent);
}

esp_err_t board_prepare_display_for_deep_sleep(void)
{
    esp_err_t ret = bsp_display_brightness_set(0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set backlight to 0%%: %s", esp_err_to_name(ret));
        return ret;
    }

    // The BSP drives this active-low line through an inverted LEDC channel.
    // Stop PWM at physical HIGH, then switch the pad to GPIO output and hold it.
    ret = ledc_stop(LEDC_LOW_SPEED_MODE,
                    CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH,
                    1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to stop backlight LEDC: %s", esp_err_to_name(ret));
        return ret;
    }

    gpio_config_t io_config = {
        .pin_bit_mask = 1ULL << BSP_LCD_BACKLIGHT,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_sleep_sel_dis(BSP_LCD_BACKLIGHT), TAG,
                        "Failed to keep active backlight GPIO configuration in sleep");
    ESP_RETURN_ON_ERROR(gpio_config(&io_config), TAG,
                        "Failed to configure backlight sleep level");
    ESP_RETURN_ON_ERROR(gpio_set_level(BSP_LCD_BACKLIGHT, 1), TAG,
                        "Failed to turn off backlight for deep sleep");
    ESP_RETURN_ON_ERROR(gpio_hold_en(BSP_LCD_BACKLIGHT), TAG,
                        "Failed to hold backlight GPIO");
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    // Errata DIG-399 (rev < 3.0): the per-IO hold register for HP pads
    // (GPIO16+) is in the TOP domain and loses power in deep sleep, so
    // gpio_hold_en() alone cannot keep GPIO32 driven. Latch all HP pads from
    // the always-on PMU while the chip is in HP_SLEEP. The latch releases on
    // wake-up reset and boot-time pmu_init() clears this bit again.
    pmu_ll_hp_set_hold_all_hp_pad(&PMU, PMU_MODE_HP_SLEEP, true);
#endif

    ESP_LOGI(TAG, "Backlight GPIO%d held HIGH (off) for deep sleep",
             BSP_LCD_BACKLIGHT);
    return ESP_OK;
}

bool board_display_lock(uint32_t timeout_ms)
{
    return bsp_display_lock(timeout_ms);
}

esp_err_t board_restore_display_after_sleep_failure(uint8_t brightness)
{
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    pmu_ll_hp_set_hold_all_hp_pad(&PMU, PMU_MODE_HP_SLEEP, false);
#endif
    ESP_RETURN_ON_ERROR(gpio_hold_dis(BSP_LCD_BACKLIGHT), TAG,
                        "Failed to release backlight hold");
    // Preparation may have stopped LEDC or remuxed the pad to GPIO. A duty
    // update alone cannot recover it; reconnect the complete PWM channel.
    ESP_RETURN_ON_ERROR(bsp_display_brightness_init(), TAG,
                        "Failed to restore backlight PWM");
    return board_set_backlight(brightness);
}

void board_display_unlock(void)
{
    bsp_display_unlock();
}
