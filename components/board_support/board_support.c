#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "bsp/esp-bsp.h"

static const char *TAG = "board";

esp_err_t board_init_core(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK && ret != ESP_ERR_NO_MEM) {
        // Covers page-format upgrades and the one-time migration from a
        // legacy plaintext partition after NVS encryption was enabled
        // (Wi-Fi Stage 3): the old content is unreadable and must be
        // erased. Settings fall back to compiled-in defaults once.
        ESP_LOGW(TAG, "NVS unreadable (%s) - erasing and reinitializing; "
                 "stored settings reset to defaults", esp_err_to_name(ret));
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS erase failed");
        ret = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(ret, TAG, "NVS init failed");

    size_t psram_total    = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t psram_free     = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t internal_free  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    if (psram_total > 0) {
        ESP_LOGI(TAG, "PSRAM: %zu MB total, %zu KB free",
                 psram_total / (1024 * 1024), psram_free / 1024);
    } else {
        ESP_LOGW(TAG, "PSRAM not detected - check sdkconfig SPIRAM settings");
    }
    ESP_LOGI(TAG, "Internal heap: %zu KB free", internal_free / 1024);

    return ESP_OK;
}

esp_err_t board_init_i2c(void)
{
    // BSP initializes the shared I2C master bus on GPIO8 (SCL) / GPIO7 (SDA).
    // External 4.7 kOhm pull-ups are present; internal pull-ups are disabled by the BSP.
    // All I2C subsystems (touch GT911, audio ES8311/ES7210, camera, H10) share this handle.
    ESP_LOGI(TAG, "Initializing shared I2C bus: SCL=GPIO%d SDA=GPIO%d (BSP-managed)",
             BOARD_I2C_SCL_GPIO, BOARD_I2C_SDA_GPIO);
    return bsp_i2c_init();
}

esp_err_t board_i2c_add_device(uint16_t address, uint32_t clock_hz,
                               i2c_master_dev_handle_t *out_handle)
{
    ESP_RETURN_ON_FALSE(out_handle != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "I2C device handle output is null");
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    ESP_RETURN_ON_FALSE(bus != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "I2C bus not initialized");
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = address,
        .scl_speed_hz = clock_hz,
    };
    return i2c_master_bus_add_device(bus, &config, out_handle);
}
