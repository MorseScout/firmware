#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Checks for a C6 co-processor firmware image (c6_hosted.bin) on the SD card
// or internal flash FS and, if found, starts a one-shot background task that
// flashes it to the ESP32-C6 over the ESP-Hosted SDIO link and restarts the
// host. Returns ESP_OK when no update file is present (nothing to do).
esp_err_t c6_ota_check_and_start(void);

// True once an update task has been started this boot. While it runs,
// nothing else may bring up the ESP-Hosted transport (esp_wifi_init and
// esp_hosted_connect_to_slave racing each other corrupts the shared SDMMC
// slot init and the host self-resets in a loop) — defer Wi-Fi bring-up.
bool c6_ota_update_started(void);

#ifdef __cplusplus
}
#endif
