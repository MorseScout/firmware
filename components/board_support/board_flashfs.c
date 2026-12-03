#include "board_support.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

static const char *TAG = "board_flashfs";

#define BOARD_FLASHFS_BASE_PATH "/spiflash"
#define BOARD_FLASHFS_PARTITION "storage"

static wl_handle_t s_wl_handle = WL_INVALID_HANDLE;

esp_err_t board_mount_flashfs(void)
{
    if (s_wl_handle != WL_INVALID_HANDLE) {
        return ESP_OK;
    }

    const esp_vfs_fat_mount_config_t mount_config = {
        .max_files = 8,
        .format_if_mount_failed = false,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
        .use_one_fat = false,
    };

    ESP_LOGI(TAG, "Mounting internal FAT filesystem partition '%s' at %s",
             BOARD_FLASHFS_PARTITION, BOARD_FLASHFS_BASE_PATH);

    esp_err_t ret = esp_vfs_fat_spiflash_mount_rw_wl(BOARD_FLASHFS_BASE_PATH,
                                                     BOARD_FLASHFS_PARTITION,
                                                     &mount_config,
                                                     &s_wl_handle);
    if (ret != ESP_OK) {
        s_wl_handle = WL_INVALID_HANDLE;
        ESP_LOGW(TAG, "Internal FAT filesystem mount failed (%s)",
                 esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Internal FAT filesystem mounted at %s", BOARD_FLASHFS_BASE_PATH);
    return ESP_OK;
}

esp_err_t board_unmount_flashfs(void)
{
    if (s_wl_handle == WL_INVALID_HANDLE) {
        return ESP_OK;
    }

    esp_err_t ret = esp_vfs_fat_spiflash_unmount_rw_wl(BOARD_FLASHFS_BASE_PATH,
                                                       s_wl_handle);
    if (ret == ESP_OK) {
        s_wl_handle = WL_INVALID_HANDLE;
        ESP_LOGI(TAG, "Internal FAT filesystem unmounted");
    } else {
        ESP_LOGE(TAG, "Internal FAT filesystem unmount failed (%s)",
                 esp_err_to_name(ret));
    }

    return ret;
}
