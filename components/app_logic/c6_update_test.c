// Temporary acceptance controls. This translation unit is absent from normal builds.
#include "c6_update_test.h"
#include "c6_firmware.h"
#include "ui_app.h"
#include "cJSON.h"
#include "esp_log.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>

static bool s_loaded, s_force_mismatch;
static uint8_t s_fail_percent;
static char s_campaign[32];
static const char *TAG = "c6_test";

static void load_controls(void)
{
    if (s_loaded) return;
    s_loaded = true;
    ESP_LOGW(TAG, "TEST BUILD: SD-card C6 acceptance controls enabled");
    FILE *file = fopen("/sdcard/c6_update_test.json", "rb");
    if (!file) return;
    char buffer[513];
    size_t size = fread(buffer, 1, sizeof(buffer), file);
    bool bad_read = ferror(file) || size == sizeof(buffer);
    fclose(file);
    if (bad_read) { ESP_LOGE(TAG, "Invalid/oversized control file; controls disabled"); return; }
    buffer[size] = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(buffer, size + 1, NULL, true);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); ESP_LOGE(TAG, "Invalid JSON; controls disabled"); return; }
    const cJSON *campaign = cJSON_GetObjectItemCaseSensitive(root, "campaign");
    const cJSON *force = cJSON_GetObjectItemCaseSensitive(root, "force_mismatch");
    const cJSON *fail = cJSON_GetObjectItemCaseSensitive(root, "fail_after_percent");
    bool valid = cJSON_IsString(campaign) && campaign->valuestring[0] &&
        strlen(campaign->valuestring) < sizeof(s_campaign) && cJSON_IsBool(force) &&
        cJSON_IsNumber(fail) && fail->valuedouble == fail->valueint &&
        fail->valueint >= 0 && fail->valueint <= 90 && !(cJSON_IsTrue(force) && fail->valueint);
    if (valid) {
        for (const char *p = campaign->valuestring; *p; p++) {
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                  (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) valid = false;
        }
    }
    if (valid) {
        snprintf(s_campaign, sizeof(s_campaign), "%s", campaign->valuestring);
        s_force_mismatch = cJSON_IsTrue(force);
        s_fail_percent = fail->valueint;
        ESP_LOGW(TAG, "campaign=%s force_mismatch=%d fail_after_percent=%u (one-shot per release pair)",
                 s_campaign, s_force_mismatch, s_fail_percent);
    } else ESP_LOGE(TAG, "Invalid control values; controls disabled");
    cJSON_Delete(root);
}

bool c6_update_test_force_mismatch(void)
{
    load_controls();
    return s_force_mismatch;
}

esp_err_t c6_update_test_transfer_result(uint8_t percent)
{
    load_controls();
    if (!s_fail_percent || percent < s_fail_percent) return ESP_OK;
    // Persist consumption BEFORE reporting the injected failure. A restart or
    // reinstall of the same pair must not re-arm a recovery failure loop.
    char token[160], consumed[160] = {0};
    snprintf(token, sizeof(token), "%s/%s/%s", ui_app_firmware_version(),
             c6_firmware_image_sha256(), s_campaign);
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)token; *p; p++) hash = (hash ^ *p) * 16777619u;
    char key[15];
    snprintf(key, sizeof(key), "f_%08x", (unsigned)hash);
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("c6_test", NVS_READWRITE, &handle);
    if (ret != ESP_OK) return ret;
    size_t size = sizeof(consumed);
    ret = nvs_get_str(handle, key, consumed, &size);
    if (ret == ESP_OK && strcmp(token, consumed) == 0) {
        nvs_close(handle); return ESP_OK;
    }
    // A hash collision is a test configuration error, never permission to
    // overwrite another pair's consumed marker and re-arm its fault.
    if (ret == ESP_OK) { nvs_close(handle); return ESP_ERR_INVALID_STATE; }
    if (ret != ESP_OK && ret != ESP_ERR_NVS_NOT_FOUND) { nvs_close(handle); return ret; }
    ret = nvs_set_str(handle, key, token);
    if (ret == ESP_OK) ret = nvs_commit(handle);
    nvs_close(handle);
    if (ret != ESP_OK) return ret;
    ESP_LOGW(TAG, "INJECTED transfer failure after %u%% acknowledged; one-shot consumed", percent);
    return ESP_ERR_TIMEOUT;
}
