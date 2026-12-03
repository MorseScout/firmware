#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// EAP-TLS identity material store (Wi-Fi Stage 5, FSD S5-FR-030..037).
//
// Backed by the dedicated `nvs_eap` NVS partition. WaveShare opens it with NVS
// encryption using the same `nvs_keys` as the profile store and fails closed if
// encryption cannot be established. The plaintext Elecrow development profile
// opens the same dedicated partition without encryption and logs that reduced
// at-rest protection. Private keys are never stored in `/spiflash` FAT.
//
// Everything stored here is NUL-terminated PEM. Lengths passed in and reported
// out EXCLUDE the terminating NUL; the NUL is stored and restored, because the
// ESP-IDF EAP API requires zero-terminated buffers whose length counts the NUL
// (AL-FR-126 — callers pass len + 1 to esp_eap_client_set_*).
//
// Writes are transactional (S5-FR-034): material is written to the inactive
// generation, verified by CRC read-back, and only then does the committed
// generation flip. A power loss at any point leaves either the old identity or
// the new one intact, never a mix.
//
// This module owns persistence only. Parsing lives in wifi_pkcs12_import; the
// profile that references a slot lives in wifi_credentials.

#define WIFI_IDENTITY_MAX_SLOTS 4 // one per wifi_credentials profile slot

// Bounds mirror the EAP API limits (S5-FR-018 / AL-FR-126). Sizes exclude NUL.
#define WIFI_IDENTITY_CERT_MAX  8192  // client certificate PEM
#define WIFI_IDENTITY_KEY_MAX   4095  // private key PEM; 4096 incl. NUL is the
                                      // hard ESP-IDF esp_eap_client limit
#define WIFI_IDENTITY_CHAIN_MAX 16384 // client-issuing intermediates PEM

#define WIFI_IDENTITY_SUBJECT_LEN 64 // non-secret display metadata

// THIS STORE HOLDS THE CLIENT IDENTITY ONLY. There is deliberately no slot for
// the server's CA certificate, and one must not be added.
//
// The server's trust anchor is a DIFFERENT certificate, in the general case
// issued by a DIFFERENT CA than the one that issued the client identity
// (S5-FR-024). It is public, not secret, so it lives where Stage 4 already puts
// it — an imported .cer/.crt/.pem file under /spiflash/wifi/, referenced by the
// profile's ca_path and fed to esp_eap_client_set_ca_cert() from there.
//
// A "CA" slot in this store previously existed here, unused. It was removed
// because it is exactly the shape of a serious bug: an empty CA slot sitting
// next to a populated CHAIN slot invites someone to "finish the job" by
// seeding the server trust anchor from the .pfx's own chain. That makes the
// device verify the RADIUS server against a CA that never signed it —
// unnoticeable on a single-CA bench, broken in any deployment whose client and
// server certificates come from different CAs.
//
// The chain inside a .pfx is CLIENT-ISSUING material. It authenticates US to
// the server. It says nothing about whether the server is who it claims to be.
typedef enum {
    WIFI_IDENTITY_ITEM_CERT = 0, // client certificate (leaf)
    WIFI_IDENTITY_ITEM_KEY,      // private key (decrypted PEM)
    WIFI_IDENTITY_ITEM_CHAIN,    // CLIENT-ISSUING chain from the PFX — sent to
                                 // the server, never used to trust it.
    WIFI_IDENTITY_ITEM_COUNT,
} wifi_identity_item_t;

typedef enum {
    WIFI_IDENTITY_KEY_NONE = 0,
    WIFI_IDENTITY_KEY_RSA,
    WIFI_IDENTITY_KEY_EC,
} wifi_identity_key_type_t;

// Non-secret summary of a stored identity (safe for the UI).
typedef struct {
    bool present;
    wifi_identity_key_type_t key_type;
    uint16_t key_bits;
    bool has_chain;
    // Suggested EAP outer identity from the client certificate: the subject
    // emailAddress when present, else the subject CN. Used to pre-fill the
    // editable EAP Identity field on import (the field stays authoritative and
    // user-editable, S5-FR-052).
    char subject[WIFI_IDENTITY_SUBJECT_LEN];
} wifi_identity_info_t;

// Opens + formats `nvs_eap` according to the compiled board security policy.
// Encryption-enabled builds fail rather than silently falling back to plaintext.
esp_err_t wifi_identity_store_init(void);

// --- transactional import (worker task only) ---------------------------------
//
//   wifi_identity_begin(slot, &gen);
//   wifi_identity_write(slot, gen, ITEM_CERT, cert_pem, cert_len);
//   wifi_identity_write(slot, gen, ITEM_KEY,  key_pem,  key_len);
//   ...
//   wifi_identity_commit(slot, gen);   // flips the committed generation
//
// Any failure => wifi_identity_abort(slot, gen). The previously committed
// identity is untouched until commit() succeeds.

// Opens a transaction on the inactive generation and erases any stale material
// there (e.g. left by an import that lost power).
esp_err_t wifi_identity_begin(uint8_t slot, uint8_t *out_gen);

// `len` excludes the terminating NUL. pem must be NUL-terminated.
esp_err_t wifi_identity_write(uint8_t slot, uint8_t gen,
                              wifi_identity_item_t item,
                              const char *pem, size_t len);

// Records the non-secret summary for the pending generation. Optional; call
// before commit().
esp_err_t wifi_identity_set_info(uint8_t slot, uint8_t gen,
                                 wifi_identity_key_type_t key_type,
                                 uint16_t key_bits, const char *subject);

// Verifies every written item by CRC read-back, then atomically flips the
// committed generation and erases the superseded one.
esp_err_t wifi_identity_commit(uint8_t slot, uint8_t gen);

// Discards a pending generation. Safe to call on an already-aborted gen.
void wifi_identity_abort(uint8_t slot, uint8_t gen);

// --- read (worker task only) --------------------------------------------------

bool wifi_identity_has(uint8_t slot);

esp_err_t wifi_identity_get_info(uint8_t slot, wifi_identity_info_t *out);

// Copies the committed item into buf as NUL-terminated PEM. *out_len receives
// the length EXCLUDING the NUL; pass (*out_len + 1) to the esp_eap_client API.
// Returns ESP_ERR_NOT_FOUND when the item is absent (chain/CA are optional).
// Zero buf after use — this returns key material (S5-FR-057).
esp_err_t wifi_identity_read(uint8_t slot, wifi_identity_item_t item,
                             char *buf, size_t buf_len, size_t *out_len);

// Erases every generation of every item for one slot (forget-network).
esp_err_t wifi_identity_erase_slot(uint8_t slot);

// Erases the whole partition (factory reset, S5-FR-036).
esp_err_t wifi_identity_erase_all(void);

// Logs the identity store's state: nvs_eap entry usage and, per slot, whether an
// identity is present (key type/bits only — never the subject or any key
// material). Runs at store init, and can be called after a forget/factory-reset
// to confirm the material is gone. This is the ONLY way to inspect nvs_eap:
// flash encryption makes an esptool raw read return ciphertext, and NVS
// encryption sits on top.
void wifi_identity_store_log_state(void);

#ifdef __cplusplus
}
#endif
