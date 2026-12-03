#include "board_support.h"
#include "esp_log.h"
#include "esp_err.h"
#include "bsp/esp-bsp.h"
#include "lvgl.h"

static const char *TAG = "board_touch";

esp_err_t board_init_touch(void)
{
    // The compatibility BSP registers the GT911 capacitive touch controller with LVGL
    // as part of bsp_display_start_with_config(). This function validates that the
    // LVGL input device handle is available.
    // GT911 communicates via the shared I2C bus (GPIO7 SDA, GPIO8 SCL).
    lv_indev_t *touch_indev = bsp_display_get_input_dev();
    if (touch_indev == NULL) {
        ESP_LOGW(TAG, "GT911 LVGL input device not registered - "
                      "verify I2C bus init and BSP version");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "GT911 touch registered with LVGL via BSP (I2C GPIO7/8)");
    return ESP_OK;
}
