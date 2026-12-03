#include "wifi_cert_probe.h"

#include "diagnostic_service.h"

#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>

static const char *TAG = "wifi_probe";

// A monotonic attempt id. Correlates a pushed result with the probe that asked
// for it; a stale result from an abandoned attempt is discarded, never shown.
static uint32_t s_next_attempt = 1;

// The most recent result the C6 pushed, guarded by s_lock because it is written
// from the ESP-Hosted RPC callback task and read from the Wi-Fi worker.
static SemaphoreHandle_t s_lock;
static s5_cert_result_t s_result;
static bool s_have_result;
static bool s_registered;

// Runs in the ESP-Hosted RPC-callback task, not the Wi-Fi worker. Keep it to a
// bounded copy under the lock.
static void result_cb(uint32_t msg_id, const uint8_t *data, size_t len,
                      void *ctx)
{
    (void)msg_id;
    (void)ctx;
    if (data == NULL || len < sizeof(s5_cert_result_t)) {
        ESP_LOGW(TAG, "malformed probe result (%u bytes)", (unsigned)len);
        return;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    memcpy(&s_result, data, sizeof(s_result)); // payload may be unaligned
    s_have_result = true;
    uint32_t attempt_id = s_result.attempt_id;
    uint8_t available = s_result.available;
    xSemaphoreGive(s_lock);
    diagnostic_network_certificate_state(
        DIAGNOSTIC_CERT_PROBE_RESULT_AVAILABLE, attempt_id,
        (uint32_t)esp_timer_get_time());
    ESP_LOGI(TAG, "probe result received (attempt %u, available %u)",
             (unsigned)attempt_id, (unsigned)available);
}

static esp_err_t send_cmd(s5_cert_op_t op, uint32_t attempt_id,
                          const uint8_t *pin)
{
    if (!s_registered) {
        // The channel exists on the deployed C6 (custom-RPC is default-on),
        // but if init never ran the caller is out of sequence.
        return ESP_ERR_INVALID_STATE;
    }
    s5_cert_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.op = (uint8_t)op;
    cmd.attempt_id = attempt_id;
    if (pin != NULL) {
        memcpy(cmd.pin, pin, S5_CERT_SHA256_LEN);
    }
    esp_err_t ret = esp_hosted_send_custom_data(S5_MSG_CERT_CMD,
                                                (const uint8_t *)&cmd,
                                                sizeof(cmd));
    memset(&cmd, 0, sizeof(cmd));
    // A bare ESP_FAIL here is the ESP-Hosted transport-down fingerprint, not a
    // probe error — the C6 may need the Stage 5 co-processor update.
    if (ret != ESP_OK) {
        diagnostic_network_certificate_state(
            DIAGNOSTIC_CERT_PROBE_ERROR, attempt_id,
            (uint32_t)esp_timer_get_time());
        ESP_LOGW(TAG, "custom RPC op %d failed (%s)", (int)op,
                 esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t wifi_cert_probe_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_registered) {
        return ESP_OK;
    }
    esp_err_t ret = esp_hosted_register_custom_callback(S5_MSG_CERT_RESULT,
                                                        result_cb, NULL);
    if (ret != ESP_OK) {
        // On a C6 without the Stage 5 update this may fail; the connect path
        // then reports "Requires co-processor update" rather than hanging.
        ESP_LOGW(TAG, "probe result callback not registered (%s)",
                 esp_err_to_name(ret));
        return ret;
    }
    s_registered = true;
    diagnostic_network_certificate_state(DIAGNOSTIC_CERT_PROBE_READY, 0,
                                         (uint32_t)esp_timer_get_time());
    ESP_LOGI(TAG, "certificate probe ready");
    return ESP_OK;
}

esp_err_t wifi_cert_probe_arm(uint32_t *out_attempt_id)
{
    if (out_attempt_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t id;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    id = s_next_attempt++;
    if (s_next_attempt == 0) {
        s_next_attempt = 1; // never hand out 0; keeps "unset" distinguishable
    }
    // A new probe supersedes any earlier captured result.
    s_have_result = false;
    memset(&s_result, 0, sizeof(s_result));
    xSemaphoreGive(s_lock);

    esp_err_t ret = send_cmd(S5_CERT_OP_PROBE_START, id, NULL);
    if (ret == ESP_OK) {
        *out_attempt_id = id;
        diagnostic_network_certificate_state(DIAGNOSTIC_CERT_PROBE_ARMED, id,
                                             (uint32_t)esp_timer_get_time());
    }
    return ret;
}

esp_err_t wifi_cert_probe_request_result(uint32_t attempt_id)
{
    return send_cmd(S5_CERT_OP_PROBE_GET, attempt_id, NULL);
}

bool wifi_cert_probe_result_ready(uint32_t attempt_id)
{
    bool ready = false;
    if (s_lock != NULL && xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        ready = s_have_result && s_result.attempt_id == attempt_id;
        xSemaphoreGive(s_lock);
    }
    return ready;
}

esp_err_t wifi_cert_probe_get(uint32_t attempt_id, s5_cert_result_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = ESP_ERR_NOT_FOUND;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    // Only hand back a result that belongs to THIS attempt: a late push from an
    // abandoned probe must never be shown for a different network.
    if (s_have_result && s_result.attempt_id == attempt_id) {
        memcpy(out, &s_result, sizeof(*out));
        ret = ESP_OK;
    }
    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t wifi_cert_probe_clear(void)
{
    diagnostic_network_certificate_state(DIAGNOSTIC_CERT_PROBE_CLEARED, 0,
                                         (uint32_t)esp_timer_get_time());
    if (s_lock != NULL && xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_have_result = false;
        memset(&s_result, 0, sizeof(s_result));
        xSemaphoreGive(s_lock);
    }
    return send_cmd(S5_CERT_OP_PROBE_CLEAR, 0, NULL);
}

esp_err_t wifi_cert_pin_set(const uint8_t sha256[S5_CERT_SHA256_LEN])
{
    if (sha256 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return send_cmd(S5_CERT_OP_PIN_SET, 0, sha256);
}

esp_err_t wifi_cert_pin_clear(void)
{
    return send_cmd(S5_CERT_OP_PIN_CLEAR, 0, NULL);
}
