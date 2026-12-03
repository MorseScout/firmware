set(SRCS
    "board_capabilities.c"
    "board_flashfs.c"
    "board_inputs.c"
    "board_volume_pot.c"
    "board_power.c"
)

if(CONFIG_APP_BOARD_WAVESHARE)
    list(APPEND SRCS
        "board_support.c"
        "board_display.c"
        "board_touch.c"
        "board_sdcard.c"
        "board_audio.c"
        "board_battery.c"
        "board_can.c"
        "board_rs485.c"
        "board_rtc.c"
    )
elseif(CONFIG_APP_BOARD_ELECROW)
    list(APPEND SRCS
        "elecrow_display.c"
        "elecrow_audio.c"
        "elecrow_battery.c"
        "elecrow_sdcard.c"
        "elecrow_ds3231.c"
        "elecrow_rtc.c"
        "elecrow_unavailable.c"
    )
    if(MORSESCOUT_POWER_TEST)
        # External INA219 battery current sensor for the power test harness
        # (work/ideas/elecrow-battery-soc-estimator, TF-FR-017A).
        list(APPEND SRCS "elecrow_ina219.c")
    endif()
else()
    # ESP-IDF evaluates component requirements once before sdkconfig symbols
    # are loaded. The configured pass below selects the real board sources.
    message(STATUS "board_support profile pending sdkconfig evaluation")
endif()

idf_component_register(
    SRCS            ${SRCS}
    INCLUDE_DIRS    "include"
    REQUIRES        driver esp_adc nvs_flash system_config
    PRIV_REQUIRES   esp_timer fatfs wear_levelling esp_psram esp_mm esp_driver_uart esp_driver_ledc esp_hal_pmu esp_driver_sdmmc sdmmc
)
