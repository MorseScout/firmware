#include "board_support.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "system_config.h"

static const char *TAG = "board_inputs";

static bool s_morse_inputs_init;
static system_config_hardware_t s_hardware;

static bool input_active(int gpio, bool active_low)
{
    const int level = gpio_get_level((gpio_num_t)gpio);
    return active_low ? level == 0 : level != 0;
}

static void add_pull_mask(uint64_t *none, uint64_t *up, uint64_t *down,
                          int gpio, system_config_pull_t pull)
{
    uint64_t *mask = pull == SYSTEM_CONFIG_PULL_INTERNAL_UP ? up :
                     pull == SYSTEM_CONFIG_PULL_INTERNAL_DOWN ? down : none;
    *mask |= 1ULL << gpio;
}

static esp_err_t configure_mask(uint64_t mask, gpio_pullup_t pull_up,
                                gpio_pulldown_t pull_down)
{
    if (mask == 0U) {
        return ESP_OK;
    }
    const gpio_config_t config = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = pull_up,
        .pull_down_en = pull_down,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&config);
}

esp_err_t board_init_morse_inputs(void)
{
    const system_config_hardware_t *hardware = system_config_get_hardware();
    ESP_RETURN_ON_FALSE(hardware != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "hardware descriptor unavailable");
    s_hardware = *hardware;

    uint64_t no_pull = 0U;
    uint64_t pull_up = 0U;
    uint64_t pull_down = 0U;
    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        add_pull_mask(&no_pull, &pull_up, &pull_down,
                      s_hardware.key_inputs[i].tip_gpio,
                      s_hardware.key_inputs[i].pull);
        add_pull_mask(&no_pull, &pull_up, &pull_down,
                      s_hardware.key_inputs[i].ring_gpio,
                      s_hardware.key_inputs[i].pull);
    }
    add_pull_mask(&no_pull, &pull_up, &pull_down, s_hardware.encoder.a_gpio,
                  s_hardware.encoder.pull);
    add_pull_mask(&no_pull, &pull_up, &pull_down, s_hardware.encoder.b_gpio,
                  s_hardware.encoder.pull);
    add_pull_mask(&no_pull, &pull_up, &pull_down, s_hardware.encoder.button_gpio,
                  s_hardware.encoder.pull);
    for (size_t i = 0; i < s_hardware.accessory_count; ++i) {
        add_pull_mask(&no_pull, &pull_up, &pull_down,
                      s_hardware.accessories[i].input.gpio,
                      s_hardware.accessories[i].input.pull);
    }

    ESP_RETURN_ON_ERROR(configure_mask(no_pull, GPIO_PULLUP_DISABLE,
                                       GPIO_PULLDOWN_DISABLE),
                        TAG, "floating input GPIO config failed");
    ESP_RETURN_ON_ERROR(configure_mask(pull_up, GPIO_PULLUP_ENABLE,
                                       GPIO_PULLDOWN_DISABLE),
                        TAG, "pull-up input GPIO config failed");
    ESP_RETURN_ON_ERROR(configure_mask(pull_down, GPIO_PULLUP_DISABLE,
                                       GPIO_PULLDOWN_ENABLE),
                        TAG, "pull-down input GPIO config failed");
    s_morse_inputs_init = true;

    ESP_LOGI(TAG,
             "fmt=1 event=external_controls_ready source=%s key1=%d/%d key2=%d/%d key3=%d/%d enc_a=%d enc_b=%d enc_sw=%d accessory=%d",
             system_config_runtime_pin_overrides_active() ? "spiflash" : "compiled",
             s_hardware.key_inputs[0].tip_gpio, s_hardware.key_inputs[0].ring_gpio,
             s_hardware.key_inputs[1].tip_gpio, s_hardware.key_inputs[1].ring_gpio,
             s_hardware.key_inputs[2].tip_gpio, s_hardware.key_inputs[2].ring_gpio,
             s_hardware.encoder.a_gpio, s_hardware.encoder.b_gpio,
             s_hardware.encoder.button_gpio,
             s_hardware.accessory_count > 0U ? s_hardware.accessories[0].input.gpio : -1);
    return ESP_OK;
}

esp_err_t board_morse_inputs_read(board_morse_input_state_t *out_state)
{
    if (out_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_morse_inputs_init) {
        return ESP_ERR_INVALID_STATE;
    }

    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        const system_config_key_input_t *key = &s_hardware.key_inputs[i];
        out_state->key_inputs[i].tip_active =
            input_active(key->tip_gpio, key->active_low);
        out_state->key_inputs[i].ring_active =
            input_active(key->ring_gpio, key->active_low);
    }
    out_state->encoder_a_active = input_active(s_hardware.encoder.a_gpio,
                                                s_hardware.encoder.active_low);
    out_state->encoder_b_active = input_active(s_hardware.encoder.b_gpio,
                                                s_hardware.encoder.active_low);
    out_state->encoder_sw_active = input_active(s_hardware.encoder.button_gpio,
                                                 s_hardware.encoder.active_low);
    return ESP_OK;
}

