// External INA219 current sensors for the power test harness (Elecrow power
// test builds only): the battery module at 0x40 and the USB input module at
// 0x41. Both are calibration instrumentation on the shared I2C bus through
// J13; see work/ideas/elecrow-battery-soc-estimator/spec.md, TF-FR-017A and
// TF-FR-017B.

#include "board_support.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "ina219";

enum { REG_CONFIG = 0x00, REG_SHUNT = 0x01, REG_BUS = 0x02,
       CLOCK_HZ = 400000, TIMEOUT_MS = 100, MAX_DEVICES = 2 };

typedef struct {
    uint16_t address;
    i2c_master_dev_handle_t dev;
} ina219_slot_t;

// Registered devices; a slot is filled once and never released.
static ina219_slot_t s_slots[MAX_DEVICES];

static i2c_master_dev_handle_t find_device(uint16_t address)
{
    for (size_t i = 0; i < MAX_DEVICES; ++i) {
        if (s_slots[i].dev != NULL && s_slots[i].address == address) return s_slots[i].dev;
    }
    return NULL;
}

static esp_err_t read_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(dev, &reg, 1, data, sizeof(data),
                                                    TIMEOUT_MS),
                        TAG, "register 0x%02X read", (unsigned)reg);
    *value = (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
    return ESP_OK;
}

esp_err_t board_ina219_init(uint16_t address, uint16_t config)
{
    i2c_master_dev_handle_t dev = find_device(address);
    if (dev == NULL) {
        size_t free_slot = MAX_DEVICES;
        for (size_t i = 0; i < MAX_DEVICES && free_slot == MAX_DEVICES; ++i) {
            if (s_slots[i].dev == NULL) free_slot = i;
        }
        ESP_RETURN_ON_FALSE(free_slot < MAX_DEVICES, ESP_ERR_NO_MEM, TAG,
                            "no slot for 0x%02X", (unsigned)address);
        ESP_RETURN_ON_ERROR(board_i2c_add_device(address, CLOCK_HZ, &dev),
                            TAG, "registration at 0x%02X", (unsigned)address);
        s_slots[free_slot].address = address;
        s_slots[free_slot].dev = dev;
    }
    const uint8_t write[3] = { REG_CONFIG, (uint8_t)(config >> 8), (uint8_t)config };
    if (i2c_master_transmit(dev, write, sizeof(write), TIMEOUT_MS) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    uint16_t readback = 0;
    if (read_reg(dev, REG_CONFIG, &readback) != ESP_OK) return ESP_ERR_NOT_FOUND;
    if (readback != config) {
        ESP_LOGW(TAG, "0x%02X: configuration read back 0x%04X, expected 0x%04X",
                 (unsigned)address, (unsigned)readback, (unsigned)config);
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

esp_err_t board_ina219_read(uint16_t address, uint16_t *shunt_reg, uint16_t *bus_reg)
{
    i2c_master_dev_handle_t dev = find_device(address);
    ESP_RETURN_ON_FALSE(dev != NULL, ESP_ERR_INVALID_STATE, TAG, "0x%02X not initialized",
                        (unsigned)address);
    ESP_RETURN_ON_FALSE(shunt_reg != NULL && bus_reg != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "null output");
    ESP_RETURN_ON_ERROR(read_reg(dev, REG_SHUNT, shunt_reg), TAG, "shunt voltage");
    return read_reg(dev, REG_BUS, bus_reg);
}
