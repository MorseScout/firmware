#include "wifi_credentials.h"
#include "esp_check.h"
#include "esp_log.h"
#include "wifi_identity_store.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "wifi_cred";

#define WIFI_CRED_NAMESPACE "wifi_prof"
/* Persisted structs below are a storage ABI, including field sizes/order and
 * padding. Do not reshape an old layout when extending the current profile:
 * retain its decoder and add an explicit version migration for deployed NVS. */
#define WIFI_CRED_BLOB_VERSION 3

// Version-1 blob layout (Stage 3, Personal profiles only). Kept verbatim as
// the exact prefix of the v2 layout so stored v1 blobs migrate in place
// (AL-FR-155); v1's `reserved` byte was always 0 == WIFI_CRED_SEC_PERSONAL.
typedef struct {
    uint8_t version;
    uint8_t in_use;
    uint8_t auto_connect;
    uint8_t reserved;
    char ssid[WIFI_CRED_SSID_LEN];
    char password[WIFI_CRED_PASSWORD_LEN];
    uint32_t last_used;
} wifi_profile_blob_v1_t;

// Version-2 blob layout (Stage 4, adds PEAP). Kept verbatim as the exact prefix
// of the v3 layout so stored v2 blobs migrate in place, the same way v1 did.
typedef struct {
    uint8_t version;
    uint8_t in_use;
    uint8_t auto_connect;
    uint8_t sec_type;
    char ssid[WIFI_CRED_SSID_LEN];
    char password[WIFI_CRED_PASSWORD_LEN];
    uint32_t last_used;
    char identity[WIFI_CRED_IDENTITY_LEN];
    uint8_t eap_method;
    uint8_t ca_mode;
    uint8_t wpa3;
    uint8_t reserved2;
    char ca_path[WIFI_CRED_CA_PATH_LEN];
} wifi_profile_blob_v2_t;

// One NVS blob per slot, keys "p0".."p3". The whole namespace is encrypted
// at rest; the blob still never leaves this module except through
// wifi_credentials_get_password()/wifi_credentials_get_profile().
//
// EAP-TLS identity material (client certificate, private key, chain) is NOT
// stored here: it lives in wifi_identity_store (`nvs_eap` partition) under
// credential_slot. This blob carries only the reference and non-secret policy.
typedef struct {
    uint8_t version;
    uint8_t in_use;
    uint8_t auto_connect;
    uint8_t sec_type;   // wifi_cred_security_t; v1's `reserved` byte
    char ssid[WIFI_CRED_SSID_LEN];
    char password[WIFI_CRED_PASSWORD_LEN]; // Personal PSK or PEAP password
    uint32_t last_used; // monotonic sequence, higher = more recent
    // ---- v2 extension (PEAP, AL-FR-155) ----
    char identity[WIFI_CRED_IDENTITY_LEN];
    uint8_t eap_method; // 0 = PEAP (only method in Stage 4)
    uint8_t ca_mode;    // ui_wifi_ca_mode_t
    uint8_t wpa3;       // WPA3-Enterprise selected (PMF required)
    uint8_t reserved2;
    char ca_path[WIFI_CRED_CA_PATH_LEN]; // imported /spiflash reference
    // v2's fields end here, at offset 337, but sizeof(wifi_profile_blob_v2_t)
    // is 340: the uint32_t forces 4-byte alignment, so the struct carries three
    // bytes of trailing padding. Without this explicit filler the next uint8_t
    // would pack into that padding at offset 337 — INSIDE the bytes a stored v2
    // blob already occupies — and migrating a v2 profile (which zero-fills from
    // offset 340) would leave the new control bytes holding whatever the old
    // padding contained. The _Static_asserts below enforce this.
    uint8_t reserved_v2_tail[3];
    // ---- v3 extension (EAP-TLS, S5-FR-035/096) ----
    uint8_t credential_slot;   // wifi_identity_store slot
    uint8_t server_trust_mode; // wifi_cred_trust_t; 0 = CA_FILE (v2 default)
    uint8_t pin_count;         // 0..WIFI_CRED_MAX_PINS
    uint8_t reserved3;
    // Accepted RADIUS leaf fingerprints (TOFU). Not secret, but they live in
    // the encrypted blob for consistency with the rest of the profile.
    uint8_t server_pins[WIFI_CRED_MAX_PINS][WIFI_CRED_PIN_LEN];
} wifi_profile_blob_t;

// In-place migration works only while each older layout is an EXACT prefix of
// the current one: read_slot() zero-fills from the old size onward and keeps
// everything before it. If a field is ever inserted or reordered rather than
// appended, these fire at compile time instead of silently corrupting every
// stored profile on the next boot.
_Static_assert(offsetof(wifi_profile_blob_t, identity) ==
                   sizeof(wifi_profile_blob_v1_t),
               "v1 layout must remain an exact prefix of the current blob");
_Static_assert(offsetof(wifi_profile_blob_t, credential_slot) ==
                   sizeof(wifi_profile_blob_v2_t),
               "v2 layout must remain an exact prefix of the current blob");

static SemaphoreHandle_t s_lock;

static void slot_key(uint8_t slot, char *key, size_t len)
{
    snprintf(key, len, "p%u", (unsigned)slot);
}

// Reads one slot; returns false when absent/invalid. Version-1 blobs are
// upgraded in place (the v2 struct starts with the exact v1 layout); the
// stored copy upgrades on the profile's next write. Caller zeroes blob.
static bool read_slot(nvs_handle_t handle, uint8_t slot,
                      wifi_profile_blob_t *blob)
{
    char key[8];
    slot_key(slot, key, sizeof(key));

    size_t size = sizeof(*blob);
    esp_err_t ret = nvs_get_blob(handle, key, blob, &size);
    if (ret != ESP_OK) {
        return false;
    }
    // Older layouts are exact prefixes of the current one, so migration is
    // "zero-fill the extension and fix up the fields that changed meaning".
    // The stored copy upgrades on the profile's next write (AL-FR-155).
    if (size == sizeof(wifi_profile_blob_v1_t) && blob->version == 1) {
        memset((uint8_t *)blob + sizeof(wifi_profile_blob_v1_t), 0,
               sizeof(*blob) - sizeof(wifi_profile_blob_v1_t));
        blob->version = WIFI_CRED_BLOB_VERSION;
        // v1's `reserved` byte (now sec_type) was always 0 == PERSONAL.
        blob->sec_type = blob->password[0] != '\0' ? WIFI_CRED_SEC_PERSONAL
                                                   : WIFI_CRED_SEC_OPEN;
    } else if (size == sizeof(wifi_profile_blob_v2_t) && blob->version == 2) {
        // v3 adds the EAP-TLS reference + server-trust policy. Zeroing gives
        // credential_slot 0, trust mode CA_FILE and no pins — the correct
        // defaults for an existing Personal/Open/PEAP profile.
        memset((uint8_t *)blob + sizeof(wifi_profile_blob_v2_t), 0,
               sizeof(*blob) - sizeof(wifi_profile_blob_v2_t));
        blob->version = WIFI_CRED_BLOB_VERSION;
    } else if (size != sizeof(*blob) ||
               blob->version != WIFI_CRED_BLOB_VERSION) {
        return false;
    }
    if (blob->sec_type > WIFI_CRED_SEC_EAP_TLS ||
        blob->server_trust_mode > WIFI_CRED_TRUST_NONE ||
        blob->credential_slot >= WIFI_CRED_MAX_PROFILES ||
        blob->pin_count > WIFI_CRED_MAX_PINS) {
        return false; // corrupt or written by a newer firmware
    }
    if (!blob->in_use) {
        return false;
    }
    blob->ssid[sizeof(blob->ssid) - 1] = '\0';
    blob->password[sizeof(blob->password) - 1] = '\0';
    blob->identity[sizeof(blob->identity) - 1] = '\0';
    blob->ca_path[sizeof(blob->ca_path) - 1] = '\0';
    return true;
}

static esp_err_t write_slot(nvs_handle_t handle, uint8_t slot,
                            const wifi_profile_blob_t *blob)
{
    char key[8];
    slot_key(slot, key, sizeof(key));
    return nvs_set_blob(handle, key, blob, sizeof(*blob));
}

// Slot choice for an SSID: matching profile > free slot > least-recently-used.
// The single source of truth for this decision — both the save path and
// wifi_credentials_slot_for() go through here, so an EAP-TLS identity is always
// imported into the slot its profile will actually occupy.
// *evicting is set when the chosen slot currently holds a DIFFERENT network.
static uint8_t select_slot(nvs_handle_t handle, const char *ssid,
                           bool *evicting)
{
    uint8_t target = 0;
    bool found_match = false;
    bool found_free = false;
    uint32_t oldest_seq = UINT32_MAX;

    for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES; slot++) {
        wifi_profile_blob_t blob;
        bool used = read_slot(handle, slot, &blob);
        if (used && strcmp(blob.ssid, ssid) == 0) {
            target = slot;
            found_match = true;
        } else if (!used && !found_match && !found_free) {
            target = slot;
            found_free = true;
        } else if (used && !found_match && !found_free &&
                   blob.last_used < oldest_seq) {
            oldest_seq = blob.last_used;
            target = slot;
        }
        memset(&blob, 0, sizeof(blob));
        if (found_match) {
            break;
        }
    }

    if (evicting != NULL) {
        *evicting = !found_match && !found_free;
    }
    return target;
}

uint8_t wifi_credentials_slot_for(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0' || s_lock == NULL) {
        return 0;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    uint8_t slot = 0;
    nvs_handle_t handle;
    if (nvs_open(WIFI_CRED_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        slot = select_slot(handle, ssid, NULL);
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return slot;
}

static uint32_t next_seq(nvs_handle_t handle)
{
    uint32_t seq = 0;
    (void)nvs_get_u32(handle, "seq", &seq);
    seq++;
    (void)nvs_set_u32(handle, "seq", seq);
    return seq;
}

esp_err_t wifi_credentials_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    // The EAP-TLS identity store is a separate NVS partition. A failure here is
    // not fatal to Wi-Fi as a whole — Personal/Open/PEAP profiles live in the
    // main `nvs` partition and keep working — so log it and carry on with
    // EAP-TLS unavailable rather than taking the whole subsystem down.
    esp_err_t ret = wifi_identity_store_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "EAP-TLS identity store unavailable (%s); certificate "
                      "profiles disabled", esp_err_to_name(ret));
    }
    return ESP_OK;
}

uint8_t wifi_credentials_load_meta(wifi_cred_meta_t *meta, uint8_t max)
{
    if (meta == NULL || max == 0 || s_lock == NULL) {
        return 0;
    }

    uint8_t count = 0;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    nvs_handle_t handle;
    if (nvs_open(WIFI_CRED_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES && count < max;
             slot++) {
            wifi_profile_blob_t blob;
            if (read_slot(handle, slot, &blob)) {
                strlcpy(meta[count].ssid, blob.ssid, sizeof(meta[count].ssid));
                meta[count].auto_connect = blob.auto_connect != 0;
                meta[count].last_used = blob.last_used;
                meta[count].security = blob.sec_type;
                meta[count].wpa3 = blob.wpa3;
                meta[count].ca_mode = blob.ca_mode;
                strlcpy(meta[count].ca_path, blob.ca_path,
                        sizeof(meta[count].ca_path));
                meta[count].credential_slot = blob.credential_slot;
                meta[count].server_trust_mode = blob.server_trust_mode;
                count++;
            }
            memset(&blob, 0, sizeof(blob));
        }
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return count;
}

bool wifi_credentials_is_saved(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return false;
    }

    wifi_cred_meta_t meta[WIFI_CRED_MAX_PROFILES];
    uint8_t count = wifi_credentials_load_meta(meta, WIFI_CRED_MAX_PROFILES);
    for (uint8_t i = 0; i < count; i++) {
        if (strcmp(meta[i].ssid, ssid) == 0) {
            return true;
        }
    }
    return false;
}

esp_err_t wifi_credentials_get_password(const char *ssid, char *buf,
                                        size_t buf_len)
{
    if (ssid == NULL || buf == NULL || buf_len < WIFI_CRED_PASSWORD_LEN ||
        s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_ERR_NOT_FOUND;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_OK) {
        for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES; slot++) {
            wifi_profile_blob_t blob;
            if (read_slot(handle, slot, &blob) &&
                strcmp(blob.ssid, ssid) == 0) {
                strlcpy(buf, blob.password, buf_len);
                memset(&blob, 0, sizeof(blob));
                result = ESP_OK;
                break;
            }
            memset(&blob, 0, sizeof(blob));
        }
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return result;
}

esp_err_t wifi_credentials_get_profile(const char *ssid,
                                       wifi_cred_profile_t *out)
{
    if (ssid == NULL || out == NULL || s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_ERR_NOT_FOUND;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    memset(out, 0, sizeof(*out));
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_OK) {
        for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES; slot++) {
            wifi_profile_blob_t blob;
            if (read_slot(handle, slot, &blob) &&
                strcmp(blob.ssid, ssid) == 0) {
                strlcpy(out->ssid, blob.ssid, sizeof(out->ssid));
                strlcpy(out->identity, blob.identity, sizeof(out->identity));
                strlcpy(out->password, blob.password, sizeof(out->password));
                out->security = (wifi_cred_security_t)blob.sec_type;
                out->ca_mode = blob.ca_mode;
                out->wpa3 = blob.wpa3;
                strlcpy(out->ca_path, blob.ca_path, sizeof(out->ca_path));
                out->auto_connect = blob.auto_connect != 0;
                out->credential_slot = blob.credential_slot;
                out->server_trust_mode = blob.server_trust_mode;
                out->pin_count = blob.pin_count;
                memcpy(out->server_pins, blob.server_pins,
                       sizeof(out->server_pins));
                memset(&blob, 0, sizeof(blob));
                result = ESP_OK;
                break;
            }
            memset(&blob, 0, sizeof(blob));
        }
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return result;
}

esp_err_t wifi_credentials_save(const char *ssid, const char *password,
                                bool auto_connect)
{
    wifi_cred_profile_t profile = {
        .security = (password != NULL && password[0] != '\0')
                        ? WIFI_CRED_SEC_PERSONAL : WIFI_CRED_SEC_OPEN,
        .auto_connect = auto_connect,
    };
    if (ssid != NULL) {
        strlcpy(profile.ssid, ssid, sizeof(profile.ssid));
    }
    if (password != NULL) {
        if (strlen(password) >= WIFI_CRED_PASSWORD_LEN) {
            return ESP_ERR_INVALID_ARG;
        }
        strlcpy(profile.password, password, sizeof(profile.password));
    }

    esp_err_t ret = wifi_credentials_save_profile(&profile);
    memset(&profile, 0, sizeof(profile));
    return ret;
}

esp_err_t wifi_credentials_save_profile(const wifi_cred_profile_t *profile)
{
    if (profile == NULL || profile->ssid[0] == '\0' ||
        strnlen(profile->ssid, WIFI_CRED_SSID_LEN) >= WIFI_CRED_SSID_LEN ||
        strnlen(profile->password, WIFI_CRED_PASSWORD_LEN) >=
            WIFI_CRED_PASSWORD_LEN ||
        strnlen(profile->identity, WIFI_CRED_IDENTITY_LEN) >=
            WIFI_CRED_IDENTITY_LEN ||
        strnlen(profile->ca_path, WIFI_CRED_CA_PATH_LEN) >=
            WIFI_CRED_CA_PATH_LEN ||
        s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (profile->security == WIFI_CRED_SEC_PEAP &&
        (profile->identity[0] == '\0' || profile->password[0] == '\0')) {
        return ESP_ERR_INVALID_ARG;
    }
    // EAP-TLS authenticates with a certificate, not a password, but it still
    // requires an explicit outer identity (S5-FR-052) and a credential slot
    // holding the imported material.
    if (profile->security == WIFI_CRED_SEC_EAP_TLS) {
        if (profile->identity[0] == '\0' ||
            profile->server_trust_mode > WIFI_CRED_TRUST_NONE ||
            profile->pin_count > WIFI_CRED_MAX_PINS) {
            return ESP_ERR_INVALID_ARG;
        }
    }

    const char *ssid = profile->ssid;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    esp_err_t ret;
    nvs_handle_t handle;
    ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    // LRU eviction replaces a different network in this slot. If that network
    // was EAP-TLS, its client certificate and private key are still sitting in
    // the identity store under the same slot index — erase them, or the key of
    // a forgotten network outlives the profile that referenced it.
    bool evicting = false;
    uint8_t target = select_slot(handle, ssid, &evicting);

    wifi_profile_blob_t blob = {
        .version = WIFI_CRED_BLOB_VERSION,
        .in_use = 1,
        // Per-profile "Reconnect Automatically" — multiple profiles may be
        // eligible; auto_join picks by visibility/recency.
        .auto_connect = profile->auto_connect ? 1 : 0,
        .sec_type = (uint8_t)profile->security,
        .last_used = next_seq(handle),
        .eap_method = 0, // PEAP (only Stage 4 method)
        .ca_mode = profile->ca_mode,
        .wpa3 = profile->wpa3,
        // The identity store is indexed by the profile's own slot, so the two
        // can never drift apart.
        .credential_slot = target,
        .server_trust_mode = profile->server_trust_mode,
        .pin_count = profile->pin_count,
    };
    strlcpy(blob.ssid, ssid, sizeof(blob.ssid));
    strlcpy(blob.identity, profile->identity, sizeof(blob.identity));
    strlcpy(blob.password, profile->password, sizeof(blob.password));
    strlcpy(blob.ca_path, profile->ca_path, sizeof(blob.ca_path));
    memcpy(blob.server_pins, profile->server_pins, sizeof(blob.server_pins));
    ret = write_slot(handle, target, &blob);
    memset(&blob, 0, sizeof(blob));

    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    xSemaphoreGive(s_lock);

    if (ret == ESP_OK && evicting) {
        // After the new profile is durable, not before: a failed write must not
        // destroy material the still-stored old profile depends on.
        (void)wifi_identity_erase_slot(target);
    }

    if (ret == ESP_OK) {
        // SSIDs are not secret; passwords are never logged.
        ESP_LOGI(TAG, "Saved profile for \"%s\" (slot %u)", ssid,
                 (unsigned)target);
    } else {
        ESP_LOGW(TAG, "Failed to save profile (%s)", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t wifi_credentials_forget(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0' || s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    esp_err_t result = ESP_ERR_NOT_FOUND;
    bool had_identity = false;
    uint8_t identity_slot = 0;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READWRITE, &handle);
    if (ret == ESP_OK) {
        for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES; slot++) {
            wifi_profile_blob_t blob;
            if (read_slot(handle, slot, &blob) &&
                strcmp(blob.ssid, ssid) == 0) {
                char key[8];
                slot_key(slot, key, sizeof(key));
                result = nvs_erase_key(handle, key);
                if (blob.sec_type == WIFI_CRED_SEC_EAP_TLS) {
                    had_identity = true;
                    identity_slot = blob.credential_slot;
                }
                memset(&blob, 0, sizeof(blob));
                break;
            }
            memset(&blob, 0, sizeof(blob));
        }
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    } else {
        result = ret;
    }

    xSemaphoreGive(s_lock);

    // Forgetting an EAP-TLS network must take its certificate and private key
    // with it (S5-FR-036) — the profile is the only thing that referenced them.
    if (result == ESP_OK && had_identity) {
        (void)wifi_identity_erase_slot(identity_slot);
    }
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "Forgot profile for \"%s\"", ssid);
    }
    return result;
}

esp_err_t wifi_credentials_set_auto_connect(const char *ssid, bool enable)
{
    if (ssid == NULL || ssid[0] == '\0' || s_lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    esp_err_t result = ESP_ERR_NOT_FOUND;
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READWRITE, &handle);
    if (ret == ESP_OK) {
        for (uint8_t slot = 0; slot < WIFI_CRED_MAX_PROFILES; slot++) {
            wifi_profile_blob_t blob;
            if (read_slot(handle, slot, &blob) &&
                strcmp(blob.ssid, ssid) == 0) {
                if (blob.auto_connect != (enable ? 1 : 0)) {
                    blob.auto_connect = enable ? 1 : 0;
                    result = write_slot(handle, slot, &blob);
                } else {
                    result = ESP_OK;
                }
                memset(&blob, 0, sizeof(blob));
                break;
            }
            memset(&blob, 0, sizeof(blob));
        }
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    } else {
        result = ret;
    }

    xSemaphoreGive(s_lock);
    if (result == ESP_OK) {
        ESP_LOGI(TAG, "\"%s\" reconnect-automatically = %d", ssid,
                 enable ? 1 : 0);
    }
    return result;
}

bool wifi_credentials_is_auto(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return false;
    }

    wifi_cred_meta_t meta[WIFI_CRED_MAX_PROFILES];
    uint8_t count = wifi_credentials_load_meta(meta, WIFI_CRED_MAX_PROFILES);
    for (uint8_t i = 0; i < count; i++) {
        if (strcmp(meta[i].ssid, ssid) == 0) {
            return meta[i].auto_connect;
        }
    }
    return false;
}

esp_err_t wifi_credentials_set_enabled(bool enabled)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READWRITE, &handle);
    if (ret == ESP_OK) {
        ret = nvs_set_u8(handle, "enabled", enabled ? 1 : 0);
        if (ret == ESP_OK) {
            ret = nvs_commit(handle);
        }
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return ret;
}

bool wifi_credentials_get_enabled(void)
{
    if (s_lock == NULL) {
        return false;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return false;
    }

    uint8_t enabled = 0;
    nvs_handle_t handle;
    if (nvs_open(WIFI_CRED_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        (void)nvs_get_u8(handle, "enabled", &enabled);
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return enabled != 0;
}

esp_err_t wifi_credentials_factory_reset(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(WIFI_CRED_NAMESPACE, NVS_READWRITE, &handle);
    if (ret == ESP_OK) {
        ret = nvs_erase_all(handle);
        if (ret == ESP_OK) {
            ret = nvs_commit(handle);
        }
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);

    // Factory reset must not leave EAP-TLS private keys behind in nvs_eap
    // (S5-FR-036). Erasing the whole partition also clears any generation left
    // by an import that never committed.
    esp_err_t id_ret = wifi_identity_erase_all();
    if (ret == ESP_OK && id_ret != ESP_OK && id_ret != ESP_ERR_INVALID_STATE) {
        ret = id_ret;
    }

    ESP_LOGW(TAG, "All saved Wi-Fi profiles and EAP-TLS identities erased");
    return ret;
}
