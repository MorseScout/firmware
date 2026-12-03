#pragma once

#include "esp_err.h"
#include "board_capabilities.h"
#include "board_pins.h"
#include "driver/i2c_master.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_AUDIO_SAMPLE_RATE_HZ 48000U

// Core / infrastructure

// Initialize NVS flash, log PSRAM and heap info.
esp_err_t board_init_core(void);

// Initialize shared I2C bus (GPIO7 SDA, GPIO8 SCL) via BSP.
// Must be called once before any I2C device init (touch, audio, camera).
esp_err_t board_init_i2c(void);

// Register a device on the board's shared I2C bus.
esp_err_t board_i2c_add_device(uint16_t address, uint32_t clock_hz,
                               i2c_master_dev_handle_t *out_handle);

// Display + LVGL

// Initialize EK79007 MIPI-DSI panel + LVGL v9 via Waveshare BSP.
// Initializes DSI host/PHY -> EK79007 panel -> backlight -> LVGL port.
// GT911 touch is also registered with LVGL during this call.
// Must be called after board_init_i2c().
esp_err_t board_init_display_lvgl(void);

// Set display backlight brightness (0 = off, 100 = maximum).
esp_err_t board_set_backlight(uint8_t percent);

// Present a stable first frame and then enable the requested brightness.
esp_err_t board_finish_display_startup(uint8_t percent);

// Prepare the display for deep sleep and retain the inactive backlight level.
// The Elecrow implementation also places the EK79007 into DCS Sleep-In.
esp_err_t board_prepare_display_for_deep_sleep(void);
// Restore panel/backlight operation if sleep preparation is cancelled.
esp_err_t board_restore_display_after_sleep_failure(uint8_t brightness);

// Control the board-level ESP32-C6 enable rail. The pin identity and active
// level are profile details; callers only select the required logical state.
esp_err_t board_c6_set_enabled(bool enabled);
// Disable the C6 and retain that state for the complete P4 deep-sleep interval.
esp_err_t board_c6_prepare_for_deep_sleep(void);
// Release a sleep hold and power the C6 again when sleep is cancelled.
esp_err_t board_c6_restore_after_sleep_failure(void);

// Acquire the LVGL mutex before mutating LVGL objects from non-LVGL tasks.
// Returns true on success, false on timeout.
bool board_display_lock(uint32_t timeout_ms);

// Release the LVGL mutex.
void board_display_unlock(void);

// Touch input

// Validate that GT911 LVGL input device was registered during display init.
// Returns ESP_FAIL (non-fatal) if touch is unavailable; display still works.
esp_err_t board_init_touch(void);

// Storage (TF card)

// Mount internal flash FAT filesystem partition at /spiflash.
// Returns ESP_OK on success; non-fatal on failure.
esp_err_t board_mount_flashfs(void);

// Unmount internal flash FAT filesystem.
esp_err_t board_unmount_flashfs(void);

// Mount TF card via SDMMC 4-wire at CONFIG_BSP_SD_MOUNT_POINT (/sdcard).
// Returns ESP_OK on success; non-fatal on failure (no card or format error).
esp_err_t board_mount_sdcard(void);
// True when the card was successfully mounted. Does not imply hot-plug support.
bool board_sdcard_present(void);

// Unmount TF card. Ensure no LVGL file handles are open first.
esp_err_t board_unmount_sdcard(void);

// The P4 has one SDMMC controller, shared by the TF card (slot 0) and the C6
// SDIO link (slot 1). Code that starts or stops the C6 transport, and the
// power-test harness around its card writes, hold this lock so the
// controller is never reconfigured under a card transfer. Recursive; false
// on timeout.
bool board_sdmmc_lock(uint32_t timeout_ms);
void board_sdmmc_unlock(void);

// Audio (ES8311 + ES7210 + NS4150B)

// Initialize I2S + ES8311 speaker codec + ES7210 mic ADC + PA_CTRL gate.
// Gates speaker amplifier (GPIO53) HIGH after codec init to minimize pop/click.
esp_err_t board_init_audio(void);

// Set playback volume (0-100%).
esp_err_t board_audio_set_volume(uint8_t percent);

// Enable or disable the external NS4150B speaker amplifier.
esp_err_t board_audio_set_amplifier_enabled(bool enabled);
// Retain the amplifier gate in its inactive state through P4 deep sleep.
esp_err_t board_audio_retain_disabled_for_deep_sleep(void);

// Switch playback between the supported 24 kHz speech and 48 kHz mixer rates.
esp_err_t board_audio_set_sample_rate(uint32_t sample_rate_hz);

// Write interleaved signed 16-bit stereo PCM frames to ES8311 playback.
// Requires board_init_audio() to have completed successfully.
esp_err_t board_audio_write(const int16_t *samples, size_t bytes, uint32_t timeout_ms);

// Play a short 1 kHz test tone on the speaker.
esp_err_t board_audio_play_test_tone(void);

// Number of playback underruns since boot: times the DMA finished every
// written buffer before new audio arrived. ESP_ERR_NOT_SUPPORTED where the
// profile's audio driver does not expose them (WaveShare).
esp_err_t board_audio_get_underrun_count(uint32_t *out_count);

// Morse Scout external controls (active-low)

typedef enum {
    BOARD_BATTERY_CHARGE_IDLE = 0,
    BOARD_BATTERY_CHARGE_CHARGING = 1,
    BOARD_BATTERY_CHARGE_FULL = 2,
    BOARD_BATTERY_CHARGE_NOT_CHARGING = 3,
    BOARD_BATTERY_CHARGE_ERROR = 4,
} board_battery_charge_state_t;

typedef struct {
    bool tip_active;
    bool ring_active;
} board_morse_key_input_state_t;

typedef struct {
    board_morse_key_input_state_t key_inputs[BOARD_MORSE_INPUT_COUNT];
    bool encoder_a_active;
    bool encoder_b_active;
    bool encoder_sw_active;
} board_morse_input_state_t;

// Configure the three stereo key inputs and P1 encoder with internal pull-ups.
// External pull-ups are still recommended for real key/encoder wiring.
esp_err_t board_init_morse_inputs(void);

// Read all active-low Morse Scout controls.
esp_err_t board_morse_inputs_read(board_morse_input_state_t *out_state);

// Battery monitoring. Elecrow: STC8 telemetry over I2C (0x2F).
// WaveShare: ADC1-CH4 with R92/R93 divider.

typedef struct {
    uint32_t voltage_mv;            // divider-corrected battery voltage
    uint8_t  estimated_percent;     // voltage -> percent estimate (not fuel-gauge accurate)
    bool     low_battery;           // true when voltage_mv <= CONFIG_BATTERY_LOW_THRESHOLD_MV
    bool     charger_status_known;  // Elecrow: true (STC8 reports TP4059 CHRG/STDBY state);
                                    // WaveShare: false (ETA6098 STAT net not confirmed MCU-readable)
    board_battery_charge_state_t charge_state;
} board_battery_state_t;

// Initialize ADC oneshot unit on ADC1-CH4 (GPIO20) with calibration.
esp_err_t board_init_battery_adc(void);

// Read battery voltage in millivolts (averaged + divider-corrected).
esp_err_t board_battery_read_mv(uint32_t *out_millivolts);

// Read full battery state (voltage, estimated %, low-battery flag).
esp_err_t board_battery_get_state(board_battery_state_t *out_state);
esp_err_t board_battery_get_state_with_threshold(board_battery_state_t *out_state,
                                                  uint32_t low_threshold_mv);

#if MORSESCOUT_POWER_TEST
// External INA219 current sensors on the shared I2C bus (Elecrow power test
// builds only; work/ideas/elecrow-battery-soc-estimator, TF-FR-017A battery
// module, TF-FR-017B USB input module). Up to two modules, by address.
// Init writes the configuration register and reads it back: ESP_ERR_NOT_FOUND
// when the module does not answer, ESP_ERR_INVALID_RESPONSE on a mismatch.
esp_err_t board_ina219_init(uint16_t address, uint16_t config);
// Raw shunt-voltage (0x01) and bus-voltage (0x02) registers of an
// initialized module.
esp_err_t board_ina219_read(uint16_t address, uint16_t *shunt_reg, uint16_t *bus_reg);
#endif // MORSESCOUT_POWER_TEST

// Volume potentiometer (P1 IO51 / ADC2-CH2)

typedef struct {
    int raw;
    int millivolts;
    uint8_t percent;
    bool calibrated;
} board_volume_pot_sample_t;

// Initialize ADC oneshot unit on ADC2-CH2 (GPIO51) for the volume potentiometer.
esp_err_t board_init_volume_pot_adc(void);
esp_err_t board_volume_pot_detect(bool *out_present);
bool board_volume_pot_is_present(void);

// Read volume potentiometer as a calibrated percentage (0-100).
esp_err_t board_volume_pot_read_percent(uint8_t *out_percent);

// Read the bounded raw/calibrated sample used to derive the percentage.
esp_err_t board_volume_pot_read_sample(board_volume_pot_sample_t *out_sample);
esp_err_t board_volume_pot_read_sample_configured(board_volume_pot_sample_t *out_sample,
                                                   uint8_t samples_per_reading,
                                                   uint16_t minimum_mv,
                                                   uint16_t maximum_mv);

// Deep-sleep control (P3 IO2 / GPIO2, active-low)
esp_err_t board_init_sleep_wake_button(void);
bool board_sleep_wake_button_pressed(void);
esp_err_t board_configure_deep_sleep_wakeup(void);
// Deep sleep before the display and system configuration start (empty battery,
// SE-FR-017). Wakes on the compiled sleep/wake button, after waiting up to
// 10 s for its release. Returns only if sleep could not be configured.
esp_err_t board_deep_sleep_before_display(void);

// CAN / TWAI - legacy WaveShare hardware only (GPIO22/21, TJA1051T U14).
// Not used: CONFIG_USE_CAN is available only on the WaveShare profile and is
// disabled there. Elecrow has no CAN and returns ESP_ERR_NOT_SUPPORTED.

// Initialize TWAI driver. bitrate_bps: 125000 / 250000 / 500000 / 1000000.
// Guarded by CONFIG_USE_CAN; no-op if disabled.
esp_err_t board_init_can(uint32_t bitrate_bps);

// RS485 - legacy WaveShare hardware only (GPIO26/27, THVD1406DR/MAX13487EESA+ U11).
// Not used: CONFIG_USE_RS485 is available only on the WaveShare profile and is
// disabled there. Elecrow has no RS485 and returns ESP_ERR_NOT_SUPPORTED.

// Initialize UART in RS485 half-duplex mode.
// Guarded by CONFIG_USE_RS485; no-op if disabled.
esp_err_t board_init_rs485(uint32_t baudrate_bps);

#ifdef __cplusplus
}
#endif
