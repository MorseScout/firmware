#include "board_support.h"
#include "board_audio_timing.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdatomic.h>

static const char *TAG="elecrow_audio";
static i2s_chan_handle_t s_tx;
static SemaphoreHandle_t s_lock;
static atomic_uint s_volume=60;
static bool s_ready;
static uint32_t s_rate=BOARD_AUDIO_SAMPLE_RATE_HZ;
static atomic_uint s_underruns;

/* The send queue overflows only when the DMA has played every written buffer
 * and wraps onto a stale (auto-cleared) one: a playback underrun. */
static bool IRAM_ATTR on_send_queue_overflow(i2s_chan_handle_t handle,i2s_event_data_t *event,void *ctx)
{ (void)handle;(void)event;(void)ctx;atomic_fetch_add_explicit(&s_underruns,1U,memory_order_relaxed);return false; }

esp_err_t board_audio_set_amplifier_enabled(bool enabled)
{ if(!s_ready)return ESP_ERR_INVALID_STATE;return gpio_set_level(BOARD_PA_CTRL_GPIO,enabled?0:1); }

esp_err_t board_init_audio(void)
{
    if(s_ready)return ESP_OK;
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_PA_CTRL_GPIO,1),TAG,"amp latch");
    const gpio_config_t amp={.pin_bit_mask=1ULL<<BOARD_PA_CTRL_GPIO,.mode=GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&amp),TAG,"amp GPIO");
    s_lock=xSemaphoreCreateMutex();if(!s_lock)return ESP_ERR_NO_MEM;
    i2s_chan_config_t channel=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1,I2S_ROLE_MASTER);
    channel.dma_desc_num=BOARD_AUDIO_DMA_DESCRIPTORS;
    channel.dma_frame_num=BOARD_AUDIO_DMA_FRAMES;channel.auto_clear=true;
    esp_err_t ret=i2s_new_channel(&channel,&s_tx,NULL);if(ret!=ESP_OK)goto fail;
    const i2s_std_config_t cfg={
        .clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(BOARD_AUDIO_SAMPLE_RATE_HZ),
        .slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO),
        .gpio_cfg={.mclk=I2S_GPIO_UNUSED,.bclk=BOARD_I2S_BCLK_GPIO,
            .ws=BOARD_I2S_LRCK_GPIO,.dout=BOARD_I2S_DOUT_GPIO,.din=I2S_GPIO_UNUSED},
    };
    ret=i2s_channel_init_std_mode(s_tx,&cfg);if(ret!=ESP_OK)goto fail;
    const i2s_event_callbacks_t events={.on_send_q_ovf=on_send_queue_overflow};
    ret=i2s_channel_register_event_callback(s_tx,&events,NULL);if(ret!=ESP_OK)goto fail;
    ret=i2s_channel_enable(s_tx);if(ret!=ESP_OK)goto fail;
    s_ready=true;ret=board_audio_set_amplifier_enabled(true);
    if(ret!=ESP_OK){s_ready=false;(void)i2s_channel_disable(s_tx);goto fail;}
    ESP_LOGI(TAG,"NS4168 stereo output: 48 kHz, 16-bit");return ESP_OK;
fail:
    if(s_tx){(void)i2s_del_channel(s_tx);s_tx=NULL;}
    if(s_lock){vSemaphoreDelete(s_lock);s_lock=NULL;}return ret;
}
esp_err_t board_audio_set_volume(uint8_t percent)
{ if(!s_ready)return ESP_ERR_INVALID_STATE;atomic_store(&s_volume,percent>100?100:percent);return ESP_OK; }
esp_err_t board_audio_set_sample_rate(uint32_t rate)
{
    if(!s_ready||!s_tx||!s_lock)return ESP_ERR_INVALID_STATE;
    if(rate!=24000U&&rate!=BOARD_AUDIO_SAMPLE_RATE_HZ)return ESP_ERR_NOT_SUPPORTED;
    if(rate==s_rate)return ESP_OK;
    if(xSemaphoreTake(s_lock,pdMS_TO_TICKS(1000))!=pdTRUE)return ESP_ERR_TIMEOUT;
    esp_err_t ret=i2s_channel_disable(s_tx);
    if(ret==ESP_OK){i2s_std_clk_config_t clock=I2S_STD_CLK_DEFAULT_CONFIG(rate);
        ret=i2s_channel_reconfig_std_clock(s_tx,&clock);}
    esp_err_t enable=i2s_channel_enable(s_tx);if(ret==ESP_OK)ret=enable;
    if(ret==ESP_OK)s_rate=rate;else ESP_LOGE(TAG,"rate %u failed (%s)",(unsigned)rate,esp_err_to_name(ret));
    xSemaphoreGive(s_lock);return ret;
}
esp_err_t board_audio_write(const int16_t *samples,size_t bytes,uint32_t timeout_ms)
{
    if(!s_ready)return ESP_ERR_INVALID_STATE;
    if(!samples||!bytes||bytes%4)return ESP_ERR_INVALID_ARG;
    int64_t deadline=esp_timer_get_time()+(int64_t)timeout_ms*1000;
    if(xSemaphoreTake(s_lock,pdMS_TO_TICKS(timeout_ms))!=pdTRUE)return ESP_ERR_TIMEOUT;
    esp_err_t ret=ESP_OK;unsigned volume=atomic_load(&s_volume);
    int16_t chunk[BOARD_AUDIO_DMA_FRAMES*2];
    while(bytes){size_t count=bytes/sizeof(int16_t);if(count>sizeof(chunk)/sizeof(chunk[0]))count=sizeof(chunk)/sizeof(chunk[0]);
        for(size_t i=0;i<count;++i)chunk[i]=(int32_t)samples[i]*(int32_t)volume/100;
        int64_t remaining=deadline-esp_timer_get_time();if(remaining<=0){ret=ESP_ERR_TIMEOUT;break;}
        size_t written=0;ret=i2s_channel_write(s_tx,chunk,count*sizeof(int16_t),&written,(uint32_t)((remaining+999)/1000));
        if(ret!=ESP_OK||written!=count*sizeof(int16_t)){if(ret==ESP_OK)ret=ESP_ERR_TIMEOUT;break;}
        samples+=count;bytes-=written;}
    xSemaphoreGive(s_lock);return ret;
}
esp_err_t board_audio_get_underrun_count(uint32_t *out_count)
{
    if(!out_count)return ESP_ERR_INVALID_ARG;
    if(!s_ready)return ESP_ERR_INVALID_STATE;
    *out_count=atomic_load_explicit(&s_underruns,memory_order_relaxed);return ESP_OK;
}
esp_err_t board_audio_play_test_tone(void)
{
    int16_t pcm[96];for(int i=0;i<48;++i){int v=i<24?i*1000-12000:36000-i*1000;pcm[i*2]=pcm[i*2+1]=v;}
    for(int i=0;i<500;++i)ESP_RETURN_ON_ERROR(board_audio_write(pcm,sizeof(pcm),1000),TAG,"tone");
    return ESP_OK;
}
