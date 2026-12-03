#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *profile;
    bool flash_encryption_required;
    bool nvs_encryption_required;
    bool battery_charge_status;
    bool external_rtc;
    bool audio_capture;
    bool can_bus;
    bool rs485;
    uint8_t sdmmc_bus_width;
    uint32_t audio_sample_rates_hz[2];
} board_capabilities_t;

const board_capabilities_t *board_get_capabilities(void);

#ifdef __cplusplus
}
#endif
