#include "battery_diagnostic.h"

#if MORSESCOUT_BATTERY_DIAGNOSTIC

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "wifi_manager.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *TAG = "battery_diag";
static const char *DIAGNOSTIC_DIR = "/sdcard/test-bench";
static const char *DIAGNOSTIC_PATH = "/sdcard/test-bench/battery-diagnostic.csv";
static SemaphoreHandle_t s_lock;
static FILE *s_file;

static void sanitize_detail(char *out, size_t out_size, const char *detail)
{
    if (out_size == 0) return;
    size_t used = 0;
    for (const char *p = detail != NULL ? detail : "";
         *p != '\0' && used + 1 < out_size; ++p) {
        char ch = *p;
        out[used++] = (ch == ',' || ch == '\r' || ch == '\n') ? ';' : ch;
    }
    out[used] = '\0';
}

static void write_row(const char *event, const board_battery_state_t *battery,
                      const battery_estimator_t *estimator, uint8_t brightness,
                      bool load_reduced, bool sleep_suppressed, const char *detail)
{
    if (s_file == NULL || s_lock == NULL ||
        xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return;
    }

    ui_wifi_conn_state_t wifi_state = UI_WIFI_CONN_IDLE;
    bool radio_enabled = false;
    bool radio_sleeping = false;
    (void)wifi_manager_get_connection(&wifi_state, NULL, &radio_enabled,
                                      &radio_sleeping);
    char safe_detail[128];
    sanitize_detail(safe_detail, sizeof(safe_detail), detail);
    fprintf(s_file,
            "%lld,%lld,%s,%lu,%u,%u,%lld,%u,%lu,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%zu,%zu,%zu,%s\n",
            (long long)time(NULL), (long long)(esp_timer_get_time() / 1000), event,
            battery != NULL ? (unsigned long)battery->voltage_mv : 0UL,
            battery != NULL ? (unsigned)battery->estimated_percent : 0U,
            battery != NULL ? (unsigned)battery->charge_state : 0U,
            estimator != NULL ? (long long)estimator->estimate_ppb : 0LL,
            estimator != NULL ? (unsigned)estimator->displayed : 255U,
            estimator != NULL ? (unsigned long)estimator->median_mv : 0UL,
            estimator != NULL ? (unsigned)estimator->bound_percent : 255U,
            estimator != NULL ? (unsigned)estimator->low : 0U,
            estimator != NULL ? (unsigned)estimator->safety_state : 0U,
            estimator != NULL ? (unsigned)estimator->sleep_reason : 0U,
            (unsigned)brightness, radio_enabled ? 1U : 0U,
            (unsigned)wifi_state, radio_sleeping ? 1U : 0U,
            load_reduced ? 1U : 0U, sleep_suppressed ? 1U : 0U,
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
            heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
            heap_caps_get_free_size(MALLOC_CAP_SPIRAM), safe_detail);
    if (fflush(s_file) != 0 || fsync(fileno(s_file)) != 0) {
        ESP_LOGE(TAG, "Failed to synchronize %s (errno=%d)", DIAGNOSTIC_PATH, errno);
    }
    xSemaphoreGive(s_lock);
}

esp_err_t battery_diagnostic_start(void)
{
    if (s_file != NULL) return ESP_OK;
    if (mkdir(DIAGNOSTIC_DIR, 0775) != 0 && errno != EEXIST) {
        ESP_LOGE(TAG, "Cannot create %s (errno=%d)", DIAGNOSTIC_DIR, errno);
        return ESP_FAIL;
    }
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "journal mutex");
    s_file = fopen(DIAGNOSTIC_PATH, "a+");
    ESP_RETURN_ON_FALSE(s_file != NULL, ESP_FAIL, TAG, "open %s", DIAGNOSTIC_PATH);
    if (fseek(s_file, 0, SEEK_END) == 0 && ftell(s_file) == 0) {
        fputs("unix_s,uptime_ms,event,stc8_mv,stc8_percent,charge_state,estimate_ppb,displayed,median_mv,bound_percent,low,safety_state,sleep_reason,brightness,wifi_enabled,wifi_state,radio_sleeping,load_reduced,sleep_suppressed,internal_free,internal_min,spiram_free,detail\n",
              s_file);
    }
    char detail[96];
    snprintf(detail, sizeof(detail), "reset_reason=%d wake_causes=0x%llx",
             (int)esp_reset_reason(),
             (unsigned long long)esp_sleep_get_wakeup_causes());
    write_row("boot", NULL, NULL, 0, false, false, detail);
    ESP_LOGW(TAG, "Battery diagnostic active; automatic battery sleep is suppressed; journal=%s",
             DIAGNOSTIC_PATH);
    return ESP_OK;
}

void battery_diagnostic_record_battery(const board_battery_state_t *battery,
                                       const battery_estimator_t *estimator,
                                       uint8_t brightness, bool load_reduced,
                                       bool sleep_suppressed)
{
    write_row("battery", battery, estimator, brightness, load_reduced,
              sleep_suppressed, "");
}

void battery_diagnostic_record_event(const char *event, const char *detail)
{
    write_row(event, NULL, NULL, 0, false, false, detail);
}

#endif
