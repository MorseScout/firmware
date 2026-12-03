#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "esp_err.h"
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"

static const char *TAG = "board_sd";

#ifndef CONFIG_BSP_SD_MOUNT_POINT
#define CONFIG_BSP_SD_MOUNT_POINT "/sdcard"
#endif

static sdmmc_card_t *s_card;

// One lock for the shared SDMMC controller (board_support.h).
static portMUX_TYPE s_sdmmc_lock_init = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_sdmmc_lock_buffer;
static SemaphoreHandle_t s_sdmmc_lock;

bool board_sdmmc_lock(uint32_t timeout_ms)
{
    if (s_sdmmc_lock == NULL) {
        portENTER_CRITICAL(&s_sdmmc_lock_init);
        if (s_sdmmc_lock == NULL) {
            s_sdmmc_lock = xSemaphoreCreateRecursiveMutexStatic(&s_sdmmc_lock_buffer);
        }
        portEXIT_CRITICAL(&s_sdmmc_lock_init);
    }
    return xSemaphoreTakeRecursive(s_sdmmc_lock, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void board_sdmmc_unlock(void)
{
    if (s_sdmmc_lock != NULL) (void)xSemaphoreGiveRecursive(s_sdmmc_lock);
}
bool board_sdcard_present(void) { return s_card != NULL; }
static sd_pwr_ctrl_handle_t s_pwr_ctrl;

// ESP-Hosted claims the P4's single SDMMC controller for the C6 Wi-Fi link
// (SDIO slot 1) from a boot-time constructor, so sdmmc_host_init() here always
// finds it taken (ESP_ERR_NOT_FOUND). The legacy driver shares one controller
// across both slots: treat "already created" as success and manage only our
// TF-card slot 0. bsp_sdcard_mount() cannot do this, hence the local mount.
static esp_err_t sd_host_init_shared(void)
{
    // The create attempt is expected to fail while ESP-Hosted owns the
    // controller; silence the driver's error logs for this one probe.
    esp_log_level_t sd_host_level = esp_log_level_get("SD_HOST");
    esp_log_level_t periph_level = esp_log_level_get("sdmmc_periph");
    esp_log_level_set("SD_HOST", ESP_LOG_NONE);
    esp_log_level_set("sdmmc_periph", ESP_LOG_NONE);

    esp_err_t ret = sdmmc_host_init();

    esp_log_level_set("SD_HOST", sd_host_level);
    esp_log_level_set("sdmmc_periph", periph_level);

    if (ret == ESP_ERR_NOT_FOUND || ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "SDMMC controller already up (ESP-Hosted); sharing it");
        return ESP_OK;
    }
    return ret;
}

esp_err_t board_mount_sdcard(void)
{
    ESP_LOGI(TAG, "Mounting TF card (SDMMC 4-bit, D0-D3=GPIO39-42, CLK=GPIO43, CMD=GPIO44) at %s",
             CONFIG_BSP_SD_MOUNT_POINT);

    const esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        // Mounting removable media must never destroy user data. Formatting
        // belongs on the host, using the SD Association formatter.
        .format_if_mount_failed = false,
        // UI, configuration, networking, and diagnostic captures may access
        // the card concurrently. Keep enough VFS slots for a capture without
        // displacing long-lived readers owned by another subsystem.
        .max_files = 12,
        .allocation_unit_size = 64 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    host.init = &sd_host_init_shared;
    // On unmount remove only slot 0; the controller stays with ESP-Hosted.
    host.flags |= SDMMC_HOST_FLAG_DEINIT_ARG;
    host.deinit_p = &sdmmc_host_deinit_slot;

    // The WaveShare TF-card rail is supplied by the ESP32-P4's on-chip LDO4.
    // Keep the controller for the lifetime of the mount so the mount helper
    // can power and initialize the card before issuing SD protocol commands.
    if (s_pwr_ctrl == NULL) {
        const sd_pwr_ctrl_ldo_config_t ldo_config = {
            .ldo_chan_id = 4,
        };
        esp_err_t ldo_ret = sd_pwr_ctrl_new_on_chip_ldo(&ldo_config, &s_pwr_ctrl);
        if (ldo_ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create SD LDO4 power control (%s)",
                     esp_err_to_name(ldo_ret));
            return ldo_ret;
        }
    }
    host.pwr_ctrl_handle = s_pwr_ctrl;

    const sdmmc_slot_config_t slot_config = {
        // Slot 0 uses the fixed SDMMC IOMUX pins GPIO39-44 on this board.
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
        .flags = 0,
    };

    esp_err_t ret = esp_vfs_fat_sdmmc_mount(CONFIG_BSP_SD_MOUNT_POINT, &host,
                                            &slot_config, &mount_config, &s_card);
    if (ret != ESP_OK) {
        switch (ret) {
        case ESP_FAIL:
            ESP_LOGE(TAG, "SD mount failed: FAT/exFAT filesystem is unsupported or damaged");
            break;
        case ESP_ERR_INVALID_STATE:
            ESP_LOGE(TAG, "SD mount failed: already mounted");
            break;
        default:
            ESP_LOGE(TAG, "SD mount failed (%s) - check card insertion, format, and 1 kOhm series resistors",
                     esp_err_to_name(ret));
            break;
        }
        return ret;
    }

    ESP_LOGI(TAG, "TF card mounted at %s", CONFIG_BSP_SD_MOUNT_POINT);
    ESP_LOGI(TAG, "LVGL asset path active: S:/ -> %s/", CONFIG_BSP_SD_MOUNT_POINT);
    return ESP_OK;
}

esp_err_t board_unmount_sdcard(void)
{
    if (s_card == NULL) return ESP_OK;
    ESP_LOGI(TAG, "Unmounting TF card");
    esp_err_t ret = esp_vfs_fat_sdcard_unmount(CONFIG_BSP_SD_MOUNT_POINT, s_card);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SD unmount failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    s_card = NULL;
    return ESP_OK;
}
