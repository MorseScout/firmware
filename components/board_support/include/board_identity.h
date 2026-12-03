#pragma once

#include "sdkconfig.h"

#if CONFIG_APP_BOARD_WAVESHARE
#define BOARD_PROFILE_ID "waveshare"
#define BOARD_DISPLAY_NAME "WaveShare ESP32-P4-WIFI6-Touch-LCD-7B"
#elif CONFIG_APP_BOARD_ELECROW
#define BOARD_PROFILE_ID "elecrow"
#define BOARD_DISPLAY_NAME "Elecrow CrowPanel Advanced 7-inch"
#else
#error "Exactly one supported board profile must be selected"
#endif
