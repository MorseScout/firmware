#include "time_sync.h"
#include "app_settings.h"
#include "board_rtc.h"
#include "system_config.h"
#include "ui_events.h"
#include "wifi_manager.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *TAG = "time_sync";

typedef struct {
    const char *label;  // shown in the settings dropdown
    const char *posix;  // POSIX TZ string (with DST rules where applicable)
} tz_entry_t;

/* The persisted timezone is an array index. Keep this order aligned with
 * time_sync_tz_options() and migrate saved settings if existing entries move.
 * POSIX strings belong to libc's TZ parser; labels are presentation only. */
static const tz_entry_t k_timezones[] = {
    { "UTC",       "UTC0" },
    { "EST/EDT",   "EST5EDT,M3.2.0,M11.1.0" },
    { "CST/CDT",   "CST6CDT,M3.2.0,M11.1.0" },
    { "MST/MDT",   "MST7MDT,M3.2.0,M11.1.0" },
    { "PST/PDT",   "PST8PDT,M3.2.0,M11.1.0" }, // APP_SETTINGS_TIME_ZONE_DEFAULT
    { "AKST/AKDT", "AKST9AKDT,M3.2.0,M11.1.0" },
    { "HST",       "HST10" },
};

static bool s_initialized;
static StaticSemaphore_t s_state_lock_storage;
static SemaphoreHandle_t s_state_lock;
static bool s_automatic;
static bool s_sntp_running;
static bool s_network_up;
static const char *s_ntp_server = SYSTEM_CONFIG_DEFAULT_TIME_SERVER;

size_t time_sync_tz_count(void)
{
    return sizeof(k_timezones) / sizeof(k_timezones[0]);
}

const char *time_sync_tz_options(void)
{
    return "UTC\nEST/EDT\nCST/CDT\nMST/MDT\nPST/PDT\nAKST/AKDT\nHST";
}

static void apply_timezone(uint8_t tz_index)
{
    if (tz_index >= time_sync_tz_count()) {
        tz_index = APP_SETTINGS_TIME_ZONE_DEFAULT;
    }
    setenv("TZ", k_timezones[tz_index].posix, 1);
    tzset();
    ESP_LOGI(TAG, "Timezone set to %s (%s)", k_timezones[tz_index].label,
             k_timezones[tz_index].posix);
}

// Runs in the SNTP task after settimeofday() has been applied.
static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    board_rtc_mark_time_valid();

    time_t now = time(NULL);
    struct tm t;
    char text[32] = "?";
    if (localtime_r(&now, &t) != NULL) {
        strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &t);
    }
    ESP_LOGI(TAG, "NTP sync complete: %s local", text);
    wifi_manager_set_time_sync_pending(false);

    // Wi-Fi is needed only for time synchronization in the normal product
    // flow. Queue the shutdown so the Wi-Fi worker, not the SNTP task, owns
    // radio teardown. The persisted Wi-Fi preference remains enabled for the
    // next boot or an explicit future network operation.
    esp_err_t wifi_ret = wifi_manager_stop_after_time_sync();
    if (wifi_ret != ESP_OK) {
        ESP_LOGW(TAG, "Post-NTP Wi-Fi shutdown not queued (%s)",
                 esp_err_to_name(wifi_ret));
    }

    app_settings_t settings;
    app_settings_get(&settings);
    ui_event_t event = {
        .type = UI_EVENT_CLOCK_UPDATE,
        .data = {
            .time_display = settings.device.time_display,
        },
    };
    (void)ui_event_post(&event);
}

static void sntp_start(void)
{
    wifi_manager_set_time_sync_pending(true);
    if (s_sntp_running) {
        // A new IP acquisition is a new synchronization opportunity. Do not
        // confuse an initialized SNTP service with a completed request: the
        // previous disconnect/stop notification can race hosted Wi-Fi radio
        // teardown. Restarting forces lwIP to issue a fresh request now.
        esp_err_t ret = esp_netif_sntp_start();
        if (ret != ESP_OK) {
            wifi_manager_set_time_sync_pending(false);
            ESP_LOGW(TAG, "SNTP restart failed (%s)", esp_err_to_name(ret));
        } else {
            ESP_LOGI(TAG, "SNTP restarted (%s)", s_ntp_server);
        }
        return;
    }

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(s_ntp_server);
    config.start = true;
    config.sync_cb = sntp_sync_cb;
    esp_err_t ret = esp_netif_sntp_init(&config);
    if (ret != ESP_OK) {
        wifi_manager_set_time_sync_pending(false);
        ESP_LOGW(TAG, "SNTP init failed (%s)", esp_err_to_name(ret));
        return;
    }
    s_sntp_running = true;
    ESP_LOGI(TAG, "SNTP started (%s)", s_ntp_server);
}

static void sntp_stop(void)
{
    wifi_manager_set_time_sync_pending(false);
    if (!s_sntp_running) {
        return;
    }
    esp_netif_sntp_deinit();
    s_sntp_running = false;
    ESP_LOGI(TAG, "SNTP stopped");
}

// Additive esp_event handlers (wifi_manager keeps its own; both coexist).
static void net_event_handler(void *arg, esp_event_base_t base,
                              int32_t event_id, void *data)
{
    (void)arg;
    (void)data;
    if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        time_sync_notify_network_up();
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        time_sync_notify_network_down();
    }
}

void time_sync_notify_network_up(void)
{
    if (s_state_lock == NULL) return;
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    bool was_up = s_network_up;
    s_network_up = true;
    if (s_automatic && !was_up) {
        sntp_start();
    }
    xSemaphoreGive(s_state_lock);
}

void time_sync_notify_network_down(void)
{
    if (s_state_lock == NULL) return;
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_network_up = false;
    sntp_stop();
    xSemaphoreGive(s_state_lock);
}

esp_err_t time_sync_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    if (s_state_lock == NULL) {
        s_state_lock = xSemaphoreCreateMutexStatic(&s_state_lock_storage);
    }

    app_settings_t settings;
    app_settings_get(&settings);
    const system_config_t *config = system_config_get();
    if (config != NULL) {
        s_ntp_server = config->operational.time_sync.server;
    }
    ESP_LOGI(TAG, "fmt=1 event=config_apply_time_sync source=%s server=%s",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_TIME_SYNC) ?
                 "spiflash" : "compiled",
             s_ntp_server);
    apply_timezone(settings.device.time_zone);
    s_automatic =
        settings.device.time_sync_mode == APP_SETTINGS_TIME_SYNC_AUTOMATIC;

    // time_sync_init runs before wifi_manager_init, which normally creates
    // the default event loop — create it here if it doesn't exist yet, or
    // handler registration fails and SNTP never arms.
    esp_err_t ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "default event loop unavailable (%s)",
                 esp_err_to_name(ret));
        return ret;
    }

    ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     net_event_handler, NULL);
    if (ret == ESP_OK) {
        ret = esp_event_handler_register(WIFI_EVENT,
                                         WIFI_EVENT_STA_DISCONNECTED,
                                         net_event_handler, NULL);
    }
    if (ret != ESP_OK) {
        esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                      net_event_handler);
        ESP_LOGW(TAG, "event handler registration failed (%s)",
                 esp_err_to_name(ret));
        return ret;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "Time sync mode: %s",
             s_automatic ? "Automatic (NTP)" : "Manual");
    return ESP_OK;
}

void time_sync_set_timezone(uint8_t tz_index)
{
    apply_timezone(tz_index);
}

void time_sync_set_mode(bool automatic)
{
    if (s_state_lock == NULL) return;
    bool bring_up_wifi;
    // The event task and settings worker must serialize the complete SNTP
    // lifecycle, not just the flags around its blocking init/deinit calls.
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    bring_up_wifi = automatic && !s_automatic && !s_network_up;
    s_automatic = automatic;
    if (!automatic) {
        sntp_stop();
    } else if (s_network_up) {
        sntp_start();
    }
    xSemaphoreGive(s_state_lock);

    // Automatic mode is an active request to synchronize, not merely a flag
    // for a future connection. Re-enable the Wi-Fi worker after releasing the
    // time-sync lock; GOT_IP will start SNTP through net_event_handler().
    if (bring_up_wifi) {
        esp_err_t wifi_ret = wifi_manager_set_enabled(true);
        if (wifi_ret != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi bring-up for NTP failed (%s)",
                     esp_err_to_name(wifi_ret));
        }
    }
    ESP_LOGI(TAG, "Time sync mode: %s",
             automatic ? "Automatic (NTP)" : "Manual");
}
