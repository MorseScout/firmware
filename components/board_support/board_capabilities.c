#include "board_capabilities.h"
#include "sdkconfig.h"

const board_capabilities_t *board_get_capabilities(void)
{
#if CONFIG_APP_BOARD_WAVESHARE
    static const board_capabilities_t capabilities = {
        .profile = "waveshare",
        .flash_encryption_required = true,
        .nvs_encryption_required = true,
        .battery_charge_status = false,
        .external_rtc = false,
        .audio_capture = true,
        /* CAN and RS485 hardware exists on this legacy board but is not used. */
        .can_bus = false,
        .rs485 = false,
        .sdmmc_bus_width = 4,
        .audio_sample_rates_hz = {24000U, 48000U},
    };
#elif CONFIG_APP_BOARD_ELECROW
    static const board_capabilities_t capabilities = {
        .profile = "elecrow",
        .flash_encryption_required = false,
        .nvs_encryption_required = false,
        .battery_charge_status = true,
        .external_rtc = true,
        .audio_capture = false,
        .can_bus = false,
        .rs485 = false,
        .sdmmc_bus_width = 1,
        .audio_sample_rates_hz = {24000U, 48000U},
    };
#else
#error "Exactly one board profile must be selected"
#endif
    return &capabilities;
}
