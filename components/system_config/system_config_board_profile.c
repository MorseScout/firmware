#include "system_config_private.h"

#define CAP(g, cls, roles, adc_u, adc_ch, wake) \
    { (g), (cls), (roles), (adc_u), (adc_ch), (wake) }

/* Per-board custom-io-v1 GPIO tables. Every ESP32-P4 GPIO (0..54) appears once.
 * Both profiles use the ioRevision name "custom-io-v1"; the board id selects
 * which table applies. allowed_roles is what the validator enforces: runtime
 * configuration may select only roles represented here. classification is
 * descriptive and records the schematic function of each pin.
 * Sources: Elecrow - library/hardware/board-schematics/elecrow-esp32-p4-display-v1-1-schematic.pdf;
 * legacy WaveShare - library/hardware/board-schematics/waveshare-esp32-p4-wifi6-touch-lcd-7b-schematic.pdf.
 * Keep each table synchronized with that profile's block in board_pins.h. */
#if CONFIG_APP_BOARD_WAVESHARE
/* Legacy WaveShare developer board. */
/* PROFILE_BEGIN waveshare-esp32-p4-wifi6-touch-lcd-7b */
static const system_config_gpio_capability_t s_gpio_capabilities[] = {
    CAP( 0, SYSTEM_CONFIG_GPIO_UNROUTED,           0, -1, -1, true),
    CAP( 1, SYSTEM_CONFIG_GPIO_UNROUTED,           0, -1, -1, true),
    CAP( 2, SYSTEM_CONFIG_GPIO_SLEEP_WAKE,         SYSTEM_CONFIG_ROLE_SLEEP_WAKE, -1, -1, true),
    CAP( 3, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),
    CAP( 4, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),
    CAP( 5, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),
    CAP( 6, SYSTEM_CONFIG_GPIO_UNROUTED,           0, -1, -1, true),
    CAP( 7, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP( 8, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP( 9, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP(10, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP(11, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP(12, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP(13, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, true),
    CAP(14, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0, -1, -1, false),
    CAP(15, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0, -1, -1, false),
    CAP(16, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  0, false),
    CAP(17, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  1, false),
    CAP(18, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  2, false),
    CAP(19, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  3, false),
    CAP(20, SYSTEM_CONFIG_GPIO_FIXED_BATTERY_ADC,  0,  1,  4, false),
    CAP(21, SYSTEM_CONFIG_GPIO_FIXED_CAN,          0,  1,  5, false),
    CAP(22, SYSTEM_CONFIG_GPIO_FIXED_CAN,          0,  1,  6, false),
    CAP(23, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0,  1,  7, false),
    CAP(24, SYSTEM_CONFIG_GPIO_FIXED_USB_JTAG,     0, -1, -1, false),
    CAP(25, SYSTEM_CONFIG_GPIO_FIXED_USB_JTAG,     0, -1, -1, false),
    CAP(26, SYSTEM_CONFIG_GPIO_FIXED_RS485,        0, -1, -1, false),
    CAP(27, SYSTEM_CONFIG_GPIO_FIXED_RS485,        0, -1, -1, false),
    CAP(28, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false),
    CAP(29, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false),
    CAP(30, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false),
    CAP(31, SYSTEM_CONFIG_GPIO_NOT_CONNECTED,      0, -1, -1, false),
    CAP(32, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),
    CAP(33, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),
    CAP(34, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),
    CAP(35, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),
    CAP(36, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),
    CAP(37, SYSTEM_CONFIG_GPIO_FIXED_DEBUG_UART,   0, -1, -1, false),
    CAP(38, SYSTEM_CONFIG_GPIO_FIXED_DEBUG_UART,   0, -1, -1, false),
    CAP(39, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(40, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(41, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(42, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(43, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(44, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(45, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),
    CAP(46, SYSTEM_CONFIG_GPIO_NOT_CONNECTED,      0, -1, -1, false),
    CAP(47, SYSTEM_CONFIG_GPIO_NOT_CONNECTED,      0, -1, -1, false),
    CAP(48, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_A, -1, -1, false),
    CAP(49, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_B, 2, 0, false),
    CAP(50, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_SW, 2, 1, false),
    CAP(51, SYSTEM_CONFIG_GPIO_VOLUME_ADC,         SYSTEM_CONFIG_ROLE_VOLUME_ADC, 2, 2, false),
    CAP(52, SYSTEM_CONFIG_GPIO_NOT_CONNECTED,      0, 2, 3, false),
    CAP(53, SYSTEM_CONFIG_GPIO_FIXED_PA,           0, 2, 4, false),
    CAP(54, SYSTEM_CONFIG_GPIO_UNROUTED,           0, 2, 5, false),
};
/* PROFILE_END */
#elif CONFIG_APP_BOARD_ELECROW
/* PROFILE_BEGIN elecrow-crowpanel-p4-7-v1.1 */
static const system_config_gpio_capability_t s_gpio_capabilities[] = {
    CAP( 0, SYSTEM_CONFIG_GPIO_FIXED_CRYSTAL,      0, -1, -1, true),   /* 32.768 kHz crystal Y4 */
    CAP( 1, SYSTEM_CONFIG_GPIO_FIXED_CRYSTAL,      0, -1, -1, true),   /* 32.768 kHz crystal Y4 */
    CAP( 2, SYSTEM_CONFIG_GPIO_SLEEP_WAKE,         SYSTEM_CONFIG_ROLE_SLEEP_WAKE, -1, -1, true),   /* P4_IO2 */
    CAP( 3, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),  /* P4_IO3 */
    CAP( 4, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),  /* P4_IO4 */
    CAP( 5, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, true),  /* P4_IO5 */
    CAP( 6, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, -1, -1, true),   /* SPI2_MOSI, wireless-module socket J9 */
    CAP( 7, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, -1, -1, true),   /* SPI2_MISO, wireless-module socket J9 */
    CAP( 8, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, -1, -1, true),   /* SPI2_SCK, wireless-module socket J9 */
    CAP( 9, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, -1, -1, true),   /* IO9_W, wireless-module socket J11 */
    CAP(10, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, -1, -1, true),   /* IO10_W_BUSY, wireless-module socket J11 */
    CAP(11, SYSTEM_CONFIG_GPIO_FIXED_CAMERA,       0, -1, -1, true),   /* IO11_CSI_RESET */
    CAP(12, SYSTEM_CONFIG_GPIO_FIXED_CAMERA,       0, -1, -1, true),   /* I2C2_SDA, camera */
    CAP(13, SYSTEM_CONFIG_GPIO_FIXED_CAMERA,       0, -1, -1, true),   /* I2C2_SCL, camera */
    CAP(14, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0, -1, -1, false),  /* SD2_D3, ESP32-C6 SDIO */
    CAP(15, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0, -1, -1, false),  /* SD2_D2 */
    CAP(16, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  0, false),  /* SD2_D1 */
    CAP(17, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  1, false),  /* SD2_D0 */
    CAP(18, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  2, false),  /* SD2_CLK */
    CAP(19, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0,  1,  3, false),  /* SD2_CMD */
    CAP(20, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0,  1,  4, false),  /* MIC_L/R */
    CAP(21, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0,  1,  5, false),  /* I2S_LRCK */
    CAP(22, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0,  1,  6, false),  /* I2S_SCLK */
    CAP(23, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0,  1,  7, false),  /* I2S_SDOUT */
    CAP(24, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, false),  /* I2S_MCLK */
    CAP(25, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false), /* P4_IO25 */
    CAP(26, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, false),  /* I2S_SDIN2 */
    CAP(27, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false), /* P4_IO27 */
    CAP(28, SYSTEM_CONFIG_GPIO_KEY_INPUT,          SYSTEM_CONFIG_ROLE_KEY_CONTACT, -1, -1, false), /* P4_IO28 */
    CAP(29, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),  /* LCD_BK_POWER */
    CAP(30, SYSTEM_CONFIG_GPIO_FIXED_PA,           0, -1, -1, false),  /* AUDIO_OUT_SD, active-low amplifier gate */
    CAP(31, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),  /* LCD_BK_EN */
    CAP(32, SYSTEM_CONFIG_GPIO_FIXED_ESP_HOSTED,   0, -1, -1, false),  /* C6_EN */
    CAP(33, SYSTEM_CONFIG_GPIO_FIXED_UART_HEADER,  0, -1, -1, false),  /* RXD3, UART_5V_IN header J10 */
    CAP(34, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),  /* TXD3, UART_5V_IN header J10; strapping */
    CAP(35, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),  /* SPI_BOOT */
    CAP(36, SYSTEM_CONFIG_GPIO_FIXED_STRAPPING,    0, -1, -1, false),  /* DOWNLOAD_BOOT */
    CAP(37, SYSTEM_CONFIG_GPIO_FIXED_DEBUG_UART,   0, -1, -1, false),  /* TXD0, CH340K */
    CAP(38, SYSTEM_CONFIG_GPIO_FIXED_DEBUG_UART,   0, -1, -1, false),  /* RXD0, CH340K */
    CAP(39, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),  /* SD1_D0 */
    CAP(40, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),  /* RESET_TP, touch reset */
    CAP(41, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),  /* LCD_RESET */
    CAP(42, SYSTEM_CONFIG_GPIO_FIXED_DISPLAY,      0, -1, -1, false),  /* INT_TP, touch interrupt */
    CAP(43, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),  /* SD1_SCK */
    CAP(44, SYSTEM_CONFIG_GPIO_FIXED_SDMMC,        0, -1, -1, false),  /* SD1_CMD */
    CAP(45, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, false),  /* I2C1_SDA */
    CAP(46, SYSTEM_CONFIG_GPIO_FIXED_I2C_I2S,      0, -1, -1, false),  /* I2C1_SCL */
    CAP(47, SYSTEM_CONFIG_GPIO_FIXED_UART_HEADER,  0, -1, -1, false),  /* TXD1, UART0_OUT header J2 */
    CAP(48, SYSTEM_CONFIG_GPIO_FIXED_UART_HEADER,  0, -1, -1, false),  /* RXD1, UART0_OUT header J2 */
    CAP(49, SYSTEM_CONFIG_GPIO_VOLUME_ADC,         SYSTEM_CONFIG_ROLE_VOLUME_ADC, 2, 0, false), /* P4_IO49 */
    CAP(50, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_A, 2, 1, false),  /* P4_IO50 */
    CAP(51, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_B, 2, 2, false),  /* P4_IO51 */
    CAP(52, SYSTEM_CONFIG_GPIO_ENCODER,            SYSTEM_CONFIG_ROLE_ENCODER_SW, 2, 3, false), /* P4_IO52 */
    CAP(53, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, 2, 4, false),    /* P4_TXD2, wireless-module socket J9 */
    CAP(54, SYSTEM_CONFIG_GPIO_FIXED_EXPANSION,    0, 2, 5, false),    /* P4_RXD2, wireless-module socket J11 */
};
/* PROFILE_END */
#else
#error "Exactly one board profile must be selected"
#endif

_Static_assert(sizeof(s_gpio_capabilities) / sizeof(s_gpio_capabilities[0]) == 55,
               "custom-io-v1 must classify GPIO0 through GPIO54");

const system_config_gpio_capability_t *system_config_board_gpio_capabilities(size_t *count)
{
    if (count != NULL) {
        *count = sizeof(s_gpio_capabilities) / sizeof(s_gpio_capabilities[0]);
    }
    return s_gpio_capabilities;
}

static bool role_allowed(int gpio, uint32_t role)
{
    return gpio >= 0 && gpio < (int)(sizeof(s_gpio_capabilities) / sizeof(s_gpio_capabilities[0])) &&
           s_gpio_capabilities[gpio].gpio == gpio &&
           (s_gpio_capabilities[gpio].allowed_roles & role) != 0;
}

static bool add_unique_gpio(bool used[55], int gpio)
{
    if (gpio < 0 || gpio >= 55 || used[gpio]) {
        return false;
    }
    used[gpio] = true;
    return true;
}

bool system_config_validate_hardware(const system_config_hardware_t *hardware)
{
    bool used[55] = { false };

    if (hardware == NULL || hardware->accessory_count > SYSTEM_CONFIG_MAX_ACCESSORY_INPUTS) {
        return false;
    }

    for (size_t i = 0; i < SYSTEM_CONFIG_KEY_INPUT_COUNT; ++i) {
        const system_config_key_input_t *key = &hardware->key_inputs[i];
        if (!role_allowed(key->tip_gpio, SYSTEM_CONFIG_ROLE_KEY_CONTACT) ||
            !role_allowed(key->ring_gpio, SYSTEM_CONFIG_ROLE_KEY_CONTACT) ||
            !add_unique_gpio(used, key->tip_gpio) || !add_unique_gpio(used, key->ring_gpio)) {
            return false;
        }
    }

    const system_config_encoder_hw_t *encoder = &hardware->encoder;
    if (!role_allowed(encoder->a_gpio, SYSTEM_CONFIG_ROLE_ENCODER_A) ||
        !role_allowed(encoder->b_gpio, SYSTEM_CONFIG_ROLE_ENCODER_B) ||
        !role_allowed(encoder->button_gpio, SYSTEM_CONFIG_ROLE_ENCODER_SW) ||
        !add_unique_gpio(used, encoder->a_gpio) || !add_unique_gpio(used, encoder->b_gpio) ||
        !add_unique_gpio(used, encoder->button_gpio)) {
        return false;
    }

    const system_config_volume_hw_t *volume = &hardware->volume;
    if (!role_allowed(volume->gpio, SYSTEM_CONFIG_ROLE_VOLUME_ADC) ||
        s_gpio_capabilities[volume->gpio].adc_unit != volume->adc_unit ||
        s_gpio_capabilities[volume->gpio].adc_channel != volume->adc_channel ||
        volume->attenuation_db != 12 ||
        !add_unique_gpio(used, volume->gpio)) {
        return false;
    }

    const system_config_digital_input_t *sleep = &hardware->sleep_wake;
    if (!role_allowed(sleep->gpio, SYSTEM_CONFIG_ROLE_SLEEP_WAKE) ||
        !s_gpio_capabilities[sleep->gpio].ext1_wake_capable ||
        !add_unique_gpio(used, sleep->gpio)) {
        return false;
    }

    for (size_t i = 0; i < hardware->accessory_count; ++i) {
        const system_config_accessory_t *accessory = &hardware->accessories[i];
        if (!role_allowed(accessory->input.gpio, SYSTEM_CONFIG_ROLE_ACCESSORY) ||
            !add_unique_gpio(used, accessory->input.gpio)) {
            return false;
        }
    }

    return true;
}
