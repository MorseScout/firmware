#include "board_support.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lvgl_port.h"
#include "esp_lvgl_port_touch.h"
#include "esp_ldo_regulator.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "hal/pmu_ll.h"
#include "sdkconfig.h"

static const char *TAG="elecrow";
static i2c_master_bus_handle_t s_i2c;
static lv_display_t *s_display;
static lv_indev_t *s_touch_input;
static esp_lcd_dsi_bus_handle_t s_dsi;
static esp_lcd_panel_io_handle_t s_dbi;
static esp_lcd_panel_handle_t s_panel;
static esp_ldo_channel_handle_t s_phy,s_io_power;

enum {
    PANEL_DISPLAY_OFF_SETTLE_MS = 20,
    PANEL_SLEEP_TRANSITION_MS = 120,
};

esp_err_t board_init_core(void)
{
    esp_err_t ret=nvs_flash_init();
    if(ret==ESP_ERR_NVS_NO_FREE_PAGES||ret==ESP_ERR_NVS_NEW_VERSION_FOUND){
        ESP_RETURN_ON_ERROR(nvs_flash_erase(),TAG,"NVS format");ret=nvs_flash_init();}
    ESP_RETURN_ON_ERROR(ret,TAG,"NVS init");
    ESP_LOGI(TAG,"Elecrow PCB V1.1; plaintext storage; PSRAM free=%u KiB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)/1024));return ESP_OK;
}
esp_err_t board_init_i2c(void)
{
    if(s_i2c)return ESP_OK;
    const i2c_master_bus_config_t cfg={.i2c_port=0,.sda_io_num=BOARD_I2C_SDA_GPIO,
        .scl_io_num=BOARD_I2C_SCL_GPIO,.clk_source=I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt=7,.flags.enable_internal_pullup=true};
    return i2c_new_master_bus(&cfg,&s_i2c);
}
esp_err_t board_i2c_add_device(uint16_t address,uint32_t clock_hz,
                               i2c_master_dev_handle_t *out_handle)
{
    ESP_RETURN_ON_FALSE(s_i2c,ESP_ERR_INVALID_STATE,TAG,"I2C not initialized");
    ESP_RETURN_ON_FALSE(out_handle,ESP_ERR_INVALID_ARG,TAG,"null handle output");
    const i2c_device_config_t cfg={.dev_addr_length=I2C_ADDR_BIT_LEN_7,
        .device_address=address,.scl_speed_hz=clock_hz};
    return i2c_master_bus_add_device(s_i2c,&cfg,out_handle);
}
static esp_err_t backlight_init(void)
{
    // Keep the active-high backlight physically off while releasing the
    // deep-sleep hold and reconnecting GPIO31 to LEDC. Releasing the hold
    // before establishing the inactive output level can expose a stale DSI
    // framebuffer for a fraction of a frame.
    const gpio_config_t backlight_gpio = {
        .pin_bit_mask = 1ULL << BOARD_LCD_BACKLIGHT_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&backlight_gpio),TAG,"backlight GPIO off");
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_BACKLIGHT_GPIO,0),TAG,"backlight off level");
    (void)gpio_hold_dis(BOARD_LCD_BACKLIGHT_GPIO);
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_BACKLIGHT_GPIO,0),TAG,"backlight keep off");
    const ledc_timer_config_t timer={.speed_mode=LEDC_LOW_SPEED_MODE,.timer_num=LEDC_TIMER_0,
        .duty_resolution=LEDC_TIMER_10_BIT,.freq_hz=30000,.clk_cfg=LEDC_USE_PLL_DIV_CLK};
    const ledc_channel_config_t channel={.gpio_num=BOARD_LCD_BACKLIGHT_GPIO,
        .speed_mode=LEDC_LOW_SPEED_MODE,.channel=LEDC_CHANNEL_0,.timer_sel=LEDC_TIMER_0,.duty=0};
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer),TAG,"backlight timer");
    return ledc_channel_config(&channel);
}

static esp_err_t panel_enter_sleep(void)
{
    ESP_RETURN_ON_FALSE(s_dbi != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "panel command interface unavailable");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_io_tx_param(s_dbi, LCD_CMD_DISPOFF, NULL, 0),
        TAG, "panel display off");
    vTaskDelay(pdMS_TO_TICKS(PANEL_DISPLAY_OFF_SETTLE_MS));
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_io_tx_param(s_dbi, LCD_CMD_SLPIN, NULL, 0),
        TAG, "panel sleep in");
    vTaskDelay(pdMS_TO_TICKS(PANEL_SLEEP_TRANSITION_MS));
    ESP_LOGI(TAG, "EK79007 entered Sleep-In before video shutdown");
    return ESP_OK;
}

static esp_err_t panel_exit_sleep(void)
{
    ESP_RETURN_ON_FALSE(s_dbi != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "panel command interface unavailable");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_io_tx_param(s_dbi, LCD_CMD_SLPOUT, NULL, 0),
        TAG, "panel sleep out");
    vTaskDelay(pdMS_TO_TICKS(PANEL_SLEEP_TRANSITION_MS));
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_io_tx_param(s_dbi, LCD_CMD_DISPON, NULL, 0),
        TAG, "panel display on");
    ESP_LOGI(TAG, "EK79007 restored after cancelled sleep");
    return ESP_OK;
}
esp_err_t board_set_backlight(uint8_t percent)
{
    if(percent>100)percent=100;
    uint32_t duty=1023U*percent/100U;
    ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,duty),TAG,"backlight duty");
    return ledc_update_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0);
}
esp_err_t board_init_display_lvgl(void)
{
    if(s_display)return ESP_OK;
    ESP_RETURN_ON_ERROR(backlight_init(),TAG,"backlight");
    const esp_ldo_channel_config_t phy={.chan_id=3,.voltage_mv=2500};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&phy,&s_phy),TAG,"DSI PHY");
    const esp_ldo_channel_config_t io={.chan_id=4,.voltage_mv=3300};
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&io,&s_io_power),TAG,"I/O power");
    const esp_lcd_dsi_bus_config_t bus={.bus_id=0,.num_data_lanes=2,
        .phy_clk_src=MIPI_DSI_PHY_CLK_SRC_DEFAULT,.lane_bit_rate_mbps=900};
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus,&s_dsi),TAG,"DSI bus");
    const esp_lcd_dbi_io_config_t dbi={.virtual_channel=0,.lcd_cmd_bits=8,.lcd_param_bits=8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_dsi,&dbi,&s_dbi),TAG,"DBI");
    const esp_lcd_dpi_panel_config_t dpi={.dpi_clk_src=MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz=51,.virtual_channel=0,.in_color_format=LCD_COLOR_FMT_RGB565,.num_fbs=2,
        .video_timing={.h_size=1024,.v_size=600,.hsync_back_porch=160,.hsync_pulse_width=70,
            .hsync_front_porch=160,.vsync_back_porch=23,.vsync_pulse_width=10,.vsync_front_porch=12}};
    ek79007_vendor_config_t vendor={.mipi_config={.dsi_bus=s_dsi,.dpi_config=&dpi}};
    const esp_lcd_panel_dev_config_t panel={.reset_gpio_num=BOARD_LCD_RST_GPIO,
        .rgb_ele_order=LCD_RGB_ELEMENT_ORDER_RGB,.bits_per_pixel=16,.vendor_config=&vendor,
        .flags.reset_active_high=false};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(s_dbi,&panel,&s_panel),TAG,"panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel),TAG,"panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel),TAG,"panel init");
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_enable_dma2d(s_panel),TAG,"DMA2D");
    const lvgl_port_cfg_t port=ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port),TAG,"LVGL");
    const lvgl_port_display_cfg_t display={.io_handle=s_dbi,.panel_handle=s_panel,
        .buffer_size=1024*600,.double_buffer=true,.hres=1024,.vres=600,
        .color_format=LV_COLOR_FORMAT_RGB565,
        .flags={.buff_dma=false,.buff_spiram=true,.sw_rotate=false,.direct_mode=true}};
    const lvgl_port_display_dsi_cfg_t dsi={.flags.avoid_tearing=true};
    s_display=lvgl_port_add_disp_dsi(&display,&dsi);
    ESP_RETURN_ON_FALSE(s_display,ESP_FAIL,TAG,"LVGL display");return ESP_OK;
}
esp_err_t board_finish_display_startup(uint8_t percent)
{
    ESP_RETURN_ON_FALSE(s_display,ESP_ERR_INVALID_STATE,TAG,"display not initialized");
    ESP_RETURN_ON_ERROR(board_set_backlight(0),TAG,"backlight off");
    // The DSI path uses two full-screen buffers. Repaint both while dark so a
    // buffer containing the boot main screen cannot reach scanout for one
    // frame after a deep-sleep resume.
    for(uint32_t pass=0;pass<2;++pass){
        ESP_RETURN_ON_FALSE(lvgl_port_lock(1000),ESP_ERR_TIMEOUT,TAG,"LVGL lock");
        lv_obj_t *screen=lv_screen_active();if(screen)lv_obj_invalidate(screen);lv_refr_now(s_display);lvgl_port_unlock();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    vTaskDelay(pdMS_TO_TICKS(60));
    for(uint32_t step=1;step<=8;++step){ESP_RETURN_ON_ERROR(board_set_backlight((uint8_t)(percent*step/8)),TAG,"ramp");vTaskDelay(pdMS_TO_TICKS(15));}
    return ESP_OK;
}
esp_err_t board_init_touch(void)
{
    if(s_touch_input)return ESP_OK;
    if(!s_display||!s_i2c)return ESP_ERR_INVALID_STATE;
    esp_lcd_panel_io_i2c_config_t io=ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();io.scl_speed_hz=400000;
    esp_lcd_touch_io_gt911_config_t address={.dev_addr=io.dev_addr};
    esp_lcd_touch_config_t cfg={.x_max=1024,.y_max=600,.rst_gpio_num=BOARD_TOUCH_RST_GPIO,
        .int_gpio_num=BOARD_TOUCH_INT_GPIO,.levels={.reset=0,.interrupt=0},.driver_data=&address};
    esp_lcd_panel_io_handle_t touch_io=NULL;esp_lcd_touch_handle_t touch=NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_i2c,&io,&touch_io),TAG,"touch IO");
    esp_err_t ret=esp_lcd_touch_new_i2c_gt911(touch_io,&cfg,&touch);
    if(ret!=ESP_OK){esp_lcd_panel_io_del(touch_io);return ret;}
    const lvgl_port_touch_cfg_t port={.disp=s_display,.handle=touch};s_touch_input=lvgl_port_add_touch(&port);
    if(!s_touch_input){esp_lcd_touch_del(touch);esp_lcd_panel_io_del(touch_io);return ESP_FAIL;}
    return ESP_OK;
}
bool board_display_lock(uint32_t timeout_ms){return lvgl_port_lock(timeout_ms);}
void board_display_unlock(void){lvgl_port_unlock();}
esp_err_t board_prepare_display_for_deep_sleep(void)
{
    ESP_RETURN_ON_ERROR(board_set_backlight(0),TAG,"backlight off");
    // The panel rails remain powered in deep sleep. Put the EK79007 into its
    // defined low-power state before DSI video stops to avoid the temporary
    // image retention seen when flashing leaves the powered panel unsourced.
    ESP_RETURN_ON_ERROR(panel_enter_sleep(),TAG,"panel sleep preparation");
    ESP_RETURN_ON_ERROR(ledc_stop(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,0),TAG,"PWM stop");
    const gpio_config_t cfg={.pin_bit_mask=1ULL<<BOARD_LCD_BACKLIGHT_GPIO,.mode=GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&cfg),TAG,"backlight GPIO");
    ESP_RETURN_ON_ERROR(gpio_set_level(BOARD_LCD_BACKLIGHT_GPIO,0),TAG,"backlight level");
    ESP_RETURN_ON_ERROR(gpio_hold_en(BOARD_LCD_BACKLIGHT_GPIO),TAG,"backlight hold");
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    pmu_ll_hp_set_hold_all_hp_pad(&PMU,PMU_MODE_HP_SLEEP,true);
#endif
    return ESP_OK;
}
esp_err_t board_restore_display_after_sleep_failure(uint8_t brightness)
{
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
    pmu_ll_hp_set_hold_all_hp_pad(&PMU,PMU_MODE_HP_SLEEP,false);
#endif
    ESP_RETURN_ON_ERROR(backlight_init(),TAG,"restore PWM");
    ESP_RETURN_ON_ERROR(panel_exit_sleep(),TAG,"restore panel wake");
    return board_set_backlight(brightness);
}
