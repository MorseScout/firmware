#include "board_ds3231.h"
#include "board_support.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include <string.h>
static const char *TAG = "ds3231";
#define ADDRESS 0x68U
#define TIMEOUT_MS 100U
#define REG_TIME 0x00U
#define REG_STATUS 0x0FU
#define REG_TEMP 0x11U
#define STATUS_OSF 0x80U
static i2c_master_dev_handle_t s_dev;
static uint8_t from_bcd(uint8_t v) { return (uint8_t)((v >> 4) * 10U + (v & 15U)); }
static uint8_t to_bcd(uint8_t v) { return (uint8_t)((v / 10U) << 4 | (v % 10U)); }
static esp_err_t read_regs(uint8_t reg, void *data, size_t len)
{
    if (!s_dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, len, TIMEOUT_MS);
}
static esp_err_t write_regs(uint8_t reg, const uint8_t *data, size_t len)
{
    if (!s_dev) return ESP_ERR_INVALID_STATE;
    if (!data || len > 7U) return ESP_ERR_INVALID_ARG;
    uint8_t buf[8] = {reg}; memcpy(buf + 1, data, len);
    return i2c_master_transmit(s_dev, buf, len + 1U, TIMEOUT_MS);
}
esp_err_t board_ds3231_init(void)
{
    if (s_dev) return ESP_OK;
    esp_err_t ret = board_i2c_add_device(ADDRESS, 100000U, &s_dev);
    if (ret != ESP_OK) return ret;
    uint8_t status; ret = read_regs(REG_STATUS, &status, 1);
    if (ret != ESP_OK) { s_dev = NULL; return ret; }
    ESP_LOGI(TAG, "Detected at 0x%02X (OSF=%u)", ADDRESS, (status & STATUS_OSF) != 0U);
    return ESP_OK;
}
bool board_ds3231_present(void) { return s_dev != NULL; }
static bool valid_date(int y, int m, int d)
{
    static const uint8_t md[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12 || d < 1) return false;
    int max = md[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) max = 29;
    return d <= max;
}
esp_err_t board_ds3231_read_utc(struct tm *utc)
{
    if (!utc) return ESP_ERR_INVALID_ARG;
    uint8_t status, r[7];
    ESP_RETURN_ON_ERROR(read_regs(REG_STATUS, &status, 1), TAG, "read status");
    if (status & STATUS_OSF) return ESP_ERR_INVALID_STATE;
    ESP_RETURN_ON_ERROR(read_regs(REG_TIME, r, sizeof(r)), TAG, "read time");
    int sec=from_bcd(r[0]&0x7f), min=from_bcd(r[1]&0x7f);
    int hour=from_bcd(r[2]&((r[2]&0x40)?0x1f:0x3f));
    if (r[2]&0x40) { hour%=12; if (r[2]&0x20) hour+=12; }
    int day=from_bcd(r[4]&0x3f), month=from_bcd(r[5]&0x1f);
    int year=2000+from_bcd(r[6])+((r[5]&0x80)?100:0);
    if (sec>59||min>59||hour>23||!valid_date(year,month,day)) return ESP_ERR_INVALID_RESPONSE;
    *utc=(struct tm){.tm_year=year-1900,.tm_mon=month-1,.tm_mday=day,
        .tm_hour=hour,.tm_min=min,.tm_sec=sec,.tm_isdst=0};
    return ESP_OK;
}
esp_err_t board_ds3231_write_utc(const struct tm *utc)
{
    if (!utc) return ESP_ERR_INVALID_ARG;
    int year=utc->tm_year+1900; if (year<2000||year>2199) return ESP_ERR_INVALID_ARG;
    uint8_t r[7]={to_bcd(utc->tm_sec),to_bcd(utc->tm_min),to_bcd(utc->tm_hour),
        to_bcd(utc->tm_wday+1),to_bcd(utc->tm_mday),
        (uint8_t)(to_bcd(utc->tm_mon+1)|(year>=2100?0x80:0)),to_bcd(year%100)};
    ESP_RETURN_ON_ERROR(write_regs(REG_TIME,r,sizeof(r)),TAG,"write time");
    uint8_t status; ESP_RETURN_ON_ERROR(read_regs(REG_STATUS,&status,1),TAG,"read status");
    status&=(uint8_t)~STATUS_OSF; return write_regs(REG_STATUS,&status,1);
}
esp_err_t board_ds3231_get_temperature(float *temperature_c)
{
    if (!temperature_c) return ESP_ERR_INVALID_ARG;
    uint8_t r[2]; ESP_RETURN_ON_ERROR(read_regs(REG_TEMP,r,sizeof(r)),TAG,"read temperature");
    int16_t q=(int16_t)((int16_t)(int8_t)r[0]*4+((r[1]>>6)&3U));
    *temperature_c=(float)q*0.25f; return ESP_OK;
}
