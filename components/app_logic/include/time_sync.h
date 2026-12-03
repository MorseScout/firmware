#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Index of PST/PDT in the timezone table (the factory default).
#define APP_SETTINGS_TIME_ZONE_DEFAULT 4

// NTP time synchronization (AL-FR-151). In Automatic mode SNTP runs while
// Wi-Fi is connected (pool.ntp.org, esp_netif_sntp); a successful sync
// calls board_rtc_mark_time_valid() so the title-bar clock appears.
// Timezone is applied process-wide via setenv("TZ")/tzset().

// Apply the persisted timezone and register Wi-Fi event handlers; starts
// SNTP if mode is Automatic and the network is already up. Call once from
// app_tasks_start() after app_settings_init().
esp_err_t time_sync_init(void);

// Settings-save hooks. set_timezone applies immediately (display shifts
// without reboot); set_mode starts/stops SNTP as needed.
void time_sync_set_timezone(uint8_t tz_index);
void time_sync_set_mode(bool automatic);

// Wi-Fi manager lifecycle notifications. The direct connected notification
// complements the ESP event handler because hosted Wi-Fi can complete its
// worker connection bookkeeping after the GOT_IP event has already run.
void time_sync_notify_network_up(void);
void time_sync_notify_network_down(void);

// Timezone table accessors for the settings dropdown.
size_t time_sync_tz_count(void);
// Newline-separated labels, e.g. "UTC\nEST/EDT\n..." (static storage).
const char *time_sync_tz_options(void);

#ifdef __cplusplus
}
#endif
