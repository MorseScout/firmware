#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Encrypted Wi-Fi profile store (app_logic FSD AL-FR-117..119).
// Backed by the NVS "wifi_prof" namespace, which is encrypted at rest
// (flash encryption + NVS encryption; see
// docs/operations/dual-board-build-and-flash.md).
// Up to WIFI_CRED_MAX_PROFILES saved networks with LRU eviction; passwords
// leave this module only via wifi_credentials_get_password() into a
// caller-provided buffer that the caller must zero after use.

#define WIFI_CRED_MAX_PROFILES 4
#define WIFI_CRED_SSID_LEN     33
#define WIFI_CRED_PASSWORD_LEN 65
// Matches UI_WIFI_IDENTITY_LEN (IDF supplicant limit 128 + NUL).
#define WIFI_CRED_IDENTITY_LEN 129
#define WIFI_CRED_CA_PATH_LEN  96

// Stored profile type (AL-FR-155). PERSONAL must stay 0: version-1 blobs
// carry a zeroed byte where sec_type now lives.
typedef enum {
    WIFI_CRED_SEC_PERSONAL = 0, // WPA/WPA2/WPA3-Personal password
    WIFI_CRED_SEC_OPEN,         // no credential
    WIFI_CRED_SEC_PEAP,         // WPA2/WPA3-Enterprise PEAP/MSCHAPv2
    WIFI_CRED_SEC_EAP_TLS,      // WPA2/WPA3-Enterprise EAP-TLS (Stage 5)
} wifi_cred_security_t;

// How the RADIUS server's certificate is trusted (Stage 5, S5-FR-096).
// CA_FILE must stay 0 so v2 blobs (which had no such byte) migrate to the
// Stage 4 default of "validate against the imported CA file".
typedef enum {
    WIFI_CRED_TRUST_CA_FILE = 0, // imported server CA (AL-FR-153 Pick-from-FS)
    WIFI_CRED_TRUST_RUNTIME_PIN, // TOFU: accepted SHA-256 leaf pin(s)
    WIFI_CRED_TRUST_NONE,        // Do Not Validate (explicit, insecure)
} wifi_cred_trust_t;

// Accepted RADIUS leaf fingerprints for TRUST_RUNTIME_PIN. Bounded per
// S5-FR-096 (multiple RADIUS servers may sit behind one SSID).
#define WIFI_CRED_MAX_PINS 2
#define WIFI_CRED_PIN_LEN  32 // SHA-256 over the complete leaf DER

typedef struct {
    char ssid[WIFI_CRED_SSID_LEN];
    bool auto_connect;    // per-profile "Reconnect Automatically"
    uint32_t last_used;   // monotonic recency (higher = more recent)
    uint8_t security;     // wifi_cred_security_t
    uint8_t wpa3;         // Enterprise only: WPA3-Enterprise selected
    uint8_t ca_mode;      // ui_wifi_ca_mode_t (Enterprise only)
    // Imported CA reference (non-secret file path; PEAP + PICK_FILE only).
    char ca_path[WIFI_CRED_CA_PATH_LEN];
    // ---- v3 (EAP-TLS) ----
    uint8_t credential_slot;    // wifi_identity_store slot (EAP-TLS only)
    uint8_t server_trust_mode;  // wifi_cred_trust_t
} wifi_cred_meta_t;

// Full profile, secrets included. Worker task only; caller zeroes after use
// (AL-FR-118/152).
typedef struct {
    char ssid[WIFI_CRED_SSID_LEN];
    char identity[WIFI_CRED_IDENTITY_LEN]; // PEAP + EAP-TLS (outer identity)
    char password[WIFI_CRED_PASSWORD_LEN]; // unused for EAP-TLS
    wifi_cred_security_t security;
    uint8_t ca_mode;                       // ui_wifi_ca_mode_t (Enterprise)
    uint8_t wpa3;                          // Enterprise only
    char ca_path[WIFI_CRED_CA_PATH_LEN];   // Enterprise + PICK_FILE only
    bool auto_connect;
    // ---- v3 (EAP-TLS, Stage 5) ----
    // Identity material (client cert/key/chain) lives in wifi_identity_store
    // under this slot; it is never carried in this struct or the NVS blob.
    uint8_t credential_slot;
    uint8_t server_trust_mode; // wifi_cred_trust_t
    uint8_t pin_count;         // 0..WIFI_CRED_MAX_PINS
    uint8_t server_pins[WIFI_CRED_MAX_PINS][WIFI_CRED_PIN_LEN];
} wifi_cred_profile_t;

esp_err_t wifi_credentials_init(void);

// Non-secret metadata for all saved profiles (for UI models).
// Returns the number of entries written to meta (0..max).
uint8_t wifi_credentials_load_meta(wifi_cred_meta_t *meta, uint8_t max);

bool wifi_credentials_is_saved(const char *ssid);

// Copies the stored password for ssid into buf (buf_len >= 65).
// Call only from the Wi-Fi worker task; zero buf after use.
esp_err_t wifi_credentials_get_password(const char *ssid, char *buf,
                                        size_t buf_len);

// Copies the full stored profile (including secrets) for ssid.
// Call only from the Wi-Fi worker task; zero *out after use.
esp_err_t wifi_credentials_get_profile(const char *ssid,
                                       wifi_cred_profile_t *out);

// Insert or update a Personal/Open profile (LRU eviction when all slots are
// used). auto_connect is the per-profile "Reconnect Automatically" setting.
esp_err_t wifi_credentials_save(const char *ssid, const char *password,
                                bool auto_connect);

// Insert or update any profile type, PEAP included (AL-FR-155).
esp_err_t wifi_credentials_save_profile(const wifi_cred_profile_t *profile);

// The slot wifi_credentials_save_profile() would use for `ssid`: the matching
// profile's slot if it exists, else a free slot, else the least-recently-used
// one — the exact same choice, made the same way.
//
// EAP-TLS identity material is stored in wifi_identity_store under the SAME
// index as the profile that references it, so callers must import into this
// slot rather than picking one. Returns 0 on bad input (a valid slot).
uint8_t wifi_credentials_slot_for(const char *ssid);

esp_err_t wifi_credentials_forget(const char *ssid);

// Per-profile "Reconnect Automatically" toggle.
esp_err_t wifi_credentials_set_auto_connect(const char *ssid, bool enable);

// True when a profile exists for ssid AND its auto_connect flag is set.
bool wifi_credentials_is_auto(const char *ssid);

// Persisted Wi-Fi enabled state (used by boot auto-connect).
esp_err_t wifi_credentials_set_enabled(bool enabled);
bool wifi_credentials_get_enabled(void);

// Erase all saved profiles and the enabled/auto-connect state.
// Does not touch other NVS namespaces (settings, calibration) — AL-FR-119.
esp_err_t wifi_credentials_factory_reset(void);

#ifdef __cplusplus
}
#endif
