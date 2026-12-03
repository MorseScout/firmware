#include "board_support.h"
#include "esp_check.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "elecrow_bat";
enum { STC8_ADDRESS=0x2F, STC8_CLOCK_HZ=400000, STC8_PAYLOAD_SIZE=11,
       STC8_TIMEOUT_MS=1000, STC8_MAX_BATTERY_MV=6000 };
static i2c_master_dev_handle_t s_stc8;

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static esp_err_t read_payload(uint8_t payload[STC8_PAYLOAD_SIZE])
{
    ESP_RETURN_ON_FALSE(s_stc8, ESP_ERR_INVALID_STATE, TAG, "STC8 not initialized");
    for (uint8_t reg = 0; reg < STC8_PAYLOAD_SIZE; ++reg) {
        ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(
            s_stc8, &reg, 1, &payload[reg], 1, STC8_TIMEOUT_MS),
            TAG, "STC8 register %u read", (unsigned)reg);
    }
    return ESP_OK;
}

esp_err_t board_init_battery_adc(void)
{
    if (s_stc8) return ESP_OK;
    ESP_RETURN_ON_ERROR(board_i2c_add_device(STC8_ADDRESS, STC8_CLOCK_HZ, &s_stc8),
                        TAG, "STC8 registration");
    ESP_LOGI(TAG, "STC8 battery telemetry registered at 0x%02X", STC8_ADDRESS);
    return ESP_OK;
}

esp_err_t board_battery_read_mv(uint32_t *out_millivolts)
{
    ESP_RETURN_ON_FALSE(out_millivolts, ESP_ERR_INVALID_ARG, TAG, "null voltage output");
    uint8_t payload[STC8_PAYLOAD_SIZE];
    ESP_RETURN_ON_ERROR(read_payload(payload), TAG, "STC8 payload");
    uint32_t mv = read_le32(&payload[4]);
    ESP_RETURN_ON_FALSE(mv <= STC8_MAX_BATTERY_MV, ESP_ERR_INVALID_RESPONSE,
                        TAG, "invalid STC8 voltage: %lu", (unsigned long)mv);
    *out_millivolts = mv;
    return ESP_OK;
}

esp_err_t board_battery_get_state(board_battery_state_t *out_state)
{
    return board_battery_get_state_with_threshold(out_state,
                                                   CONFIG_BATTERY_LOW_THRESHOLD_MV);
}

esp_err_t board_battery_get_state_with_threshold(board_battery_state_t *out_state,
                                                  uint32_t low_threshold_mv)
{
    ESP_RETURN_ON_FALSE(out_state, ESP_ERR_INVALID_ARG, TAG, "null state output");
    uint8_t payload[STC8_PAYLOAD_SIZE];
    ESP_RETURN_ON_ERROR(read_payload(payload), TAG, "STC8 payload");
    uint32_t mv = read_le32(&payload[4]);
    uint8_t percent = payload[8], state = payload[9];
    ESP_RETURN_ON_FALSE(mv <= STC8_MAX_BATTERY_MV && percent <= 100U &&
                        state <= BOARD_BATTERY_CHARGE_ERROR,
                        ESP_ERR_INVALID_RESPONSE, TAG,
                        "invalid STC8 payload: mv=%lu pct=%u state=%u",
                        (unsigned long)mv, percent, state);
    *out_state = (board_battery_state_t){
        .voltage_mv=mv, .estimated_percent=percent,
        .low_battery=mv > 0U && mv <= low_threshold_mv,
        .charger_status_known=true,
        .charge_state=(board_battery_charge_state_t)state,
    };
    return ESP_OK;
}
