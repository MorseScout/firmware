#include "board_support.h"
#include "system_config.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>

static const char *TAG = "board_volpot";

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t s_cali_handle = NULL;
static bool s_cali_valid = false;
static adc_unit_t s_adc_unit;
static adc_channel_t s_adc_channel;
static adc_atten_t s_adc_attenuation;
static bool s_invert;
static gpio_num_t s_gpio;
static atomic_bool s_pot_present;

enum {
    NUM_SAMPLES = 8,
    PRESENCE_SETTLE_MS = 25,
    PRESENCE_MIN_PULL_SPAN_RAW = 1000,
};

static esp_err_t read_raw_filtered(uint8_t samples, int *out_raw)
{
    if (samples == 0U || samples > 64U || out_raw == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    int readings[64];
    for (uint8_t i = 0; i < samples; i++) {
        ESP_RETURN_ON_ERROR(adc_oneshot_read(s_adc_handle, s_adc_channel,
                                             &readings[i]),
                            TAG, "ADC read failed");
    }

    /* Sort this small sample set and trim both tails. Potentiometer ADC reads
     * occasionally contain isolated spikes; a plain mean turns those into
     * visible volume jumps. The middle half retains resolution while rejecting
     * outliers without adding any time-domain lag. */
    for (uint8_t i = 1U; i < samples; i++) {
        int value = readings[i];
        uint8_t j = i;
        while (j > 0U && readings[j - 1U] > value) {
            readings[j] = readings[j - 1U];
            j--;
        }
        readings[j] = value;
    }

    uint8_t trim = samples >= 4U ? samples / 4U : 0U;
    int32_t sum = 0;
    for (uint8_t i = trim; i < samples - trim; i++) {
        sum += readings[i];
    }
    *out_raw = (int)(sum / (samples - 2U * trim));
    return ESP_OK;
}

esp_err_t board_init_volume_pot_adc(void)
{
    if (s_adc_handle != NULL) {
        return ESP_OK;
    }

    const system_config_hardware_t *hardware = system_config_get_hardware();
    ESP_RETURN_ON_FALSE(hardware != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "hardware descriptor unavailable");
    const system_config_volume_hw_t *volume = &hardware->volume;
    ESP_RETURN_ON_FALSE(volume->adc_unit == 1 || volume->adc_unit == 2,
                        ESP_ERR_INVALID_ARG, TAG, "unsupported ADC unit");
    ESP_RETURN_ON_FALSE(volume->adc_channel >= 0 && volume->adc_channel <= 9,
                        ESP_ERR_INVALID_ARG, TAG, "unsupported ADC channel");
    ESP_RETURN_ON_FALSE(volume->attenuation_db == 12, ESP_ERR_INVALID_ARG, TAG,
                        "unsupported ADC attenuation");
    s_adc_unit = volume->adc_unit == 1 ? ADC_UNIT_1 : ADC_UNIT_2;
    s_adc_channel = (adc_channel_t)volume->adc_channel;
    s_adc_attenuation = ADC_ATTEN_DB_12;
    s_invert = volume->invert;
    s_gpio = (gpio_num_t)volume->gpio;

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = s_adc_unit,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit_cfg, &s_adc_handle),
                        TAG, "ADC unit init failed");

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = s_adc_attenuation,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc_handle,
                                                   s_adc_channel,
                                                   &chan_cfg),
                        TAG, "ADC channel config failed");

    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = s_adc_unit,
        .chan = s_adc_channel,
        .atten = s_adc_attenuation,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    esp_err_t cali_ret = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali_handle);
    if (cali_ret == ESP_OK) {
        s_cali_valid = true;
        ESP_LOGI(TAG, "ADC calibration: curve-fitting scheme active");
    } else {
        ESP_LOGW(TAG, "ADC calibration unavailable (%s) - using raw percent",
                 esp_err_to_name(cali_ret));
    }

    ESP_LOGI(TAG,
             "fmt=1 event=volume_adc_ready source=%s unit=%d channel=%d gpio=%d attenuation_db=%d invert=%s",
             system_config_runtime_pin_overrides_active() ? "spiflash" : "compiled",
             volume->adc_unit, volume->adc_channel, volume->gpio,
             volume->attenuation_db, volume->invert ? "true" : "false");
    return ESP_OK;
}

esp_err_t board_volume_pot_detect(bool *out_present)
{
    if (out_present == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_adc_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    int pulled_up_raw = 0;
    int pulled_down_raw = 0;
    esp_err_t ret = gpio_set_pull_mode(s_gpio, GPIO_PULLUP_ONLY);
    if (ret == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(PRESENCE_SETTLE_MS));
        ret = read_raw_filtered(NUM_SAMPLES, &pulled_up_raw);
    }
    if (ret == ESP_OK) {
        ret = gpio_set_pull_mode(s_gpio, GPIO_PULLDOWN_ONLY);
    }
    if (ret == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(PRESENCE_SETTLE_MS));
        ret = read_raw_filtered(NUM_SAMPLES, &pulled_down_raw);
    }

    esp_err_t restore_ret = gpio_set_pull_mode(s_gpio, GPIO_FLOATING);
    if (ret != ESP_OK) {
        return ret;
    }
    ESP_RETURN_ON_ERROR(restore_ret, TAG, "failed to restore ADC pull mode");
    vTaskDelay(pdMS_TO_TICKS(PRESENCE_SETTLE_MS));

    int pull_span = pulled_up_raw - pulled_down_raw;
    if (pull_span < 0) {
        pull_span = -pull_span;
    }
    *out_present = pull_span < PRESENCE_MIN_PULL_SPAN_RAW;
    atomic_store_explicit(&s_pot_present, *out_present, memory_order_release);
    ESP_LOGI(TAG,
             "Volume potentiometer presence: %s (pull-up raw=%d, pull-down raw=%d, span=%d)",
             *out_present ? "detected" : "not detected",
             pulled_up_raw, pulled_down_raw, pull_span);
    return ESP_OK;
}

bool board_volume_pot_is_present(void)
{
    return atomic_load_explicit(&s_pot_present, memory_order_acquire);
}

esp_err_t board_volume_pot_read_sample(board_volume_pot_sample_t *out_sample)
{
    return board_volume_pot_read_sample_configured(out_sample, NUM_SAMPLES,
                                                    0U, 3300U);
}

esp_err_t board_volume_pot_read_sample_configured(board_volume_pot_sample_t *out_sample,
                                                   uint8_t samples_per_reading,
                                                   uint16_t minimum_mv,
                                                   uint16_t maximum_mv)
{
    if (out_sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_adc_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (samples_per_reading == 0U || minimum_mv >= maximum_mv) {
        return ESP_ERR_INVALID_ARG;
    }

    int raw_avg = 0;
    ESP_RETURN_ON_ERROR(read_raw_filtered(samples_per_reading, &raw_avg),
                        TAG, "ADC filtering failed");

    int percent = 0;
    int gpio_mv = -1;
    if (s_cali_valid) {
        gpio_mv = 0;
        ESP_RETURN_ON_ERROR(adc_cali_raw_to_voltage(s_cali_handle, raw_avg, &gpio_mv),
                            TAG, "ADC calibration conversion failed");
        if (gpio_mv < 0) {
            gpio_mv = 0;
        } else if (gpio_mv > 3300) {
            gpio_mv = 3300;
        }
        int bounded_mv = gpio_mv;
        if (bounded_mv < minimum_mv) {
            bounded_mv = minimum_mv;
        } else if (bounded_mv > maximum_mv) {
            bounded_mv = maximum_mv;
        }
        const int span_mv = maximum_mv - minimum_mv;
        percent = ((bounded_mv - minimum_mv) * 100 + span_mv / 2) / span_mv;
        ESP_LOGD(TAG, "ADC raw=%d gpio_mv=%d volume=%d%%", raw_avg, gpio_mv, percent);
    } else {
        if (raw_avg < 0) {
            raw_avg = 0;
        } else if (raw_avg > 4095) {
            raw_avg = 4095;
        }
        const int minimum_raw = ((int)minimum_mv * 4095 + 1650) / 3300;
        const int maximum_raw = ((int)maximum_mv * 4095 + 1650) / 3300;
        const int bounded_raw = raw_avg < minimum_raw ? minimum_raw :
                                raw_avg > maximum_raw ? maximum_raw : raw_avg;
        const int span_raw = maximum_raw - minimum_raw;
        percent = ((bounded_raw - minimum_raw) * 100 + span_raw / 2) / span_raw;
        ESP_LOGD(TAG, "ADC raw=%d volume=%d%%", raw_avg, percent);
    }

    if (percent < 0) {
        percent = 0;
    } else if (percent > 100) {
        percent = 100;
    }
    if (s_invert) {
        percent = 100 - percent;
    }

    *out_sample = (board_volume_pot_sample_t) {
        .raw = raw_avg,
        .millivolts = gpio_mv,
        .percent = (uint8_t)percent,
        .calibrated = s_cali_valid,
    };
    return ESP_OK;
}

esp_err_t board_volume_pot_read_percent(uint8_t *out_percent)
{
    if (out_percent == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    board_volume_pot_sample_t sample = {0};
    esp_err_t ret = board_volume_pot_read_sample(&sample);
    if (ret == ESP_OK) {
        *out_percent = sample.percent;
    }
    return ret;
}
