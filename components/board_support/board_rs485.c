#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "sdkconfig.h"

static const char *TAG = "board_rs485";

#if CONFIG_USE_RS485

#include "driver/uart.h"   /* provided by esp_driver_uart in ESP-IDF 6.x */

// UART_NUM_1 is used for RS485; UART_NUM_0 is reserved for debug console (GPIO37/38).
#define BOARD_RS485_UART_PORT   UART_NUM_1
#define BOARD_RS485_RX_BUF     256

esp_err_t board_init_rs485(uint32_t baudrate_bps)
{
    // Legacy WaveShare board only. No USB connector uses GPIO26/GPIO27 there
    // (see board_pins.h), so this UART has no USB conflict.
    // Verify DE/RE behavior against the exact populated transceiver variant
    // (THVD1406DR vs MAX13487EESA+) before relying on direction control.
    ESP_LOGI(TAG, "Initializing RS485: TX=GPIO%d RX=GPIO%d %lu bps (U11, H9 header)",
             BOARD_RS485_TX_GPIO, BOARD_RS485_RX_GPIO, baudrate_bps);

    uart_config_t uart_cfg = {
        .baud_rate  = (int)baudrate_bps,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(uart_param_config(BOARD_RS485_UART_PORT, &uart_cfg),
                        TAG, "UART param config failed");
    ESP_RETURN_ON_ERROR(uart_set_pin(BOARD_RS485_UART_PORT,
                                     BOARD_RS485_TX_GPIO, BOARD_RS485_RX_GPIO,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        TAG, "UART set_pin failed");
    // Driver must be installed before uart_set_mode (mode requires driver context)
    ESP_RETURN_ON_ERROR(uart_driver_install(BOARD_RS485_UART_PORT, BOARD_RS485_RX_BUF,
                                            0, 0, NULL, 0),
                        TAG, "UART driver install failed");
    // RS485 half-duplex mode; direction controlled by transceiver hardware
    // (THVD1406DR/MAX13487EESA+ handles DE/RE automatically on most variants)
    ESP_RETURN_ON_ERROR(uart_set_mode(BOARD_RS485_UART_PORT, UART_MODE_RS485_HALF_DUPLEX),
                        TAG, "UART RS485 mode failed");

    // NOTE: Install 120 Ohm termination via H6 solder header only at bus endpoints.
    // H9 silkscreen top to bottom: B/A/GND/5V; connect RS485 A to A pin, B to B pin.
    ESP_LOGI(TAG, "RS485 ready at %lu bps (UART%d, GPIO%d/GPIO%d)",
             baudrate_bps, BOARD_RS485_UART_PORT, BOARD_RS485_TX_GPIO, BOARD_RS485_RX_GPIO);
    return ESP_OK;
}

#else // CONFIG_USE_RS485 not set

esp_err_t board_init_rs485(uint32_t baudrate_bps)
{
    (void)baudrate_bps;
    ESP_LOGD(TAG, "RS485 skipped (CONFIG_USE_RS485 not enabled)");
    return ESP_OK;
}

#endif // CONFIG_USE_RS485
