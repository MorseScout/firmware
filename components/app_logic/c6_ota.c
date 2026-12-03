#include "c6_ota.h"
#include "app_task_config.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_hosted.h"
#include "esp_hosted_api_types.h"
#include "esp_hosted_host_fw_ver.h"
#include "esp_hosted_ota.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *TAG = "c6_ota";

enum {
    C6_OTA_TASK_STACK = 8192,
    C6_OTA_TASK_PRIORITY = 3,
    // Old C6 firmware sizes its RPC rx buffer near the ~1.5 KB transport
    // MTU and silently drops larger requests (write RPC then times out).
    // Match the 1400-byte chunk the component's legacy OTA path uses.
    C6_OTA_CHUNK_SIZE = 1400,
    C6_OTA_PROGRESS_STEP = 64 * 1024,
};

// Drop the freshly built ESP-Hosted C6 image (network_adapter.bin) on the
// SD card under this name to trigger a one-shot co-processor upgrade at boot.
static const char *const s_fw_paths[] = {
    "/sdcard/c6_hosted.bin",
    "/spiflash/c6_hosted.bin",
};

/* Startup coordination flag, not an update-success result. app_tasks uses it
 * to defer normal Wi-Fi restoration because OTA and Wi-Fi initialization share
 * the ESP-Hosted transport. Preserve that boot ordering when adding callers. */
static bool s_started;

static void mark_applied(const char *path)
{
    char applied[64];
    snprintf(applied, sizeof(applied), "%s.applied", path);
    (void)remove(applied);
    if (rename(path, applied) == 0) {
        return;
    }
    // The trigger file must not survive, or the update re-runs (and
    // restarts the host) on every boot. Deleting loses the image copy but
    // breaks the loop; the OTA itself already succeeded.
    if (remove(path) == 0) {
        ESP_LOGW(TAG, "Could not rename %s; deleted it instead", path);
    } else {
        ESP_LOGE(TAG, "Could not rename or delete %s; the update will "
                 "re-run on every boot until the file is removed", path);
    }
}

// Purely informational: feature/config rebuilds share the stock version
// number, so a version match must NOT skip the flash (a same-version
// enterprise rebuild would silently never deploy). The factory firmware
// predates this RPC and times out (~5 s); that is fine too.
static void log_c6_version(void)
{
    esp_hosted_coprocessor_fwver_t ver = {0};
    if (esp_hosted_get_coprocessor_fwversion(&ver) != ESP_OK) {
        ESP_LOGW(TAG, "Co-processor does not report a version (old firmware)");
        return;
    }
    ESP_LOGI(TAG, "Co-processor firmware: %lu.%lu.%lu, host library: %d.%d.%d",
             (unsigned long)ver.major1, (unsigned long)ver.minor1,
             (unsigned long)ver.patch1,
             ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1,
             ESP_HOSTED_VERSION_PATCH_1);
}

static esp_err_t stream_image(FILE *file, long file_size)
{
    static uint8_t chunk[C6_OTA_CHUNK_SIZE];
    long sent = 0;
    long next_report = C6_OTA_PROGRESS_STEP;

    ESP_RETURN_ON_ERROR(esp_hosted_slave_ota_begin(), TAG, "OTA begin failed");

    size_t read_len;
    while ((read_len = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        ESP_RETURN_ON_ERROR(esp_hosted_slave_ota_write(chunk, (uint32_t)read_len),
                            TAG, "OTA write failed");
        sent += (long)read_len;
        if (sent >= next_report) {
            ESP_LOGI(TAG, "OTA progress: %ld/%ld KB", sent / 1024, file_size / 1024);
            next_report += C6_OTA_PROGRESS_STEP;
        }
    }
    if (ferror(file)) {
        ESP_LOGE(TAG, "Read error at offset %ld", sent);
        return ESP_FAIL;
    }
    if (sent != file_size) {
        ESP_LOGE(TAG, "Short read: %ld of %ld bytes", sent, file_size);
        return ESP_FAIL;
    }

    ESP_RETURN_ON_ERROR(esp_hosted_slave_ota_end(), TAG, "OTA end failed");
    return ESP_OK;
}

static void c6_ota_task(void *arg)
{
    const char *path = (const char *)arg;

    ESP_LOGW(TAG, "C6 co-processor update image found: %s", path);

    // Bring the SDIO transport up (the constructor only arms it; the link
    // comes up on demand). Blocks up to ~20 s while the C6 boots.
    if (esp_hosted_connect_to_slave() != ESP_OK) {
        ESP_LOGE(TAG, "Co-processor link did not come up; update skipped");
        goto out;
    }

    // The trigger file is an explicit request: always flash it, even when
    // the reported version matches (feature rebuilds keep the version).
    log_c6_version();

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Failed to open %s", path);
        goto out;
    }
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    ESP_LOGI(TAG, "Flashing %ld KB to the C6 over SDIO...", file_size / 1024);

    esp_err_t ret = stream_image(file, file_size);
    fclose(file);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Co-processor update FAILED (%s); old firmware remains active",
                 esp_err_to_name(ret));
        goto out;
    }

    // C6 firmware >= 2.6.0 needs an explicit activate; older ones apply the image
    // on their next reset and don't implement this RPC — tolerate failure.
    ret = esp_hosted_slave_ota_activate();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Activate RPC not supported (%s); image applies on co-processor reset",
                 esp_err_to_name(ret));
    }

    mark_applied(path);
    ESP_LOGW(TAG, "Co-processor update complete; restarting host to resync");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();

out:
    vTaskDelete(NULL);
}

bool c6_ota_update_started(void)
{
    return s_started;
}

esp_err_t c6_ota_check_and_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    const char *found = NULL;
    struct stat st;
    for (size_t i = 0; i < sizeof(s_fw_paths) / sizeof(s_fw_paths[0]); i++) {
        if (stat(s_fw_paths[i], &st) == 0 && st.st_size > 0) {
            found = s_fw_paths[i];
            break;
        }
    }
    if (found == NULL) {
        return ESP_OK;
    }

    BaseType_t created = xTaskCreatePinnedToCore(c6_ota_task, "c6_ota",
                                                 C6_OTA_TASK_STACK,
                                                 (void *)found,
                                                 C6_OTA_TASK_PRIORITY, NULL,
                                                 APP_TASK_CORE_APP);
    ESP_RETURN_ON_FALSE(created == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "failed to create c6_ota task");
    s_started = true;
    return ESP_OK;
}
