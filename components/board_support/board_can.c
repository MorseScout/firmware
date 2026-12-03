#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "sdkconfig.h"

static const char *TAG = "board_can";

#if CONFIG_USE_CAN

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcpp"
#include "driver/twai.h"   /* legacy; suppress deprecation #warning until TWAI FD migration */
#pragma GCC diagnostic pop

esp_err_t board_init_can(uint32_t bitrate_bps)
{
    ESP_LOGI(TAG, "Initializing CAN/TWAI: TX=GPIO%d RX=GPIO%d %lu bps (TJA1051T U14)",
             BOARD_CAN_TX_GPIO, BOARD_CAN_RX_GPIO, bitrate_bps);

    twai_timing_config_t timing;
    switch (bitrate_bps) {
    case 1000000: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_1MBITS();   break;
    case  500000: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_500KBITS(); break;
    case  250000: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_250KBITS(); break;
    case  125000: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_125KBITS(); break;
    case  100000: timing = (twai_timing_config_t)TWAI_TIMING_CONFIG_100KBITS(); break;
    default:
        ESP_LOGE(TAG, "Unsupported CAN bit rate: %lu bps (use 125000/250000/500000/1000000)",
                 bitrate_bps);
        return ESP_ERR_INVALID_ARG;
    }

    twai_general_config_t g_cfg = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)BOARD_CAN_TX_GPIO,
        (gpio_num_t)BOARD_CAN_RX_GPIO,
        TWAI_MODE_NORMAL
    );
    twai_filter_config_t f_cfg = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    ESP_RETURN_ON_ERROR(twai_driver_install(&g_cfg, &timing, &f_cfg),
                        TAG, "TWAI driver install failed");
    esp_err_t ret = twai_start();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TWAI start failed (%s)", esp_err_to_name(ret));
        esp_err_t uninstall_ret = twai_driver_uninstall();
        if (uninstall_ret != ESP_OK) {
            ESP_LOGW(TAG, "TWAI cleanup after start failure also failed (%s)",
                     esp_err_to_name(uninstall_ret));
        }
        return ret;
    }

    // NOTE: Install 120 Ohm termination resistor at bus endpoints only (H5 solder header).
    // H11 silkscreen top to bottom: L/H/GND/5V; connect CANH to H, CANL to L.
    ESP_LOGI(TAG, "CAN/TWAI ready at %lu bps", bitrate_bps);
    return ESP_OK;
}

#else // CONFIG_USE_CAN not set

esp_err_t board_init_can(uint32_t bitrate_bps)
{
    (void)bitrate_bps;
    ESP_LOGD(TAG, "CAN/TWAI skipped (CONFIG_USE_CAN not enabled)");
    return ESP_OK;
}

#endif // CONFIG_USE_CAN
