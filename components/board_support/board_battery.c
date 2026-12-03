#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "sdkconfig.h"

static const char *TAG = "board_bat";

static adc_oneshot_unit_handle_t s_adc_handle  = NULL;
static adc_cali_handle_t         s_cali_handle = NULL;
static bool                      s_cali_valid  = false;

// Voltage to estimated percent table for single-cell Li-ion/LiPo under light load.
// Tune after measuring the actual battery and load profile (see hardware spec section 19.3).
// charger_status is unknown; voltage alone does not confirm charging state.
static const struct { uint32_t mv; uint8_t pct; } s_vbat_lut[] = {
    { 4150, 100 },
    { 4050,  85 },
    { 3950,  70 },
    { 3850,  55 },
    { 3750,  40 },
    { 3650,  25 },
    { 3500,  10 },
    { 3300,   3 },
    {    0,   0 },
};

// Linearly interpolates between the two LUT rows bracketing mv, instead of
// snapping to the lower row's percent. The table's ~100 mV rows previously
// each mapped to a flat step (e.g. 4050-4149 mV all read 85%, then 4150 mV
// jumped straight to 100%), so a couple mV of ADC ripple crossing a row
// boundary produced a double-digit percent jump - most visible near full
// charge, where the resting/CV-tail voltage curve is flattest and the cell
// sits on that boundary for a long time.
static uint8_t voltage_to_percent(uint32_t mv)
{
    const int lut_len = (int)(sizeof(s_vbat_lut) / sizeof(s_vbat_lut[0]));

    if (mv >= s_vbat_lut[0].mv) {
        return s_vbat_lut[0].pct;
    }
    for (int i = 0; i < lut_len - 1; i++) {
        if (mv >= s_vbat_lut[i + 1].mv) {
            uint32_t hi_mv  = s_vbat_lut[i].mv;
            uint32_t lo_mv  = s_vbat_lut[i + 1].mv;
            uint32_t hi_pct = s_vbat_lut[i].pct;
            uint32_t lo_pct = s_vbat_lut[i + 1].pct;
            uint32_t offset_mv = mv - lo_mv;
            return (uint8_t)(lo_pct + (offset_mv * (hi_pct - lo_pct)) / (hi_mv - lo_mv));
        }
    }
    return 0;
}

esp_err_t board_init_battery_adc(void)
{
    // ADC Unit 1, Channel 4 = GPIO20 (confirmed: ESP32-P4 datasheet Table 2-7)
    // Resistor divider: R92=200 kOhm (high-side) / R93=100 kOhm (low-side), C190=100 nF filter
    // V_BAT = V_GPIO20 * 3  (3:1 divider ratio)
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BOARD_BATTERY_ADC_UNIT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit_cfg, &s_adc_handle),
                        TAG, "ADC unit init failed");

    // ADC_ATTEN_DB_12: input range ~0-3.1 V; ADC node ranges ~1.0-1.4 V for 3.0-4.2 V battery
    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc_handle, BOARD_BATTERY_ADC_CHANNEL, &chan_cfg),
                        TAG, "ADC channel config failed");

    // Try curve-fitting calibration first (most accurate on ESP32-P4)
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id  = BOARD_BATTERY_ADC_UNIT,
        .chan     = BOARD_BATTERY_ADC_CHANNEL,
        .atten   = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    esp_err_t cali_ret = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle);
    if (cali_ret == ESP_OK) {
        s_cali_valid = true;
        ESP_LOGI(TAG, "ADC calibration: curve-fitting scheme active");
    } else {
        ESP_LOGW(TAG, "ADC calibration unavailable (%s) - using approximate raw-to-mV conversion",
                 esp_err_to_name(cali_ret));
    }

    ESP_LOGI(TAG, "Battery ADC: ADC1-CH%d (GPIO%d), divider %.0f:1",
             BOARD_BATTERY_ADC_CHANNEL, BOARD_BATTERY_ADC_GPIO, BOARD_BATTERY_DIVIDER_RATIO);
    return ESP_OK;
}

esp_err_t board_battery_read_mv(uint32_t *out_millivolts)
{
    if (!s_adc_handle || !out_millivolts) {
        return ESP_ERR_INVALID_STATE;
    }

    // Average 8 samples to reduce ADC noise
    const int NUM_SAMPLES = 8;
    int32_t raw_sum = 0;
    for (int i = 0; i < NUM_SAMPLES; i++) {
        int raw;
        ESP_RETURN_ON_ERROR(adc_oneshot_read(s_adc_handle, BOARD_BATTERY_ADC_CHANNEL, &raw),
                            TAG, "ADC read failed");
        raw_sum += raw;
    }
    int raw_avg = (int)(raw_sum / NUM_SAMPLES);

    int gpio_mv;
    if (s_cali_valid) {
        ESP_RETURN_ON_ERROR(adc_cali_raw_to_voltage(s_cali_handle, raw_avg, &gpio_mv),
                            TAG, "ADC calibration conversion failed");
    } else {
        // Approximate: ADC_ATTEN_DB_12 full-scale ~3100 mV at 12-bit (4095 counts)
        gpio_mv = (int)((int64_t)raw_avg * 3100 / 4095);
    }

    *out_millivolts = (uint32_t)((float)gpio_mv * BOARD_BATTERY_DIVIDER_RATIO);
    ESP_LOGD(TAG, "ADC raw=%d gpio_mv=%d bat_mv=%lu", raw_avg, gpio_mv, *out_millivolts);
    return ESP_OK;
}

esp_err_t board_battery_get_state(board_battery_state_t *out_state)
{
    return board_battery_get_state_with_threshold(
        out_state, CONFIG_BATTERY_LOW_THRESHOLD_MV);
}

esp_err_t board_battery_get_state_with_threshold(board_battery_state_t *out_state,
                                                  uint32_t low_threshold_mv)
{
    if (!out_state) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(board_battery_read_mv(&out_state->voltage_mv), TAG, "Read failed");

    out_state->estimated_percent    = voltage_to_percent(out_state->voltage_mv);
    out_state->low_battery          = (out_state->voltage_mv <= low_threshold_mv);
    out_state->charger_status_known = false; // ETA6098 STAT net readability not confirmed on this board
    out_state->charge_state = BOARD_BATTERY_CHARGE_IDLE;

    ESP_LOGD(TAG, "Battery state: %lu mV ~%u%% low=%d",
             out_state->voltage_mv, out_state->estimated_percent, (int)out_state->low_battery);
    return ESP_OK;
}
