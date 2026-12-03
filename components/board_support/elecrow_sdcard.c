#include "board_support.h"
#include "board_pins.h"
#include "esp_log.h"
#include "driver/sdmmc_host.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG="elecrow_sd";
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
static esp_err_t shared_host_init(void)
{
    esp_log_level_t host=esp_log_level_get("SD_HOST"),periph=esp_log_level_get("sdmmc_periph");
    esp_log_level_set("SD_HOST",ESP_LOG_NONE);esp_log_level_set("sdmmc_periph",ESP_LOG_NONE);
    esp_err_t ret=sdmmc_host_init();
    esp_log_level_set("SD_HOST",host);esp_log_level_set("sdmmc_periph",periph);
    return (ret==ESP_ERR_NOT_FOUND||ret==ESP_ERR_INVALID_STATE)?ESP_OK:ret;
}
esp_err_t board_mount_sdcard(void)
{
    // Mounting removable media must never destroy user data. Formatting
    // belongs on the host, using the SD Association formatter.
    const esp_vfs_fat_sdmmc_mount_config_t mount={.format_if_mount_failed=false,
        .max_files=12,.allocation_unit_size=64*1024};
    sdmmc_host_t host=SDMMC_HOST_DEFAULT();host.slot=SDMMC_HOST_SLOT_0;
    host.max_freq_khz=10000;host.init=&shared_host_init;
    host.flags|=SDMMC_HOST_FLAG_DEINIT_ARG;host.deinit_p=&sdmmc_host_deinit_slot;
    host.io_voltage=3.3f;host.pwr_ctrl_handle=NULL;
    sdmmc_slot_config_t slot=SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk=BOARD_SD_CLK_GPIO;slot.cmd=BOARD_SD_CMD_GPIO;slot.d0=BOARD_SD_D0_GPIO;
    slot.width=1;slot.flags|=SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_err_t ret=esp_vfs_fat_sdmmc_mount(CONFIG_BSP_SD_MOUNT_POINT,&host,&slot,&mount,&s_card);
    if(ret!=ESP_OK)ESP_LOGE(TAG,"SD mount failed (%s)",esp_err_to_name(ret));
    return ret;
}
esp_err_t board_unmount_sdcard(void)
{
    if(!s_card)return ESP_OK;
    esp_err_t ret=esp_vfs_fat_sdcard_unmount(CONFIG_BSP_SD_MOUNT_POINT,s_card);
    if(ret==ESP_OK)s_card=NULL;
    return ret;
}
