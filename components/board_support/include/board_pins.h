#pragma once

#include "sdkconfig.h"

#if CONFIG_APP_BOARD_WAVESHARE

// ============================================================
// LEGACY: WaveShare ESP32-P4-WIFI6-Touch-LCD-7B - board pin definitions.
// Developer-only legacy profile; the product board is Elecrow (below).
//
// Source authority (highest to lowest):
//   1. BSP macros from waveshare__esp32_p4_wifi6_touch_lcd_7b
//   2. WaveShare schematic, cited inline per pin:
//      library/hardware/board-schematics/waveshare-esp32-p4-wifi6-touch-lcd-7b-schematic.pdf
//   3. ESP32-P4 datasheet (cited for ADC channel mapping)
//
// Before adding GPIOs, verify conflicts with display/MIPI, touch/I2C,
// audio/I2S, SDMMC, CAN, RS485, USB and boot/strapping pins in the WaveShare
// schematic and docs/history/evidence/hardware/waveshare-hardware-support-notes.md
// section 21.
// ============================================================

#include "bsp/esp32_p4_wifi6_touch_lcd_7b.h"

// Shared I2C bus
// Devices: GT911 touch, ES8311 codec, ES7210 mic ADC, camera, H10 header
// Source: BSP macros BSP_I2C_SCL / BSP_I2C_SDA; schematic shared I2C block
// External 4.7 kOhm pull-ups present on board; do NOT enable internal pull-ups
#define BOARD_I2C_SCL_GPIO      BSP_I2C_SCL     /* GPIO8 */
#define BOARD_I2C_SDA_GPIO      BSP_I2C_SDA     /* GPIO7 */

// I2S audio
// Source: BSP macros BSP_I2S_*; schematic audio block (ES8311 + ES7210)
#define BOARD_I2S_MCLK_GPIO     BSP_I2S_MCLK    /* GPIO13 */
#define BOARD_I2S_BCLK_GPIO     BSP_I2S_SCLK    /* GPIO12 */
#define BOARD_I2S_LRCK_GPIO     BSP_I2S_LCLK    /* GPIO10 */
#define BOARD_I2S_DOUT_GPIO     BSP_I2S_DOUT    /* GPIO9  - playback to ES8311 */
#define BOARD_I2S_DIN_GPIO      BSP_I2S_DSIN    /* GPIO11 - capture from ES7210 */

// Speaker amplifier gate - NS4150B PA_CTRL (U19)
// Source: BSP macro BSP_POWER_AMP_IO; schematic PA block
// Must be driven HIGH after ES8311 init to minimize pop/click
#define BOARD_PA_CTRL_GPIO      BSP_POWER_AMP_IO  /* GPIO53 */
#define BOARD_PA_ENABLE_LEVEL   1

// Display (EK79007, MIPI-DSI 2-lane)
// Source: BSP macros BSP_LCD_BACKLIGHT / BSP_LCD_RST
// Use BSP API (bsp_display_backlight_on/off/set) for backlight control
#define BOARD_LCD_BACKLIGHT_GPIO    BSP_LCD_BACKLIGHT   /* GPIO32 */
#define BOARD_LCD_RST_GPIO          BSP_LCD_RST         /* GPIO33 */

// microSD / TF card (SDMMC 4-wire)
// Source: BSP macros BSP_SD_*; schematic SDMMC block with R5-R10 (1 kOhm) and Q1
// Do NOT use SDSPI - board uses SDMMC host driver
#define BOARD_SD_D0_GPIO        BSP_SD_D0   /* GPIO39 */
#define BOARD_SD_D1_GPIO        BSP_SD_D1   /* GPIO40 */
#define BOARD_SD_D2_GPIO        BSP_SD_D2   /* GPIO41 */
#define BOARD_SD_D3_GPIO        BSP_SD_D3   /* GPIO42 */
#define BOARD_SD_CLK_GPIO       BSP_SD_CLK  /* GPIO43 */
#define BOARD_SD_CMD_GPIO       BSP_SD_CMD  /* GPIO44 */

// Battery ADC (R92/R93 voltage divider)
// Source: schematic battery monitoring block (R92=200 kOhm, R93=100 kOhm, C190=100 nF)
// GPIO20 = ADC1_CH4 per ESP32-P4 datasheet Table 2-7
// V_BAT = V_GPIO20 * (200+100)/100 = V_GPIO20 * 3
#define BOARD_BATTERY_ADC_GPIO          20
#define BOARD_BATTERY_ADC_UNIT          ADC_UNIT_1
#define BOARD_BATTERY_ADC_CHANNEL       ADC_CHANNEL_4   /* GPIO20 = ADC1_CH4 */
#define BOARD_BATTERY_DIVIDER_RATIO     3.0f

// CAN / TWAI (TJA1051T U14, H11 header)
// Source: schematic CAN block
// H11 silkscreen top to bottom: L / H / GND / 5V (reversed from schematic pin 4/3/2/1)
#define BOARD_CAN_TX_GPIO   22  /* GPIO22 -> CANTX to TJA1051T */
#define BOARD_CAN_RX_GPIO   21  /* GPIO21 <- CANRX from TJA1051T */

// RS485 (THVD1406DR / MAX13487EESA+ U11, H9 header)
// Source: schematic RS485 block; GPIO26/27 reach 485_TXD/485_RXD through R63/R60.
// H9 silkscreen top to bottom: B / A / GND / 5V (reversed from schematic pin 4/3/2/1)
// No USB connector uses GPIO26/27: H2 "USB1.1" Type-C is on GPIO24/25
// (USB Serial/JTAG) and J1 Type-A high-speed OTG is on the dedicated DM/DP
// package pins 49/50, which are not GPIOs. CAN and RS485 are not used on this
// legacy board; CONFIG_USE_CAN/CONFIG_USE_RS485 stay disabled.
#define BOARD_RS485_TX_GPIO 26  /* GPIO26 -> 485_TXD to U11 */
#define BOARD_RS485_RX_GPIO 27  /* GPIO27 <- 485_RXD from U11 */

// USB paths
// USB Serial/JTAG FS_PHY1 (D-/D+), wired to H2 "USB1.1" Type-C (USB1P1_N/P)
// - RESERVED, do not reconfigure as GPIO
// Source: ESP32-P4 datasheet USB section; WaveShare schematic H2
#define BOARD_USB_JTAG_DM_GPIO  24  /* FS_PHY1 D- - RESERVED */
#define BOARD_USB_JTAG_DP_GPIO  25  /* FS_PHY1 D+ - RESERVED */

// USB-to-UART debug bridge (CH343P U6, H1 Type-C, H8 header, UART0)
// Source: schematic USB-to-UART block
// Shared with UART0 and H8 header; do not use for external UART while console active
#define BOARD_DEBUG_TXD_GPIO    37  /* GPIO37 = UART0_TXD / CH343P / H8 */
#define BOARD_DEBUG_RXD_GPIO    38  /* GPIO38 = UART0_RXD / CH343P / H8 */

// Boot / strapping pins
// Source: ESP32-P4 datasheet strapping pin table
// DO NOT drive these externally during power-on reset
#define BOARD_STRAPPING_BOOT_GPIO   35  /* Primary SPI/download mode (BOOT button) */
#define BOARD_STRAPPING_JTAG_GPIO   34  /* JTAG source selection (P3 header) */
#define BOARD_STRAPPING_ROM_GPIO    36  /* ROM message / boot-mode select (P3 header) */

// Morse Scout external controls. Each key jack is stereo/TRS and active-low.
// GPIO assignments reflect continuity observed at the physical plug contacts
// after the custom PCB harness reversal and STX-3120 jack contact mapping.
// Inputs are active-low to GND and use internal pull-ups.
#define BOARD_MORSE_INPUT_COUNT      3
#define BOARD_MORSE_INPUT1_TIP_GPIO 29  /* Physical Key 1 tip */
#define BOARD_MORSE_INPUT1_RING_GPIO 30 /* Physical Key 1 ring */
#define BOARD_MORSE_INPUT2_TIP_GPIO 5   /* Physical Key 2 tip */
#define BOARD_MORSE_INPUT2_RING_GPIO 28 /* Physical Key 2 ring */
#define BOARD_MORSE_INPUT3_TIP_GPIO 3   /* Physical Key 3 tip */
#define BOARD_MORSE_INPUT3_RING_GPIO 4  /* Physical Key 3 ring */
#define BOARD_MORSE_ENCODER_A_GPIO  48  /* P1 IO48 - rotary encoder A / CLK */
#define BOARD_MORSE_ENCODER_B_GPIO  49  /* P1 IO49 - rotary encoder B / DT */
#define BOARD_MORSE_ENCODER_SW_GPIO 50  /* P1 IO50 - rotary encoder switch */
#define BOARD_VOLUME_ADC_GPIO       51  /* P1 IO51 - volume potentiometer wiper */
#define BOARD_VOLUME_ADC_UNIT       ADC_UNIT_2
#define BOARD_VOLUME_ADC_CHANNEL    ADC_CHANNEL_2   /* GPIO51 = ADC2_CH2 */

// Deep-sleep / wake button on P3, active-low with external 10 kOhm pull-up.
// GPIO2 is LP_GPIO2 / RTCIO2 and supports EXT1 deep-sleep wake.
#define BOARD_SLEEP_WAKE_GPIO       2   /* P3 IO2 */

#elif CONFIG_APP_BOARD_ELECROW

// Elecrow CrowPanel Advanced 7-inch PCB V1.1 - the product and default board.
// library/hardware/board-schematics/elecrow-esp32-p4-display-v1-1-schematic.pdf
// and the checked-in custom I/O schematic are the authority for these
// immutable assignments. Battery telemetry comes from the STC8 over I2C
// (elecrow_battery.c); there is no battery ADC GPIO. The direct Type-C
// connector J16 uses the dedicated high-speed USB DM/DP package pins 49/50,
// not GPIO49/GPIO50.
#define BOARD_I2C_SDA_GPIO 45
#define BOARD_I2C_SCL_GPIO 46
#define BOARD_LCD_BACKLIGHT_GPIO 31
#define BOARD_LCD_RST_GPIO 41
#define BOARD_TOUCH_RST_GPIO 40
#define BOARD_TOUCH_INT_GPIO 42
#define BOARD_I2S_MCLK_GPIO (-1)
#define BOARD_I2S_BCLK_GPIO 22
#define BOARD_I2S_LRCK_GPIO 21
#define BOARD_I2S_DOUT_GPIO 23
#define BOARD_I2S_DIN_GPIO (-1)
#define BOARD_PA_CTRL_GPIO 30
#define BOARD_PA_ENABLE_LEVEL 0
#define BOARD_SD_D0_GPIO 39
#define BOARD_SD_CLK_GPIO 43
#define BOARD_SD_CMD_GPIO 44

#define BOARD_EXTERNAL_CONTROLS_VERIFIED 1
#define BOARD_MORSE_INPUT_COUNT 3
#define BOARD_MORSE_INPUT1_TIP_GPIO 27
#define BOARD_MORSE_INPUT1_RING_GPIO 28
#define BOARD_MORSE_INPUT2_TIP_GPIO 5
#define BOARD_MORSE_INPUT2_RING_GPIO 25
#define BOARD_MORSE_INPUT3_TIP_GPIO 3
#define BOARD_MORSE_INPUT3_RING_GPIO 4
#define BOARD_MORSE_ENCODER_A_GPIO 50
#define BOARD_MORSE_ENCODER_B_GPIO 51
#define BOARD_MORSE_ENCODER_SW_GPIO 52
#define BOARD_VOLUME_ADC_GPIO 49
#define BOARD_VOLUME_ADC_UNIT 2
#define BOARD_VOLUME_ADC_CHANNEL 0
#define BOARD_SLEEP_WAKE_GPIO 2
#define BOARD_C6_ENABLE_GPIO 32
#define BOARD_C6_ENABLE_LEVEL 1

#else
#error "Exactly one board profile must be selected"
#endif
