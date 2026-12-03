#include "wifi_manager.h"
#include "battery_diagnostic.h"
#include "board_support.h"
#include "c6_firmware.h"
#include "esp_hosted.h"
#include "app_task_config.h"
#include "ui_events.h"
#include "wifi_credentials.h"
#include "wifi_cert_probe.h"
#include "wifi_pkcs12_import.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_eap_client.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_hosted_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "diagnostic_service.h"
#include "system_config.h"
#include "time_sync.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/x509_crt.h"
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *TAG = "wifi_manager";

enum {
    WIFI_CMD_QUEUE_LEN = 8,
    // 6144 was enough through Stage 4. Stage 5 runs a PKCS#12 parser on this
    // task, over hostile SD-card input, through a call chain that reaches into
    // wolfCrypt. The big wolfSSL structs are heap-allocated deliberately
    // (RsaKey alone is ~6.2 KB — see key_size_bits), but this path is the one
    // place where an overflow is both plausible and attacker-influenced, so it
    // gets margin rather than a tight fit. Costs 2 KB of internal RAM.
    WIFI_TASK_STACK = 8192,
    WIFI_TASK_PRIORITY = 3,
    WIFI_CMD_SEND_TIMEOUT_MS = 100,
    WIFI_RSSI_STRONG_THRESHOLD_DBM = -64,
    WIFI_RSSI_MEDIUM_THRESHOLD_DBM = -79,
    // Covers association + 4-way handshake + DHCP on a congested AP.
    WIFI_CONNECT_TIMEOUT_MS = 20000,
    // Enterprise attempts get a longer window: the PEAP exchange stalls on
    // the RADIUS server's backend (hardware-observed: FreeRADIUS opening a
    // cold LDAPS pool to the domain controllers mid-EAP blew the 20 s
    // budget; the immediate retry on warm connections took ~2 s).
    WIFI_CONNECT_TIMEOUT_PEAP_MS = 30000,
    // A user-entered enterprise profile gets a few chances to ride out the
    // same association/EAP timing failures tolerated by saved-profile
    // reconnect. This is the total attempt count, not the retry count.
    WIFI_ENTERPRISE_USER_ATTEMPTS = 3,
    // The radio is brought up on demand. Keep it available briefly for NTP or
    // user Wi-Fi operations, then stop it when no command has used it.
    WIFI_IDLE_TIMEOUT_MS = 30000,
    WIFI_TIME_SYNC_TIMEOUT_MS = 120000,
    // AL-FR-126: CA certificate size limit, including the added NUL the
    // esp_eap_client API requires for PEM buffers.
    WIFI_CA_MAX_BYTES = 16 * 1024,
};

// Certificate files may be picked from any folder on the SD card and are
// imported to internal storage so a saved profile survives SD removal.
#define WIFI_CERT_SD_PREFIX "/sdcard/"
#define WIFI_CA_IMPORT_DIR "/spiflash/wifi"

static bool wifi_cert_source_is_on_sdcard(const char *path)
{
    if (path == NULL ||
        strncmp(path, WIFI_CERT_SD_PREFIX,
                strlen(WIFI_CERT_SD_PREFIX)) != 0) {
        return false;
    }

    // File-manager paths are normalized, but retain this worker-side boundary
    // because certificate paths cross a task queue and refer to two mounted
    // filesystems. Never let a crafted path escape /sdcard via a .. component.
    const char *relative = path + strlen(WIFI_CERT_SD_PREFIX);
    size_t relative_len = strlen(relative);
    return relative_len > 0 &&
           strcmp(relative, "..") != 0 &&
           strncmp(relative, "../", 3) != 0 &&
           strstr(relative, "/../") == NULL &&
           !(relative_len >= 3 &&
             strcmp(relative + relative_len - 3, "/..") == 0);
}

#define WIFI_CONN_BIT_GOT_IP       BIT0
#define WIFI_CONN_BIT_DISCONNECTED BIT1
#define WIFI_SLEEP_ACK_BIT         BIT2

typedef enum {
    WIFI_CMD_SET_ENABLED,
    WIFI_CMD_C6_CHECK,
    WIFI_CMD_C6_UPDATE,
    WIFI_CMD_REFRESH,
    WIFI_CMD_CONNECT,
    // WPA2/WPA3-Enterprise PEAP connect (AL-FR-151: separate from the
    // Personal connect command).
    WIFI_CMD_CONNECT_PEAP,
    // WPA2/WPA3-Enterprise EAP-TLS connect (S5-FR-050: its own command, not an
    // overloaded PEAP one).
    WIFI_CMD_CONNECT_TLS,
    // Validate + import a CA certificate candidate (AL-FR-125/126).
    WIFI_CMD_CA_VALIDATE,
    // Import an EAP-TLS identity from a PKCS#12 (.pfx) container (S5-FR-010).
    // Parsing hostile ASN.1 belongs on the worker, never in an LVGL callback.
    WIFI_CMD_PFX_IMPORT,
    // Accept-at-Runtime (TOFU): the user reviewed the probed server certificate
    // and accepted / rejected it (S5-FR-076..079).
    WIFI_CMD_CERT_ACCEPT,
    WIFI_CMD_CERT_REJECT,
    WIFI_CMD_FORGET,
    // Post a fresh connection-details snapshot (details screen opened).
    WIFI_CMD_DETAILS,
    // No-op: wakes the worker so it recomputes its retry-wait deadline.
    WIFI_CMD_KICK,
    // Stop the radio after startup NTP without changing the persisted setting.
    WIFI_CMD_STOP_IDLE,
} wifi_cmd_type_t;

// Bounded exponential backoff for automatic reconnects (AL-FR-113).
static const uint16_t k_retry_delays_s[] = {1, 2, 4, 8, 16, 30};

typedef struct {
    wifi_cmd_type_t type;
    c6_update_command_t c6_command;
    bool enabled;
    // WIFI_CMD_REFRESH only: the request woke a power-stopped radio, so join
    // the best visible profile whose Reconnect Automatically flag is enabled.
    bool wake_and_join;
    // WIFI_CMD_CONNECT: use the stored profile password for ssid instead
    // of the password field (saved-network tap).
    bool use_saved;
    // WIFI_CMD_CONNECT: per-profile "Reconnect Automatically" to persist
    // with the profile on success.
    bool auto_connect;
    // Secret-bearing: zeroed by the worker after use, never logged.
    char ssid[33];
    char password[65];
    // WIFI_CMD_CONNECT_PEAP only. identity is privacy-sensitive: zeroed
    // with the password, never logged (AL-FR-152).
    char identity[UI_WIFI_IDENTITY_LEN];
    uint8_t ca_mode;   // ui_wifi_ca_mode_t
    char ca_path[UI_WIFI_CA_PATH_LEN];
    bool wpa3;         // WPA3-Enterprise: PMF required
    // WIFI_CMD_PFX_IMPORT only. The PFX password rides in `password` above (and
    // is zeroed with it); this is the identity-store slot to import into.
    uint8_t cred_slot;
    // WIFI_CMD_CONNECT_TLS with a saved RUNTIME_PIN profile: the accepted
    // server-certificate fingerprint to enforce (S5-FR-095). has_pin gates it.
    bool has_pin;
    uint8_t server_pin[S5_CERT_SHA256_LEN];
} wifi_cmd_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_cmd_queue;
static TaskHandle_t s_task;
/* 4.3 KB scan/profile model; task+event-handler CPU access only, so PSRAM. */
EXT_RAM_BSS_ATTR static ui_wifi_model_t s_model;
static bool s_initialized;
// Odd generations request sleep. Only the worker performs radio teardown.
static atomic_uint s_sleep_request;
static atomic_uint s_sleep_ack;
static esp_err_t s_sleep_result;
// Remote (ESP32-C6) radio state; guarded by s_lock because the worker task
// and the ESP-Hosted transport event handler both touch these.
static bool s_wifi_initialized;
static bool s_wifi_started;
// Worker-owned. The ESP-Hosted constructor starts the transport at boot; this
// becomes true only after the worker has deliberately torn it down and powered
// off the C6.
static bool s_c6_powered_down;
#if MORSESCOUT_POWER_TEST
static atomic_uint s_power_test_cold_start_settle_ms;
#endif
// True only after the intentional post-NTP shutdown. Prevents the normal
// disconnect handler from scheduling reconnects for the stopped radio.
static bool s_idle_stopped;
// Enterprise (EAP) state; guarded by s_lock. s_eap_active means credentials
// are resident on the C6 supplicant; s_enterprise_probed/-supported track
// the one-shot Stage 4 capability probe (AL-FR-120 / BS-TC-020).
static bool s_eap_active;
static bool s_enterprise_probed;
static esp_netif_t *s_sta_netif;

// Worker-task-only gates used by the bounded user-enterprise retry wrappers.
// The failed state is still recorded for retry classification, but the UI is
// not told about an intermediate failure, so its existing spinner stays up.
static bool s_defer_enterprise_failure;
static bool s_defer_cert_review_error;
static char s_deferred_cert_review_error[UI_WIFI_STATUS_LEN];

// Accept-at-Runtime pending state (worker task only, so no lock needed): the
// connect parameters and the captured fingerprint from a probe, held between
// the probe and the user's Accept so the follow-up connect can reuse them.
static struct {
    bool active;
    bool is_peap; // Accept reconnects via PEAP (else EAP-TLS)
    char ssid[33];
    char identity[UI_WIFI_IDENTITY_LEN];
    // PEAP only: the phase-2 password, held between the probe and the user's
    // Accept so the follow-up connect can reuse it. Zeroed on Accept/Reject.
    char password[65];
    uint8_t cred_slot;
    bool wpa3;
    bool auto_connect;
    uint8_t sha256[S5_CERT_SHA256_LEN];
} s_pending_probe;
// Connection state; s_conn guarded by s_lock (worker, STA event handler, and
// the model publisher all touch it).
static EventGroupHandle_t s_conn_events;
static ui_wifi_conn_status_t s_conn;
static wifi_err_reason_t s_disconnect_reason;
static bool s_connect_in_progress;
static bool s_sta_events_registered;
// Automatic-reconnect schedule; guarded by s_lock. s_retry_due_us is the
// esp_timer timestamp of the next attempt; s_retry_pending gates it.
static bool s_retry_pending;
static int64_t s_retry_due_us;
static uint8_t s_retry_index;
// Consecutive "Authentication failed" attempts; bounded so genuinely bad
// credentials cannot retry-storm (transient 202s recover within a try or
// two).
static uint8_t s_retry_auth_streak;
// While connected: esp_timer deadline of the next RSSI poll (AL-FR-115);
// 0 = not scheduled. Guarded by s_lock.
static int64_t s_rssi_poll_due_us;
// Worker-owned deadline for shutting down an otherwise unused connected
// radio. A zero deadline means idle shutdown is not armed.
static int64_t s_idle_stop_due_us;
static bool s_time_sync_pending;
// The Wi-Fi details screen depends on the live connection for its contents.
// Keep the on-demand radio awake for exactly as long as that screen is visible.
// Guarded by s_lock.
static bool s_details_visible;
// An online room session (the -OnlineRoom development build) holds the radio
// for as long as it runs. Guarded by s_lock.
static bool s_online_lease;

// True while something needs the live connection; idle shutdown waits.
// Caller holds s_lock.
static bool radio_lease_held_locked(void)
{
    return s_details_visible || s_online_lease;
}
#define WIFI_RSSI_POLL_INTERVAL_US (10LL * 1000 * 1000)
static system_config_wifi_signal_t s_wifi_signal = {
    (int)(WIFI_RSSI_POLL_INTERVAL_US / 1000LL),
    WIFI_RSSI_STRONG_THRESHOLD_DBM,
    WIFI_RSSI_MEDIUM_THRESHOLD_DBM,
};

static int64_t rssi_poll_interval_us(void)
{
    return (int64_t)s_wifi_signal.poll_ms * 1000LL;
}

static void cancel_retry_locked(void);

static uint8_t signal_level_from_rssi(int8_t rssi)
{
    if (rssi >= s_wifi_signal.strong_threshold_dbm) {
        return 3;
    }
    if (rssi >= s_wifi_signal.medium_threshold_dbm) {
        return 2;
    }
    return 1;
}

// Human-friendly signal strength: -100 dBm = 0%, -50 dBm and up = 100%.
static uint8_t percent_from_rssi(int8_t rssi)
{
    int percent = 2 * ((int)rssi + 100);
    return (uint8_t)(percent < 0 ? 0 : percent > 100 ? 100 : percent);
}

static void set_single_row_locked(const char *ssid, const char *status, int8_t rssi)
{
    s_model.network_count = 1;
    ui_wifi_network_t *row = &s_model.networks[0];
    memset(row, 0, sizeof(*row));
    strlcpy(row->ssid, ssid, sizeof(row->ssid));
    strlcpy(row->status, status, sizeof(row->status));
    row->rssi = rssi;
    row->signal_level = signal_level_from_rssi(rssi);
}

static void post_conn_status_locked(void)
{
    ui_event_t status_event = {
        .type = UI_EVENT_WIFI_STATUS,
    };
    status_event.data.wifi_status = s_conn;
    (void)ui_event_post(&status_event);
}

static void post_model_locked(void)
{
    ui_event_t event = {
        .type = UI_EVENT_WIFI_MODEL,
        .data = {
            .wifi_model = &s_model,
        },
    };
    (void)ui_event_post(&event);

    post_conn_status_locked();
}

// Update the connection snapshot and notify the UI. Any argument may be NULL
// to leave the current value untouched.
static void set_conn_status(ui_wifi_conn_state_t state, const char *ssid,
                            const char *ip, const char *error)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    s_conn.state = state;
    if (ssid != NULL) {
        strlcpy(s_conn.ssid, ssid, sizeof(s_conn.ssid));
    }
    if (ip != NULL) {
        strlcpy(s_conn.ip, ip, sizeof(s_conn.ip));
    }
    if (error != NULL) {
        strlcpy(s_conn.error, error, sizeof(s_conn.error));
    }
    if (!(s_defer_enterprise_failure && state == UI_WIFI_CONN_FAILED)) {
        post_conn_status_locked();
    }
    xSemaphoreGive(s_lock);
}

static void clear_networks_locked(void)
{
    memset(s_model.networks, 0, sizeof(s_model.networks));
    s_model.network_count = 0;
}

static void set_error_model_locked(esp_err_t err, const char *stage)
{
    char status[UI_WIFI_STATUS_LEN];
    if (err == ESP_FAIL) {
        // On this board every esp_wifi_* call is an esp_wifi_remote RPC and a
        // bare ESP_FAIL means check_transport_up() rejected it: the ESP-Hosted
        // SDIO link to the ESP32-C6 co-processor is down (C6 firmware
        // mismatch, reset/SDIO wiring, or the C6 has not booted yet).
        snprintf(status, sizeof(status), "module not responding");
    } else {
        snprintf(status, sizeof(status), "%s", esp_err_to_name(err));
    }
    set_single_row_locked(stage, status, -100);
    s_model.scanning = false;
    s_model.backend_available = false;
}

static void publish_error(esp_err_t err, const char *stage)
{
    ESP_LOGE(TAG, "%s (%s)", stage, esp_err_to_name(err));
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        set_error_model_locked(err, stage);
        post_model_locked();
        xSemaphoreGive(s_lock);
    }
}

static esp_err_t init_netif_and_event_loop(void)
{
    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }

    if (s_sta_netif == NULL) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
        if (s_sta_netif == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

// One-shot Stage 4 capability probe (AL-FR-120 / BS-TC-020): proves the C6
// firmware transports the enterprise (esp_eap_client_*) RPCs. A C6
// built without CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT rejects the RPC cleanly,
// which keeps the enterprise UI gated. Worker task only.
static void probe_enterprise_capability(void)
{
    if (!c6_update_enterprise_allowed()) {
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_model.enterprise_supported = false;
            post_model_locked();
            xSemaphoreGive(s_lock);
        }
        return;
    }
    bool need_probe = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        need_probe = !s_enterprise_probed;
        xSemaphoreGive(s_lock);
    }
    if (!need_probe) {
        return;
    }

    esp_err_t ret = esp_wifi_sta_enterprise_enable();
    bool supported = ret == ESP_OK;
    if (supported) {
        (void)esp_wifi_sta_enterprise_disable();
        ESP_LOGI(TAG, "Enterprise capability: supported");
    } else {
        ESP_LOGW(TAG, "Enterprise capability: unsupported (%s)",
                 esp_err_to_name(ret));
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_enterprise_probed = true;
        s_model.enterprise_supported = supported;
        post_model_locked();
        xSemaphoreGive(s_lock);
    }

    // Register the Accept-at-Runtime certificate-probe callback now that the
    // hosted transport is up (S5-FR-094). Harmless on a C6 without the
    // Stage 5 TOFU support — registration simply fails and the probe path then
    // reports "Requires co-processor update" (S5-FR-097).
    if (supported) {
        (void)wifi_cert_probe_init();
    }
}

// Clear EAP credentials from the C6 supplicant and leave enterprise mode
// (AL-FR-152: no stale secrets resident). Called on Personal connects after
// a PEAP attempt, forget-current, disable, sleep quiesce, and PEAP connect
// failure. NOT called while connected: the AP may force re-authentication,
// so credentials must stay set for the lifetime of the link.
static void eap_teardown(void)
{
    bool active = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        active = s_eap_active;
        s_eap_active = false;
        xSemaphoreGive(s_lock);
    }
    if (!active) {
        return;
    }
    esp_eap_client_clear_password();
    esp_eap_client_clear_identity();
    esp_eap_client_clear_username();
    esp_eap_client_clear_ca_cert();
    // EAP-TLS (S5-FR-054): the C6 keeps plaintext heap copies of the client
    // certificate and private key until this RPC reaches it. Every abandonment
    // path routes through here — failed setup, failed/timed-out connect,
    // disconnect, forget, disable, sleep quiesce, profile replacement, and
    // PEAP<->TLS switches — so the key never outlives the attempt that needed
    // it. While CONNECTED it must stay resident: the AP may force EAP
    // re-authentication (S5-FR-053), which is why teardown is never called on
    // the success path.
    esp_eap_client_clear_certificate_and_key();
    // Accept-at-Runtime (S5-FR-054): clear any armed probe or pin on the C6 so
    // it does not carry over into the next attempt. Same abandonment discipline
    // as the credential clears above; no-ops on a non-TOFU C6.
    (void)wifi_cert_probe_clear();
    (void)wifi_cert_pin_clear();
    esp_err_t ret = esp_wifi_sta_enterprise_disable();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Enterprise disable failed (%s)", esp_err_to_name(ret));
    }
}

// The C6 SDIO link shares the P4's SDMMC controller with the TF card. Hold
// the board lock while ESP-Hosted claims or releases its slot and the C6 rail
// changes, so no card write is in flight (power-test SD hang, 2026-12-01).
// A card write is never held this long; on timeout the change goes ahead.
#define C6_SDMMC_LOCK_MS 5000

static int64_t s_c6_lock_taken_us;

static bool c6_sdmmc_lock(const char *what)
{
    int64_t asked = esp_timer_get_time();
    bool locked = board_sdmmc_lock(C6_SDMMC_LOCK_MS);
    s_c6_lock_taken_us = esp_timer_get_time();
    if (!locked) {
        ESP_LOGW(TAG, "SDMMC controller busy for %d ms; %s anyway", C6_SDMMC_LOCK_MS, what);
    } else {
        ESP_LOGI(TAG, "fmt=1 event=c6_sdmmc_lock what=\"%s\" waited_ms=%lld", what,
                 (long long)((s_c6_lock_taken_us - asked) / 1000));
    }
    return locked;
}

static void c6_sdmmc_unlock(void)
{
    ESP_LOGI(TAG, "fmt=1 event=c6_sdmmc_unlock held_ms=%lld",
             (long long)((esp_timer_get_time() - s_c6_lock_taken_us) / 1000));
    board_sdmmc_unlock();
}

static esp_err_t ensure_c6_transport_locked(void);

// Worker task only. Powering the coprocessor and bringing up ESP-Hosted is
// deliberately separate from starting the remote radio: identity and OTA
// operations need the transport even while the user's Wi-Fi policy is off.
static esp_err_t ensure_c6_transport(void)
{
    if (!s_c6_powered_down) return ESP_OK;
    bool locked = c6_sdmmc_lock("starting the C6 transport");
    esp_err_t ret = ensure_c6_transport_locked();
    if (locked) c6_sdmmc_unlock();
    return ret;
}

static esp_err_t ensure_c6_transport_locked(void)
{
    esp_err_t power_ret = board_c6_set_enabled(true);
    if (power_ret != ESP_OK) return power_ret;
    // Allow the C6 rail and oscillator to settle before ESP-Hosted starts SDIO
    // enumeration. The connect operation retains its own C6-ready wait.
    vTaskDelay(pdMS_TO_TICKS(10));
    int hosted_ret = esp_hosted_init();
    if (hosted_ret != ESP_OK) return (esp_err_t)hosted_ret;
    hosted_ret = esp_hosted_connect_to_slave();
    if (hosted_ret != ESP_OK) {
        (void)esp_hosted_deinit();
        (void)board_c6_set_enabled(false);
        return (esp_err_t)hosted_ret;
    }
    s_c6_powered_down = false;
    ESP_LOGI(TAG, "fmt=1 event=c6_transport state=ready");
    return ESP_OK;
}

// Runs on the worker task only. Publishes a stage-specific error model on
// failure so the UI can tell transport/netif/init/start problems apart.
static esp_err_t ensure_wifi_started(void)
{
    bool cold_start = s_c6_powered_down;
    esp_err_t ret = ensure_c6_transport();
    if (ret != ESP_OK) {
        publish_error(ret, "C6 transport start failed");
        return ret;
    }

#if MORSESCOUT_POWER_TEST
    uint32_t settle_ms = cold_start
        ? atomic_load_explicit(&s_power_test_cold_start_settle_ms, memory_order_acquire)
        : 0U;
    if (settle_ms > 0U) {
        ESP_LOGI(TAG, "fmt=1 event=c6_cold_start_settle delay_ms=%lu",
                 (unsigned long)settle_ms);
        vTaskDelay(pdMS_TO_TICKS(settle_ms));
    }
#else
    (void)cold_start;
#endif

    ret = init_netif_and_event_loop();
    if (ret != ESP_OK) {
        publish_error(ret, "Wi-Fi netif init failed");
        return ret;
    }

    bool need_init;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    need_init = !s_wifi_initialized;
    xSemaphoreGive(s_lock);

    if (need_init) {
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ret = esp_wifi_init(&cfg);
        if (ret != ESP_OK) {
            publish_error(ret, "Wi-Fi init failed");
            return ret;
        }
        ret = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (ret != ESP_OK) {
            publish_error(ret, "Wi-Fi storage config failed");
            return ret;
        }
        ret = esp_wifi_set_mode(WIFI_MODE_STA);
        if (ret != ESP_OK) {
            publish_error(ret, "Wi-Fi mode config failed");
            return ret;
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_wifi_initialized = true;
            xSemaphoreGive(s_lock);
        }
    }

    bool need_start;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    need_start = !s_wifi_started;
    xSemaphoreGive(s_lock);

    if (need_start) {
        ret = esp_wifi_start();
        if (ret != ESP_OK) {
            publish_error(ret, "Wi-Fi start failed");
            return ret;
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_wifi_started = true;
            s_idle_stopped = false;
            xSemaphoreGive(s_lock);
        }
        ESP_LOGI(TAG, "Hosted Wi-Fi station started");
    }

    probe_enterprise_capability();
    return ESP_OK;
}

// Symbolic name for an esp-wifi / 802.11 disconnect reason, so logs read
// "802_1X_AUTH_FAILED" instead of a bare "reason 23" that needs a lookup table.
// Mirrors wifi_err_reason_t in esp_wifi_types_generic.h.
static const char *wifi_reason_name(wifi_err_reason_t reason)
{
    switch (reason) {
    case WIFI_REASON_UNSPECIFIED:                return "UNSPECIFIED";
    case WIFI_REASON_AUTH_EXPIRE:                return "AUTH_EXPIRE";
    case WIFI_REASON_AUTH_LEAVE:                 return "AUTH_LEAVE";
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY: return "DISASSOC_DUE_TO_INACTIVITY";
    case WIFI_REASON_ASSOC_TOOMANY:              return "ASSOC_TOOMANY";
    case WIFI_REASON_ASSOC_LEAVE:                return "ASSOC_LEAVE";
    case WIFI_REASON_ASSOC_NOT_AUTHED:           return "ASSOC_NOT_AUTHED";
    case WIFI_REASON_DISASSOC_PWRCAP_BAD:        return "DISASSOC_PWRCAP_BAD";
    case WIFI_REASON_DISASSOC_SUPCHAN_BAD:       return "DISASSOC_SUPCHAN_BAD";
    case WIFI_REASON_BSS_TRANSITION_DISASSOC:    return "BSS_TRANSITION_DISASSOC";
    case WIFI_REASON_IE_INVALID:                 return "IE_INVALID";
    case WIFI_REASON_MIC_FAILURE:                return "MIC_FAILURE";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:     return "4WAY_HANDSHAKE_TIMEOUT";
    case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT:   return "GROUP_KEY_UPDATE_TIMEOUT";
    case WIFI_REASON_IE_IN_4WAY_DIFFERS:         return "IE_IN_4WAY_DIFFERS";
    case WIFI_REASON_GROUP_CIPHER_INVALID:       return "GROUP_CIPHER_INVALID";
    case WIFI_REASON_PAIRWISE_CIPHER_INVALID:    return "PAIRWISE_CIPHER_INVALID";
    case WIFI_REASON_AKMP_INVALID:               return "AKMP_INVALID";
    case WIFI_REASON_UNSUPP_RSN_IE_VERSION:      return "UNSUPP_RSN_IE_VERSION";
    case WIFI_REASON_INVALID_RSN_IE_CAP:         return "INVALID_RSN_IE_CAP";
    case WIFI_REASON_802_1X_AUTH_FAILED:         return "802_1X_AUTH_FAILED";
    case WIFI_REASON_CIPHER_SUITE_REJECTED:      return "CIPHER_SUITE_REJECTED";
    case WIFI_REASON_INVALID_PMKID:              return "INVALID_PMKID";
    case WIFI_REASON_BEACON_TIMEOUT:             return "BEACON_TIMEOUT";
    case WIFI_REASON_NO_AP_FOUND:                return "NO_AP_FOUND";
    case WIFI_REASON_AUTH_FAIL:                  return "AUTH_FAIL";
    case WIFI_REASON_ASSOC_FAIL:                 return "ASSOC_FAIL";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:          return "HANDSHAKE_TIMEOUT";
    case WIFI_REASON_CONNECTION_FAIL:            return "CONNECTION_FAIL";
    case WIFI_REASON_ROAMING:                    return "ROAMING";
    case WIFI_REASON_SA_QUERY_TIMEOUT:           return "SA_QUERY_TIMEOUT";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        return "NO_AP_FOUND_W_COMPATIBLE_SECURITY";
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return "NO_AP_FOUND_IN_AUTHMODE_THRESHOLD";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "NO_AP_FOUND_IN_RSSI_THRESHOLD";
    default:                                     return "UNKNOWN";
    }
}

// A plain-language explanation of what failed and the likely cause, for the log.
// enterprise selects the EAP-oriented reading of the shared reason codes.
// Returns "" when the name alone is explanation enough.
static const char *wifi_reason_detail(wifi_err_reason_t reason, bool enterprise)
{
    switch (reason) {
    case WIFI_REASON_802_1X_AUTH_FAILED:
        return "the 802.1X/RADIUS server rejected authentication - check the "
               "EAP identity, the client certificate or PEAP password, and that "
               "the server accepts the client's issuing CA; for Accept-at-Runtime "
               "it also means the server certificate no longer matches the pin";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return enterprise
                   ? "the WPA handshake stalled - the AP went quiet mid-connect "
                     "(weak signal, roaming, or a DFS radar pause); retryable"
                   : "the WPA 4-way handshake failed - almost always a wrong "
                     "Wi-Fi password";
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY:
        return "the AP dropped the session before it completed - usually a weak "
               "or roaming signal, or the AP briefly stopped responding";
    case WIFI_REASON_AUTH_FAIL:
        return "the AP rejected open/personal authentication - MAC-address "
               "filtering or a transient AP state; often succeeds on retry";
    case WIFI_REASON_ASSOC_FAIL:
        return "association did not complete - AP/client state may still be "
               "settling; retryable";
    case WIFI_REASON_ASSOC_TOOMANY:
        return "the AP has reached its client limit";
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "the AP was not seen in the scan - out of range, wrong SSID, a "
               "security-mode mismatch, or a 5 GHz-only AP (this radio is "
               "2.4 GHz)";
    case WIFI_REASON_BEACON_TIMEOUT:
    case WIFI_REASON_CONNECTION_FAIL:
        return "contact with the AP was lost - signal strength or range";
    case WIFI_REASON_CIPHER_SUITE_REJECTED:
    case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
    case WIFI_REASON_GROUP_CIPHER_INVALID:
    case WIFI_REASON_AKMP_INVALID:
        return "the AP and client could not agree on an encryption/key-management "
               "suite - a WPA2/WPA3 configuration mismatch";
    default:
        return "";
    }
}

static const char *conn_error_from_reason(wifi_err_reason_t reason,
                                          bool enterprise, bool pin_enforced,
                                          char *buf, size_t buf_len)
{
    switch (reason) {
    case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY: // reason 4
        if (enterprise) {
            // Association timed out before EAP could start (observed as
            // reason 4 on a transiently quiet AP) — retryable.
            return "AP not responding";
        }
        // Personal keeps the Stage 3 numeric presentation.
        snprintf(buf, buf_len, "Connection failed: %s (reason %d)",
                 wifi_reason_name(reason), (int)reason);
        return buf;
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        // Enterprise credentials travel inside the EAP tunnel; a bad PEAP
        // login arrives as 802_1X_AUTH_FAILED (23), never as an auth or
        // handshake timeout. On PEAP these reasons mean the AP went quiet
        // (observed: reason 2 right after a disassoc, and during DFS
        // windows) — retryable, and must not hard-stop auto-reconnect.
        return enterprise ? "AP not responding" : "Wrong password";
    case WIFI_REASON_AUTH_FAIL:
        // ESP-internal auth failure (202): ALSO fires transiently on a
        // first contact (phone hotspots especially) with correct
        // credentials — retryable, unlike the handshake reasons above.
        return "Authentication failed";
    case WIFI_REASON_802_1X_AUTH_FAILED:
        // With a runtime pin armed, an 802.1X failure means the C6 rejected the
        // server certificate because it no longer matches the accepted pin
        // (S5-FR-095) — say exactly that instead of a generic credential error.
        // Otherwise it is a credential rejected by RADIUS. Both are hard stops
        // (no automatic retries — see the do_reconnect hard_auth set).
        return pin_enforced ? "Server certificate changed"
                            : "Credentials rejected";
    case WIFI_REASON_NO_AP_FOUND:
        return "Network not found";
    case WIFI_REASON_ASSOC_TOOMANY:
        return "Access point is full";
    default:
        snprintf(buf, buf_len, "Connection failed: %s (reason %d)",
                 wifi_reason_name(reason), (int)reason);
        return buf;
    }
}

// Runs on the default event loop task; keep it short. Signals the worker's
// wait during an active attempt, and reports link loss otherwise.
static void sta_event_handler(void *arg, esp_event_base_t base,
                              int32_t event_id, void *event_data)
{
    (void)arg;

    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *evt = event_data;
        bool in_progress = false;

        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_disconnect_reason = (wifi_err_reason_t)evt->reason;
            in_progress = s_connect_in_progress;
            xSemaphoreGive(s_lock);
        }

        if (in_progress) {
            diagnostic_network_disconnect(evt->reason, false,
                                          (uint32_t)esp_timer_get_time());
            xEventGroupSetBits(s_conn_events, WIFI_CONN_BIT_DISCONNECTED);
        } else {
            // Unsolicited link loss: clear the connected row, tell the UI,
            // and schedule an automatic reconnect when Wi-Fi is enabled and
            // the network is saved (AL-FR-113).
            bool kick = false;
            if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                if (s_conn.state == UI_WIFI_CONN_CONNECTED) {
                    ESP_LOGW(TAG, "Disconnected from AP: reason %d (%s)",
                             (int)evt->reason,
                             wifi_reason_name(
                                 (wifi_err_reason_t)evt->reason));
                    s_conn.ip[0] = '\0';
                    bool retry = s_model.enabled && !s_idle_stopped &&
                                 wifi_credentials_is_auto(s_conn.ssid);
                    for (uint8_t i = 0; i < s_model.network_count; i++) {
                        ui_wifi_network_t *net = &s_model.networks[i];
                        bool was_connected_row = net->connected;
                        net->connected = false;
                        if (retry && strcmp(net->ssid, s_conn.ssid) == 0) {
                            strlcpy(net->status, "Reconnecting...",
                                    sizeof(net->status));
                        } else if (was_connected_row) {
                            // Stale "CONNECTED <ip>" must not survive the
                            // disconnect.
                            if (net->saved) {
                                strlcpy(net->status, "Saved",
                                        sizeof(net->status));
                            } else {
                                snprintf(net->status, sizeof(net->status),
                                         "%u%%",
                                         (unsigned)percent_from_rssi(net->rssi));
                            }
                        }
                    }
                    if (retry) {
                        s_conn.state = UI_WIFI_CONN_RETRY_WAIT;
                        strlcpy(s_conn.error, "Reconnecting",
                                sizeof(s_conn.error));
                        s_retry_index = 0;
                        s_retry_due_us = esp_timer_get_time() +
                            (int64_t)k_retry_delays_s[0] * 1000000;
                        s_retry_pending = true;
                        kick = true;
                        ESP_LOGW(TAG, "Reconnect attempt 1 in %u s",
                                 (unsigned)k_retry_delays_s[0]);
                    } else {
                        s_conn.state = UI_WIFI_CONN_FAILED;
                        strlcpy(s_conn.error, "Disconnected",
                                sizeof(s_conn.error));
                    }
                    post_model_locked();
                }
                xSemaphoreGive(s_lock);
            }
            if (kick) {
                wifi_cmd_t cmd = { .type = WIFI_CMD_KICK };
                (void)xQueueSend(s_cmd_queue, &cmd, 0);
            }
            diagnostic_network_disconnect(evt->reason, kick,
                                          (uint32_t)esp_timer_get_time());
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        diagnostic_network_connected((uint32_t)esp_timer_get_time());
        xEventGroupSetBits(s_conn_events, WIFI_CONN_BIT_GOT_IP);
    }
}

static esp_err_t ensure_sta_events_registered(void)
{
    if (s_sta_events_registered) {
        return ESP_OK;
    }

    esp_err_t ret = esp_event_handler_register(WIFI_EVENT,
                                               WIFI_EVENT_STA_DISCONNECTED,
                                               sta_event_handler, NULL);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     sta_event_handler, NULL);
    if (ret != ESP_OK) {
        (void)esp_event_handler_unregister(WIFI_EVENT,
                                           WIFI_EVENT_STA_DISCONNECTED,
                                           sta_event_handler);
        return ret;
    }
    s_sta_events_registered = true;
    return ESP_OK;
}

// Move (or synthesize) the connected network as row 0 of the model.
// Caller holds s_lock.
static void pin_connected_network_locked(void)
{
    if (s_conn.state != UI_WIFI_CONN_CONNECTED || s_conn.ssid[0] == '\0') {
        return;
    }

    uint8_t found = UI_WIFI_MAX_NETWORKS;
    for (uint8_t i = 0; i < s_model.network_count; i++) {
        if (strcmp(s_model.networks[i].ssid, s_conn.ssid) == 0) {
            found = i;
            break;
        }
    }

    ui_wifi_network_t row;
    if (found < UI_WIFI_MAX_NETWORKS) {
        row = s_model.networks[found];
        memmove(&s_model.networks[1], &s_model.networks[0],
                (size_t)found * sizeof(row));
    } else {
        // AP missed by this scan; keep showing the live connection anyway.
        memset(&row, 0, sizeof(row));
        strlcpy(row.ssid, s_conn.ssid, sizeof(row.ssid));
        row.rssi = s_conn.rssi;
        row.signal_level = signal_level_from_rssi(row.rssi);
        uint8_t movable = s_model.network_count;
        if (movable >= UI_WIFI_MAX_NETWORKS) {
            movable = UI_WIFI_MAX_NETWORKS - 1;
        }
        memmove(&s_model.networks[1], &s_model.networks[0],
                (size_t)movable * sizeof(row));
        s_model.network_count = (uint8_t)(movable + 1);
    }

    row.connected = true;
    snprintf(row.status, sizeof(row.status), "CONNECTED\nIP: %s", s_conn.ip);
    s_model.networks[0] = row;
}

// Security-dropdown preselection hint from a scan record (AL-FR-154).
// A hint only: manual selection on the security screen stays authoritative.
static ui_wifi_security_t security_hint_from_authmode(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:
        return UI_WIFI_SEC_OPEN;
    case WIFI_AUTH_WPA3_PSK:
        return UI_WIFI_SEC_WPA3_PERSONAL;
    case WIFI_AUTH_WPA2_ENTERPRISE:
        return UI_WIFI_SEC_WPA_ENTERPRISE;
    case WIFI_AUTH_WPA3_ENT_192:
        return UI_WIFI_SEC_WPA3_ENTERPRISE;
    default:
        // WPA/WPA2-PSK, WPA2/WPA3 transition, and anything unknown: the
        // Personal password flow is the safe preselection.
        return UI_WIFI_SEC_WPA_PERSONAL;
    }
}

// Mark saved networks (all rows get the `saved` flag; non-connected saved
// rows get the "Saved" status and float directly below the pinned connected
// row, preserving RSSI order within each group). Caller holds s_lock.
static void mark_saved_networks_locked(void)
{
    wifi_cred_meta_t meta[WIFI_CRED_MAX_PROFILES];
    uint8_t meta_count =
        wifi_credentials_load_meta(meta, WIFI_CRED_MAX_PROFILES);

    for (uint8_t i = 0; i < s_model.network_count; i++) {
        ui_wifi_network_t *net = &s_model.networks[i];
        net->saved = false;
        net->auto_conn = false;
        net->saved_ca_mode = UI_WIFI_CA_ACCEPT_RUNTIME;
        net->saved_ca_path[0] = '\0';
        for (uint8_t m = 0; m < meta_count; m++) {
            if (strcmp(meta[m].ssid, net->ssid) == 0) {
                net->saved = true;
                net->auto_conn = meta[m].auto_connect;
                // The stored profile type beats the scan hint so a saved
                // PEAP network reopens on the enterprise flow (AL-FR-156).
                if (meta[m].security == WIFI_CRED_SEC_PEAP) {
                    net->security_hint = meta[m].wpa3
                        ? UI_WIFI_SEC_WPA3_ENTERPRISE
                        : UI_WIFI_SEC_WPA_ENTERPRISE;
                    net->saved_ca_mode = meta[m].ca_mode;
                    strlcpy(net->saved_ca_path, meta[m].ca_path,
                            sizeof(net->saved_ca_path));
                } else if (meta[m].security == WIFI_CRED_SEC_OPEN) {
                    net->security_hint = UI_WIFI_SEC_OPEN;
                }
                break;
            }
        }
    }
    if (meta_count == 0) {
        return;
    }

    uint8_t insert = (s_model.network_count > 0 &&
                      s_model.networks[0].connected) ? 1 : 0;
    for (uint8_t i = insert; i < s_model.network_count; i++) {
        ui_wifi_network_t *net = &s_model.networks[i];
        if (!net->saved) {
            continue;
        }
        strlcpy(net->status, "Saved", sizeof(net->status));
        if (i != insert) {
            ui_wifi_network_t moved = *net;
            memmove(&s_model.networks[insert + 1], &s_model.networks[insert],
                    (size_t)(i - insert) * sizeof(moved));
            s_model.networks[insert] = moved;
        }
        insert++;
    }
}

// Blocking scan; runs on the worker task so the UI action task stays
// responsive (transport bring-up alone can block for ~20 s inside
// esp_wifi_init, and a blocking scan RPC has a 30 s timeout).
static void do_scan(void)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_model.radio_sleeping = false;
        s_model.scanning = true;
        post_model_locked();
        xSemaphoreGive(s_lock);
    }
    if (ensure_wifi_started() != ESP_OK) {
        return;
    }

    wifi_scan_config_t scan_config = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };

    ESP_LOGI(TAG, "Starting Wi-Fi scan");
    esp_err_t ret = esp_wifi_scan_start(&scan_config, true);
    if (ret != ESP_OK) {
        publish_error(ret, "Wi-Fi scan failed");
        return;
    }

    uint16_t ap_count = 0;
    ret = esp_wifi_scan_get_ap_num(&ap_count);
    if (ret != ESP_OK) {
        publish_error(ret, "Wi-Fi scan read failed");
        return;
    }

    uint16_t record_count = UI_WIFI_MAX_NETWORKS;
    wifi_ap_record_t records[UI_WIFI_MAX_NETWORKS];
    memset(records, 0, sizeof(records));
    ret = esp_wifi_scan_get_ap_records(&record_count, records);
    if (ret != ESP_OK) {
        publish_error(ret, "Wi-Fi scan read failed");
        return;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }

    if (!s_model.enabled) {
        // Wi-Fi was switched off while the scan was in flight; drop results.
        xSemaphoreGive(s_lock);
        return;
    }

    clear_networks_locked();
    s_model.scanning = false;
    s_model.backend_available = true;

    uint8_t count = 0;
    for (uint16_t i = 0; i < record_count && count < UI_WIFI_MAX_NETWORKS;
         i++) {
        const char *ssid = (const char *)records[i].ssid;
        bool hidden = ssid[0] == '\0';

        // One row per network name: multi-AP SSIDs return one record per
        // BSSID; results arrive strongest-first, so the kept record is the
        // best signal for that network. Hidden SSIDs are left as-is.
        if (!hidden) {
            bool duplicate = false;
            for (uint8_t k = 0; k < count; k++) {
                if (strcmp(s_model.networks[k].ssid, ssid) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
        }

        ui_wifi_network_t *network = &s_model.networks[count++];
        strlcpy(network->ssid, hidden ? "<hidden>" : ssid,
                sizeof(network->ssid));
        snprintf(network->status, sizeof(network->status), "%u%%",
                 (unsigned)percent_from_rssi(records[i].rssi));
        network->rssi = records[i].rssi;
        network->signal_level = signal_level_from_rssi(network->rssi);
        // The kept record is the strongest for this SSID (results arrive
        // strongest-first), so this is the BSSID we want to pin at connect.
        memcpy(network->bssid, records[i].bssid, sizeof(network->bssid));
        network->channel = records[i].primary;
        network->connected = false;
        network->security_hint =
            (uint8_t)security_hint_from_authmode(records[i].authmode);

        // Per-AP visibility for the multi-AP roaming case: which physical AP
        // won each SSID, and at what signal. This is how a weak-AP association
        // failure (reason 2 before EAP, RADIUS silent) is spotted.
        ESP_LOGI(TAG, "  scan: %-20s %02x:%02x:%02x:%02x:%02x:%02x  %d dBm",
                 network->ssid, records[i].bssid[0], records[i].bssid[1],
                 records[i].bssid[2], records[i].bssid[3], records[i].bssid[4],
                 records[i].bssid[5], (int)records[i].rssi);
    }
    s_model.network_count = count;

    pin_connected_network_locked();
    mark_saved_networks_locked();

    if (s_model.network_count == 0U) {
        set_single_row_locked("No networks found", "Try refresh", -100);
    }

    ESP_LOGI(TAG, "Wi-Fi scan complete: %u APs found, showing %u",
             (unsigned)ap_count, (unsigned)s_model.network_count);
    s_idle_stop_due_us = esp_timer_get_time() +
        (int64_t)WIFI_IDLE_TIMEOUT_MS * 1000;
    post_model_locked();
    xSemaphoreGive(s_lock);
}

// Success bookkeeping shared by the Personal and PEAP connect paths:
// publishes the CONNECTED state and arms the RSSI poll.
static void finish_connect_success(const char *ssid, const char *ip_str)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_connect_in_progress = false;
        s_conn.state = UI_WIFI_CONN_CONNECTED;
        strlcpy(s_conn.ssid, ssid, sizeof(s_conn.ssid));
        strlcpy(s_conn.ip, ip_str, sizeof(s_conn.ip));
        s_conn.error[0] = '\0';
        for (uint8_t i = 0; i < s_model.network_count; i++) {
            s_model.networks[i].connected = false;
            if (strcmp(s_model.networks[i].ssid, ssid) == 0) {
                s_conn.rssi = s_model.networks[i].rssi;
            }
        }
        pin_connected_network_locked();
        mark_saved_networks_locked();
        post_model_locked();
        s_rssi_poll_due_us = esp_timer_get_time() +
                             rssi_poll_interval_us();
        s_idle_stop_due_us = esp_timer_get_time() +
            (int64_t)(s_time_sync_pending ? WIFI_TIME_SYNC_TIMEOUT_MS
                                          : WIFI_IDLE_TIMEOUT_MS) * 1000;
        xSemaphoreGive(s_lock);
    }
    // Hosted Wi-Fi reports GOT_IP before the worker finishes connection
    // bookkeeping. Notify time sync from this authoritative success point as
    // well; its edge guard makes the earlier event-handler notification safe.
    time_sync_notify_network_up();
}

// Failure reporting shared by the Personal and enterprise connect paths: maps
// the disconnect reason (or timeout) to a user-readable status.
static void report_connect_failure(const char *ssid, EventBits_t bits,
                                   bool enterprise, bool pin_enforced)
{
    char reason_buf[UI_WIFI_STATUS_LEN];

    if (bits & WIFI_CONN_BIT_DISCONNECTED) {
        // The radio has already transitioned to disconnected. Do not queue a
        // redundant ESP-Hosted disconnect RPC: it can complete after the
        // worker starts its next join and tear down that new association.
        wifi_err_reason_t reason = WIFI_REASON_UNSPECIFIED;
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            reason = s_disconnect_reason;
            xSemaphoreGive(s_lock);
        }
        const char *detail = wifi_reason_detail(reason, enterprise);
        ESP_LOGW(TAG, "Connect to \"%s\" failed: reason %d (%s)%s%s", ssid,
                 (int)reason, wifi_reason_name(reason),
                 detail[0] != '\0' ? " - " : "", detail);
        set_conn_status(UI_WIFI_CONN_FAILED, ssid, "",
                        conn_error_from_reason(reason, enterprise, pin_enforced,
                                               reason_buf,
                                               sizeof(reason_buf)));
    } else {
        // No disconnect event arrived, so explicitly cancel the timed-out
        // attempt before a later retry is scheduled.
        (void)esp_wifi_disconnect();
        ESP_LOGW(TAG, "Connect to \"%s\" timed out", ssid);
        set_conn_status(UI_WIFI_CONN_FAILED, ssid, "",
                        "Connection timed out");
    }
}

// Connect attempt; runs on the worker task (esp_wifi_connect is a hosted
// RPC and the wait spans association + DHCP). cmd->password is zeroed here.
static void do_connect(wifi_cmd_t *cmd)
{
    // A previous PEAP attempt may have left enterprise mode + credentials
    // on the C6 supplicant; a Personal connect must not inherit them.
    eap_teardown();

    if (ensure_wifi_started() != ESP_OK) {
        // ensure_wifi_started() already published the stage error to the
        // model; mirror it into the connect status for the security screen.
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi module not responding");
        goto out;
    }

    if (ensure_sta_events_registered() != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi event setup failed");
        goto out;
    }

    // Re-connecting (possibly to a different AP): drop the current link
    // first so the disconnect event cannot race the new attempt.
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        bool was_connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        s_connect_in_progress = true;
        xSemaphoreGive(s_lock);
        if (was_connected) {
            (void)esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    xEventGroupClearBits(s_conn_events,
                         WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED);

    wifi_config_t config;
    memset(&config, 0, sizeof(config));
    strlcpy((char *)config.sta.ssid, cmd->ssid, sizeof(config.sta.ssid));
    strlcpy((char *)config.sta.password, cmd->password,
            sizeof(config.sta.password));
    config.sta.threshold.authmode =
        cmd->password[0] != '\0' ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    // WPA3-SAE: accept both hunting-and-pecking and hash-to-element so
    // WPA3-only and WPA2/WPA3 transition APs both work (AL-FR-112).
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    ESP_LOGI(TAG, "Connecting to \"%s\"", cmd->ssid);
    set_conn_status(UI_WIFI_CONN_CONNECTING, cmd->ssid, "", "");

    esp_err_t ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    memset(&config, 0, sizeof(config));
    if (ret != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        ret == ESP_ERR_WIFI_PASSWORD ? "Invalid password"
                        : ret == ESP_FAIL ? "Wi-Fi module not responding"
                                          : esp_err_to_name(ret));
        goto out_clear_progress;
    }

    ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        ret == ESP_FAIL ? "Wi-Fi module not responding"
                                        : esp_err_to_name(ret));
        goto out_clear_progress;
    }

    EventBits_t bits = xEventGroupWaitBits(
        s_conn_events, WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED,
        pdTRUE, pdFALSE, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS));

    if (bits & WIFI_CONN_BIT_GOT_IP) {
        esp_netif_ip_info_t ip_info;
        char ip_str[16] = "";
        if (esp_netif_get_ip_info(s_sta_netif, &ip_info) == ESP_OK) {
            snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip_info.ip));
        }
        ESP_LOGI(TAG, "Connected to \"%s\" with IP %s", cmd->ssid, ip_str);

        // Checkbox checked: persist the profile (encrypted NVS) before the
        // password is zeroed. Unchecked: session-only credential — nothing
        // stored, and any stale profile for this SSID is dropped.
        if (cmd->auto_connect) {
            if (wifi_credentials_save(cmd->ssid, cmd->password,
                                      true) != ESP_OK) {
                ESP_LOGW(TAG, "Could not save Wi-Fi profile; "
                         "connection unaffected");
            }
        } else {
            (void)wifi_credentials_forget(cmd->ssid);
        }

        finish_connect_success(cmd->ssid, ip_str);
        goto out;
    }

    // Failure: timed out or the AP rejected/dropped us.
    report_connect_failure(cmd->ssid, bits, false, false);

out_clear_progress:
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_connect_in_progress = false;
        xSemaphoreGive(s_lock);
    }
out:
    memset(cmd->password, 0, sizeof(cmd->password));
}

static void post_cert_status(ui_wifi_cert_kind_t kind, ui_wifi_ca_state_t state,
                             const char *path, const char *error,
                             const char *identity)
{
    ui_event_t evt = { .type = UI_EVENT_WIFI_CA_STATUS };
    evt.data.wifi_ca.kind = kind;
    evt.data.wifi_ca.state = state;
    if (path != NULL) {
        const char *base = strrchr(path, '/');
        strlcpy(evt.data.wifi_ca.name, base != NULL ? base + 1 : path,
                sizeof(evt.data.wifi_ca.name));
        strlcpy(evt.data.wifi_ca.path, path, sizeof(evt.data.wifi_ca.path));
    }
    if (error != NULL) {
        strlcpy(evt.data.wifi_ca.error, error, sizeof(evt.data.wifi_ca.error));
    }
    // Suggested EAP identity from the imported certificate (IDENTITY/VALID
    // only). Privacy-sensitive, so it is carried to the UI but never logged.
    if (identity != NULL) {
        strlcpy(evt.data.wifi_ca.identity, identity,
                sizeof(evt.data.wifi_ca.identity));
    }
    (void)ui_event_post(&evt);
}

// Server-CA status (the Stage 4 flow). The client identity uses
// post_cert_status(UI_WIFI_CERT_IDENTITY, ...) — the two are different
// certificates from usually-different CAs (S5-FR-024) and the screen shows both.
static void post_ca_status(ui_wifi_ca_state_t state, const char *path,
                           const char *error)
{
    post_cert_status(UI_WIFI_CERT_CA, state, path, error, NULL);
}

// Read a CA candidate into a PSRAM buffer with a trailing NUL (the
// esp_eap_client PEM contract, AL-FR-126). Returns NULL and sets *error on
// any failure; caller zeroes + frees the buffer.
static uint8_t *load_ca_file(const char *path, size_t *out_len,
                             const char **error)
{
    struct stat st;
    if (path == NULL || path[0] == '\0' || stat(path, &st) != 0 ||
        !S_ISREG(st.st_mode)) {
        *error = "Unreadable file";
        return NULL;
    }
    if (st.st_size <= 0) {
        *error = "Empty file";
        return NULL;
    }
    if (st.st_size >= WIFI_CA_MAX_BYTES) {
        *error = "File too large (max 16 KB)";
        return NULL;
    }

    size_t size = (size_t)st.st_size;
    // Internal RAM on purpose: SD reads DMA directly into the destination
    // buffer, and SDMMC-DMA-into-PSRAM is corrupt on this board with flash
    // encryption active (same erratum that forced the ESP-Hosted transport
    // buffers internal). A PSRAM buffer here made the PEM check fail
    // intermittently on valid files. Bounded at 16 KiB and freed right
    // after validation.
    uint8_t *buf = heap_caps_malloc(size + 1,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        *error = "Out of memory";
        return NULL;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL || fread(buf, 1, size, f) != size) {
        if (f != NULL) {
            fclose(f);
        }
        memset(buf, 0, size + 1);
        free(buf);
        *error = "Unreadable file";
        return NULL;
    }
    fclose(f);
    buf[size] = '\0';
    *out_len = size;
    return buf;
}

// Validate a picked CA candidate and import it to the internal FAT
// partition (worker task only). Never logs file contents.
static void do_ca_validate(const char *src_path)
{
    post_ca_status(UI_WIFI_CA_STATE_VALIDATING, src_path, "");

    if (!wifi_cert_source_is_on_sdcard(src_path)) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Certificate must be on the SD card");
        return;
    }
    const char *dot = strrchr(src_path, '.');
    if (dot == NULL || (strcasecmp(dot, ".cer") != 0 &&
                        strcasecmp(dot, ".pem") != 0 &&
                        strcasecmp(dot, ".crt") != 0)) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Only .cer, .crt or .pem files");
        return;
    }

    const char *error = NULL;
    size_t size = 0;
    uint8_t *buf = load_ca_file(src_path, &size, &error);
    if (buf == NULL) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path, error);
        return;
    }

    if (strstr((const char *)buf, "-----BEGIN CERTIFICATE-----") == NULL) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Not a PEM certificate");
        goto out;
    }

    // Parseability proof on the host; the C6 supplicant re-parses at
    // connect time. At least one certificate in the file must actually be
    // a CA (basicConstraints CA:TRUE) — importing the server's leaf cert
    // by mistake is the most likely user error and would otherwise sit as
    // "valid" until the connect fails with "unknown CA". Whether it is THE
    // CA that signed the RADIUS server's chain can only be proven by the
    // connect itself.
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int parse_ret = mbedtls_x509_crt_parse(&crt, buf, size + 1);
    bool has_ca = false;
    for (const mbedtls_x509_crt *c = &crt; parse_ret == 0 && c != NULL;
         c = c->next) {
        if (mbedtls_x509_crt_get_ca_istrue(c) == 1) {
            has_ca = true;
            break;
        }
    }
    mbedtls_x509_crt_free(&crt);
    if (parse_ret != 0) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Certificate parse failed");
        goto out;
    }
    if (!has_ca) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Not a CA certificate (server cert?)");
        goto out;
    }

    // Import (AL-FR-128). The destination must also fit the profile blob's
    // CA reference field once persistence lands.
    (void)mkdir(WIFI_CA_IMPORT_DIR, 0775);
    const char *base = strrchr(src_path, '/') + 1;
    char dst[UI_WIFI_CA_PATH_LEN];
    int n = snprintf(dst, sizeof(dst), WIFI_CA_IMPORT_DIR "/%s", base);
    if (n < 0 || n >= 95) {
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "File name too long");
        goto out;
    }

    FILE *out_file = fopen(dst, "wb");
    bool written = out_file != NULL &&
                   fwrite(buf, 1, size, out_file) == size;
    if (out_file != NULL) {
        fclose(out_file);
    }
    if (!written) {
        (void)remove(dst);
        post_ca_status(UI_WIFI_CA_STATE_ERROR, src_path,
                       "Import to internal storage failed");
        goto out;
    }

    ESP_LOGI(TAG, "CA certificate imported (%u bytes)", (unsigned)size);
    post_ca_status(UI_WIFI_CA_STATE_VALID, dst, "");

out:
    memset(buf, 0, size + 1);
    free(buf);
}

// Import an EAP-TLS identity from a .pfx on the SD card (S5-FR-010..024);
// worker task only. The parse runs against a user-supplied, potentially hostile
// container, so it never touches the UI task.
//
// Zeroes cmd->password on every path: the PFX password is used to decrypt the
// container here and must exist nowhere else — not in storage, not on the C6
// (S5-FR-019).
static void do_pfx_import(wifi_cmd_t *cmd)
{
    post_cert_status(UI_WIFI_CERT_IDENTITY, UI_WIFI_CA_STATE_VALIDATING,
                     cmd->ca_path, "", NULL);

    if (!wifi_cert_source_is_on_sdcard(cmd->ca_path)) {
        post_cert_status(UI_WIFI_CERT_IDENTITY, UI_WIFI_CA_STATE_ERROR,
                         cmd->ca_path, "Certificate must be on the SD card",
                         NULL);
        goto out;
    }
    const char *dot = strrchr(cmd->ca_path, '.');
    if (dot == NULL || strcasecmp(dot, ".pfx") != 0) {
        post_cert_status(UI_WIFI_CERT_IDENTITY, UI_WIFI_CA_STATE_ERROR,
                         cmd->ca_path, "Only .pfx files", NULL);
        goto out;
    }

    wifi_identity_info_t info;
    wifi_pfx_result_t res = wifi_pkcs12_import(cmd->ca_path, cmd->password,
                                               cmd->cred_slot, &info);
    if (res != WIFI_PFX_OK) {
        // Non-secret class only: "Wrong password" and "Unsupported legacy
        // encryption" are distinct so the user knows which problem they have.
        post_cert_status(UI_WIFI_CERT_IDENTITY, UI_WIFI_CA_STATE_ERROR,
                         cmd->ca_path, wifi_pkcs12_error_text(res), NULL);
        goto out;
    }

    ESP_LOGI(TAG, "EAP-TLS identity imported (slot %u, %s-%u)",
             (unsigned)cmd->cred_slot,
             info.key_type == WIFI_IDENTITY_KEY_EC ? "EC" : "RSA",
             (unsigned)info.key_bits);
    // Pass the cert-derived identity so the UI can pre-fill the (editable) EAP
    // Identity field. info.subject is the subject email when present, else CN.
    post_cert_status(UI_WIFI_CERT_IDENTITY, UI_WIFI_CA_STATE_VALID,
                     cmd->ca_path, "", info.subject);
    memset(&info, 0, sizeof(info));

out:
    memset(cmd->password, 0, sizeof(cmd->password));
}

// Enterprise PEAP/MSCHAPv2 connect attempt (AL-FR-152); worker task only.
// Mirrors do_connect(): the wait spans association + EAP/TLS handshake +
// DHCP. cmd->password and cmd->identity are zeroed here and never logged.
static void do_connect_peap_once(wifi_cmd_t *cmd)
{
    uint8_t *ca_buf = NULL;
    size_t ca_len = 0;

    if (ensure_wifi_started() != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi module not responding");
        goto out;
    }

    if (ensure_sta_events_registered() != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi event setup failed");
        goto out;
    }

    bool supported = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        supported = s_model.enterprise_supported && c6_update_enterprise_allowed();
        xSemaphoreGive(s_lock);
    }
    if (!supported) {
        // Capability gate (AL-FR-120/BS-TC-020): the C6 firmware does
        // not transport the EAP RPCs.
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Enterprise not supported by Wi-Fi module");
        goto out;
    }

    if (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && !cmd->has_pin) {
        // Accept-at-Runtime must be probed and accepted first: the command
        // router sends the no-pin case to do_cert_probe, so reaching here
        // without a pin would mean an unverified connect. Refuse it (S5-FR-095).
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Server certificate not yet accepted");
        goto out;
    }

    if (cmd->ca_mode == UI_WIFI_CA_PICK_FILE) {
        // No clock gate on purpose (AL-FR-124 limitation): certificate
        // validity-period checking is architecturally unavailable — the
        // chain is validated on the C6, whose clock is never synced, so
        // requiring host time here would only block first-boot enterprise
        // connects (Wi-Fi needed for NTP) without adding any validation.
        // The server chain is verified against the imported CA; expiry is
        // not checked.
        const char *ca_error = NULL;
        ca_buf = load_ca_file(cmd->ca_path, &ca_len, &ca_error);
        if (ca_buf == NULL) {
            // Never fall back to an unvalidated connect (AL-FR-153).
            set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                            "CA file missing - re-pick certificate");
            goto out;
        }
    }

    // Re-connecting (possibly to a different AP): drop the current link
    // first so the disconnect event cannot race the new attempt.
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        bool was_connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        s_connect_in_progress = true;
        xSemaphoreGive(s_lock);
        if (was_connected) {
            (void)esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    xEventGroupClearBits(s_conn_events,
                         WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED);

    // Reset any stale EAP state, then load this attempt's credentials. The
    // C6 copies each buffer during the (synchronous) RPC, so nothing
    // here needs to outlive the calls (AL-FR-127). The single Identity
    // field feeds both the EAP identity and the MSCHAPv2 username
    // (AL-FR-122).
    eap_teardown();
    // Mark the C6 EAP state dirty BEFORE loading credentials: any
    // failure below must make the next eap_teardown() actually clear the
    // C6, or a stale CA cert from a failed validated attempt would poison
    // later Do-Not-Validate connects (validation silently on).
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_eap_active = true;
        xSemaphoreGive(s_lock);
    }

    // Accept-at-Runtime: arm pin enforcement AFTER the teardown that cleared it.
    // No ca_cert is set for this mode, so the pinned fingerprint is the sole
    // trust decision — the phase-1 tunnel completes only if the server presents
    // exactly this certificate (S5-FR-095).
    if (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && cmd->has_pin) {
        if (wifi_cert_pin_set(cmd->server_pin) != ESP_OK) {
            set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                            "Requires co-processor update");
            eap_teardown();
            goto out_clear_progress;
        }
    }

    esp_err_t ret = esp_eap_client_set_identity(
        (const unsigned char *)cmd->identity, (int)strlen(cmd->identity));
    if (ret == ESP_OK) {
        ret = esp_eap_client_set_username(
            (const unsigned char *)cmd->identity,
            (int)strlen(cmd->identity));
    }
    if (ret == ESP_OK) {
        ret = esp_eap_client_set_password(
            (const unsigned char *)cmd->password,
            (int)strlen(cmd->password));
    }
    if (ret == ESP_OK) {
        // Pin the method to PEAP; MSCHAPv2 is PEAP's default phase-2.
        ret = esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP);
    }
    if (ret == ESP_OK) {
        // Explicit policy, not a default: certificate validity-period
        // checking must stay off on the C6 (its clock is never synced —
        // 1970 would fail every validated connect). Documented AL-FR-124
        // limitation: chain-of-trust is verified, expiry is not.
        ret = esp_eap_client_set_disable_time_check(true);
    }
    if (ret == ESP_OK && ca_buf != NULL) {
        // NUL-terminated PEM; the length counts the terminator (AL-FR-126).
        // The C6 copies the buffer during the synchronous RPC, so it can
        // be zeroed and freed right after the call returns (AL-FR-127).
        ret = esp_eap_client_set_ca_cert(ca_buf, (int)(ca_len + 1));
    }
    if (ca_buf != NULL) {
        memset(ca_buf, 0, ca_len + 1);
        free(ca_buf);
        ca_buf = NULL;
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "EAP setup failed (%s)", esp_err_to_name(ret));
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "EAP setup failed");
        eap_teardown();
        goto out_clear_progress;
    }

    wifi_config_t config;
    memset(&config, 0, sizeof(config));
    strlcpy((char *)config.sta.ssid, cmd->ssid, sizeof(config.sta.ssid));
    // No PSK: credentials go through the EAP client.
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
    config.sta.pmf_cfg.capable = true;
    // WPA3-Enterprise requires protected management frames.
    config.sta.pmf_cfg.required = cmd->wpa3;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    ESP_LOGI(TAG, "Connecting to \"%s\" (PEAP)", cmd->ssid);
    set_conn_status(UI_WIFI_CONN_CONNECTING, cmd->ssid, "", "");

    ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    memset(&config, 0, sizeof(config));
    if (ret == ESP_OK) {
        // s_eap_active is already set (before credential loading).
        ret = esp_wifi_sta_enterprise_enable();
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_connect();
    }
    if (ret != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        ret == ESP_FAIL ? "Wi-Fi module not responding"
                                        : esp_err_to_name(ret));
        eap_teardown();
        goto out_clear_progress;
    }

    EventBits_t bits = xEventGroupWaitBits(
        s_conn_events, WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED,
        pdTRUE, pdFALSE, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_PEAP_MS));

    if (bits & WIFI_CONN_BIT_GOT_IP) {
        esp_netif_ip_info_t ip_info;
        char ip_str[16] = "";
        if (esp_netif_get_ip_info(s_sta_netif, &ip_info) == ESP_OK) {
            snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip_info.ip));
        }
        ESP_LOGI(TAG, "Connected to \"%s\" with IP %s (PEAP)", cmd->ssid,
                 ip_str);
        // Checkbox checked: persist the enterprise profile (schema v2,
        // AL-FR-155) before the secrets are zeroed. Unchecked: session-only
        // credential, and any stale profile for this SSID is dropped.
        if (cmd->auto_connect) {
            wifi_cred_trust_t trust =
                (cmd->ca_mode == UI_WIFI_CA_PICK_FILE) ? WIFI_CRED_TRUST_CA_FILE
                : (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME)
                    ? WIFI_CRED_TRUST_RUNTIME_PIN
                    : WIFI_CRED_TRUST_NONE;
            wifi_cred_profile_t profile = {
                .security = WIFI_CRED_SEC_PEAP,
                .ca_mode = cmd->ca_mode,
                .wpa3 = cmd->wpa3 ? 1 : 0,
                .auto_connect = true,
                .server_trust_mode = (uint8_t)trust,
            };
            strlcpy(profile.ssid, cmd->ssid, sizeof(profile.ssid));
            strlcpy(profile.identity, cmd->identity,
                    sizeof(profile.identity));
            strlcpy(profile.password, cmd->password,
                    sizeof(profile.password));
            strlcpy(profile.ca_path, cmd->ca_path, sizeof(profile.ca_path));
            // Persist the accepted TOFU fingerprint so future connects enforce
            // it without another probe (S5-FR-096).
            if (trust == WIFI_CRED_TRUST_RUNTIME_PIN && cmd->has_pin) {
                profile.pin_count = 1;
                memcpy(profile.server_pins[0], cmd->server_pin,
                       WIFI_CRED_PIN_LEN);
            }
            if (wifi_credentials_save_profile(&profile) != ESP_OK) {
                ESP_LOGW(TAG, "Could not save Wi-Fi profile; "
                         "connection unaffected");
            }
            memset(&profile, 0, sizeof(profile));
        } else {
            (void)wifi_credentials_forget(cmd->ssid);
        }
        finish_connect_success(cmd->ssid, ip_str);
        goto out;
    }

    // Failure: timed out or rejected. With a runtime pin armed, an 802.1X
    // rejection is the C6 refusing a changed server certificate, not a bad
    // credential (S5-FR-095) — report_connect_failure distinguishes them. Leave
    // no secrets resident.
    report_connect_failure(cmd->ssid, bits, true,
                           cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME &&
                               cmd->has_pin);
    eap_teardown();

out_clear_progress:
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_connect_in_progress = false;
        xSemaphoreGive(s_lock);
    }
out:
    memset(cmd->password, 0, sizeof(cmd->password));
    memset(cmd->identity, 0, sizeof(cmd->identity));
}

// Whether the client-issuing intermediates from the PFX are transmitted to the
// RADIUS server alongside the leaf certificate, as one concatenated PEM buffer.
//
// UNVERIFIED until the Phase 1 hardware spike (S5-TC-003c / S5-FR-058): mbedTLS
// parses concatenated PEM happily, but whether the C6 supplicant actually sends
// the extra certificates in its TLS Certificate message is unproven. Defaulting
// to false is the conservative choice: leaf-only fails ONLY when the RADIUS
// server lacks the client-issuing intermediates (a server-side misconfiguration
// with a clear error), whereas sending a multi-cert buffer to a supplicant that
// rejects it would break EVERY connect, including single-CA deployments.
//
// Flip to true once the spike proves the chain is transmitted.
#define WIFI_TLS_SEND_CLIENT_CHAIN false

// Loads one PEM item from the identity store into a fresh PSRAM buffer.
// *out_len excludes the NUL; the EAP API is handed (len + 1) — AL-FR-126.
static char *load_identity_pem(uint8_t slot, wifi_identity_item_t item,
                               size_t max_len, size_t *out_len)
{
    char *buf = heap_caps_malloc(max_len + 1,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        return NULL;
    }
    if (wifi_identity_read(slot, item, buf, max_len + 1, out_len) != ESP_OK) {
        memset(buf, 0, max_len + 1);
        free(buf);
        return NULL;
    }
    return buf;
}

static void free_identity_pem(char *buf, size_t max_len)
{
    if (buf != NULL) {
        // Key material: wiped before release, PSRAM included (it survives a
        // warm reset).
        memset(buf, 0, max_len + 1);
        free(buf);
    }
}

// Enterprise EAP-TLS connect attempt (S5-FR-050/051); worker task only.
// Mirrors do_connect_peap(), with certificate-based authentication in place of
// username/password: no set_username, no set_password.
static void do_connect_tls_once(wifi_cmd_t *cmd)
{
    uint8_t *ca_buf = NULL;
    size_t ca_len = 0;
    char *cert_pem = NULL;
    size_t cert_len = 0;
    char *key_pem = NULL;
    size_t key_len = 0;

    // The client_cert buffer holds the leaf, plus the issuing chain when that is
    // enabled (see WIFI_TLS_SEND_CLIENT_CHAIN).
    const size_t cert_buf_max = WIFI_TLS_SEND_CLIENT_CHAIN
                                    ? (WIFI_IDENTITY_CERT_MAX +
                                       WIFI_IDENTITY_CHAIN_MAX)
                                    : WIFI_IDENTITY_CERT_MAX;

    if (ensure_wifi_started() != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi module not responding");
        goto out;
    }
    if (ensure_sta_events_registered() != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Wi-Fi event setup failed");
        goto out;
    }

    bool supported = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        supported = s_model.enterprise_supported && c6_update_enterprise_allowed();
        xSemaphoreGive(s_lock);
    }
    if (!supported) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Enterprise not supported by Wi-Fi module");
        goto out;
    }

    if (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && !cmd->has_pin) {
        // Accept-at-Runtime with no accepted fingerprint yet: the first-time
        // probe/review flow (do_cert_probe) handles acceptance, not this connect
        // path. Reaching here without a pin means the profile was saved before a
        // certificate was accepted — re-run the review.
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Server certificate not accepted - re-pick");
        goto out;
    }

    // The client identity: certificate + private key, from the encrypted store.
    cert_pem = load_identity_pem(cmd->cred_slot, WIFI_IDENTITY_ITEM_CERT,
                                 cert_buf_max, &cert_len);
    key_pem = load_identity_pem(cmd->cred_slot, WIFI_IDENTITY_ITEM_KEY,
                                WIFI_IDENTITY_KEY_MAX, &key_len);
    if (cert_pem == NULL || key_pem == NULL) {
        // The profile references a slot whose material is gone or corrupt (the
        // store refuses to hand back key material that fails its CRC check).
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Certificate missing - re-import it");
        goto out;
    }

#if WIFI_TLS_SEND_CLIENT_CHAIN
    // Append the client-issuing intermediates so the RADIUS server can build a
    // path to its trusted client CA without holding them itself. The buffer was
    // sized for leaf + chain above.
    {
        size_t chain_len = 0;
        if (wifi_identity_read(cmd->cred_slot, WIFI_IDENTITY_ITEM_CHAIN,
                               cert_pem + cert_len,
                               cert_buf_max + 1 - cert_len,
                               &chain_len) == ESP_OK) {
            cert_len += chain_len;
            cert_pem[cert_len] = '\0';
        }
        // A missing chain is not an error: many identities are issued directly
        // by the root, and the server may already hold the intermediates.
    }
#endif

    if (cmd->ca_mode == UI_WIFI_CA_PICK_FILE) {
        // The SERVER's CA — the trust anchor for the RADIUS server's
        // certificate. This is commonly a DIFFERENT CA than the one that issued
        // our client certificate (S5-FR-024), which is why it comes from the
        // separate CA-import flow and never from the PFX's own chain.
        //
        // No clock gate, as for PEAP: the C6's clock is never synced, so the
        // chain is verified but expiry is not (AL-FR-124).
        const char *ca_error = NULL;
        ca_buf = load_ca_file(cmd->ca_path, &ca_len, &ca_error);
        if (ca_buf == NULL) {
            set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                            "CA file missing - re-pick certificate");
            goto out;
        }
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        bool was_connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        s_connect_in_progress = true;
        xSemaphoreGive(s_lock);
        if (was_connected) {
            (void)esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    xEventGroupClearBits(s_conn_events,
                         WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED);

    eap_teardown();
    // Dirty BEFORE loading credentials, exactly as the PEAP path does: any
    // failure below must make the next teardown actually clear the C6.
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_eap_active = true;
        xSemaphoreGive(s_lock);
    }

    // Accept-at-Runtime: arm pin enforcement AFTER the teardown that just
    // cleared it. The handshake then completes only if the server presents
    // exactly this fingerprint (S5-FR-095) — no ca_cert is set for this mode
    // (ca_buf stays NULL), so the pin IS the trust decision.
    if (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && cmd->has_pin) {
        if (wifi_cert_pin_set(cmd->server_pin) != ESP_OK) {
            set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                            "Requires co-processor update");
            eap_teardown();
            goto out_clear_progress;
        }
    }

    // EAP still carries an outer identity, and RADIUS routes on it. The TLS
    // screen has no identity field (the certificate IS the credential), so when
    // the caller supplies none it is taken from the certificate's subject CN,
    // captured at import. A deployment that needs a specific outer identity or
    // realm (e.g. "anonymous@example.com") would need that field back — see
    // S5-FR-052.
    if (cmd->identity[0] == '\0') {
        wifi_identity_info_t info;
        if (wifi_identity_get_info(cmd->cred_slot, &info) == ESP_OK &&
            info.subject[0] != '\0') {
            strlcpy(cmd->identity, info.subject, sizeof(cmd->identity));
        }
        memset(&info, 0, sizeof(info));
    }
    if (cmd->identity[0] == '\0') {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "Certificate has no usable identity");
        eap_teardown();
        goto out_clear_progress;
    }

    esp_err_t ret = esp_eap_client_set_identity(
        (const unsigned char *)cmd->identity, (int)strlen(cmd->identity));
    if (ret == ESP_OK) {
        ret = esp_eap_client_set_eap_methods(ESP_EAP_TYPE_TLS);
    }
    if (ret == ESP_OK) {
        ret = esp_eap_client_set_disable_time_check(true);
    }
    if (ret == ESP_OK && ca_buf != NULL) {
        ret = esp_eap_client_set_ca_cert(ca_buf, (int)(ca_len + 1));
    }
    if (ret == ESP_OK) {
        // Lengths INCLUDE the terminating NUL (AL-FR-126). The private key was
        // decrypted on this processor during import, so the key-password
        // argument is NULL: the PFX password is never sent to the C6
        // (S5-FR-019).
        ret = esp_eap_client_set_certificate_and_key(
            (const unsigned char *)cert_pem, (int)(cert_len + 1),
            (const unsigned char *)key_pem, (int)(key_len + 1), NULL, 0);
    }

    // The C6 copies every buffer during the synchronous RPC, so none of this
    // needs to outlive the calls (AL-FR-127).
    if (ca_buf != NULL) {
        memset(ca_buf, 0, ca_len + 1);
        free(ca_buf);
        ca_buf = NULL;
    }
    free_identity_pem(cert_pem, cert_buf_max);
    cert_pem = NULL;
    free_identity_pem(key_pem, WIFI_IDENTITY_KEY_MAX);
    key_pem = NULL;

    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "EAP-TLS setup failed (%s)", esp_err_to_name(ret));
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        "EAP setup failed");
        eap_teardown();
        goto out_clear_progress;
    }

    wifi_config_t config;
    memset(&config, 0, sizeof(config));
    strlcpy((char *)config.sta.ssid, cmd->ssid, sizeof(config.sta.ssid));
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = cmd->wpa3;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    // NO bssid_set / channel pin, and NO 802.11k/v (rm/btm) here.
    //
    // Both were tried against the intermittent reconnect failures on the UniFi
    // network and neither helped — BSSID pinning is counter-indicated for a BTM
    // network, and enabling 11k/v made the failures WORSE on hardware
    // (2026-07-12). This is the plain association the first successful connects
    // used. The 11kv config bits stay off, so the 11kv-capable C6 behaves
    // exactly like the pre-11kv one; the real cause is still being diagnosed
    // from the UniFi controller side.
    ESP_LOGI(TAG, "Connecting to \"%s\" (EAP-TLS)", cmd->ssid);
    // Confirms this attempt loaded a complete identity — the point of comparison
    // between a manual connect and an auto-join. Sizes and lengths only, never
    // the identity value or any key material (S5-FR-021). If auto-join ever
    // shows different numbers than a working manual connect, the profile or the
    // stored material is the problem; identical numbers point at RF or timing.
    ESP_LOGI(TAG, "  EAP-TLS material: identity=%uch cert=%uB key=%uB ca=%s "
                  "wpa3=%d ca_mode=%u",
             (unsigned)strlen(cmd->identity), (unsigned)cert_len,
             (unsigned)key_len, ca_len > 0 ? "set" : "none", (int)cmd->wpa3,
             (unsigned)cmd->ca_mode);
    set_conn_status(UI_WIFI_CONN_CONNECTING, cmd->ssid, "", "");

    ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    memset(&config, 0, sizeof(config));
    if (ret == ESP_OK) {
        ret = esp_wifi_sta_enterprise_enable();
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_connect();
    }
    if (ret != ESP_OK) {
        set_conn_status(UI_WIFI_CONN_FAILED, cmd->ssid, "",
                        ret == ESP_FAIL ? "Wi-Fi module not responding"
                                        : esp_err_to_name(ret));
        eap_teardown();
        goto out_clear_progress;
    }

    // Same 30 s enterprise window as PEAP (AL-FR-134): the RADIUS backend can
    // stall well past the 20 s Personal bound.
    EventBits_t bits = xEventGroupWaitBits(
        s_conn_events, WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED,
        pdTRUE, pdFALSE, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_PEAP_MS));

    if (bits & WIFI_CONN_BIT_GOT_IP) {
        esp_netif_ip_info_t ip_info;
        char ip_str[16] = "";
        if (esp_netif_get_ip_info(s_sta_netif, &ip_info) == ESP_OK) {
            snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&ip_info.ip));
        }
        ESP_LOGI(TAG, "Connected to \"%s\" with IP %s (EAP-TLS)", cmd->ssid,
                 ip_str);
        if (cmd->auto_connect) {
            // Profile v3: metadata only. The certificate and key stay in the
            // identity store; the profile just names the slot (S5-FR-035).
            wifi_cred_trust_t trust =
                (cmd->ca_mode == UI_WIFI_CA_PICK_FILE) ? WIFI_CRED_TRUST_CA_FILE
                : (cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME)
                    ? WIFI_CRED_TRUST_RUNTIME_PIN
                    : WIFI_CRED_TRUST_NONE;
            wifi_cred_profile_t profile = {
                .security = WIFI_CRED_SEC_EAP_TLS,
                .ca_mode = cmd->ca_mode,
                .wpa3 = cmd->wpa3 ? 1 : 0,
                .auto_connect = true,
                .credential_slot = cmd->cred_slot,
                .server_trust_mode = (uint8_t)trust,
            };
            strlcpy(profile.ssid, cmd->ssid, sizeof(profile.ssid));
            strlcpy(profile.identity, cmd->identity, sizeof(profile.identity));
            strlcpy(profile.ca_path, cmd->ca_path, sizeof(profile.ca_path));
            // Persist the accepted TOFU fingerprint so future connects enforce
            // it without another probe (S5-FR-096).
            if (trust == WIFI_CRED_TRUST_RUNTIME_PIN && cmd->has_pin) {
                profile.pin_count = 1;
                memcpy(profile.server_pins[0], cmd->server_pin,
                       WIFI_CRED_PIN_LEN);
            }
            if (wifi_credentials_save_profile(&profile) != ESP_OK) {
                ESP_LOGW(TAG, "Could not save Wi-Fi profile; "
                         "connection unaffected");
            }
            memset(&profile, 0, sizeof(profile));
        } else {
            (void)wifi_credentials_forget(cmd->ssid);
        }
        // No eap_teardown() here on purpose: the C6 must keep the certificate
        // and key for the life of the connection so AP-initiated
        // re-authentication can succeed (S5-FR-053).
        finish_connect_success(cmd->ssid, ip_str);
        goto out;
    }

    // A certificate rejected by RADIUS arrives as reason 23 -> "Credentials
    // rejected", which stops the automatic retries (AL-FR-135/S5-FR-056). With a
    // runtime pin armed, that same reason 23 means the server certificate no
    // longer matches the pin -> "Server certificate changed" (S5-FR-095).
    report_connect_failure(cmd->ssid, bits, true,
                           cmd->ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME &&
                               cmd->has_pin);
    eap_teardown();

out_clear_progress:
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_connect_in_progress = false;
        xSemaphoreGive(s_lock);
    }
out:
    if (ca_buf != NULL) {
        memset(ca_buf, 0, ca_len + 1);
        free(ca_buf);
    }
    free_identity_pem(cert_pem, cert_buf_max);
    free_identity_pem(key_pem, WIFI_IDENTITY_KEY_MAX);
    // Identity is privacy-sensitive (AL-FR-152). There is no password on the
    // TLS path, but the command is zeroed wholesale anyway.
    memset(cmd->identity, 0, sizeof(cmd->identity));
    memset(cmd->password, 0, sizeof(cmd->password));
}

typedef void (*enterprise_connect_attempt_fn_t)(wifi_cmd_t *cmd);

static bool enterprise_connect_retryable_failure(void)
{
    char error[UI_WIFI_STATUS_LEN] = "";
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        strlcpy(error, s_conn.error, sizeof(error));
        xSemaphoreGive(s_lock);
    }

    return strcmp(error, "AP not responding") == 0 ||
           strcmp(error, "Authentication failed") == 0 ||
           strcmp(error, "Connection timed out") == 0 ||
           strcmp(error, "Network not found") == 0 ||
           strcmp(error, "Wi-Fi module not responding") == 0 ||
           strncmp(error, "Connection failed:",
                   strlen("Connection failed:")) == 0;
}

static bool enterprise_connect_is_connected(void)
{
    bool connected = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        xSemaphoreGive(s_lock);
    }
    return connected;
}

static void publish_deferred_connect_failure(void)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        post_conn_status_locked();
        xSemaphoreGive(s_lock);
    }
}

// User-initiated enterprise setup only. Saved-profile auto-join keeps using
// its existing long-lived exponential-backoff policy. Each attempt receives a
// private command copy because the single-attempt functions securely erase
// identity/password fields before returning.
static void do_enterprise_connect_with_retries(
    wifi_cmd_t *cmd, enterprise_connect_attempt_fn_t attempt_fn,
    const char *method)
{
    static const uint16_t retry_delays_ms[] = {1000, 2000};

    s_defer_enterprise_failure = true;
    for (uint8_t attempt = 0; attempt < WIFI_ENTERPRISE_USER_ATTEMPTS;
         attempt++) {
        wifi_cmd_t attempt_cmd = *cmd;
        ESP_LOGI(TAG, "User %s connect attempt %u/%u", method,
                 (unsigned)(attempt + 1),
                 (unsigned)WIFI_ENTERPRISE_USER_ATTEMPTS);
        attempt_fn(&attempt_cmd);
        memset(&attempt_cmd, 0, sizeof(attempt_cmd));

        if (enterprise_connect_is_connected()) {
            s_defer_enterprise_failure = false;
            break;
        }

        bool retryable = enterprise_connect_retryable_failure();
        bool have_retry = attempt + 1 < WIFI_ENTERPRISE_USER_ATTEMPTS;
        if (!retryable || !have_retry) {
            s_defer_enterprise_failure = false;
            publish_deferred_connect_failure();
            break;
        }

        ESP_LOGW(TAG, "Transient %s connect failure; retry %u/%u in %u ms",
                 method, (unsigned)(attempt + 2),
                 (unsigned)WIFI_ENTERPRISE_USER_ATTEMPTS,
                 (unsigned)retry_delays_ms[attempt]);
        // Every failed enterprise network attempt already reached either a
        // disconnect event or an explicit timeout disconnect. Clear the EAP
        // credentials/probe/pin state, then allow ESP-Hosted cleanup to settle
        // before configuring the next attempt.
        eap_teardown();
        vTaskDelay(pdMS_TO_TICKS(retry_delays_ms[attempt]));
    }

    s_defer_enterprise_failure = false;
    memset(cmd->identity, 0, sizeof(cmd->identity));
    memset(cmd->password, 0, sizeof(cmd->password));
}

// Formats a probe result into the display-only review event and posts it.
static void post_cert_review(const s5_cert_result_t *r)
{
    ui_event_t evt = { .type = UI_EVENT_WIFI_CERT_REVIEW };
    ui_wifi_cert_review_t *rev = &evt.data.wifi_cert_review;
    rev->ok = true;
    strlcpy(rev->subject, r->subject, sizeof(rev->subject));
    strlcpy(rev->issuer, r->issuer, sizeof(rev->issuer));
    strlcpy(rev->not_before, r->not_before, sizeof(rev->not_before));
    strlcpy(rev->not_after, r->not_after, sizeof(rev->not_after));
    rev->key_bits = r->key_bits;
    rev->self_signed = r->self_signed != 0;
    strlcpy(rev->key_type,
            r->key_type == S5_CERT_KEY_EC ? "EC"
            : r->key_type == S5_CERT_KEY_RSA ? "RSA" : "?",
            sizeof(rev->key_type));
    // SHA-256 as uppercase colon-hex, the format an administrator publishes.
    char *p = rev->fingerprint;
    for (int i = 0; i < S5_CERT_SHA256_LEN; i++) {
        p += snprintf(p, 4, "%02X%s", r->sha256[i],
                      i + 1 < S5_CERT_SHA256_LEN ? ":" : "");
    }
    // SHA-1 thumbprint as space-separated hex pairs, matching Windows'
    // certificate viewer so the user can eyeball it (display only).
    char *t = rev->thumbprint;
    for (int i = 0; i < S5_CERT_SHA1_LEN; i++) {
        t += snprintf(t, 4, "%02X%s", r->sha1[i],
                      i + 1 < S5_CERT_SHA1_LEN ? " " : "");
    }
    (void)ui_event_post(&evt);
}

static void post_cert_review_error(const char *error)
{
    if (s_defer_cert_review_error) {
        strlcpy(s_deferred_cert_review_error, error,
                sizeof(s_deferred_cert_review_error));
        return;
    }
    ui_event_t evt = { .type = UI_EVENT_WIFI_CERT_REVIEW };
    evt.data.wifi_cert_review.ok = false;
    strlcpy(evt.data.wifi_cert_review.error, error,
            sizeof(evt.data.wifi_cert_review.error));
    (void)ui_event_post(&evt);
}

// First-time Accept-at-Runtime: probe the server certificate, capture it, and
// post it for review — WITHOUT completing authentication or exposing any
// credential (S5-FR-090..093). Worker task only. The follow-up connect happens
// only if the user Accepts (do_cert_accept).
static void do_cert_probe_once(wifi_cmd_t *cmd)
{
    size_t cert_len = 0, key_len = 0;
    // PEAP and EAP-TLS share this two-pass probe flow; the method only changes
    // which credentials the probe installs and how the Accept reconnects.
    bool probe_peap = (cmd->type == WIFI_CMD_CONNECT_PEAP);
    if (ensure_wifi_started() != ESP_OK ||
        ensure_sta_events_registered() != ESP_OK) {
        post_cert_review_error("Wi-Fi module not responding");
        goto out;
    }
    bool supported = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        supported = s_model.enterprise_supported && c6_update_enterprise_allowed();
        xSemaphoreGive(s_lock);
    }
    if (!supported) {
        post_cert_review_error("Enterprise not supported by Wi-Fi module");
        goto out;
    }

    // Outer identity is still needed to start EAP. For EAP-TLS it may be derived
    // from the imported certificate when the field is empty; PEAP always carries
    // a user-entered identity (the UI gate requires it), and it has no identity
    // store slot, so the derive path is TLS-only.
    if (!probe_peap && cmd->identity[0] == '\0') {
        wifi_identity_info_t info;
        if (wifi_identity_get_info(cmd->cred_slot, &info) == ESP_OK) {
            strlcpy(cmd->identity, info.subject, sizeof(cmd->identity));
        }
        memset(&info, 0, sizeof(info));
    }
    if (cmd->identity[0] == '\0') {
        post_cert_review_error("Certificate has no usable identity");
        goto out;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        bool was_connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        s_connect_in_progress = true;
        xSemaphoreGive(s_lock);
        if (was_connected) {
            (void)esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    xEventGroupClearBits(s_conn_events,
                         WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED);

    eap_teardown(); // clean slate; also clears any prior probe/pin
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_eap_active = true;
        xSemaphoreGive(s_lock);
    }

    // Arm probe mode on the C6 AFTER the teardown that would clear it. The C6's
    // verify callback captures the server's leaf and deliberately fails the
    // handshake (S5-FR-091).
    uint32_t attempt_id = 0;
    if (wifi_cert_probe_arm(&attempt_id) != ESP_OK) {
        post_cert_review_error("Requires co-processor update");
        eap_teardown();
        goto out_clear;
    }

    // The probe must configure real credentials, even though it is only a probe
    // and completes no authentication. The C6 supplicant will not begin the TLS
    // exchange from an incomplete config — EAP-TLS with no client certificate
    // degrades to an EAP-Nak loop (S5-FR-093 revised, hardware-driven
    // 2026-07-12), and PEAP likewise needs its phase-2 credentials set before it
    // will start phase 1. Doing so is safe: the verify callback aborts when the
    // client validates the SERVER's certificate, which is BEFORE the client
    // sends anything of its own (the EAP-TLS client Certificate/CertificateVerify
    // flight, or the PEAP phase-2 MSCHAPv2 exchange inside the tunnel). No secret
    // reaches the wire. NO CA is set either way, so the --wrap forces
    // VERIFY_OPTIONAL and the callback runs.
    esp_err_t ret;
    if (probe_peap) {
        // PEAP probe: outer identity + inner username/password + PEAP method.
        ret = esp_eap_client_set_identity(
            (const unsigned char *)cmd->identity, (int)strlen(cmd->identity));
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_username(
                (const unsigned char *)cmd->identity,
                (int)strlen(cmd->identity));
        }
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_password(
                (const unsigned char *)cmd->password,
                (int)strlen(cmd->password));
        }
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP);
        }
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_disable_time_check(true);
        }
    } else {
        // EAP-TLS probe: outer identity + client certificate/key + TLS method.
        char *probe_cert = load_identity_pem(cmd->cred_slot,
                                             WIFI_IDENTITY_ITEM_CERT,
                                             WIFI_IDENTITY_CERT_MAX, &cert_len);
        char *probe_key = load_identity_pem(cmd->cred_slot,
                                            WIFI_IDENTITY_ITEM_KEY,
                                            WIFI_IDENTITY_KEY_MAX, &key_len);
        if (probe_cert == NULL || probe_key == NULL) {
            free_identity_pem(probe_cert, WIFI_IDENTITY_CERT_MAX);
            free_identity_pem(probe_key, WIFI_IDENTITY_KEY_MAX);
            post_cert_review_error("Certificate missing - re-import it");
            eap_teardown();
            goto out_clear;
        }
        ret = esp_eap_client_set_identity(
            (const unsigned char *)cmd->identity, (int)strlen(cmd->identity));
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_eap_methods(ESP_EAP_TYPE_TLS);
        }
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_disable_time_check(true);
        }
        if (ret == ESP_OK) {
            ret = esp_eap_client_set_certificate_and_key(
                (const unsigned char *)probe_cert, (int)(cert_len + 1),
                (const unsigned char *)probe_key, (int)(key_len + 1), NULL, 0);
        }
        // The C6 copies the buffers during the synchronous RPC (AL-FR-127).
        free_identity_pem(probe_cert, WIFI_IDENTITY_CERT_MAX);
        free_identity_pem(probe_key, WIFI_IDENTITY_KEY_MAX);
    }
    if (ret != ESP_OK) {
        post_cert_review_error("EAP setup failed");
        eap_teardown();
        goto out_clear;
    }

    wifi_config_t config;
    memset(&config, 0, sizeof(config));
    strlcpy((char *)config.sta.ssid, cmd->ssid, sizeof(config.sta.ssid));
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = cmd->wpa3;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    ESP_LOGI(TAG, "Probing server certificate for \"%s\"", cmd->ssid);
    set_conn_status(UI_WIFI_CONN_CONNECTING, cmd->ssid, "", "");

    ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    memset(&config, 0, sizeof(config));
    if (ret == ESP_OK) {
        ret = esp_wifi_sta_enterprise_enable();
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_connect();
    }
    if (ret != ESP_OK) {
        post_cert_review_error("Wi-Fi module not responding");
        eap_teardown();
        goto out_clear;
    }

    // The probe handshake is MEANT to fail (the callback aborts it), so a
    // disconnect is the expected, successful outcome. Bounded by the enterprise
    // window.
    (void)xEventGroupWaitBits(
        s_conn_events, WIFI_CONN_BIT_GOT_IP | WIFI_CONN_BIT_DISCONNECTED,
        pdTRUE, pdFALSE, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_PEAP_MS));

    // Ask the C6 to push what it captured, then wait briefly for it to arrive
    // on the RPC-callback task.
    (void)wifi_cert_probe_request_result(attempt_id);
    s5_cert_result_t result;
    memset(&result, 0, sizeof(result));
    bool got = false;
    for (int i = 0; i < 40; i++) {
        if (wifi_cert_probe_result_ready(attempt_id)) {
            got = wifi_cert_probe_get(attempt_id, &result) == ESP_OK;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    if (!got || !result.available) {
        post_cert_review_error("Could not read the server certificate");
        eap_teardown();
        goto out_clear;
    }

    // Hold the connect parameters + fingerprint for the Accept step.
    memset(&s_pending_probe, 0, sizeof(s_pending_probe));
    s_pending_probe.active = true;
    s_pending_probe.is_peap = probe_peap;
    strlcpy(s_pending_probe.ssid, cmd->ssid, sizeof(s_pending_probe.ssid));
    strlcpy(s_pending_probe.identity, cmd->identity,
            sizeof(s_pending_probe.identity));
    // PEAP needs its password again to complete the connect after Accept; it is
    // held here (worker-task-only state) until Accept/Reject, then zeroed.
    if (probe_peap) {
        strlcpy(s_pending_probe.password, cmd->password,
                sizeof(s_pending_probe.password));
    }
    s_pending_probe.cred_slot = cmd->cred_slot;
    s_pending_probe.wpa3 = cmd->wpa3;
    s_pending_probe.auto_connect = cmd->auto_connect;
    memcpy(s_pending_probe.sha256, result.sha256, S5_CERT_SHA256_LEN);

    ESP_LOGI(TAG, "Server certificate captured; awaiting user review");
    post_cert_review(&result);
    memset(&result, 0, sizeof(result));

    // Leave probe mode cleared but keep s_pending_probe; the C6 no longer needs
    // probe state. eap_teardown clears the probe on the C6 and the EAP config.
    eap_teardown();

out_clear:
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        s_connect_in_progress = false;
        xSemaphoreGive(s_lock);
    }
out:
    memset(cmd->identity, 0, sizeof(cmd->identity));
    memset(cmd->password, 0, sizeof(cmd->password));
}

static void do_cert_probe_with_retries(wifi_cmd_t *cmd)
{
    static const uint16_t retry_delays_ms[] = {1000, 2000};

    s_defer_cert_review_error = true;
    for (uint8_t attempt = 0; attempt < WIFI_ENTERPRISE_USER_ATTEMPTS;
         attempt++) {
        wifi_cmd_t attempt_cmd = *cmd;
        s_deferred_cert_review_error[0] = '\0';
        ESP_LOGI(TAG, "Server-certificate probe attempt %u/%u",
                 (unsigned)(attempt + 1),
                 (unsigned)WIFI_ENTERPRISE_USER_ATTEMPTS);
        do_cert_probe_once(&attempt_cmd);
        memset(&attempt_cmd, 0, sizeof(attempt_cmd));

        if (s_pending_probe.active) {
            s_defer_cert_review_error = false;
            break;
        }

        bool retryable =
            strcmp(s_deferred_cert_review_error,
                   "Could not read the server certificate") == 0 ||
            strcmp(s_deferred_cert_review_error,
                   "Wi-Fi module not responding") == 0;
        bool have_retry = attempt + 1 < WIFI_ENTERPRISE_USER_ATTEMPTS;
        if (!retryable || !have_retry) {
            s_defer_cert_review_error = false;
            post_cert_review_error(s_deferred_cert_review_error[0] != '\0'
                                       ? s_deferred_cert_review_error
                                       : "Could not read the server certificate");
            break;
        }

        ESP_LOGW(TAG, "Transient certificate-probe failure; retry %u/%u "
                      "in %u ms",
                 (unsigned)(attempt + 2),
                 (unsigned)WIFI_ENTERPRISE_USER_ATTEMPTS,
                 (unsigned)retry_delays_ms[attempt]);
        // do_cert_probe_once() tears probe/EAP state down on every armed-probe
        // exit. The delay lets the asynchronous hosted disconnect settle.
        vTaskDelay(pdMS_TO_TICKS(retry_delays_ms[attempt]));
    }

    s_defer_cert_review_error = false;
    s_deferred_cert_review_error[0] = '\0';
    memset(cmd->identity, 0, sizeof(cmd->identity));
    memset(cmd->password, 0, sizeof(cmd->password));
}

// User accepted the reviewed certificate: pin it and connect for real, reusing
// the probe's connect parameters (S5-FR-078 — a fresh connect, never a resumed
// handshake). Worker task only.
static void do_cert_accept(void)
{
    if (!s_pending_probe.active) {
        ESP_LOGW(TAG, "cert accept with no pending probe");
        return;
    }

    bool is_peap = s_pending_probe.is_peap;

    wifi_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = is_peap ? WIFI_CMD_CONNECT_PEAP : WIFI_CMD_CONNECT_TLS;
    cmd.ca_mode = UI_WIFI_CA_ACCEPT_RUNTIME;
    cmd.wpa3 = s_pending_probe.wpa3;
    cmd.auto_connect = s_pending_probe.auto_connect;
    cmd.cred_slot = s_pending_probe.cred_slot;
    cmd.has_pin = true;
    strlcpy(cmd.ssid, s_pending_probe.ssid, sizeof(cmd.ssid));
    strlcpy(cmd.identity, s_pending_probe.identity, sizeof(cmd.identity));
    if (is_peap) {
        strlcpy(cmd.password, s_pending_probe.password, sizeof(cmd.password));
    }
    memcpy(cmd.server_pin, s_pending_probe.sha256, S5_CERT_SHA256_LEN);

    // Clears the held password too.
    memset(&s_pending_probe, 0, sizeof(s_pending_probe));

    // The connect path arms the pin (after its teardown) and connects; on
    // success it persists the profile, including the accepted pin, via the
    // RUNTIME_PIN trust mode. Both paths zero the secret fields in cmd.
    if (is_peap) {
        do_enterprise_connect_with_retries(&cmd, do_connect_peap_once,
                                           "PEAP");
    } else {
        do_enterprise_connect_with_retries(&cmd, do_connect_tls_once,
                                           "EAP-TLS");
    }
    memset(&cmd, 0, sizeof(cmd));
}

// User rejected the reviewed certificate: discard everything, no connect
// (S5-FR-077). Worker task only.
static void do_cert_reject(void)
{
    memset(&s_pending_probe, 0, sizeof(s_pending_probe));
    (void)wifi_cert_probe_clear();
    ESP_LOGI(TAG, "server certificate rejected by user");
}

static void cancel_retry_locked(void)
{
    s_retry_pending = false;
    s_retry_index = 0;
    s_retry_auth_streak = 0;
}

// Schedule the next automatic join attempt. Caller holds s_lock.
static void schedule_retry_locked(void)
{
    if (atomic_load_explicit(&s_sleep_request, memory_order_acquire) & 1U) return;
    uint8_t max_index = (uint8_t)(sizeof(k_retry_delays_s) /
                                  sizeof(k_retry_delays_s[0]) - 1);
    if (s_retry_pending) {
        return;
    }
    if (s_retry_index > max_index) {
        s_retry_index = max_index;
    }
    s_retry_due_us = esp_timer_get_time() +
        (int64_t)k_retry_delays_s[s_retry_index] * 1000000;
    s_retry_pending = true;
    ESP_LOGW(TAG, "Next automatic join attempt in %u s",
             (unsigned)k_retry_delays_s[s_retry_index]);
}

// Connect to `ssid` using the stored profile (worker task only); PEAP
// profiles route to the enterprise path (AL-FR-156). Returns true when the
// attempt ended CONNECTED.
static bool connect_with_saved_profile(const char *ssid)
{
    wifi_cred_profile_t profile;
    if (wifi_credentials_get_profile(ssid, &profile) != ESP_OK) {
        ESP_LOGW(TAG, "No stored profile for \"%s\"", ssid);
        set_conn_status(UI_WIFI_CONN_FAILED, ssid, "", "No saved password");
        return false;
    }

    wifi_cmd_t cmd = {
        // A stored profile connecting by itself stays stored.
        .auto_connect = true,
    };
    if (!c6_update_enterprise_allowed() &&
        (profile.security == WIFI_CRED_SEC_PEAP || profile.security == WIFI_CRED_SEC_EAP_TLS)) {
        memset(&profile, 0, sizeof(profile));
        set_conn_status(UI_WIFI_CONN_FAILED, ssid, "", "WPA-ENT requires C6 update.");
        return false;
    }
    strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));
    strlcpy(cmd.password, profile.password, sizeof(cmd.password));
    if (profile.security == WIFI_CRED_SEC_PEAP) {
        cmd.type = WIFI_CMD_CONNECT_PEAP;
        strlcpy(cmd.identity, profile.identity, sizeof(cmd.identity));
        cmd.ca_mode = profile.ca_mode;
        strlcpy(cmd.ca_path, profile.ca_path, sizeof(cmd.ca_path));
        cmd.wpa3 = profile.wpa3 != 0;
        // Accept-at-Runtime PEAP profiles carry the accepted fingerprint; enforce
        // it on auto-join without another probe (S5-FR-096).
        if (profile.server_trust_mode == WIFI_CRED_TRUST_RUNTIME_PIN &&
            profile.pin_count > 0) {
            cmd.has_pin = true;
            memcpy(cmd.server_pin, profile.server_pins[0], WIFI_CRED_PIN_LEN);
        }
        memset(&profile, 0, sizeof(profile));
        do_connect_peap_once(&cmd); // zeroes cmd.password + cmd.identity
    } else if (profile.security == WIFI_CRED_SEC_EAP_TLS) {
        // Saved EAP-TLS profiles auto-join on the same terms as everything else
        // (S5-FR-055). The certificate and key come from the identity store, so
        // this works with the SD card removed — nothing is read from /sdcard at
        // connect time.
        cmd.type = WIFI_CMD_CONNECT_TLS;
        strlcpy(cmd.identity, profile.identity, sizeof(cmd.identity));
        cmd.ca_mode = profile.ca_mode;
        strlcpy(cmd.ca_path, profile.ca_path, sizeof(cmd.ca_path));
        cmd.wpa3 = profile.wpa3 != 0;
        cmd.cred_slot = profile.credential_slot;
        // Accept-at-Runtime profiles carry the accepted fingerprint; enforce it
        // on the auto-join without another probe (S5-FR-096).
        if (profile.server_trust_mode == WIFI_CRED_TRUST_RUNTIME_PIN &&
            profile.pin_count > 0) {
            cmd.has_pin = true;
            memcpy(cmd.server_pin, profile.server_pins[0], WIFI_CRED_PIN_LEN);
        }
        memset(&profile, 0, sizeof(profile));
        do_connect_tls_once(&cmd); // zeroes cmd.identity
    } else {
        cmd.type = WIFI_CMD_CONNECT;
        memset(&profile, 0, sizeof(profile));
        do_connect(&cmd); // zeroes cmd.password
    }

    bool connected = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        xSemaphoreGive(s_lock);
    }
    return connected;
}

// Join a saved network based on the current scan model. Preference order:
// prefer_ssid when visible and saved (the network we just lost), else the
// auto-connect selection when visible, else the strongest visible saved
// network, else a blind attempt (prefer_ssid or the selection — covers
// hidden SSIDs). Returns 1 when connected, 0 when an attempt was made and
// failed, -1 when there was no candidate to try.
static int auto_join(const char *prefer_ssid)
{
    char target[WIFI_CRED_SSID_LEN] = "";

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return -1;
    }
    bool skip = !s_model.enabled || s_conn.state == UI_WIFI_CONN_CONNECTED ||
                s_conn.state == UI_WIFI_CONN_CONNECTING;
    xSemaphoreGive(s_lock);
    if (skip) {
        return -1;
    }

    // Only profiles with "Reconnect Automatically" set are eligible.
    wifi_cred_meta_t meta[WIFI_CRED_MAX_PROFILES];
    uint8_t raw_count =
        wifi_credentials_load_meta(meta, WIFI_CRED_MAX_PROFILES);
    uint8_t meta_count = 0;
    for (uint8_t m = 0; m < raw_count; m++) {
        if (meta[m].auto_connect && (c6_update_enterprise_allowed() ||
            (meta[m].security != WIFI_CRED_SEC_PEAP && meta[m].security != WIFI_CRED_SEC_EAP_TLS))) {
            meta[meta_count++] = meta[m];
        }
    }
    if (meta_count == 0) {
        ESP_LOGI(TAG, "Auto-join: no auto-connect profiles (%u saved)",
                 (unsigned)raw_count);
        return -1;
    }

    bool prefer_eligible = false;
    if (prefer_ssid != NULL && prefer_ssid[0] != '\0') {
        for (uint8_t m = 0; m < meta_count; m++) {
            if (strcmp(meta[m].ssid, prefer_ssid) == 0) {
                prefer_eligible = true;
                break;
            }
        }
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return -1;
    }
    // Pass 1: the lost/preferred network, when visible and eligible.
    if (prefer_eligible) {
        for (uint8_t i = 0; i < s_model.network_count; i++) {
            if (strcmp(s_model.networks[i].ssid, prefer_ssid) == 0) {
                strlcpy(target, prefer_ssid, sizeof(target));
                break;
            }
        }
    }
    // Pass 2: strongest visible eligible network (saved rows float to the
    // top of the model strongest-first).
    if (target[0] == '\0') {
        for (uint8_t i = 0; i < s_model.network_count && target[0] == '\0';
             i++) {
            for (uint8_t m = 0; m < meta_count; m++) {
                if (strcmp(meta[m].ssid, s_model.networks[i].ssid) == 0) {
                    strlcpy(target, meta[m].ssid, sizeof(target));
                    break;
                }
            }
        }
    }
    // Capture the target's scanned signal, if it is visible, before releasing
    // the lock. A repeated NO_AP_FOUND (reason 201) or a fast AUTH_EXPIRE
    // (reason 2) on a weak signal points at RF, not firmware.
    int8_t target_rssi = 0;
    bool target_visible = false;
    if (target[0] != '\0') {
        for (uint8_t i = 0; i < s_model.network_count; i++) {
            if (strcmp(s_model.networks[i].ssid, target) == 0) {
                target_rssi = s_model.networks[i].rssi;
                target_visible = true;
                break;
            }
        }
    }
    xSemaphoreGive(s_lock);

    if (target[0] != '\0') {
        if (target_visible) {
            ESP_LOGI(TAG, "Auto-join target \"%s\": RSSI %d dBm (%u%%)", target,
                     (int)target_rssi,
                     (unsigned)percent_from_rssi(target_rssi));
        } else {
            ESP_LOGI(TAG, "Auto-join target \"%s\": not in the latest scan",
                     target);
        }
    }

    // Pass 3: nothing visible — blind attempt at the most recently used
    // eligible profile (hidden-SSID networks never appear in scans).
    if (target[0] == '\0') {
        uint32_t best_seq = 0;
        if (prefer_eligible) {
            strlcpy(target, prefer_ssid, sizeof(target));
        } else {
            for (uint8_t m = 0; m < meta_count; m++) {
                if (meta[m].last_used >= best_seq) {
                    best_seq = meta[m].last_used;
                    strlcpy(target, meta[m].ssid, sizeof(target));
                }
            }
        }
        if (target[0] != '\0') {
            ESP_LOGI(TAG, "Auto-join: no eligible network visible; trying "
                     "\"%s\" blind", target);
        }
    }

    if (target[0] == '\0') {
        ESP_LOGI(TAG, "Auto-join: no eligible network available");
        return -1;
    }

    ESP_LOGI(TAG, "Auto-joining \"%s\"", target);
    return connect_with_saved_profile(target) ? 1 : 0;
}

// A scheduled reconnect attempt came due. Re-scan and rejoin ANY saved
// network (preferring the one we lost) — a vanished AP must not starve
// other usable known networks.
static void do_reconnect(void)
{
    char lost[WIFI_CRED_SSID_LEN];

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    s_retry_pending = false;
    bool skip = !s_model.enabled || s_conn.state == UI_WIFI_CONN_CONNECTED;
    strlcpy(lost, s_conn.ssid, sizeof(lost));
    uint8_t attempt = s_retry_index;
    xSemaphoreGive(s_lock);
    if (skip) {
        return;
    }

    if (lost[0] != '\0') {
        ESP_LOGI(TAG, "Reconnect attempt %u (lost network \"%s\")",
                 (unsigned)(attempt + 1), lost);
    } else {
        ESP_LOGI(TAG, "Reconnect attempt %u (failover to a saved network)",
                 (unsigned)(attempt + 1));
    }
    do_scan(); // refresh visibility so auto_join can consider alternates
    int join = auto_join(lost[0] != '\0' ? lost : NULL);
    if (join > 0) {
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            cancel_retry_locked();
            xSemaphoreGive(s_lock);
        }
        return;
    }

    // Failed or nothing in range: reschedule with backoff — unless a stored
    // credential was rejected (stop rather than retry-storm, AL-FR-113).
    // "Authentication failed" (reason 202) also fires transiently with
    // correct credentials, so it gets a small bounded streak.
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        bool hard_auth = strcmp(s_conn.error, "Wrong password") == 0 ||
                         strcmp(s_conn.error, "Invalid password") == 0 ||
                         strcmp(s_conn.error, "Credentials rejected") == 0 ||
                         // A changed server certificate must not retry-storm; it
                         // needs human re-verification (S5-FR-095).
                         strcmp(s_conn.error, "Server certificate changed") == 0;
        bool soft_auth = join == 0 &&
                         strcmp(s_conn.error, "Authentication failed") == 0;
        if (soft_auth) {
            s_retry_auth_streak++;
        } else if (join == 0) {
            s_retry_auth_streak = 0;
        }

        if (!s_model.enabled || hard_auth || s_retry_auth_streak >= 4) {
            cancel_retry_locked();
            if (hard_auth || s_retry_auth_streak != 0) {
                ESP_LOGW(TAG, "Credential rejected; automatic reconnect "
                         "stopped");
            }
        } else {
            uint8_t max_index =
                (uint8_t)(sizeof(k_retry_delays_s) /
                          sizeof(k_retry_delays_s[0]) - 1);
            if (s_retry_index < max_index) {
                s_retry_index++;
            }
            s_conn.state = UI_WIFI_CONN_RETRY_WAIT;
            strlcpy(s_conn.error, "Reconnecting", sizeof(s_conn.error));
            schedule_retry_locked();
            post_conn_status_locked();
        }
        xSemaphoreGive(s_lock);
    }
}

static const char *authmode_str(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:            return "Open";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2-PSK";
    case WIFI_AUTH_WPA3_PSK:        return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3-PSK";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Enterprise";
    default:                        return "Unknown";
    }
}

// Gather and post the connection-details snapshot (worker task only; the
// AP-info call is a blocking RPC to the C6).
static void post_wifi_details(void)
{
    bool connected = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        xSemaphoreGive(s_lock);
    }
    if (!connected || s_sta_netif == NULL) {
        return;
    }

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return;
    }

    ui_event_t event = { .type = UI_EVENT_WIFI_DETAILS };
    ui_wifi_details_t *det = &event.data.wifi_details;

    strlcpy(det->ssid, (const char *)ap.ssid, sizeof(det->ssid));
    snprintf(det->bssid, sizeof(det->bssid),
             "%02x:%02x:%02x:%02x:%02x:%02x", ap.bssid[0], ap.bssid[1],
             ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5]);
    det->channel = ap.primary;
    det->rssi = ap.rssi;
    det->signal_percent = percent_from_rssi(ap.rssi);
    strlcpy(det->security, authmode_str(ap.authmode), sizeof(det->security));

    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(s_sta_netif, &ip_info) == ESP_OK) {
        snprintf(det->ip, sizeof(det->ip), IPSTR, IP2STR(&ip_info.ip));
        snprintf(det->netmask, sizeof(det->netmask), IPSTR,
                 IP2STR(&ip_info.netmask));
        snprintf(det->gateway, sizeof(det->gateway), IPSTR,
                 IP2STR(&ip_info.gw));
    }

    esp_netif_dns_info_t dns;
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) ==
            ESP_OK && dns.ip.u_addr.ip4.addr != 0) {
        snprintf(det->dns1, sizeof(det->dns1), IPSTR,
                 IP2STR(&dns.ip.u_addr.ip4));
    }
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_BACKUP, &dns) ==
            ESP_OK && dns.ip.u_addr.ip4.addr != 0) {
        snprintf(det->dns2, sizeof(det->dns2), IPSTR,
                 IP2STR(&dns.ip.u_addr.ip4));
    }

    esp_netif_dhcp_status_t dhcp_status;
    det->dhcp = esp_netif_dhcpc_get_status(s_sta_netif, &dhcp_status) ==
                    ESP_OK &&
                dhcp_status == ESP_NETIF_DHCP_STARTED;

    (void)ui_event_post(&event);
}

// Periodic RSSI refresh while connected (AL-FR-115): updates the status
// snapshot (title-bar tiers) and the pinned row's signal level silently
// (no model post — a full list re-render every poll would dismiss any
// revealed forget button).
static void do_rssi_poll(void)
{
    bool connected = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        connected = s_conn.state == UI_WIFI_CONN_CONNECTED;
        xSemaphoreGive(s_lock);
    }
    if (!connected) {
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_rssi_poll_due_us = 0;
            xSemaphoreGive(s_lock);
        }
        return;
    }

    wifi_ap_record_t ap;
    esp_err_t ret = esp_wifi_sta_get_ap_info(&ap);
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        if (ret == ESP_OK && s_conn.state == UI_WIFI_CONN_CONNECTED) {
            s_conn.rssi = ap.rssi;
            for (uint8_t i = 0; i < s_model.network_count; i++) {
                ui_wifi_network_t *net = &s_model.networks[i];
                if (net->connected) {
                    net->rssi = ap.rssi;
                    net->signal_level = signal_level_from_rssi(ap.rssi);
                }
            }
            post_conn_status_locked();
        }
        s_rssi_poll_due_us = esp_timer_get_time() + rssi_poll_interval_us();
        xSemaphoreGive(s_lock);
    }
    if (ret != ESP_OK) {
        ESP_LOGD(TAG, "RSSI poll failed (%s)", esp_err_to_name(ret));
    } else {
        diagnostic_network_rssi(ap.rssi, (uint32_t)esp_timer_get_time());
        diagnostic_network_bssid(ap.bssid, ap.rssi,
                                 (uint32_t)esp_timer_get_time());
        // Keep an open details screen fresh (UI ignores it elsewhere).
        post_wifi_details();
    }
}

// Erase a saved profile. If it is the current connection, disconnect too —
// and because the profile is gone before the disconnect event arrives, the
// unsolicited-disconnect handler will not schedule a reconnect to it.
// Other eligible profiles get a scheduled fail-over attempt instead.
static void do_forget(const char *ssid)
{
    // Capture the profile's imported CA reference before erasing it so an
    // unreferenced import can be cleaned up afterwards (best effort).
    char ca_path[WIFI_CRED_CA_PATH_LEN] = "";
    wifi_cred_meta_t ca_meta[WIFI_CRED_MAX_PROFILES];
    uint8_t ca_meta_count =
        wifi_credentials_load_meta(ca_meta, WIFI_CRED_MAX_PROFILES);
    for (uint8_t m = 0; m < ca_meta_count; m++) {
        if (strcmp(ca_meta[m].ssid, ssid) == 0) {
            strlcpy(ca_path, ca_meta[m].ca_path, sizeof(ca_path));
            break;
        }
    }

    if (wifi_credentials_forget(ssid) != ESP_OK) {
        ESP_LOGW(TAG, "No profile to forget for \"%s\"", ssid);
    }

    if (ca_path[0] != '\0') {
        bool referenced = false;
        ca_meta_count =
            wifi_credentials_load_meta(ca_meta, WIFI_CRED_MAX_PROFILES);
        for (uint8_t m = 0; m < ca_meta_count; m++) {
            if (strcmp(ca_meta[m].ca_path, ca_path) == 0) {
                referenced = true;
                break;
            }
        }
        if (!referenced) {
            if (remove(ca_path) == 0) {
                ESP_LOGI(TAG, "Removed unreferenced imported CA %s", ca_path);
            } else {
                ESP_LOGW(TAG, "Could not remove imported CA %s", ca_path);
            }
        }
    }

    bool was_connected = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        cancel_retry_locked();
        was_connected = s_conn.state == UI_WIFI_CONN_CONNECTED &&
                        strcmp(s_conn.ssid, ssid) == 0;
        for (uint8_t i = 0; i < s_model.network_count; i++) {
            ui_wifi_network_t *net = &s_model.networks[i];
            if (strcmp(net->ssid, ssid) == 0) {
                net->saved = false;
                if (!net->connected) {
                    snprintf(net->status, sizeof(net->status), "%u%%",
                             (unsigned)percent_from_rssi(net->rssi));
                }
            }
        }
        if (!was_connected) {
            post_model_locked();
        }
        xSemaphoreGive(s_lock);
    }

    if (was_connected) {
        (void)esp_wifi_disconnect();
        // Forgetting the current enterprise connection: drop its EAP
        // credentials from the C6 supplicant too (AL-FR-152).
        eap_teardown();
        // Fail over only when another auto-connect profile actually remains.
        // The forgotten SSID is already erased from the store, so this counts
        // only genuine alternates — without this check a device with no other
        // saved network would loop backoff forever, referencing the network it
        // was just told to forget.
        bool have_other = false;
        wifi_cred_meta_t meta[WIFI_CRED_MAX_PROFILES];
        uint8_t meta_n = wifi_credentials_load_meta(meta, WIFI_CRED_MAX_PROFILES);
        for (uint8_t i = 0; i < meta_n; i++) {
            if (meta[i].auto_connect) {
                have_other = true;
                break;
            }
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            // Forget everything about this SSID: it must no longer be the "last
            // connected" network that do_reconnect / auto_join key on.
            s_conn.state = UI_WIFI_CONN_IDLE;
            s_conn.ssid[0] = '\0';
            s_conn.ip[0] = '\0';
            s_conn.error[0] = '\0';
            // The failover attempt re-scans and auto_join picks from the
            // remaining saved networks (never the forgotten SSID — no prefer).
            if (s_model.enabled && have_other) {
                s_retry_index = 0;
                schedule_retry_locked();
            }
            post_conn_status_locked();
            xSemaphoreGive(s_lock);
        }
    }
}

static esp_err_t do_disable(void)
{
    bool started = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        started = s_wifi_started;
        s_connect_in_progress = false;
        cancel_retry_locked();
        s_rssi_poll_due_us = 0;
        s_idle_stop_due_us = 0;
        s_model.scanning = false;
        s_model.radio_sleeping = s_model.enabled;
        post_model_locked();
        s_conn.state = UI_WIFI_CONN_IDLE;
        s_conn.ssid[0] = '\0';
        s_conn.ip[0] = '\0';
        s_conn.error[0] = '\0';
        post_conn_status_locked();
        xSemaphoreGive(s_lock);
    }

    if (started) {
        (void)esp_wifi_disconnect();
        eap_teardown();
        esp_err_t ret = esp_wifi_stop();
        if (ret != ESP_OK && ret != ESP_ERR_WIFI_NOT_INIT) {
            ESP_LOGW(TAG, "esp_wifi_stop failed (%s)", esp_err_to_name(ret));
            return ret;
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_wifi_started = false;
            xSemaphoreGive(s_lock);
        }
    }
    // Do not rely solely on the remote disconnect event. A stopped hosted
    // radio must never leave SNTP/network state looking connected.
    time_sync_notify_network_down();
    return ESP_OK;
}

// Worker task only. Stop the remote Wi-Fi API before dismantling ESP-Hosted;
// the pinned 2.12.9 transport removes its RPC channels and SDIO resources in
// esp_hosted_deinit(). The C6 rail is changed only after both layers agree.
static esp_err_t power_down_c6(bool retain_for_deep_sleep)
{
    if (s_c6_powered_down) {
        return retain_for_deep_sleep ? board_c6_prepare_for_deep_sleep() : ESP_OK;
    }
    ESP_RETURN_ON_ERROR(do_disable(), TAG, "Wi-Fi stop before C6 shutdown");

    if (s_wifi_initialized) {
        esp_err_t ret = esp_wifi_deinit();
        if (ret != ESP_OK && ret != ESP_ERR_WIFI_NOT_INIT) {
            ESP_LOGE(TAG, "esp_wifi_deinit failed (%s)", esp_err_to_name(ret));
            return ret;
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_wifi_initialized = false;
            s_wifi_started = false;
            s_model.backend_available = false;
            xSemaphoreGive(s_lock);
        }
    }

    // esp_wifi_deinit() does not destroy the default station netif. Keeping
    // that object across a later esp_wifi_init() leaves its lwIP netif linked;
    // the remote Wi-Fi start path then tries to add it again and asserts
    // "netif already added". Recreate the default netif with each full radio
    // lifecycle, while retaining the process-wide esp_netif/event loop.
    if (s_sta_netif != NULL) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
    }

    bool locked = c6_sdmmc_lock("stopping the C6 transport");
    int hosted_ret = esp_hosted_deinit();
    if (hosted_ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_hosted_deinit failed (%s)",
                 esp_err_to_name((esp_err_t)hosted_ret));
        (void)esp_hosted_init();
        (void)esp_hosted_connect_to_slave();
        if (locked) c6_sdmmc_unlock();
        if (wifi_manager_is_enabled()) (void)ensure_wifi_started();
        return (esp_err_t)hosted_ret;
    }

    esp_err_t ret = retain_for_deep_sleep
        ? board_c6_prepare_for_deep_sleep()
        : board_c6_set_enabled(false);
    if (ret != ESP_OK) {
        // Keep the device usable when the final electrical step fails.
        (void)esp_hosted_init();
        (void)esp_hosted_connect_to_slave();
        if (locked) c6_sdmmc_unlock();
        if (wifi_manager_is_enabled()) (void)ensure_wifi_started();
        return ret;
    }
    if (locked) c6_sdmmc_unlock();
    s_c6_powered_down = true;
    battery_diagnostic_record_event("c6_transport_off",
                                    retain_for_deep_sleep ? "sleep_hold=true" :
                                                            "sleep_hold=false");
    ESP_LOGI(TAG, "fmt=1 event=c6_transport state=off sleep_hold=%s",
             retain_for_deep_sleep ? "true" : "false");
    return ESP_OK;
}

static esp_err_t restore_c6_after_cancelled_sleep(void)
{
    if (!s_c6_powered_down) return ESP_OK;
    bool locked = c6_sdmmc_lock("restoring the C6 transport");
    esp_err_t ret = board_c6_restore_after_sleep_failure();
    if (ret == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(10));
        ret = (esp_err_t)esp_hosted_init();
        if (ret == ESP_OK) ret = (esp_err_t)esp_hosted_connect_to_slave();
    }
    if (locked) c6_sdmmc_unlock();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "C6 transport restore failed (%s)", esp_err_to_name(ret));
        return ret;
    }
    s_c6_powered_down = false;
    battery_diagnostic_record_event("c6_transport_restored", "cancelled sleep");
    ESP_LOGI(TAG, "fmt=1 event=c6_transport state=restored");
    return ESP_OK;
}

static bool handle_sleep_request(void)
{
    uint32_t request = atomic_load_explicit(&s_sleep_request, memory_order_acquire);
    if ((request & 1U) == 0U) return false;

    esp_err_t ret = power_down_c6(true);
    eap_teardown();
    memset(&s_pending_probe, 0, sizeof(s_pending_probe));
    s_sleep_result = ret;
    atomic_store_explicit(&s_sleep_ack, request, memory_order_release);
    xEventGroupSetBits(s_conn_events, WIFI_SLEEP_ACK_BIT);

    // Do not dequeue commands or run retry/RSSI work after acknowledgement.
    // Cancellation also releases a teardown that finished after its deadline.
    while (atomic_load_explicit(&s_sleep_request, memory_order_acquire) == request) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    esp_err_t restore_ret = restore_c6_after_cancelled_sleep();
    if (restore_ret != ESP_OK) {
        ESP_LOGE(TAG, "Cancelled-sleep C6 restore failed (%s)",
                 esp_err_to_name(restore_ret));
        return true;
    }
    if ((atomic_load_explicit(&s_sleep_request, memory_order_acquire) & 1U) == 0U &&
        wifi_manager_is_enabled()) {
        do_scan();
        if (auto_join(NULL) == 0) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            schedule_retry_locked();
            xSemaphoreGive(s_lock);
        }
    }
    return true;
}

static void wifi_manager_task(void *arg)
{
    (void)arg;
    wifi_cmd_t cmd;

    // Bring-up only, and a no-op unless the SD card carries the trigger file.
    // Runs here rather than in an init path because parsing hostile ASN.1
    // belongs on this worker, and because the SD card is mounted long before
    // this task starts (main.c mounts it well ahead of app_tasks_start()).
    wifi_pkcs12_selftest_on_boot();

    for (;;) {
        if (handle_sleep_request()) continue;
        // Sleep until the next command — or until the earlier of a
        // scheduled reconnect attempt (AL-FR-113 backoff) and the periodic
        // RSSI poll while connected (AL-FR-115).
        TickType_t wait = portMAX_DELAY;
        typedef enum {
            WIFI_TIMEOUT_NONE,
            WIFI_TIMEOUT_RETRY,
            WIFI_TIMEOUT_RSSI,
            WIFI_TIMEOUT_IDLE,
        } wifi_timeout_t;
        wifi_timeout_t timeout_kind = WIFI_TIMEOUT_NONE;
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            int64_t due = -1;
            if (s_retry_pending) {
                due = s_retry_due_us;
                timeout_kind = WIFI_TIMEOUT_RETRY;
            }
            if (s_conn.state == UI_WIFI_CONN_CONNECTED &&
                s_rssi_poll_due_us != 0 &&
                (due < 0 || s_rssi_poll_due_us < due)) {
                due = s_rssi_poll_due_us;
                timeout_kind = WIFI_TIMEOUT_RSSI;
            }
            if (s_wifi_started && s_model.enabled &&
                !radio_lease_held_locked() && s_idle_stop_due_us != 0 &&
                (due < 0 || s_idle_stop_due_us < due)) {
                due = s_idle_stop_due_us;
                timeout_kind = WIFI_TIMEOUT_IDLE;
            }
            if (due >= 0) {
                int64_t remaining_us = due - esp_timer_get_time();
                wait = remaining_us > 0
                    ? pdMS_TO_TICKS((uint32_t)(remaining_us / 1000) + 1)
                    : 0;
            }
            xSemaphoreGive(s_lock);
        }

        if (xQueueReceive(s_cmd_queue, &cmd, wait) != pdTRUE) {
            if (handle_sleep_request()) continue;
            if (timeout_kind == WIFI_TIMEOUT_RETRY) {
                do_reconnect();
            } else if (timeout_kind == WIFI_TIMEOUT_RSSI) {
                do_rssi_poll();
            } else if (timeout_kind == WIFI_TIMEOUT_IDLE) {
                bool should_stop = false;
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                    if (!radio_lease_held_locked() && s_idle_stop_due_us != 0 &&
                        esp_timer_get_time() >= s_idle_stop_due_us) {
                        s_idle_stopped = true;
                        s_idle_stop_due_us = 0;
                        s_time_sync_pending = false;
                        should_stop = true;
                    }
                    xSemaphoreGive(s_lock);
                }
                if (should_stop) {
                    esp_err_t ret = power_down_c6(false);
                    ESP_LOGI(TAG, "Wi-Fi and C6 stopped after %u ms idle (%s)",
                             (unsigned)WIFI_IDLE_TIMEOUT_MS,
                             esp_err_to_name(ret));
                }
            }
            continue;
        }

        // Any externally visible Wi-Fi operation counts as activity. This
        // keeps an open settings interaction usable while retaining a bounded
        // radio-on time when no operation follows a successful connection.
        if (cmd.type != WIFI_CMD_KICK && cmd.type != WIFI_CMD_STOP_IDLE &&
            xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            if (s_wifi_started && s_model.enabled) {
                s_idle_stop_due_us = esp_timer_get_time() +
                    (int64_t)WIFI_IDLE_TIMEOUT_MS * 1000;
            }
            xSemaphoreGive(s_lock);
        }

        while (handle_sleep_request()) {}
        switch (cmd.type) {
        case WIFI_CMD_C6_UPDATE:
            if (s_c6_powered_down) {
                esp_err_t wake = ensure_c6_transport();
                if (wake != ESP_OK) {
                    c6_update_abort(wake, "Could not start the C6 transport.");
                    break;
                }
            }
            if (cmd.c6_command == C6_UPDATE_INSTALL || cmd.c6_command == C6_UPDATE_RESET_RETRY) {
                esp_err_t stop = do_disable();
                if (stop != ESP_OK) {
                    // Coordinator still reports a durable actionable failure;
                    // it must never begin OTA after unsuccessful quiescence.
                    c6_update_abort(stop, "Could not stop Wi-Fi safely.");
                    ESP_LOGE(TAG, "C6 update Wi-Fi quiesce failed (%s)", esp_err_to_name(stop));
                    break;
                }
            }
            c6_update_execute(cmd.c6_command);
            if ((cmd.c6_command == C6_UPDATE_CONTINUE || cmd.c6_command == C6_UPDATE_DISMISS_RECOVERY) &&
                wifi_manager_is_enabled()) {
                do_scan();
                (void)auto_join(NULL);
            }
            break;
        case WIFI_CMD_C6_CHECK: {
#if CONFIG_APP_BOARD_ELECROW
            c6_firmware_identity_t identity = {0};
            esp_err_t ret = ensure_c6_transport();
            if (ret == ESP_OK) ret = esp_hosted_connect_to_slave();
            if (ret == ESP_OK) ret = c6_firmware_read_identity(&identity);
            ui_event_t event = {.type = UI_EVENT_C6_IDENTITY};
            snprintf(event.data.c6_identity.version,
                     sizeof(event.data.c6_identity.version), "%s", identity.version);
            snprintf(event.data.c6_identity.required_version,
                     sizeof(event.data.c6_identity.required_version), "%s",
                     c6_firmware_required_version());
            event.data.c6_identity.available = identity.identity != C6_IDENTITY_UNAVAILABLE;
            event.data.c6_identity.matches = identity.identity == C6_IDENTITY_MATCH;
            event.data.c6_identity.legacy_custom = identity.custom_handler_confirmed;
            if (ui_event_post(&event) != ESP_OK) {
                ESP_LOGW(TAG, "Could not post C6 identity result");
            }
            ESP_LOGI(TAG, "C6 identity: state=%d version=%s check=%s",
                     identity.identity, identity.version, esp_err_to_name(ret));
            c6_update_observe(&identity, ret);
            if (!wifi_manager_is_enabled()) {
                esp_err_t off = power_down_c6(false);
                if (off != ESP_OK) {
                    ESP_LOGW(TAG, "Post-identity C6 shutdown failed (%s)",
                             esp_err_to_name(off));
                }
            }
#endif
            break;
        }
        case WIFI_CMD_SET_ENABLED:
            if (cmd.enabled) {
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                    s_idle_stopped = false;
                    xSemaphoreGive(s_lock);
                }
                do_scan();
                int join = auto_join(NULL);
                // Always let a failed initial join enter the normal delayed
                // retry path. ESP-Hosted disconnect cleanup is asynchronous;
                // starting another association immediately can collide with
                // that cleanup. The delayed path also performs a fresh scan.
                if (join == 0) {
                    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                        if (s_model.enabled &&
                            s_conn.state != UI_WIFI_CONN_CONNECTED) {
                            s_retry_index = 0;
                            schedule_retry_locked();
                        }
                        xSemaphoreGive(s_lock);
                    }
                }
            } else {
                esp_err_t ret = power_down_c6(false);
                if (ret != ESP_OK) {
                    ESP_LOGE(TAG, "Wi-Fi-off C6 shutdown failed (%s)",
                             esp_err_to_name(ret));
                }
            }
            break;

        case WIFI_CMD_REFRESH: {
            bool enabled = false;
            if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                enabled = s_model.enabled;
                xSemaphoreGive(s_lock);
            }
            if (enabled) {
                do_scan();
                if (cmd.wake_and_join) {
                    int join = auto_join(NULL);
                    if (join == 0 &&
                        xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                        if (s_model.enabled &&
                            s_conn.state != UI_WIFI_CONN_CONNECTED) {
                            s_retry_index = 0;
                            schedule_retry_locked();
                        }
                        xSemaphoreGive(s_lock);
                    }
                }
            }
            break;
        }

        case WIFI_CMD_CONNECT:
            // User-initiated: supersedes any automatic retry schedule.
            if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                cancel_retry_locked();
                xSemaphoreGive(s_lock);
            }
            if (cmd.use_saved) {
                (void)connect_with_saved_profile(cmd.ssid);
            } else {
                do_connect(&cmd);
            }
            break;

        case WIFI_CMD_CONNECT_PEAP:
            // User-initiated: supersedes any automatic retry schedule.
            if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                cancel_retry_locked();
                xSemaphoreGive(s_lock);
            }
            // Accept-at-Runtime with no accepted fingerprint yet → probe the
            // server certificate and post it for review, same two-pass flow as
            // EAP-TLS (S5-FR-090). With a pin in hand (Accept / auto-join),
            // connect directly and enforce it.
            if (cmd.ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && !cmd.has_pin) {
                do_cert_probe_with_retries(&cmd);
            } else {
                do_enterprise_connect_with_retries(&cmd,
                                                   do_connect_peap_once,
                                                   "PEAP");
            }
            break;

        case WIFI_CMD_CONNECT_TLS:
            // User-initiated: supersedes any automatic retry schedule.
            if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                cancel_retry_locked();
                xSemaphoreGive(s_lock);
            }
            // Accept-at-Runtime with no accepted fingerprint yet → first probe
            // the server certificate and post it for review; the real connect
            // waits for the user's Accept (WIFI_CMD_CERT_ACCEPT). With a pin
            // already in hand (returning user / auto-join), connect directly and
            // enforce it.
            if (cmd.ca_mode == UI_WIFI_CA_ACCEPT_RUNTIME && !cmd.has_pin) {
                do_cert_probe_with_retries(&cmd);
            } else {
                do_enterprise_connect_with_retries(&cmd,
                                                   do_connect_tls_once,
                                                   "EAP-TLS");
            }
            break;

        case WIFI_CMD_CERT_ACCEPT:
            do_cert_accept();
            break;

        case WIFI_CMD_CERT_REJECT:
            do_cert_reject();
            break;

        case WIFI_CMD_CA_VALIDATE:
            do_ca_validate(cmd.ca_path);
            break;

        case WIFI_CMD_PFX_IMPORT:
            do_pfx_import(&cmd); // zeroes cmd.password
            break;

        case WIFI_CMD_FORGET:
            do_forget(cmd.ssid);
            break;

        case WIFI_CMD_DETAILS:
            post_wifi_details();
            break;

        case WIFI_CMD_STOP_IDLE:
            // Completion of startup/on-demand NTP normally releases the
            // radio immediately. The details view is an explicit live-radio
            // lease, so defer shutdown until the view is closed.
            {
                bool details_visible = false;
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
                    details_visible = radio_lease_held_locked();
                    s_time_sync_pending = false;
                    if (details_visible) {
                        s_idle_stop_due_us = 0;
                    } else {
                        s_idle_stopped = true;
                        s_idle_stop_due_us = 0;
                    }
                    xSemaphoreGive(s_lock);
                }
                if (details_visible) {
                    ESP_LOGI(TAG, "Wi-Fi shutdown deferred while the radio is leased");
                    break;
                }
            }
            // Set the gate before disconnecting: the disconnect event is
            // asynchronous and must not arm the normal reconnect schedule.
            esp_err_t ret = power_down_c6(false);
            ESP_LOGI(TAG, "Wi-Fi and C6 stopped after time synchronization (%s)",
                     esp_err_to_name(ret));
            break;

        case WIFI_CMD_KICK:
        default:
            break;
        }

        memset(&cmd, 0, sizeof(cmd));
    }
}

static void hosted_event_handler(void *arg, esp_event_base_t base,
                                 int32_t event_id, void *event_data)
{
    (void)arg;
    (void)base;
    (void)event_data;

    switch (event_id) {
    case ESP_HOSTED_EVENT_TRANSPORT_UP:
        ESP_LOGI(TAG, "ESP-Hosted transport up");
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            s_model.backend_available = true;
            xSemaphoreGive(s_lock);
        }
        break;

    case ESP_HOSTED_EVENT_TRANSPORT_DOWN:
    case ESP_HOSTED_EVENT_TRANSPORT_FAILURE:
        ESP_LOGW(TAG, "ESP-Hosted transport down; Wi-Fi co-processor unavailable");
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            // The C6 link dropped: remote radio state is gone, force re-init
            // on the next enable/refresh.
            s_wifi_initialized = false;
            s_wifi_started = false;
            if (s_model.enabled) {
                set_error_model_locked(ESP_FAIL, "Wi-Fi link lost");
                post_model_locked();
            } else {
                s_model.backend_available = false;
            }
            xSemaphoreGive(s_lock);
        }
        break;

    default:
        break;
    }
}

esp_err_t wifi_manager_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    const system_config_t *config = system_config_get();
    if (config != NULL) {
        s_wifi_signal = config->operational.wifi;
    }
    ESP_LOGI(TAG,
             "fmt=1 event=config_apply_wifi source=%s poll_ms=%d strong_dbm=%d medium_dbm=%d",
             system_config_section_uses_external(SYSTEM_CONFIG_SECTION_WIFI) ?
                 "spiflash" : "compiled",
             s_wifi_signal.poll_ms, s_wifi_signal.strong_threshold_dbm,
             s_wifi_signal.medium_threshold_dbm);

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    // PSRAM-backed: the PEAP fields grew the item to ~370 B and nothing
    // touches this queue from an ISR (internal-heap policy).
    s_cmd_queue = xQueueCreateWithCaps(WIFI_CMD_QUEUE_LEN, sizeof(wifi_cmd_t),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_cmd_queue == NULL) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }

    s_conn_events = xEventGroupCreate();
    if (s_conn_events == NULL) {
        vQueueDeleteWithCaps(s_cmd_queue);
        s_cmd_queue = NULL;
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }

    memset(&s_model, 0, sizeof(s_model));
    memset(&s_conn, 0, sizeof(s_conn));

    esp_err_t cred_ret = wifi_credentials_init();
    if (cred_ret != ESP_OK) {
        ESP_LOGW(TAG, "Credential store init failed (%s); profiles disabled",
                 esp_err_to_name(cred_ret));
    }

    // The ESP-Hosted transport comes up asynchronously shortly after boot and
    // posts to the default event loop; create the loop now so the
    // TRANSPORT_UP/DOWN events are not lost before the first scan.
    esp_err_t ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "default event loop create failed (%s)",
                 esp_err_to_name(ret));
    } else {
        ret = esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID,
                                         hosted_event_handler, NULL);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "hosted event handler register failed (%s)",
                     esp_err_to_name(ret));
        }
    }

    BaseType_t created = xTaskCreatePinnedToCore(wifi_manager_task, "wifi_mgr",
                                                 WIFI_TASK_STACK, NULL,
                                                 WIFI_TASK_PRIORITY, &s_task,
                                                 APP_TASK_CORE_APP);
    if (created != pdPASS) {
        vQueueDeleteWithCaps(s_cmd_queue);
        s_cmd_queue = NULL;
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "Wi-Fi manager initialized");
    return ESP_OK;
}

esp_err_t wifi_manager_check_c6_firmware(void)
{
    if (!s_initialized || !s_cmd_queue) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.type = WIFI_CMD_C6_CHECK};
    return xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) == pdTRUE
        ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_manager_c6_command(c6_update_command_t command, bool usb_confirmed)
{
    if (!s_initialized || !s_cmd_queue) return ESP_ERR_INVALID_STATE;
    if (command == C6_UPDATE_CHECK) return wifi_manager_check_c6_firmware();
    bool exclusive = command == C6_UPDATE_INSTALL || command == C6_UPDATE_RESET_RETRY;
    if (command == C6_UPDATE_INSTALL && !usb_confirmed) return ESP_ERR_INVALID_STATE;
    if (exclusive && !c6_update_reserve()) return ESP_ERR_INVALID_STATE;
    wifi_cmd_t cmd = {.type = WIFI_CMD_C6_UPDATE, .c6_command = command};
    if (xQueueSend(s_cmd_queue, &cmd, pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        if (exclusive) c6_update_release();
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_set_enabled(bool enabled)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    s_model.enabled = enabled;
    s_model.scanning = enabled;
    s_model.radio_sleeping = false;
    s_model.backend_available = s_wifi_initialized;
    clear_networks_locked();
    post_model_locked();
    xSemaphoreGive(s_lock);

    // Persist so boot can restore the radio state (AL-FR-113 auto-connect).
    if (wifi_credentials_set_enabled(enabled) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to persist Wi-Fi enabled state");
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_SET_ENABLED,
        .enabled = enabled,
    };
    if (xQueueSend(s_cmd_queue, &cmd,
                   pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; enable=%d dropped",
                 enabled ? 1 : 0);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_stop_after_time_sync(void)
{
    if (!s_initialized || s_cmd_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    wifi_cmd_t cmd = { .type = WIFI_CMD_STOP_IDLE };
    if (xQueueSend(s_cmd_queue, &cmd,
                   pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "Failed to queue post-NTP Wi-Fi shutdown");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

void wifi_manager_set_time_sync_pending(bool pending)
{
    if (!s_initialized || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;

    s_time_sync_pending = pending;
    if (s_conn.state == UI_WIFI_CONN_CONNECTED) {
        s_idle_stop_due_us = esp_timer_get_time() +
            (int64_t)(pending ? WIFI_TIME_SYNC_TIMEOUT_MS
                              : WIFI_IDLE_TIMEOUT_MS) * 1000;
    }
    xSemaphoreGive(s_lock);
}

bool wifi_manager_get_connection(ui_wifi_conn_state_t *state, int8_t *rssi,
                                 bool *radio_enabled, bool *radio_sleeping)
{
    if (!s_initialized || s_lock == NULL) return false;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    if (state != NULL) *state = s_conn.state;
    if (rssi != NULL) *rssi = s_conn.rssi;
    if (radio_enabled != NULL) *radio_enabled = s_model.enabled;
    if (radio_sleeping != NULL) *radio_sleeping = s_model.radio_sleeping;
    xSemaphoreGive(s_lock);
    return true;
}

void wifi_manager_set_details_visible(bool visible)
{
    if (!s_initialized || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;

    s_details_visible = visible;
    if (s_conn.state == UI_WIFI_CONN_CONNECTED) {
        s_idle_stop_due_us = visible
            ? 0
            : esp_timer_get_time() + (int64_t)WIFI_IDLE_TIMEOUT_MS * 1000;
    }
    xSemaphoreGive(s_lock);

    // Wake the worker so a pending idle wait is cancelled immediately when
    // the screen opens, or recomputed from the new deadline when it closes.
    wifi_cmd_t kick = { .type = WIFI_CMD_KICK };
    (void)xQueueSendToFront(s_cmd_queue, &kick, 0);
}

void wifi_manager_set_online_lease(bool held)
{
    if (!s_initialized || s_lock == NULL) return;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return;

    s_online_lease = held;
    bool wake = held && s_model.enabled && s_model.radio_sleeping;
    if (s_conn.state == UI_WIFI_CONN_CONNECTED && !radio_lease_held_locked()) {
        s_idle_stop_due_us = esp_timer_get_time() +
            (int64_t)WIFI_IDLE_TIMEOUT_MS * 1000;
    }
    xSemaphoreGive(s_lock);

    if (wake) {
        // The idle shutdown already stopped the radio: wake it and join the
        // saved network, as opening the Wi-Fi screen does.
        (void)wifi_manager_refresh();
    } else {
        wifi_cmd_t kick = { .type = WIFI_CMD_KICK };
        (void)xQueueSendToFront(s_cmd_queue, &kick, 0);
    }
}

esp_err_t wifi_manager_refresh(void)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }

    bool enabled = false;
    bool waking = false;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        enabled = s_model.enabled;
        if (enabled) {
            waking = s_model.radio_sleeping;
            if (waking) {
                // Sleeping results are deliberately hidden by the UI. Drop
                // them when waking so they cannot briefly reappear as though
                // they came from the new scan.
                clear_networks_locked();
            }
            s_model.scanning = true;
            s_model.radio_sleeping = false;
        } else {
            clear_networks_locked();
        }
        post_model_locked();
        xSemaphoreGive(s_lock);
    }

    if (!enabled) {
        return ESP_OK;
    }

    battery_diagnostic_record_event("wifi_scan_requested",
                                    waking ? "wake_and_join=true" :
                                             "wake_and_join=false");

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_REFRESH,
        .wake_and_join = waking,
    };
    // Drop silently when full: a scan request is already pending.
    (void)xQueueSend(s_cmd_queue, &cmd, 0);
    return ESP_OK;
}

esp_err_t wifi_manager_connect_saved(const char *ssid)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_CONNECT,
        .use_saved = true,
    };
    strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));

    BaseType_t sent = xQueueSend(s_cmd_queue, &cmd,
                                 pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS));
    if (sent != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; saved-connect dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_prepare_sleep(void)
{
    if (!s_initialized) {
        return board_c6_prepare_for_deep_sleep();
    }

    xEventGroupClearBits(s_conn_events, WIFI_SLEEP_ACK_BIT);
    uint32_t request =
        (atomic_load_explicit(&s_sleep_request, memory_order_acquire) & ~1U) + 3U;
    atomic_store_explicit(&s_sleep_request, request, memory_order_release);
    wifi_cmd_t kick = { .type = WIFI_CMD_KICK };
    // A full queue already guarantees the worker will wake. The request itself
    // is out-of-band and cannot be dropped with a queue item.
    (void)xQueueSendToFront(s_cmd_queue, &kick, 0);

    TickType_t started = xTaskGetTickCount();
    TickType_t timeout = pdMS_TO_TICKS(2000);
    for (;;) {
        if (atomic_load_explicit(&s_sleep_ack, memory_order_acquire) == request) {
            esp_err_t ret = s_sleep_result;
            if (ret != ESP_OK) wifi_manager_resume_after_sleep();
            return ret;
        }
        TickType_t elapsed = xTaskGetTickCount() - started;
        if (elapsed >= timeout) break;
        xEventGroupWaitBits(s_conn_events, WIFI_SLEEP_ACK_BIT, pdTRUE,
                             pdTRUE, timeout - elapsed);
    }
    wifi_manager_resume_after_sleep();
    ESP_LOGW(TAG, "Wi-Fi sleep preparation timed out; remaining awake");
    return ESP_ERR_TIMEOUT;
}

void wifi_manager_resume_after_sleep(void)
{
    if (!s_initialized) return;
    atomic_fetch_and_explicit(&s_sleep_request, ~1U, memory_order_release);
    wifi_cmd_t kick = { .type = WIFI_CMD_KICK };
    (void)xQueueSendToFront(s_cmd_queue, &kick, 0);
}

#if MORSESCOUT_POWER_TEST
void wifi_manager_power_test_set_cold_start_settle_ms(uint32_t delay_ms)
{
    atomic_store_explicit(&s_power_test_cold_start_settle_ms, delay_ms,
                          memory_order_release);
}
#endif

esp_err_t wifi_manager_request_details(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_cmd_t cmd = {
        .type = WIFI_CMD_DETAILS,
    };
    return xQueueSend(s_cmd_queue, &cmd,
                      pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) == pdTRUE
               ? ESP_OK : ESP_FAIL;
}

esp_err_t wifi_manager_forget(const char *ssid)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_FORGET,
    };
    strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));

    BaseType_t sent = xQueueSend(s_cmd_queue, &cmd,
                                 pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS));
    if (sent != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; forget request dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password,
                               bool auto_connect)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }

    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32) {
        return ESP_ERR_INVALID_ARG;
    }
    if (password != NULL && strlen(password) > 64) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_CONNECT,
        .auto_connect = auto_connect,
    };
    strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));
    if (password != NULL) {
        strlcpy(cmd.password, password, sizeof(cmd.password));
    }

    BaseType_t sent = xQueueSend(s_cmd_queue, &cmd,
                                 pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS));
    memset(&cmd, 0, sizeof(cmd));
    if (sent != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; connect request dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_connect_peap(const wifi_peap_request_t *req)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }

    if (req == NULL || req->ssid[0] == '\0' || strnlen(req->ssid, 33) > 32) {
        return ESP_ERR_INVALID_ARG;
    }
    if (req->identity[0] == '\0' ||
        strnlen(req->identity, UI_WIFI_IDENTITY_LEN) >
            UI_WIFI_IDENTITY_LEN - 1) {
        return ESP_ERR_INVALID_ARG;
    }
    if (req->password[0] == '\0' || strnlen(req->password, 65) > 64) {
        return ESP_ERR_INVALID_ARG;
    }
    if (req->ca_mode == UI_WIFI_CA_PICK_FILE && req->ca_path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_CONNECT_PEAP,
        .auto_connect = req->auto_connect,
        .ca_mode = (uint8_t)req->ca_mode,
        .wpa3 = req->wpa3,
    };
    strlcpy(cmd.ssid, req->ssid, sizeof(cmd.ssid));
    strlcpy(cmd.identity, req->identity, sizeof(cmd.identity));
    strlcpy(cmd.password, req->password, sizeof(cmd.password));
    strlcpy(cmd.ca_path, req->ca_path, sizeof(cmd.ca_path));

    BaseType_t sent = xQueueSend(s_cmd_queue, &cmd,
                                 pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS));
    memset(&cmd, 0, sizeof(cmd));
    if (sent != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; PEAP connect dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_validate_ca(const char *path)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }
    if (path == NULL || path[0] == '\0' ||
        strnlen(path, UI_WIFI_CA_PATH_LEN) > UI_WIFI_CA_PATH_LEN - 1) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_CA_VALIDATE,
    };
    strlcpy(cmd.ca_path, path, sizeof(cmd.ca_path));

    if (xQueueSend(s_cmd_queue, &cmd,
                   pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; CA validate dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_connect_tls(const wifi_tls_request_t *req)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }

    if (req == NULL || req->ssid[0] == '\0' || strnlen(req->ssid, 33) > 32) {
        return ESP_ERR_INVALID_ARG;
    }
    // An EMPTY identity is legal and is the normal case (S5-FR-052 as revised):
    // the TLS screen has no identity field, because the certificate is the
    // credential. do_connect_tls() fills it from the certificate's subject CN,
    // and fails with "Certificate has no usable identity" if that yields
    // nothing. Only a malformed (unterminated) identity is rejected here.
    if (strnlen(req->identity, UI_WIFI_IDENTITY_LEN) >
        UI_WIFI_IDENTITY_LEN - 1) {
        return ESP_ERR_INVALID_ARG;
    }
    if (req->ca_mode == UI_WIFI_CA_PICK_FILE && req->ca_path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    // Same resolution the importer used, so the certificate and the profile
    // that references it are always in the same slot.
    uint8_t slot = wifi_credentials_slot_for(req->ssid);
    // Refuse before touching the radio if the slot holds no identity: the user
    // must import a .pfx first.
    if (!wifi_identity_has(slot)) {
        return ESP_ERR_NOT_FOUND;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_CONNECT_TLS,
        .auto_connect = req->auto_connect,
        .ca_mode = (uint8_t)req->ca_mode,
        .wpa3 = req->wpa3,
        .cred_slot = slot,
    };
    strlcpy(cmd.ssid, req->ssid, sizeof(cmd.ssid));
    strlcpy(cmd.identity, req->identity, sizeof(cmd.identity));
    strlcpy(cmd.ca_path, req->ca_path, sizeof(cmd.ca_path));
    // No password on the TLS path: the private key was decrypted at import.

    BaseType_t sent = xQueueSend(s_cmd_queue, &cmd,
                                 pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS));
    memset(&cmd, 0, sizeof(cmd));
    if (sent != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; EAP-TLS connect dropped");
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t queue_simple_cmd(wifi_cmd_type_t type)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }
    wifi_cmd_t cmd = { .type = type };
    if (xQueueSend(s_cmd_queue, &cmd,
                   pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t wifi_manager_cert_accept(void)
{
    return queue_simple_cmd(WIFI_CMD_CERT_ACCEPT);
}

esp_err_t wifi_manager_cert_reject(void)
{
    return queue_simple_cmd(WIFI_CMD_CERT_REJECT);
}

esp_err_t wifi_manager_import_pfx(const char *path, const char *password,
                                  const char *ssid)
{
    if (!s_initialized) {
        ESP_RETURN_ON_ERROR(wifi_manager_init(), TAG, "init failed");
    }
    if (path == NULL || path[0] == '\0' ||
        strnlen(path, UI_WIFI_CA_PATH_LEN) > UI_WIFI_CA_PATH_LEN - 1 ||
        password == NULL || strlen(password) >= 65 ||
        ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_cmd_t cmd = {
        .type = WIFI_CMD_PFX_IMPORT,
        // The slot this SSID's profile will occupy — never a caller's guess.
        .cred_slot = wifi_credentials_slot_for(ssid),
    };
    strlcpy(cmd.ssid, ssid, sizeof(cmd.ssid));
    strlcpy(cmd.ca_path, path, sizeof(cmd.ca_path));
    // An empty PFX password is legal, so it is copied verbatim rather than
    // treated as "absent".
    strlcpy(cmd.password, password, sizeof(cmd.password));

    esp_err_t ret = ESP_OK;
    if (xQueueSend(s_cmd_queue, &cmd,
                   pdMS_TO_TICKS(WIFI_CMD_SEND_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Wi-Fi command queue full; PFX import dropped");
        ret = ESP_FAIL;
    }
    // The queue holds its own copy; this one must not linger on the caller's
    // stack (AL-FR-152 zeroing discipline).
    memset(&cmd, 0, sizeof(cmd));
    return ret;
}

bool wifi_manager_is_enabled(void)
{
    if (!s_initialized || s_lock == NULL) {
        return false;
    }

    bool enabled = false;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
        enabled = s_model.enabled;
        xSemaphoreGive(s_lock);
    }
    return enabled;
}
