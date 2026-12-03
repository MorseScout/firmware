#include "board_rtc.h"
#include "board_ds3231.h"
#include "esp_attr.h"
#include "esp_log.h"
#include <sys/time.h>
#include <time.h>

static const char *TAG="elecrow_rtc";
#define MIN_VALID_EPOCH ((time_t)1704067200)
#define RTC_VALID_MAGIC UINT32_C(0x4D545243)
static RTC_NOINIT_ATTR uint32_t s_rtc_valid_magic;

static void sync_external(void)
{
    if(!board_ds3231_present())return;
    time_t now=time(NULL); struct tm utc;
    if(gmtime_r(&now,&utc)==NULL)return;
    esp_err_t ret=board_ds3231_write_utc(&utc);
    if(ret!=ESP_OK)ESP_LOGW(TAG,"DS3231 write-back failed (%s)",esp_err_to_name(ret));
}
void board_rtc_init(void)
{
    esp_err_t ret=board_ds3231_init();
    if(ret==ESP_OK){struct tm utc; ret=board_ds3231_read_utc(&utc);
        if(ret==ESP_OK){time_t restored=mktime(&utc); if(restored>=MIN_VALID_EPOCH){
            struct timeval tv={.tv_sec=restored}; if(settimeofday(&tv,NULL)==0){
                s_rtc_valid_magic=RTC_VALID_MAGIC; ESP_LOGI(TAG,"Restored DS3231 UTC"); return;}}}
        ESP_LOGW(TAG,"DS3231 time invalid (%s)",esp_err_to_name(ret));
    } else ESP_LOGW(TAG,"DS3231 unavailable (%s); using ESP RTC",esp_err_to_name(ret));
    time_t now=time(NULL);
    if(now>=MIN_VALID_EPOCH&&s_rtc_valid_magic==RTC_VALID_MAGIC){sync_external();return;}
    s_rtc_valid_magic=0; ESP_LOGI(TAG,"No trusted RTC time; waiting for manual/SNTP sync");
}
bool board_rtc_time_is_valid(void)
{ return s_rtc_valid_magic==RTC_VALID_MAGIC&&time(NULL)>=MIN_VALID_EPOCH; }
void board_rtc_mark_time_valid(void)
{ if(time(NULL)>=MIN_VALID_EPOCH){s_rtc_valid_magic=RTC_VALID_MAGIC;sync_external();} }
bool board_rtc_external_present(void) { return board_ds3231_present(); }
esp_err_t board_rtc_get_temperature(float *temperature_c)
{ return board_ds3231_get_temperature(temperature_c); }
esp_err_t board_rtc_get_local_time(uint8_t *hour,uint8_t *minute)
{
    if(!hour||!minute)return ESP_ERR_INVALID_ARG;
    time_t now=time(NULL);struct tm local;
    if(localtime_r(&now,&local)==NULL)return ESP_FAIL;
    *hour=(uint8_t)local.tm_hour;*minute=(uint8_t)local.tm_min;return ESP_OK;
}
esp_err_t board_rtc_set_local_time(uint8_t hour,uint8_t minute)
{
    if(hour>23U||minute>59U)return ESP_ERR_INVALID_ARG;
    time_t now=time(NULL);struct tm local;
    if(localtime_r(&now,&local)==NULL)return ESP_FAIL;
    local.tm_hour=hour;local.tm_min=minute;local.tm_sec=0;local.tm_isdst=-1;
    time_t updated=mktime(&local);if(updated==(time_t)-1)return ESP_FAIL;
    struct timeval tv={.tv_sec=updated};if(settimeofday(&tv,NULL)!=0)return ESP_FAIL;
    board_rtc_mark_time_valid();return ESP_OK;
}
