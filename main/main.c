#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "app_startup.h"
#include "app_tasks.h"
#include "backlight_policy.h"
#include "app_settings.h"
#include "board_identity.h"
#include "board_rtc.h"
#include "board_support.h"
#include "diagnostic_service.h"
#include "esp_err.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mixer_load_test.h"
#include "morse_audio.h"
#include "sdkconfig.h"
#include "system_config.h"
#include "ui_app.h"
#include "ui_events.h"
#include "ui_resume.h"
#if MORSESCOUT_POWER_TEST
#include "power_test.h"
#endif // MORSESCOUT_POWER_TEST
#if MORSESCOUT_USB_LINK
#include "morse_input.h"
#include "usb_link.h"
#include "computer_link.h"
#endif // MORSESCOUT_USB_LINK
#if MORSESCOUT_ONLINE_ROOM
#include "online_room.h"

// Online Room spike (ticket 13): the keyed output goes to Computer Link and
// to the room. Both observers return at once.
static void key_output_fan_out(bool down, void *arg)
{
    usb_link_key_output(down, arg);
    online_room_key_output(down, arg);
}
#endif // MORSESCOUT_ONLINE_ROOM

static const char *TAG = "main";
static bool s_startup_animation_enabled;

enum {
    BACKGROUND_INIT_STACK = 10240,
    BACKGROUND_INIT_PRIORITY = 2,
    WEB_FLASH_GUARD_STACK = 3072,
    WEB_FLASH_GUARD_PRIORITY = 3,
};

static const char WEB_FLASH_PREPARE_COMMAND[] = "MORSE_SCOUT_PREPARE_FLASH\n";
static const char WEB_FLASH_PREPARE_ACK[] = "MORSE_SCOUT_PREPARE_FLASH_OK\n";
static const char WEB_FLASH_PREPARE_ERROR[] = "MORSE_SCOUT_PREPARE_FLASH_ERROR\n";
static const char WEB_FLASH_LOG_PATH[] = "/sdcard/web-flash-prep.log";

typedef struct {
    int fd;
    const char *name;
    size_t matched;
} web_flash_transport_t;

static void web_flash_sd_log(const char *event, const char *transport,
                             esp_err_t result, TickType_t elapsed_ticks)
{
    if (!board_sdcard_present()) {
        return;
    }
    FILE *file = fopen(WEB_FLASH_LOG_PATH, "a");
    if (file == NULL) {
        ESP_LOGW(TAG, "Could not append web-flash diagnostics to SD card");
        return;
    }
    fprintf(file,
            "tick=%lu event=%s transport=%s result=%s elapsed_ms=%lu\n",
            (unsigned long)xTaskGetTickCount(), event, transport,
            esp_err_to_name(result),
            (unsigned long)(elapsed_ticks * portTICK_PERIOD_MS));
    fflush(file);
    (void)fsync(fileno(file));
    fclose(file);
}

static bool web_flash_transport_received_command(web_flash_transport_t *transport)
{
    uint8_t input[32];
    ssize_t count = read(transport->fd, input, sizeof(input));
    for (ssize_t index = 0; index < count; ++index) {
        const char byte = (char)input[index];
        if (byte == WEB_FLASH_PREPARE_COMMAND[transport->matched]) {
            ++transport->matched;
        } else {
            transport->matched = byte == WEB_FLASH_PREPARE_COMMAND[0] ? 1U : 0U;
        }
        if (transport->matched == sizeof(WEB_FLASH_PREPARE_COMMAND) - 1U) {
            return true;
        }
    }
    return false;
}

static void web_flash_guard_task(void *arg)
{
    (void)arg;
    int stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    int uart_fd = -1;
    if (stdin_flags >= 0 &&
        fcntl(STDIN_FILENO, F_SETFL, stdin_flags | O_NONBLOCK) == 0) {
        uart_fd = STDIN_FILENO;
    }
    web_flash_transport_t transports[] = {
        {.fd = uart_fd, .name = "uart0"},
        {.fd = open("/dev/secondary", O_RDONLY | O_NONBLOCK), .name = "usb_jtag"},
    };
    ESP_LOGI(TAG, "Web flasher guard ready: uart0=%s usb_jtag=%s",
             transports[0].fd >= 0 ? "yes" : "no",
             transports[1].fd >= 0 ? "yes" : "no");
    if (transports[0].fd < 0 && transports[1].fd < 0) {
        ESP_LOGW(TAG, "Web flasher guard unavailable: no command transport opened");
        vTaskDelete(NULL);
        return;
    }

    for (;;) {
        for (size_t index = 0; index < sizeof(transports) / sizeof(transports[0]); ++index) {
            web_flash_transport_t *transport = &transports[index];
            if (transport->fd >= 0 && web_flash_transport_received_command(transport)) {
                ESP_LOGI(TAG, "Web flasher requested display shutdown via %s",
                         transport->name);
                web_flash_sd_log("prepare_received", transport->name, ESP_OK, 0);
                TickType_t started = xTaskGetTickCount();
                esp_err_t ret = board_prepare_display_for_deep_sleep();
                TickType_t elapsed = xTaskGetTickCount() - started;
                web_flash_sd_log("prepare_complete", transport->name, ret, elapsed);
                if (ret != ESP_OK) {
                    ESP_LOGE(TAG, "Web flasher display shutdown failed (%s)",
                             esp_err_to_name(ret));
                } else {
                    ESP_LOGI(TAG,
                             "Web flasher display shutdown complete in %lu ms",
                             (unsigned long)(elapsed * portTICK_PERIOD_MS));
                }
                const char *response = ret == ESP_OK ? WEB_FLASH_PREPARE_ACK :
                                                       WEB_FLASH_PREPARE_ERROR;
                (void)write(STDOUT_FILENO, response, strlen(response));
                (void)fsync(STDOUT_FILENO);
                for (size_t close_index = 0;
                     close_index < sizeof(transports) / sizeof(transports[0]);
                     ++close_index) {
                    if (transports[close_index].fd > STDERR_FILENO) {
                        close(transports[close_index].fd);
                    }
                }
                vTaskDelete(NULL);
                return;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void background_init_task(void *arg)
{
    (void)arg;

    // RTC, storage, configuration, optional hardware, and network services are
    // deliberately off the first-frame path. Configuration is still published
    // before any consumer caches tuning or runtime GPIO descriptors.
    board_rtc_init();

    esp_err_t flashfs_ret = board_mount_flashfs();
    if (flashfs_ret != ESP_OK) {
        ESP_LOGW(TAG, "Internal flash filesystem not mounted (ret=%s) - continuing",
                 esp_err_to_name(flashfs_ret));
    }
    ESP_ERROR_CHECK(system_config_init());

    esp_err_t startup_volume_ret = app_tasks_prepare_startup_volume();
    if (startup_volume_ret != ESP_OK && startup_volume_ret != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "Initial physical volume unavailable (%s); using Device volume",
                 esp_err_to_name(startup_volume_ret));
    }

    esp_err_t startup_ret = app_startup_start(s_startup_animation_enabled);
    if (startup_ret != ESP_OK) {
        ESP_LOGW(TAG, "Startup animation task not started (%s)",
                 esp_err_to_name(startup_ret));
        for (uint8_t note = 0; note < 5; note++) {
            ui_event_t event = {
                .type = UI_EVENT_STARTUP_NOTE,
                .data.startup_note_index = note,
            };
            (void)ui_event_post(&event);
        }
    }

    esp_err_t diagnostic_ret = diagnostic_service_init();
    if (diagnostic_ret != ESP_OK) {
        ESP_LOGW(TAG, "Diagnostics unavailable (ret=%s) - continuing normally",
                 esp_err_to_name(diagnostic_ret));
    }

    esp_err_t sd_ret = board_mount_sdcard();
    if (sd_ret != ESP_OK) {
        ESP_LOGW(TAG, "TF card not mounted (ret=%s) - continuing without storage",
                 esp_err_to_name(sd_ret));
    } else {
        web_flash_sd_log("boot_ready", "startup", ESP_OK, 0);
    }

    ESP_ERROR_CHECK(board_init_morse_inputs());
    ESP_ERROR_CHECK(board_init_sleep_wake_button());

    esp_err_t battery_ret = board_init_battery_adc();
    if (battery_ret != ESP_OK) {
        ESP_LOGW(TAG, "Battery telemetry unavailable (ret=%s) - continuing",
                 esp_err_to_name(battery_ret));
    }

    const system_config_t *device_config = system_config_get();
    int can_bitrate = 0;
    int rs485_baud = 0;
#if CONFIG_USE_CAN
    const bool can_compiled = true;
    can_bitrate = CONFIG_CAN_BITRATE_BPS;
#else
    const bool can_compiled = false;
#endif
#if CONFIG_USE_RS485
    const bool rs485_compiled = true;
    rs485_baud = CONFIG_RS485_BAUD_RATE;
#else
    const bool rs485_compiled = false;
#endif
    if (device_config != NULL) {
        can_bitrate = device_config->operational.communications.can_bitrate;
        rs485_baud = device_config->operational.communications.rs485_baud;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_communications source=%s can_compiled=%s can_bitrate=%d rs485_compiled=%s rs485_baud=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_COMMUNICATIONS) ?
                 "spiflash" : "compiled",
             can_compiled ? "true" : "false", can_bitrate,
             rs485_compiled ? "true" : "false", rs485_baud);
#if CONFIG_USE_CAN
    esp_err_t can_ret = board_init_can(can_bitrate);
    if (can_ret != ESP_OK) {
        ESP_LOGW(TAG, "CAN/TWAI init failed (%s)", esp_err_to_name(can_ret));
    }
#endif
#if CONFIG_USE_RS485
    esp_err_t rs485_ret = board_init_rs485(rs485_baud);
    if (rs485_ret != ESP_OK) {
        ESP_LOGW(TAG, "RS485 init failed (%s)", esp_err_to_name(rs485_ret));
    }
#endif

    ESP_ERROR_CHECK(app_tasks_start());
    esp_err_t resume_ret = ui_resume_restore_after_startup();
    if (resume_ret != ESP_OK && resume_ret != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "Deep-sleep UI restore failed (%s); using main menu",
                 esp_err_to_name(resume_ret));
    }
    if (resume_ret != ESP_ERR_NOT_FOUND) {
        esp_err_t display_ret = board_finish_display_startup(backlight_policy_startup_percent(80));
        if (display_ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to reveal resumed UI (%s)",
                     esp_err_to_name(display_ret));
        }
        if (board_display_lock(2000)) {
            // The backlight was raised on the opaque black cover. Removing it
            // now reveals only the already-restored screen, never boot home.
            ui_app_set_resume_cover(false);
            board_display_unlock();
        } else {
            ESP_LOGE(TAG, "Failed to remove deep-sleep resume cover");
        }
    }
#if defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) && CONFIG_APP_DEVELOPMENT_SELF_TESTS
    // Development-only screen teardown self-test (#40). Needs the compile
    // gate, the diagnostics master and diagnostics.selfTests.screenTeardown.
    const system_config_t *self_test_config = system_config_get();
    if (self_test_config != NULL && self_test_config->diagnostics.enabled &&
        self_test_config->diagnostics.self_tests.screen_teardown) {
        if (board_display_lock(2000)) {
            ESP_LOGW(TAG, "Screen teardown self-test requested");
            ui_app_start_screen_teardown_selftest(100);
            board_display_unlock();
        } else {
            ESP_LOGE(TAG, "Screen teardown self-test not started: LVGL lock timeout");
        }
    }
    // Development-only audio mixer load test (#87). Needs the compile gate,
    // the diagnostics master and diagnostics.selfTests.mixerLoad.
    if (self_test_config != NULL && self_test_config->diagnostics.enabled &&
        self_test_config->diagnostics.self_tests.mixer_load) {
        esp_err_t mixer_load_ret = mixer_load_test_start();
        if (mixer_load_ret != ESP_OK) {
            ESP_LOGE(TAG, "Mixer load test not started (%s)",
                     esp_err_to_name(mixer_load_ret));
        }
    }
#endif
#if MORSESCOUT_POWER_TEST
    // Battery-calibration power test harness (test builds only). It does
    // nothing unless /sdcard/test-bench/power-test.json is present.
    esp_err_t power_test_ret = power_test_start();
    if (power_test_ret != ESP_OK) {
        ESP_LOGE(TAG, "Power test harness not started (%s)",
                 esp_err_to_name(power_test_ret));
    }
#endif // MORSESCOUT_POWER_TEST
#if MORSESCOUT_USB_LINK
    // Computer Link (Elecrow): the task only; TinyUSB starts on first enable.
    computer_link_register_effects();
    esp_err_t usb_link_ret = usb_link_start();
    if (usb_link_ret == ESP_OK) {
#if MORSESCOUT_ONLINE_ROOM
        morse_input_set_key_output_observer(key_output_fan_out, NULL);
#else
        morse_input_set_key_output_observer(usb_link_key_output, NULL);
#endif // MORSESCOUT_ONLINE_ROOM
        _Static_assert(USB_LINK_CONTACT_DIT == MORSE_INPUT_CONTACT_DIT &&
                       USB_LINK_CONTACT_DAH == MORSE_INPUT_CONTACT_DAH,
                       "Computer Link contact bits must match morse_input");
        morse_input_set_contacts_observer(usb_link_key_contacts, NULL);
    } else {
        ESP_LOGE(TAG, "Computer Link not started (%s)",
                 esp_err_to_name(usb_link_ret));
    }
#endif // MORSESCOUT_USB_LINK
#if MORSESCOUT_ONLINE_ROOM
    // The task only; it connects while Send Practice is open.
    esp_err_t online_room_ret = online_room_start();
    if (online_room_ret != ESP_OK) {
        ESP_LOGE(TAG, "Online Room not started (%s)",
                 esp_err_to_name(online_room_ret));
    }
#endif // MORSESCOUT_ONLINE_ROOM
    ESP_LOGI(TAG, "Background bring-up complete. All tasks running.");
    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "  %s", BOARD_DISPLAY_NAME);
    ESP_LOGI(TAG, "  ESP-IDF %s", esp_get_idf_version());
    ESP_LOGI(TAG, "============================================================");

    ESP_ERROR_CHECK(board_init_core());

#if CONFIG_PM_ENABLE
    const esp_pm_config_t pm_config = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 40,
        .light_sleep_enable = true,
    };
    ESP_ERROR_CHECK(esp_pm_configure(&pm_config));
    ESP_LOGI(TAG, "Power management enabled: CPU %d..%d MHz, light sleep on",
             pm_config.min_freq_mhz, pm_config.max_freq_mhz);
#endif

    backlight_policy_init();
    ESP_ERROR_CHECK(board_init_i2c());
    // An empty battery goes back to sleep before the display powers up, so a
    // brownout does not turn into a reset loop (SE-FR-017).
    app_tasks_battery_empty_start_check();

    uint64_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & (1ULL << ESP_SLEEP_WAKEUP_EXT1)) {
        ESP_LOGI(TAG, "Woke from EXT1 GPIO mask 0x%llx",
                 (unsigned long long)esp_sleep_get_ext1_wakeup_status());
    } else if (wake_causes != 0) {
        ESP_LOGI(TAG, "Woke from deep sleep, causes=0x%llx",
                 (unsigned long long)wake_causes);
    }
    ui_resume_prepare_boot();

    ESP_ERROR_CHECK(board_init_display_lvgl());
    BaseType_t web_flash_guard_created = xTaskCreate(
        web_flash_guard_task, "web_flash_guard", WEB_FLASH_GUARD_STACK, NULL,
        WEB_FLASH_GUARD_PRIORITY, NULL);
    if (web_flash_guard_created != pdPASS) {
        ESP_LOGW(TAG, "Web flasher guard task could not be started");
    }
    ESP_ERROR_CHECK(ui_events_init());

    const bool resume_pending = ui_resume_should_skip_startup_animation();
    const bool startup_animation_enabled =
        app_settings_load_startup_animation_enabled() &&
        !resume_pending;
    const app_settings_color_theme_t color_theme = app_settings_load_color_theme();
    app_copy_call_settings_t saved_copy_call;
    app_settings_load_copy_call(&saved_copy_call);
    const ui_copy_call_setup_t copy_call_setup = {
        .include_us = saved_copy_call.include_us,
        .include_canada = saved_copy_call.include_canada,
        .include_international = saved_copy_call.include_international,
        .show_country = saved_copy_call.show_country,
        .advanced_options = saved_copy_call.advanced_options,
        .us_weight = saved_copy_call.us_weight,
        .canada_weight = saved_copy_call.canada_weight,
        .international_weight = saved_copy_call.international_weight,
        .remembered_weight = {saved_copy_call.remembered_weight[0],
                              saved_copy_call.remembered_weight[1],
                              saved_copy_call.remembered_weight[2]},
        .locked_origin = saved_copy_call.locked_origin,
    };
    s_startup_animation_enabled = startup_animation_enabled;
    ESP_ERROR_CHECK(board_display_lock(1000) ? ESP_OK : ESP_ERR_TIMEOUT);
    ESP_ERROR_CHECK(ui_app_init(startup_animation_enabled, color_theme,
                                &copy_call_setup));
    if (resume_pending) {
        // Install before releasing the first UI lock, so the LVGL task never
        // has an opportunity to scan out the initially-created home screen.
        ui_app_set_resume_cover(true);
    }
    board_display_unlock();
    // On resume, keep the backlight at 0 until the retained screen has been
    // rebuilt. Otherwise the main screen loaded by ui_app_init() is visible
    // briefly before background initialization can restore the saved screen.
    if (!resume_pending) {
        ESP_ERROR_CHECK(board_finish_display_startup(backlight_policy_startup_percent(80)));
    }

    // UI queues and dispatch run throughout the animation. Touch is not
    // registered until the animation coordinator finishes.
    ESP_ERROR_CHECK(app_ui_tasks_start());

    esp_err_t audio_ret = board_init_audio();
    if (audio_ret != ESP_OK) {
        ESP_LOGW(TAG, "Audio init failed (ret=%s) - continuing without audio",
                 esp_err_to_name(audio_ret));
    } else if (startup_animation_enabled) {
        // The physical volume potentiometer is initialized by background
        // bring-up. Keep the codec muted until its first reading is applied.
        ESP_ERROR_CHECK(board_audio_set_volume(0));
    }
    esp_err_t morse_audio_ret = morse_audio_start();
    if (morse_audio_ret != ESP_OK) {
        ESP_LOGW(TAG, "Morse audio task not started (%s)",
                 esp_err_to_name(morse_audio_ret));
    }
    BaseType_t created = xTaskCreatePinnedToCore(
        background_init_task, "background_init", BACKGROUND_INIT_STACK, NULL,
        BACKGROUND_INIT_PRIORITY, NULL, 0);
    ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_LOGI(TAG, "Main screen visible; background bring-up started");
}
