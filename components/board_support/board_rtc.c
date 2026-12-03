#include "board_rtc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char *TAG = "board_rtc";

// Minimum timestamp considered valid: 2024-01-01 00:00:00 UTC.
#define MIN_VALID_EPOCH ((time_t)1704067200)
#define RTC_VALID_MAGIC UINT32_C(0x4D545243)

// Kept in the RTC no-init region so deep sleep and the VBAT-backed RTC domain
// preserve whether the wall clock came from a trusted source.
static RTC_NOINIT_ATTR uint32_t s_rtc_valid_magic;

static time_t build_timestamp(void)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    int day = 1, year = 2024, h = 0, m = 0, s = 0;

    sscanf(__DATE__, "%3s %d %d", mon, &day, &year);
    sscanf(__TIME__, "%d:%d:%d", &h, &m, &s);

    const char *p = strstr(months, mon);
    struct tm t = {
        .tm_year = year - 1900,
        .tm_mon = p ? (int)(p - months) / 3 : 0,
        .tm_mday = day,
        .tm_hour = h,
        .tm_min = m,
        .tm_sec = s,
        .tm_isdst = -1,
    };
    return mktime(&t);
}

void board_rtc_init(void)
{
    // With ESP-IDF RTC+HRT timekeeping, settimeofday() stores the wall-clock
    // offset in retained RTC registers. time() already includes elapsed RTC
    // time after reset when the LP/VBAT domain remained powered.
    time_t now = time(NULL);
    time_t build = build_timestamp();

    if (now >= MIN_VALID_EPOCH && now >= build &&
        s_rtc_valid_magic == RTC_VALID_MAGIC) {
        ESP_LOGI(TAG, "RTC retained across reboot: %lld", (long long)now);
        return;
    }

    // First boot, lost backup power, or a newer firmware image was flashed.
    s_rtc_valid_magic = 0;
    struct timeval tv = {.tv_sec = build, .tv_usec = 0};
    settimeofday(&tv, NULL);
    ESP_LOGI(TAG, "RTC seeded from build timestamp: %s %s", __DATE__, __TIME__);
}

bool board_rtc_time_is_valid(void)
{
    return s_rtc_valid_magic == RTC_VALID_MAGIC &&
           time(NULL) >= MIN_VALID_EPOCH;
}

void board_rtc_mark_time_valid(void)
{
    if (time(NULL) >= MIN_VALID_EPOCH) {
        s_rtc_valid_magic = RTC_VALID_MAGIC;
    }
}

bool board_rtc_external_present(void)
{
    return false;
}

esp_err_t board_rtc_get_temperature(float *temperature_c)
{
    if (temperature_c == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_rtc_get_local_time(uint8_t *hour, uint8_t *minute)
{
    if (hour == NULL || minute == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local) == NULL) {
        return ESP_FAIL;
    }

    *hour = (uint8_t)local.tm_hour;
    *minute = (uint8_t)local.tm_min;
    return ESP_OK;
}

esp_err_t board_rtc_set_local_time(uint8_t hour, uint8_t minute)
{
    if (hour > 23U || minute > 59U) {
        return ESP_ERR_INVALID_ARG;
    }

    time_t now = time(NULL);
    struct tm local;
    if (localtime_r(&now, &local) == NULL) {
        return ESP_FAIL;
    }

    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_isdst = -1;

    time_t updated = mktime(&local);
    if (updated == (time_t)-1) {
        return ESP_FAIL;
    }

    struct timeval tv = {
        .tv_sec = updated,
        .tv_usec = 0,
    };
    if (settimeofday(&tv, NULL) != 0) {
        return ESP_FAIL;
    }

    board_rtc_mark_time_valid();
    ESP_LOGI(TAG, "RTC time set to %02u:%02u", hour, minute);
    return ESP_OK;
}
