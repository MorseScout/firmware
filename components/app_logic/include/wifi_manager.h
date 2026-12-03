#pragma once

#include "esp_err.h"
#include "ui_events.h"
#include "c6_update.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t wifi_manager_init(void);
// Queue a read-only C6 check on the sole ESP-Hosted transport owner.
esp_err_t wifi_manager_check_c6_firmware(void);
esp_err_t wifi_manager_c6_command(c6_update_command_t command, bool usb_confirmed);
esp_err_t wifi_manager_set_enabled(bool enabled);
esp_err_t wifi_manager_refresh(void);
bool wifi_manager_is_enabled(void);

// Read-only snapshot of the connection state for instrumentation. Safe from
// any task; any output pointer may be NULL. Returns false before init.
bool wifi_manager_get_connection(ui_wifi_conn_state_t *state, int8_t *rssi,
                                 bool *radio_enabled, bool *radio_sleeping);

// Stop the radio once its current on-demand work is complete without changing
// the persisted Wi-Fi-enabled preference. The next boot or explicit network
// operation can restore it.
esp_err_t wifi_manager_stop_after_time_sync(void);

// Hold the on-demand radio awake while an NTP request is outstanding. The
// hold is bounded inside the Wi-Fi worker so a failed server cannot leave the
// radio on indefinitely.
void wifi_manager_set_time_sync_pending(bool pending);

// Keep the radio awake while the live Wi-Fi details screen is visible. When
// released, the normal bounded idle-shutdown interval starts again.
void wifi_manager_set_details_visible(bool visible);

// Keep the radio awake for an online room session (the -OnlineRoom
// development build). Taking the lease wakes a radio stopped by the idle
// shutdown and joins the saved network; releasing it restarts the normal
// bounded idle-shutdown interval.
void wifi_manager_set_online_lease(bool held);

// Connect to a WPA/WPA2/WPA3-Personal (or open, when password is empty) AP.
// Non-blocking: enqueues the attempt for the worker task; progress and result
// arrive via UI_EVENT_WIFI_STATUS. On success the profile is persisted to
// encrypted NVS with the given "Reconnect Automatically" setting. The
// password is kept in RAM only outside the store and zeroed after use; it is
// never logged.
esp_err_t wifi_manager_connect(const char *ssid, const char *password,
                               bool auto_connect);

// Connect to a saved network using its stored (encrypted) credential.
// Fails with a "No saved password" status event when no profile exists.
esp_err_t wifi_manager_connect_saved(const char *ssid);

// WPA2/WPA3-Enterprise PEAP/MSCHAPv2 connect request (AL-FR-151/152).
// Secret-bearing: identity is privacy-sensitive, password is secret;
// neither is ever logged, and the caller's copy should be zeroed after the
// call returns.
typedef struct {
    char ssid[33];
    char identity[UI_WIFI_IDENTITY_LEN]; // maps to EAP identity AND username
    char password[65];
    bool wpa3;                           // WPA3-Enterprise: PMF required
    ui_wifi_ca_mode_t ca_mode;
    char ca_path[UI_WIFI_CA_PATH_LEN];   // imported CA ref (PICK_FILE only)
    bool auto_connect;
} wifi_peap_request_t;

// Connect to a WPA2/WPA3-Enterprise PEAP network. Non-blocking like
// wifi_manager_connect(); requires the enterprise capability probe to have
// passed (AL-FR-120), otherwise the attempt fails with a status event.
esp_err_t wifi_manager_connect_peap(const wifi_peap_request_t *req);

// EAP-TLS connect request (Wi-Fi Stage 5). Authentication is by certificate,
// so there is no password — but an explicit outer identity is still required
// (S5-FR-052); it is what the RADIUS server routes on and it is never derived
// from the certificate.
typedef struct {
    char ssid[33];
    char identity[UI_WIFI_IDENTITY_LEN]; // outer identity (privacy-sensitive)
    // Server-certificate trust: the CA that signed the RADIUS server's
    // certificate, which is usually NOT the CA that issued the client
    // certificate inside the .pfx (S5-FR-024).
    ui_wifi_ca_mode_t ca_mode;
    char ca_path[UI_WIFI_CA_PATH_LEN];
    bool wpa3;
    bool auto_connect;
} wifi_tls_request_t;

// Connect to a WPA2/WPA3-Enterprise EAP-TLS network using the identity
// previously imported for this SSID by wifi_manager_import_pfx().
// Non-blocking; same enterprise capability gate as PEAP.
//
// The identity-store slot is resolved from the SSID, not supplied by the
// caller: the profile store owns that mapping (identity slot == profile slot),
// so callers cannot put the certificate and the profile that references it in
// different slots.
esp_err_t wifi_manager_connect_tls(const wifi_tls_request_t *req);

// Accept-at-Runtime: the user reviewed the probed server certificate (delivered
// as UI_EVENT_WIFI_CERT_REVIEW) and accepted or rejected it. Accept pins the
// fingerprint and connects for real; reject discards it (S5-FR-076..079).
esp_err_t wifi_manager_cert_accept(void);
esp_err_t wifi_manager_cert_reject(void);

// Validate a CA certificate candidate picked from anywhere under /sdcard
// (PEM .cer/.crt/.pem, <16 KiB, parseable) and import it to /spiflash/wifi/
// so the profile survives SD-card removal (AL-FR-125/126). Non-blocking;
// progress and result arrive via UI_EVENT_WIFI_CA_STATUS.
esp_err_t wifi_manager_validate_ca(const char *path);

// Import an EAP-TLS identity from a PKCS#12 container on the SD card, for the
// network `ssid` (Wi-Fi Stage 5). Runs on the Wi-Fi worker; the result arrives
// as UI_EVENT_WIFI_CA_STATUS with kind = UI_WIFI_CERT_IDENTITY.
//
// The identity-store slot is derived from `ssid` (the slot the profile for that
// network will occupy), so the certificate can never land in a different slot
// than the profile that points at it.
//
// `password` is the PFX password. It is copied into the queued command, used
// only to decrypt the container on this processor, and zeroed everywhere after
// use — it is never stored and never sent to the C6.
esp_err_t wifi_manager_import_pfx(const char *path, const char *password,
                                  const char *ssid);

// Erase the saved profile for ssid; disconnects first when it is the
// current connection (without scheduling a reconnect).
esp_err_t wifi_manager_forget(const char *ssid);

// Request a UI_EVENT_WIFI_DETAILS snapshot (details screen opened); the
// 10 s RSSI poll refreshes it afterwards while connected.
esp_err_t wifi_manager_request_details(void);

// Quiesce Wi-Fi before deep sleep (AL-FR-129): cancel retry/poll
// scheduling and stop the radio, bounded wait. The persisted enable flag
// is kept so the cold-boot wake path restores Wi-Fi and auto-joins.
esp_err_t wifi_manager_prepare_sleep(void);

// Cancel sleep quiescence after a later preparation failure. The worker
// restores the radio and auto-join policy; the persisted enable flag is intact.
void wifi_manager_resume_after_sleep(void);

#if MORSESCOUT_POWER_TEST
// Test-build-only A/B control. Applied after a cold C6 transport start and
// before remote Wi-Fi initialization; normal firmware always uses zero.
void wifi_manager_power_test_set_cold_start_settle_ms(uint32_t delay_ms);
#endif

#ifdef __cplusplus
}
#endif
