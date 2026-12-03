#include "board_support.h"
#include "board_audio_timing.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

static const char *TAG = "board_audio";

#define BOARD_AUDIO_DEFAULT_OUT_VOL     60
#define BOARD_AUDIO_DEFAULT_MIC_GAIN_DB 24.0f

/* Board-level codec/I2S ownership stops here; waveform synthesis belongs to
 * morse_audio. Initialization runs during boot before application audio tasks.
 * s_audio_lock serializes runtime codec access, but does not make concurrent
 * initialization/partial cleanup safe. Preserve the single boot initializer. */
static esp_codec_dev_handle_t s_play_dev   = NULL;
static esp_codec_dev_handle_t s_record_dev = NULL;
static SemaphoreHandle_t s_audio_lock = NULL;
static bool s_audio_init = false;
static bool s_pa_gpio_init = false;
static uint32_t s_sample_rate_hz = BOARD_AUDIO_SAMPLE_RATE_HZ;
static uint8_t s_output_volume = BOARD_AUDIO_DEFAULT_OUT_VOL;

static esp_err_t board_audio_open_devices(uint32_t sample_rate_hz)
{
    esp_codec_dev_sample_info_t format = {
        .sample_rate = sample_rate_hz,
        .channel = 2,
        .bits_per_sample = 16,
    };
    esp_err_t ret = esp_codec_dev_open(s_play_dev, &format);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = esp_codec_dev_open(s_record_dev, &format);
    if (ret != ESP_OK) {
        (void)esp_codec_dev_close(s_play_dev);
        return ret;
    }
    ret = esp_codec_dev_set_out_vol(s_play_dev, s_output_volume);
    if (ret == ESP_OK) {
        ret = esp_codec_dev_set_in_gain(s_record_dev, BOARD_AUDIO_DEFAULT_MIC_GAIN_DB);
    }
    if (ret != ESP_OK) {
        (void)esp_codec_dev_close(s_record_dev);
        (void)esp_codec_dev_close(s_play_dev);
    }
    return ret;
}

static void board_audio_cleanup_partial(void)
{
    if (s_record_dev) {
        esp_codec_dev_delete(s_record_dev);
        s_record_dev = NULL;
    }
    if (s_play_dev) {
        esp_codec_dev_delete(s_play_dev);
        s_play_dev = NULL;
    }
    if (s_pa_gpio_init) {
        gpio_set_level(BOARD_PA_CTRL_GPIO, 0);
    }
    s_audio_init = false;
}

esp_err_t board_init_audio(void)
{
    if (s_audio_init) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing audio: ES8311 (playback) + ES7210 (capture)");
    ESP_LOGI(TAG, "  I2S pins: MCLK=GPIO%d BCLK=GPIO%d LRCK=GPIO%d DOUT=GPIO%d DIN=GPIO%d",
             BOARD_I2S_MCLK_GPIO, BOARD_I2S_BCLK_GPIO, BOARD_I2S_LRCK_GPIO,
             BOARD_I2S_DOUT_GPIO, BOARD_I2S_DIN_GPIO);

    // Hold the external amplifier disabled before clocks or codec outputs change.
    gpio_config_t pa_io = {
        .pin_bit_mask = (1ULL << BOARD_PA_CTRL_GPIO),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&pa_io);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "PA_CTRL GPIO config failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    s_pa_gpio_init = true;
    gpio_set_level(BOARD_PA_CTRL_GPIO, 0);

    if (s_audio_lock == NULL) {
        s_audio_lock = xSemaphoreCreateMutex();
        if (s_audio_lock == NULL) {
            ESP_LOGE(TAG, "Audio mutex allocation failed");
            return ESP_ERR_NO_MEM;
        }
    }

    // Initialize I2S via BSP; BSP uses pin macros from bsp/esp32_p4_wifi6_touch_lcd_7b.h
    i2s_std_config_t i2s_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk  = BOARD_I2S_MCLK_GPIO,
            .bclk  = BOARD_I2S_BCLK_GPIO,
            .ws    = BOARD_I2S_LRCK_GPIO,
            .dout  = BOARD_I2S_DOUT_GPIO,
            .din   = BOARD_I2S_DIN_GPIO,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };
    ret = bsp_audio_init(&i2s_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "bsp_audio_init() failed (%s)", esp_err_to_name(ret));
        return ret;
    }

    // Initialize ES8311 speaker codec device handle
    s_play_dev = bsp_audio_codec_speaker_init();
    if (s_play_dev == NULL) {
        ESP_LOGE(TAG, "ES8311 speaker codec init failed - check I2C bus and ES8311 I2C address");
        board_audio_cleanup_partial();
        return ESP_FAIL;
    }

    // Initialize ES7210 microphone ADC/frontend device handle
    // Treat as audio ADC frontend; validate AEC behavior empirically (see hardware spec section 10.2)
    s_record_dev = bsp_audio_codec_microphone_init();
    if (s_record_dev == NULL) {
        ESP_LOGE(TAG, "ES7210 mic ADC init failed - check I2C bus and ES7210 I2C address");
        board_audio_cleanup_partial();
        return ESP_FAIL;
    }

    // Open codec at 48 kHz, 16-bit, stereo. Morse sidetone streams through this path.
    esp_codec_dev_sample_info_t fs = {
        .sample_rate    = BOARD_AUDIO_SAMPLE_RATE_HZ,
        .channel        = 2,
        .bits_per_sample = 16,
    };
    ret = esp_codec_dev_open(s_play_dev, &fs);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Codec speaker open failed (%s)", esp_err_to_name(ret));
        board_audio_cleanup_partial();
        return ret;
    }
    ret = esp_codec_dev_open(s_record_dev, &fs);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Codec mic open failed (%s)", esp_err_to_name(ret));
        board_audio_cleanup_partial();
        return ret;
    }

    // Set default volume and mic gain
    ret = esp_codec_dev_set_out_vol(s_play_dev, BOARD_AUDIO_DEFAULT_OUT_VOL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Set volume failed (%s)", esp_err_to_name(ret));
        board_audio_cleanup_partial();
        return ret;
    }
    ret = esp_codec_dev_set_in_gain(s_record_dev, BOARD_AUDIO_DEFAULT_MIC_GAIN_DB);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Set mic gain failed (%s)", esp_err_to_name(ret));
        board_audio_cleanup_partial();
        return ret;
    }

    // Enable speaker amplifier AFTER codec init to minimize power-on pop/click
    // PA_CTRL (GPIO53) gates NS4150B (U19) connected to H7 PH2.0 speaker connector
    gpio_set_level(BOARD_PA_CTRL_GPIO, 1);
    ESP_LOGI(TAG, "PA_CTRL GPIO%d -> HIGH: NS4150B speaker amplifier enabled", BOARD_PA_CTRL_GPIO);

    s_audio_init = true;
    ESP_LOGI(TAG, "Audio initialized: ES8311 + ES7210, 48 kHz 16-bit stereo");
    ESP_LOGI(TAG, "I2S DMA: %u descriptors x %u frames (%u us total)",
             BOARD_AUDIO_DMA_DESCRIPTORS, BOARD_AUDIO_DMA_FRAMES,
             BOARD_AUDIO_DMA_DESCRIPTORS * BOARD_AUDIO_DMA_FRAMES *
             1000000U / BOARD_AUDIO_SAMPLE_RATE_HZ);
    return ESP_OK;
}

esp_err_t board_audio_set_volume(uint8_t percent)
{
    if (!s_play_dev) {
        ESP_LOGE(TAG, "Audio not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    int vol = (percent > 100) ? 100 : (int)percent;
    if (xSemaphoreTake(s_audio_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Volume update timed out waiting for audio stream");
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = esp_codec_dev_set_out_vol(s_play_dev, vol);
    if (ret == ESP_OK) {
        s_output_volume = (uint8_t)vol;
    }
    xSemaphoreGive(s_audio_lock);
    return ret;
}

esp_err_t board_audio_set_amplifier_enabled(bool enabled)
{
    if (!s_pa_gpio_init) {
        return ESP_ERR_INVALID_STATE;
    }
    return gpio_set_level(BOARD_PA_CTRL_GPIO, enabled ? 1 : 0);
}

esp_err_t board_audio_set_sample_rate(uint32_t sample_rate_hz)
{
    if (!s_audio_init || !s_play_dev || !s_record_dev || !s_audio_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (sample_rate_hz != 24000U && sample_rate_hz != BOARD_AUDIO_SAMPLE_RATE_HZ) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (sample_rate_hz == s_sample_rate_hz) {
        return ESP_OK;
    }
    if (xSemaphoreTake(s_audio_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    (void)gpio_set_level(BOARD_PA_CTRL_GPIO, 0);
    const uint32_t previous_rate_hz = s_sample_rate_hz;
    esp_err_t ret = esp_codec_dev_close(s_record_dev);
    if (ret != ESP_OK) {
        (void)gpio_set_level(BOARD_PA_CTRL_GPIO, 1);
        xSemaphoreGive(s_audio_lock);
        return ret;
    }
    ret = esp_codec_dev_close(s_play_dev);
    if (ret != ESP_OK) {
        esp_codec_dev_sample_info_t old_format = {
            .sample_rate = previous_rate_hz,
            .channel = 2,
            .bits_per_sample = 16,
        };
        esp_err_t rollback_ret = esp_codec_dev_open(s_record_dev, &old_format);
        if (rollback_ret == ESP_OK) {
            (void)esp_codec_dev_set_in_gain(s_record_dev, BOARD_AUDIO_DEFAULT_MIC_GAIN_DB);
            (void)gpio_set_level(BOARD_PA_CTRL_GPIO, 1);
        }
        xSemaphoreGive(s_audio_lock);
        return ret;
    }

    ret = board_audio_open_devices(sample_rate_hz);
    if (ret == ESP_OK) {
        s_sample_rate_hz = sample_rate_hz;
    }
    if (ret == ESP_OK) {
        (void)gpio_set_level(BOARD_PA_CTRL_GPIO, 1);
        ESP_LOGI(TAG, "Codec playback rate switched to %u Hz",
                 (unsigned)sample_rate_hz);
    } else {
        esp_err_t rollback_ret = board_audio_open_devices(previous_rate_hz);
        if (rollback_ret == ESP_OK) {
            (void)gpio_set_level(BOARD_PA_CTRL_GPIO, 1);
            ESP_LOGE(TAG, "Codec playback rate %u Hz failed (%s); restored %u Hz",
                     (unsigned)sample_rate_hz, esp_err_to_name(ret),
                     (unsigned)previous_rate_hz);
        } else {
            ESP_LOGE(TAG, "Codec playback rate %u Hz failed (%s); rollback failed (%s), amplifier remains off",
                     (unsigned)sample_rate_hz, esp_err_to_name(ret),
                     esp_err_to_name(rollback_ret));
        }
    }
    xSemaphoreGive(s_audio_lock);
    return ret;
}

esp_err_t board_audio_write(const int16_t *samples, size_t bytes, uint32_t timeout_ms)
{
    if (!s_play_dev || !s_audio_init) {
        return ESP_ERR_INVALID_STATE;
    }
    if (samples == NULL || bytes == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_audio_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xSemaphoreTake(s_audio_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = esp_codec_dev_write(s_play_dev, (void *)samples, bytes);
    xSemaphoreGive(s_audio_lock);
    return ret;
}

esp_err_t board_audio_play_test_tone(void)
{
    if (!s_play_dev) {
        ESP_LOGE(TAG, "Audio not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    // 1 kHz sine at 48 kHz sample rate: 48 samples per cycle
    // Amplitude: ~75% full-scale to avoid clipping
    static const int16_t s_sine_tbl[48] = {
        0, 3263, 6470, 9567, 12500, 15215, 17678, 19838,
        21651, 23097, 24148, 24786, 25000, 24786, 24148, 23097,
        21651, 19838, 17678, 15215, 12500, 9567, 6470, 3263,
        0, -3263, -6470, -9567, -12500, -15215, -17678, -19838,
        -21651, -23097, -24148, -24786, -25000, -24786, -24148, -23097,
        -21651, -19838, -17678, -15215, -12500, -9567, -6470, -3263,
    };

    enum { BUF_FRAMES = 256 };
    static int16_t buf[BUF_FRAMES * 2]; // stereo
    for (int i = 0; i < BUF_FRAMES; i++) {
        int16_t s = s_sine_tbl[i % 48];
        buf[i * 2]     = s;
        buf[i * 2 + 1] = s;
    }

    // Play ~0.5 s: 24000 stereo frames / 256 per buffer = 94 writes
    for (int rep = 0; rep < 94; rep++) {
        ESP_RETURN_ON_ERROR(board_audio_write(buf, sizeof(buf), 1000), TAG, "test tone write failed");
    }

    ESP_LOGI(TAG, "Test tone played (1 kHz, ~0.5 s)");
    return ESP_OK;
}

esp_err_t board_audio_get_underrun_count(uint32_t *out_count)
{
    /* The BSP owns the I2S channel, so its DMA events are not reachable. */
    (void)out_count;
    return ESP_ERR_NOT_SUPPORTED;
}
