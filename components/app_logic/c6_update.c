#include "c6_update.h"
#include "c6_update_test.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_system.h"
#include "ui_app.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_APP_BOARD_ELECROW
#include "esp_hosted.h"
#include "esp_hosted_ota.h"
#include "psa/crypto.h"
#endif

static atomic_bool s_busy;
static atomic_bool s_verified;
static bool s_loaded, s_storage_ok, s_dirty_session;
static ui_c6_status_t s_status;
// One atomic blob per transition; no percentage writes or raw credentials.
typedef struct {
    uint32_t schema;
    char p4[64], image_hash[65], required[32], observed[32];
    uint32_t attempts;
    uint32_t phase;
    int32_t error;
    uint32_t last_result;
    int32_t last_error;
    uint8_t mismatch_dismissals, recovery_dismissals;
    bool success_ack, retry_screen;
} c6_record_t;
static c6_record_t s_record;
static const char *TAG = "c6_update";

bool c6_update_reserve(void) { bool expected = false; return atomic_compare_exchange_strong(&s_busy, &expected, true); }
void c6_update_release(void) { atomic_store(&s_busy, false); }
bool c6_update_busy(void) { return atomic_load(&s_busy); }
bool c6_update_enterprise_allowed(void)
{
#if CONFIG_APP_BOARD_ELECROW
    return atomic_load(&s_verified) && !c6_update_busy();
#else
    return true;
#endif
}

static esp_err_t store(void)
{
    if (s_record.schema != 1) return ESP_ERR_INVALID_STATE;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("c6_update", NVS_READWRITE, &handle);
    if (ret != ESP_OK) return ret;
    ret = nvs_set_blob(handle, "current", &s_record, sizeof(s_record));
    if (ret == ESP_OK) ret = nvs_commit(handle);
    nvs_close(handle);
    s_storage_ok = ret == ESP_OK;
    return ret;
}

static void load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("c6_update", NVS_READWRITE, &handle);
    if (ret != ESP_OK) return;
    size_t size = sizeof(s_record);
    ret = nvs_get_blob(handle, "current", &s_record, &size);
    if (ret != ESP_OK && ret != ESP_ERR_NVS_NOT_FOUND) { nvs_close(handle); return; }
    if (ret == ESP_OK && (size != sizeof(s_record) || s_record.schema != 1)) {
        nvs_close(handle); return;
    }
    // Stored strings are compared with bounds even if storage is damaged.
    s_record.p4[sizeof(s_record.p4)-1] = 0;
    s_record.image_hash[sizeof(s_record.image_hash)-1] = 0;
    if (strcmp(s_record.p4, ui_app_firmware_version()) ||
        strcmp(s_record.image_hash, c6_firmware_image_sha256())) {
        if (ret == ESP_OK) {
            ret = nvs_set_blob(handle, "previous", &s_record, sizeof(s_record));
            if (ret == ESP_OK) ret = nvs_commit(handle);
            if (ret != ESP_OK) { nvs_close(handle); return; }
        }
        memset(&s_record, 0, sizeof(s_record));
        s_record.schema = 1;
        snprintf(s_record.p4, sizeof(s_record.p4), "%s", ui_app_firmware_version());
        snprintf(s_record.image_hash, sizeof(s_record.image_hash), "%s", c6_firmware_image_sha256());
        snprintf(s_record.required, sizeof(s_record.required), "%s", c6_firmware_required_version());
    }
    nvs_close(handle);
    s_storage_ok = true;
}

static void publish(ui_c6_phase_t phase, const char *message)
{
    s_status.phase = phase;
    s_status.busy = c6_update_busy();
    s_status.verified = atomic_load(&s_verified);
    s_status.reset_before_retry = s_dirty_session;
    snprintf(s_status.message, sizeof(s_status.message), "%s", message);
    ui_event_t event = {.type = UI_EVENT_C6_UPDATE, .data.c6_update = s_status};
    // Progress is best effort; terminal states must survive a temporary full queue.
    for (int i = 0; i < (phase == UI_C6_WRITING ? 1 : 20); i++) {
        if (ui_event_post(&event) == ESP_OK) return;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "C6 status queue full (phase %d)", phase);
}

static void failed(esp_err_t error, const char *message)
{
    ESP_LOGE(TAG, "%s (%s)", message, esp_err_to_name(error));
    s_record.phase = UI_C6_FAILED;
    s_record.error = error;
    s_record.last_result = UI_C6_FAILED;
    s_record.last_error = error;
    s_record.success_ack = false;
    s_status.issue = true;
    s_status.recovery_prompt = true;
    s_status.automatic_prompt = false;
    (void)store();
    c6_update_release();
    char text[160];
    snprintf(text, sizeof(text), "%s\nError: %s. Retry or tap Continue.", message, esp_err_to_name(error));
    publish(UI_C6_FAILED, text);
}

void c6_update_abort(esp_err_t error, const char *message)
{
    load();
    failed(error, message);
}

void c6_update_observe(const c6_firmware_identity_t *identity, esp_err_t error)
{
    load();
    bool simulated_mismatch = c6_update_test_force_mismatch();
    bool matches = identity->identity == C6_IDENTITY_MATCH && !simulated_mismatch;
    atomic_store(&s_verified, matches);
    snprintf(s_status.installed, sizeof(s_status.installed), "%s", simulated_mismatch ?
             "TEST: SIMULATED MISMATCH" : identity->version[0] ? identity->version : "NOT RECOGNIZED");
    snprintf(s_status.required, sizeof(s_status.required), "%s", c6_firmware_required_version());
    snprintf(s_record.observed, sizeof(s_record.observed), "%s", identity->version);
    bool unfinished = s_record.phase == UI_C6_PREPARING || s_record.phase == UI_C6_WRITING || s_record.phase == UI_C6_VERIFY_PENDING;
    bool issue = unfinished || s_record.phase == UI_C6_FAILED;
    esp_reset_reason_t reason = esp_reset_reason();
    bool cold = reason == ESP_RST_POWERON || reason == ESP_RST_EXT;
    s_status.issue = !matches && issue;
    s_status.recovery_prompt = issue;
    if (matches) {
        if (unfinished || issue) s_record.success_ack = true;
        if (unfinished) {
            s_record.last_result = UI_C6_SUCCESS;
            s_record.last_error = ESP_OK;
        }
        // A separate last-result field preserves a failed attempt when an
        // independent installation resolves the current issue.
        s_record.phase = UI_C6_SUCCESS;
        s_record.mismatch_dismissals = s_record.recovery_dismissals = 0;
        s_status.automatic_prompt = s_record.success_ack;
        s_record.retry_screen = false;
        if (s_storage_ok) (void)store();
        publish(UI_C6_SUCCESS, "C6 firmware verified.\nTap Continue to return to the main menu.");
    } else {
        s_status.automatic_prompt = s_record.retry_screen ||
            (cold && (issue ? s_record.recovery_dismissals < 2 :
                identity->identity != C6_IDENTITY_UNAVAILABLE && s_record.mismatch_dismissals < 2));
        s_record.retry_screen = false;
        if (issue) {
            s_record.phase = UI_C6_FAILED;
            if (unfinished) {
                s_record.error = error == ESP_OK ? ESP_ERR_INVALID_STATE : error;
                s_record.last_result = UI_C6_FAILED;
                s_record.last_error = s_record.error;
            }
        }
        if (s_storage_ok) (void)store();
        publish(identity->identity == C6_IDENTITY_UNAVAILABLE ? UI_C6_UNAVAILABLE : issue ? UI_C6_FAILED : UI_C6_OFFER,
                identity->identity == C6_IDENTITY_UNAVAILABLE ? "C6 unavailable. Check the connection, then Retry." :
                issue ? "Previous update was not verified.\nRetry the complete update, or Continue." :
                "The required C6 firmware is not installed.\nConnect USB power before updating.");
    }
}

void c6_update_execute(c6_update_command_t command)
{
    load();
    if (command == C6_UPDATE_DISMISS_MISMATCH || command == C6_UPDATE_DISMISS_RECOVERY || command == C6_UPDATE_ACK_SUCCESS) {
        if (command == C6_UPDATE_DISMISS_MISMATCH && s_record.mismatch_dismissals < 2) s_record.mismatch_dismissals++;
        if (command == C6_UPDATE_DISMISS_RECOVERY && s_record.recovery_dismissals < 2) s_record.recovery_dismissals++;
        if (command == C6_UPDATE_ACK_SUCCESS) s_record.success_ack = false;
        if (store() != ESP_OK) ESP_LOGE(TAG, "Could not persist C6 dismissal");
        return;
    }
    if (command == C6_UPDATE_RESET_RETRY) {
        s_record.retry_screen = true;
        if (!s_storage_ok || store() != ESP_OK) { failed(ESP_FAIL, "Cannot save retry state."); return; }
        publish(UI_C6_PREPARING, "Restarting to prepare a clean C6 session...");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    }
#if CONFIG_APP_BOARD_ELECROW
    if (command != C6_UPDATE_INSTALL) return;
    if (!c6_update_busy()) { failed(ESP_ERR_INVALID_STATE, "Update ownership was not acquired."); return; }
    if (c6_update_test_force_mismatch()) {
        failed(ESP_ERR_INVALID_STATE, "TEST mismatch mode blocks firmware writes. Remove the control file and restart."); return;
    }
    if (!s_storage_ok) { failed(ESP_FAIL, "Update history could not be saved."); return; }
    const uint8_t *image;
    size_t size;
    if (!c6_firmware_bundle(&image, &size)) { failed(ESP_ERR_INVALID_SIZE, "Bundled image is invalid."); return; }
    uint8_t digest[32] = {0};
    char hex[65];
    size_t digest_size = 0;
    psa_status_t hash_ret = psa_crypto_init();
    if (hash_ret == PSA_SUCCESS) hash_ret = psa_hash_compute(PSA_ALG_SHA_256,
        image, size, digest, sizeof(digest), &digest_size);
    esp_err_t ret = hash_ret == PSA_SUCCESS && digest_size == sizeof(digest) ? ESP_OK : ESP_FAIL;
    for (size_t i = 0; i < 32; i++) snprintf(hex + i*2, 3, "%02x", digest[i]);
    if (ret != ESP_OK || strcmp(hex, c6_firmware_image_sha256())) { failed(ESP_ERR_INVALID_CRC, "Bundled image checksum failed."); return; }
    s_status.automatic_prompt = false;
    s_status.percent = 0;
    s_record.phase = UI_C6_PREPARING;
    s_record.attempts++;
    s_record.error = 0;
    if (store() != ESP_OK) { failed(ESP_FAIL, "Cannot save update state."); return; }
    publish(UI_C6_PREPARING, "Connecting to C6...");
    ret = esp_hosted_connect_to_slave();
    if (ret != ESP_OK) { failed(ret, "C6 connection failed."); return; }
    c6_firmware_identity_t live;
    ret = c6_firmware_read_identity(&live);
    if (ret != ESP_OK || live.identity == C6_IDENTITY_UNAVAILABLE) { failed(ret == ESP_OK ? ESP_ERR_INVALID_RESPONSE : ret, "C6 identity is unavailable."); return; }
    if (live.identity == C6_IDENTITY_MATCH) { c6_update_release(); c6_update_observe(&live, ESP_OK); return; }
    // Only an explicitly versioned legacy peer may skip activation. Unknown
    // factory versions are not a reason to ignore a failed activate RPC.
    esp_hosted_coprocessor_fwver_t version = {0};
    bool legacy_activate = esp_hosted_get_coprocessor_fwversion(&version) == ESP_OK && version.major1 > 0 &&
        (version.major1 < 2 || (version.major1 == 2 && version.minor1 < 6));
    s_record.phase = UI_C6_WRITING;
    if (store() != ESP_OK) { failed(ESP_FAIL, "Cannot save transfer state."); return; }
    s_dirty_session = true;
    atomic_store(&s_verified, false);
    ret = esp_hosted_slave_ota_begin();
    if (ret != ESP_OK) { failed(ret, "Could not begin C6 update."); return; }
    uint8_t chunk[1400];
    for (size_t offset = 0; offset < size;) {
        size_t length = size - offset < sizeof(chunk) ? size - offset : sizeof(chunk);
        memcpy(chunk, image + offset, length);
        ret = esp_hosted_slave_ota_write(chunk, length);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "C6 write failed at byte %u; chunk will not be resent", (unsigned)offset);
            failed(ret, "C6 transfer failed."); return;
        }
        offset += length;
        uint8_t percent = (offset * 100) / size;
        ret = c6_update_test_transfer_result(percent);
        if (ret != ESP_OK) { failed(ret, "TEST: controlled transfer failure."); return; }
        if (percent != s_status.percent) { s_status.percent = percent; publish(UI_C6_WRITING, "Installing C6 firmware..."); }
    }
    ret = esp_hosted_slave_ota_end();
    if (ret != ESP_OK) { failed(ret, "C6 image validation failed."); return; }
    s_record.phase = UI_C6_VERIFY_PENDING;
    s_record.success_ack = true;
    if (store() != ESP_OK) { failed(ESP_FAIL, "Cannot save verification state."); return; }
    publish(UI_C6_VERIFY_PENDING, "Restarting, then verifying C6 firmware...");
    ESP_LOGI(TAG, "Transfer validated; restarting for live C6 identity verification");
    if (!legacy_activate) {
        ret = esp_hosted_slave_ota_activate();
        if (ret != ESP_OK) { failed(ret, "C6 activation failed."); return; }
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
#else
    c6_update_release();
#endif
}
