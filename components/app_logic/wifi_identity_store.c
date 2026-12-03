#include "wifi_identity_store.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "wifi_ident";

#define IDENTITY_PARTITION "nvs_eap"
#define IDENTITY_NAMESPACE "wifi_eap"
#define IDENTITY_META_VERSION 1

// Two generations, alternating. The committed one is named by the slot's meta
// blob; the other is scratch for the next import. This bounds storage at
// 2x one identity per slot and makes the "flip" a single meta write.
#define IDENTITY_GEN_COUNT 2

// Per-item bounds, indexed by wifi_identity_item_t. Sizes exclude the NUL.
static const size_t k_item_max[WIFI_IDENTITY_ITEM_COUNT] = {
    [WIFI_IDENTITY_ITEM_CERT] = WIFI_IDENTITY_CERT_MAX,
    [WIFI_IDENTITY_ITEM_KEY] = WIFI_IDENTITY_KEY_MAX,
    [WIFI_IDENTITY_ITEM_CHAIN] = WIFI_IDENTITY_CHAIN_MAX,
};

// NVS key prefix per item. Keys are "<p><slot>g<gen>", e.g. "c0g1".
static const char k_item_prefix[WIFI_IDENTITY_ITEM_COUNT] = {
    [WIFI_IDENTITY_ITEM_CERT] = 'c',
    [WIFI_IDENTITY_ITEM_KEY] = 'k',
    [WIFI_IDENTITY_ITEM_CHAIN] = 'h',
};

// Slot metadata ("m<slot>"). Holds the committed generation and, per item, the
// stored length and a CRC32. The CRCs let commit() prove a read-back matches
// what was written without keeping the source buffers alive, and let read()
// detect corruption. None of this is secret.
typedef struct {
    uint8_t version;
    uint8_t gen;       // committed generation (0 or 1)
    uint8_t key_type;  // wifi_identity_key_type_t
    uint8_t reserved;
    uint16_t key_bits;
    uint16_t item_len[WIFI_IDENTITY_ITEM_COUNT];  // 0 = absent; excludes NUL
    uint32_t item_crc[WIFI_IDENTITY_ITEM_COUNT];  // over len bytes, no NUL
    char subject[WIFI_IDENTITY_SUBJECT_LEN];
} identity_meta_t;

static SemaphoreHandle_t s_lock;
static bool s_ready;

// Pending transaction state. Only one import runs at a time (the Wi-Fi worker
// is the sole caller), so a single staging meta is enough.
/* The mutex protects individual calls, not a caller's entire begin/write/commit
 * sequence. Keep that transaction on the sole Wi-Fi worker; adding another
 * importer requires transaction-level serialization or separate staging state. */
static identity_meta_t s_pending;
static bool s_pending_active;
static uint8_t s_pending_slot;

static void item_key(uint8_t slot, uint8_t gen, wifi_identity_item_t item,
                     char *key, size_t len)
{
    snprintf(key, len, "%c%ug%u", k_item_prefix[item], (unsigned)slot,
             (unsigned)gen);
}

static void meta_key(uint8_t slot, char *key, size_t len)
{
    snprintf(key, len, "m%u", (unsigned)slot);
}

static bool slot_valid(uint8_t slot)
{
    return slot < WIFI_IDENTITY_MAX_SLOTS;
}

static bool read_meta(nvs_handle_t handle, uint8_t slot, identity_meta_t *out)
{
    char key[16];
    meta_key(slot, key, sizeof(key));
    size_t size = sizeof(*out);
    if (nvs_get_blob(handle, key, out, &size) != ESP_OK ||
        size != sizeof(*out) || out->version != IDENTITY_META_VERSION ||
        out->gen >= IDENTITY_GEN_COUNT) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->subject[sizeof(out->subject) - 1] = '\0';
    return true;
}

// Erases every item of one generation. Missing keys are not an error.
static void erase_generation(nvs_handle_t handle, uint8_t slot, uint8_t gen)
{
    for (int i = 0; i < WIFI_IDENTITY_ITEM_COUNT; i++) {
        char key[16];
        item_key(slot, gen, (wifi_identity_item_t)i, key, sizeof(key));
        esp_err_t ret = nvs_erase_key(handle, key);
        if (ret != ESP_OK && ret != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "erase %s failed (%s)", key, esp_err_to_name(ret));
        }
    }
}

esp_err_t wifi_identity_store_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_ready) {
        return ESP_OK;
    }

#if !CONFIG_NVS_ENCRYPTION
    // Elecrow is an explicitly plaintext development target. Keep EAP-TLS
    // identity material in the dedicated NVS partition (never in FAT), while
    // making its reduced at-rest protection unambiguous in the boot log.
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                 ESP_PARTITION_SUBTYPE_DATA_NVS,
                                 IDENTITY_PARTITION) == NULL) {
        ESP_LOGE(TAG, "'%s' is not in the device's partition table",
                 IDENTITY_PARTITION);
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t plaintext_ret = nvs_flash_init_partition(IDENTITY_PARTITION);
    if (plaintext_ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        plaintext_ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "formatting %s", IDENTITY_PARTITION);
        plaintext_ret = nvs_flash_erase_partition(IDENTITY_PARTITION);
        if (plaintext_ret == ESP_OK) {
            plaintext_ret = nvs_flash_init_partition(IDENTITY_PARTITION);
        }
    }
    if (plaintext_ret != ESP_OK) {
        ESP_LOGE(TAG, "plaintext init of %s failed (%s)", IDENTITY_PARTITION,
                 esp_err_to_name(plaintext_ret));
        return plaintext_ret;
    }

    s_ready = true;
    ESP_LOGW(TAG, "identity store ready (%s, plaintext development target)",
             IDENTITY_PARTITION);
    wifi_identity_store_log_state();
    return ESP_OK;
#endif

    // The identity partition MUST be encrypted at rest: it holds the user's
    // private key. Marking a partition as NVS is not proof that access is
    // encrypted (S5-FR-031) — we read the same XTS keys the profile store uses
    // and initialise explicitly, and treat any failure as fatal for the store
    // rather than falling back to a plaintext init.
    const esp_partition_t *keys = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS_KEYS, NULL);
    if (keys == NULL) {
        ESP_LOGE(TAG, "nvs_keys partition missing; refusing plaintext identity "
                      "storage");
        return ESP_ERR_NOT_FOUND;
    }

    // Distinguish "the partition table on the device predates this firmware"
    // from every other failure. A bare ESP_ERR_NOT_FOUND out of
    // nvs_flash_secure_init_partition() is easy to misread as a code bug, when
    // the real cause is an app-only reflash: the partition table lives at
    // 0xc000 and is only written by the FULL flash args, not the app-only ones.
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                 ESP_PARTITION_SUBTYPE_DATA_NVS,
                                 IDENTITY_PARTITION) == NULL) {
        ESP_LOGE(TAG, "'%s' is not in the device's partition table — the app "
                      "was flashed but the table was not. Reflash with the "
                      "FULL args (bootloader + partition table + app), not the "
                      "app-only args.", IDENTITY_PARTITION);
        return ESP_ERR_NOT_FOUND;
    }

    // This board keys NVS encryption from the `nvs_keys` partition protected by
    // flash encryption (the classic scheme), which is what the profile store in
    // the main `nvs` partition already uses. Reading the same XTS keys here
    // means both partitions share one key set — no new eFuse state, and the
    // identity partition is exactly as protected as the profiles that point at
    // it. (The _v2 reader is for the pluggable HMAC scheme and requires a
    // scheme handle; it is not what this board is provisioned with.)
    nvs_sec_cfg_t cfg;
    esp_err_t ret = nvs_flash_read_security_cfg(keys, &cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS security cfg unavailable (%s); refusing plaintext "
                      "identity storage", esp_err_to_name(ret));
        return ret;
    }

    ret = nvs_flash_secure_init_partition(IDENTITY_PARTITION, &cfg);
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "formatting %s", IDENTITY_PARTITION);
        ret = nvs_flash_erase_partition(IDENTITY_PARTITION);
        if (ret == ESP_OK) {
            ret = nvs_flash_secure_init_partition(IDENTITY_PARTITION, &cfg);
        }
    }
    memset(&cfg, 0, sizeof(cfg));
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "secure init of %s failed (%s)", IDENTITY_PARTITION,
                 esp_err_to_name(ret));
        return ret;
    }

    s_ready = true;
    ESP_LOGI(TAG, "identity store ready (%s, encrypted)", IDENTITY_PARTITION);
    wifi_identity_store_log_state();
    return ESP_OK;
}

void wifi_identity_store_log_state(void)
{
    if (!s_ready) {
        ESP_LOGW(TAG, "identity store not ready");
        return;
    }

    // Partition-level usage: proves erasure physically frees entries, not just
    // hides them. Reading through the NVS API is the only way to inspect this
    // partition at all — flash encryption makes an esptool raw read return
    // ciphertext, and NVS encryption sits on top of that.
    nvs_stats_t st;
    if (nvs_get_stats(IDENTITY_PARTITION, &st) == ESP_OK) {
        ESP_LOGI(TAG, "%s: %u/%u entries used across %u namespaces",
                 IDENTITY_PARTITION, (unsigned)st.used_entries,
                 (unsigned)st.total_entries, (unsigned)st.namespace_count);
    }

    // Per-slot logical presence: an "orphaned key" is one still readable here
    // after its profile is gone. Key type/bits only — never the subject, never
    // any key material (S5-FR-021).
    for (uint8_t slot = 0; slot < WIFI_IDENTITY_MAX_SLOTS; slot++) {
        wifi_identity_info_t info;
        if (wifi_identity_get_info(slot, &info) == ESP_OK && info.present) {
            ESP_LOGI(TAG, "  slot %u: identity present (%s-%u%s)",
                     (unsigned)slot,
                     info.key_type == WIFI_IDENTITY_KEY_EC ? "EC" : "RSA",
                     (unsigned)info.key_bits, info.has_chain ? ", +chain" : "");
            memset(&info, 0, sizeof(info));
        } else {
            ESP_LOGI(TAG, "  slot %u: empty", (unsigned)slot);
        }
    }
}

esp_err_t wifi_identity_begin(uint8_t slot, uint8_t *out_gen)
{
    if (!s_ready || !slot_valid(slot) || out_gen == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READWRITE,
                                            &handle);
    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    identity_meta_t committed;
    uint8_t gen = 0;
    if (read_meta(handle, slot, &committed)) {
        gen = (uint8_t)(1U - committed.gen); // the inactive generation
    }
    memset(&committed, 0, sizeof(committed));

    // Clear anything stale sitting in the target generation (e.g. an import
    // that lost power before commit).
    erase_generation(handle, slot, gen);
    ret = nvs_commit(handle);
    nvs_close(handle);

    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    memset(&s_pending, 0, sizeof(s_pending));
    s_pending.version = IDENTITY_META_VERSION;
    s_pending.gen = gen;
    s_pending_slot = slot;
    s_pending_active = true;
    *out_gen = gen;

    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t wifi_identity_write(uint8_t slot, uint8_t gen,
                              wifi_identity_item_t item,
                              const char *pem, size_t len)
{
    if (!s_ready || !slot_valid(slot) || item >= WIFI_IDENTITY_ITEM_COUNT ||
        pem == NULL || len == 0 || gen >= IDENTITY_GEN_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    // Bounds are the EAP API's, enforced here as a last line of defence: the
    // importer already checked PEM sizes (S5-FR-018), but nothing oversized may
    // reach flash.
    if (len > k_item_max[item]) {
        ESP_LOGE(TAG, "item %d too large (%u > %u)", (int)item, (unsigned)len,
                 (unsigned)k_item_max[item]);
        return ESP_ERR_INVALID_SIZE;
    }
    if (pem[len] != '\0') {
        return ESP_ERR_INVALID_ARG; // caller must hand us NUL-terminated PEM
    }

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    if (!s_pending_active || s_pending_slot != slot || s_pending.gen != gen) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READWRITE,
                                            &handle);
    if (ret == ESP_OK) {
        char key[16];
        item_key(slot, gen, item, key, sizeof(key));
        // Store the NUL so a read-back reconstructs a valid C string directly.
        ret = nvs_set_blob(handle, key, pem, len + 1);
        if (ret == ESP_OK) {
            ret = nvs_commit(handle);
        }
        nvs_close(handle);
    }

    if (ret == ESP_OK) {
        s_pending.item_len[item] = (uint16_t)len;
        s_pending.item_crc[item] =
            esp_rom_crc32_le(0, (const uint8_t *)pem, len);
    }

    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t wifi_identity_set_info(uint8_t slot, uint8_t gen,
                                 wifi_identity_key_type_t key_type,
                                 uint16_t key_bits, const char *subject)
{
    if (!s_ready || !slot_valid(slot) || gen >= IDENTITY_GEN_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    if (!s_pending_active || s_pending_slot != slot || s_pending.gen != gen) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_pending.key_type = (uint8_t)key_type;
    s_pending.key_bits = key_bits;
    if (subject != NULL) {
        strlcpy(s_pending.subject, subject, sizeof(s_pending.subject));
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

// Re-reads one item and checks it against the length + CRC recorded at write
// time. This is the read-back validation S5-FR-034 requires before the commit
// point: a truncated or corrupted write must not become the committed identity.
static esp_err_t verify_item(nvs_handle_t handle, uint8_t slot, uint8_t gen,
                             wifi_identity_item_t item,
                             const identity_meta_t *meta)
{
    size_t len = meta->item_len[item];
    if (len == 0) {
        return ESP_OK; // absent by design (chain/CA are optional)
    }

    char key[16];
    item_key(slot, gen, item, key, sizeof(key));

    size_t size = 0;
    esp_err_t ret = nvs_get_blob(handle, key, NULL, &size);
    if (ret != ESP_OK) {
        return ret;
    }
    if (size != len + 1) {
        ESP_LOGE(TAG, "%s size mismatch (%u != %u)", key, (unsigned)size,
                 (unsigned)(len + 1));
        return ESP_ERR_INVALID_SIZE;
    }

    // PSRAM: these are multi-KB buffers and the internal heap is tight
    // (internal-RAM policy). Nothing here is DMA'd.
    char *buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    ret = nvs_get_blob(handle, key, buf, &size);
    if (ret == ESP_OK) {
        if (buf[len] != '\0' ||
            esp_rom_crc32_le(0, (const uint8_t *)buf, len) !=
                meta->item_crc[item]) {
            ESP_LOGE(TAG, "%s failed read-back verification", key);
            ret = ESP_ERR_INVALID_CRC;
        }
    }
    memset(buf, 0, size); // held key material
    free(buf);
    return ret;
}

esp_err_t wifi_identity_commit(uint8_t slot, uint8_t gen)
{
    if (!s_ready || !slot_valid(slot) || gen >= IDENTITY_GEN_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    if (!s_pending_active || s_pending_slot != slot || s_pending.gen != gen) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    // An identity without a cert+key is not an identity.
    if (s_pending.item_len[WIFI_IDENTITY_ITEM_CERT] == 0 ||
        s_pending.item_len[WIFI_IDENTITY_ITEM_KEY] == 0) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READWRITE,
                                            &handle);
    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    // Verify everything we wrote BEFORE the generation flips. Until the meta
    // blob is written, the old identity is still the committed one.
    for (int i = 0; ret == ESP_OK && i < WIFI_IDENTITY_ITEM_COUNT; i++) {
        ret = verify_item(handle, slot, gen, (wifi_identity_item_t)i,
                          &s_pending);
    }

    identity_meta_t old_meta;
    bool had_old = read_meta(handle, slot, &old_meta);

    if (ret == ESP_OK) {
        // THE commit point: this single write flips which generation is live.
        char key[16];
        meta_key(slot, key, sizeof(key));
        ret = nvs_set_blob(handle, key, &s_pending, sizeof(s_pending));
        if (ret == ESP_OK) {
            ret = nvs_commit(handle);
        }
    }

    if (ret == ESP_OK && had_old && old_meta.gen != gen) {
        // Superseded generation. Losing power here is harmless: the new
        // identity is already live and the stale generation is erased on the
        // next wifi_identity_begin() for this slot.
        erase_generation(handle, slot, old_meta.gen);
        (void)nvs_commit(handle);
    }

    memset(&old_meta, 0, sizeof(old_meta));
    nvs_close(handle);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "identity committed (slot %u, gen %u)", (unsigned)slot,
                 (unsigned)gen);
        s_pending_active = false;
        memset(&s_pending, 0, sizeof(s_pending));
    } else {
        ESP_LOGE(TAG, "commit failed (%s); previous identity retained",
                 esp_err_to_name(ret));
    }

    xSemaphoreGive(s_lock);
    return ret;
}

void wifi_identity_abort(uint8_t slot, uint8_t gen)
{
    if (!s_ready || !slot_valid(slot) || gen >= IDENTITY_GEN_COUNT) {
        return;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }

    nvs_handle_t handle;
    if (nvs_open_from_partition(IDENTITY_PARTITION, IDENTITY_NAMESPACE,
                                NVS_READWRITE, &handle) == ESP_OK) {
        erase_generation(handle, slot, gen);
        (void)nvs_commit(handle);
        nvs_close(handle);
    }

    if (s_pending_active && s_pending_slot == slot && s_pending.gen == gen) {
        s_pending_active = false;
        memset(&s_pending, 0, sizeof(s_pending));
    }
    xSemaphoreGive(s_lock);
}

bool wifi_identity_has(uint8_t slot)
{
    wifi_identity_info_t info;
    return wifi_identity_get_info(slot, &info) == ESP_OK && info.present;
}

esp_err_t wifi_identity_get_info(uint8_t slot, wifi_identity_info_t *out)
{
    if (!s_ready || !slot_valid(slot) || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READONLY,
                                            &handle);
    if (ret == ESP_OK) {
        identity_meta_t meta;
        if (read_meta(handle, slot, &meta)) {
            out->present = meta.item_len[WIFI_IDENTITY_ITEM_CERT] > 0 &&
                           meta.item_len[WIFI_IDENTITY_ITEM_KEY] > 0;
            out->key_type = (wifi_identity_key_type_t)meta.key_type;
            out->key_bits = meta.key_bits;
            out->has_chain = meta.item_len[WIFI_IDENTITY_ITEM_CHAIN] > 0;
            strlcpy(out->subject, meta.subject, sizeof(out->subject));
        } else {
            ret = ESP_ERR_NOT_FOUND;
        }
        memset(&meta, 0, sizeof(meta));
        nvs_close(handle);
    }

    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t wifi_identity_read(uint8_t slot, wifi_identity_item_t item,
                             char *buf, size_t buf_len, size_t *out_len)
{
    if (!s_ready || !slot_valid(slot) || item >= WIFI_IDENTITY_ITEM_COUNT ||
        buf == NULL || buf_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READONLY,
                                            &handle);
    if (ret != ESP_OK) {
        xSemaphoreGive(s_lock);
        return ret;
    }

    identity_meta_t meta;
    if (!read_meta(handle, slot, &meta)) {
        nvs_close(handle);
        xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FOUND;
    }

    size_t len = meta.item_len[item];
    if (len == 0) {
        ret = ESP_ERR_NOT_FOUND; // chain/CA legitimately absent
    } else if (len + 1 > buf_len) {
        ret = ESP_ERR_INVALID_SIZE;
    } else {
        char key[16];
        item_key(slot, meta.gen, item, key, sizeof(key));
        size_t size = buf_len;
        ret = nvs_get_blob(handle, key, buf, &size);
        if (ret == ESP_OK) {
            if (size != len + 1 || buf[len] != '\0' ||
                esp_rom_crc32_le(0, (const uint8_t *)buf, len) !=
                    meta.item_crc[item]) {
                // Corruption: refuse to hand key material of unknown integrity
                // to the supplicant.
                ESP_LOGE(TAG, "%s failed integrity check on read", key);
                memset(buf, 0, buf_len);
                ret = ESP_ERR_INVALID_CRC;
            } else if (out_len != NULL) {
                *out_len = len; // excludes NUL; caller passes len + 1 to EAP
            }
        }
    }

    memset(&meta, 0, sizeof(meta));
    nvs_close(handle);
    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t wifi_identity_erase_slot(uint8_t slot)
{
    if (!s_ready || !slot_valid(slot)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open_from_partition(IDENTITY_PARTITION,
                                            IDENTITY_NAMESPACE, NVS_READWRITE,
                                            &handle);
    if (ret == ESP_OK) {
        // Every generation, not just the committed one (S5-FR-036).
        for (uint8_t gen = 0; gen < IDENTITY_GEN_COUNT; gen++) {
            erase_generation(handle, slot, gen);
        }
        char key[16];
        meta_key(slot, key, sizeof(key));
        esp_err_t er = nvs_erase_key(handle, key);
        if (er != ESP_OK && er != ESP_ERR_NVS_NOT_FOUND) {
            ret = er;
        }
        if (ret == ESP_OK) {
            ret = nvs_commit(handle);
        }
        nvs_close(handle);
    }

    if (s_pending_active && s_pending_slot == slot) {
        s_pending_active = false;
        memset(&s_pending, 0, sizeof(s_pending));
    }

    xSemaphoreGive(s_lock);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "identity erased (slot %u)", (unsigned)slot);
    }
    return ret;
}

esp_err_t wifi_identity_erase_all(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }

    s_pending_active = false;
    memset(&s_pending, 0, sizeof(s_pending));

    // Erasing the partition invalidates the NVS handles cached by the driver,
    // so the store must be re-initialised before further use.
    esp_err_t ret = nvs_flash_deinit_partition(IDENTITY_PARTITION);
    if (ret == ESP_OK || ret == ESP_ERR_NVS_NOT_INITIALIZED) {
        s_ready = false;
        ret = nvs_flash_erase_partition(IDENTITY_PARTITION);
    }
    xSemaphoreGive(s_lock);

    if (ret == ESP_OK) {
        ESP_LOGW(TAG, "all EAP-TLS identity material erased");
        ret = wifi_identity_store_init();
    }
    return ret;
}
