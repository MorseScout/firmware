#pragma once

#include "esp_err.h"
#include "wifi_identity_store.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// PKCS#12 (.pfx/.p12) importer for EAP-TLS (Wi-Fi Stage 5, FSD S5-FR-010..024).
//
// Parses a password-protected PKCS#12 container from the SD card with wolfCrypt,
// validates the identity inside it, normalises the results to NUL-terminated PEM
// and hands them to wifi_identity_store. wolfSSL is used ONLY here, as the
// import/conversion layer; EAP-TLS itself is performed by the ESP-IDF supplicant
// on the ESP32-C6.
//
// Worker-task only (AL-FR-116): parsing hostile ASN.1 must never run in an LVGL
// callback or on a Morse timing loop.
//
// The PFX password is used here and nowhere else. It is never stored, never sent
// to the C6, and is zeroed on every path (S5-FR-019).

#define WIFI_PFX_MAX_BYTES  (32 * 1024) // S5-FR-011
#define WIFI_PFX_MAX_CHAIN_CERTS 4      // S5-FR-016

// Import outcome. Each value maps to one non-secret, user-actionable message;
// crucially a wrong password (PKCS#12 MAC failure) is distinguishable from an
// unsupported cipher (S5-FR-006), because the two need different user actions.
typedef enum {
    WIFI_PFX_OK = 0,
    WIFI_PFX_ERR_FILE,             // missing or unreadable
    WIFI_PFX_ERR_EMPTY,            // zero-length file
    WIFI_PFX_ERR_TOO_LARGE,        // over WIFI_PFX_MAX_BYTES
    WIFI_PFX_ERR_NOT_PKCS12,       // not a PKCS#12 container / malformed ASN.1
    WIFI_PFX_ERR_WRONG_PASSWORD,   // MAC verification failed
    WIFI_PFX_ERR_UNSUPPORTED_ALGO, // e.g. RC2-40: deliberately not compiled in
    WIFI_PFX_ERR_NO_IDENTITY,      // no private key + certificate pair inside
    WIFI_PFX_ERR_KEY_MISMATCH,     // no certificate matches the private key
    WIFI_PFX_ERR_UNSUPPORTED_KEY,  // not RSA or EC
    WIFI_PFX_ERR_LEAF_IS_CA,       // basicConstraints CA:TRUE on the identity
    WIFI_PFX_ERR_KEY_USAGE,        // keyUsage/EKU forbid client authentication
    WIFI_PFX_ERR_KEY_TOO_LARGE,    // key PEM over the 4096-byte EAP API limit
    WIFI_PFX_ERR_CERT_TOO_LARGE,
    WIFI_PFX_ERR_CHAIN_TOO_LARGE,
    WIFI_PFX_ERR_NO_MEM,
    WIFI_PFX_ERR_STORE,            // parsed fine, but persisting it failed
} wifi_pfx_result_t;

// Short, non-secret, user-facing text. Never contains file contents, key
// material, or the password (S5-FR-021).
const char *wifi_pkcs12_error_text(wifi_pfx_result_t result);

// Imports `src_path` from the mounted SD card into identity-store `slot`.
//
// On WIFI_PFX_OK the client certificate, private key and any client-issuing
// chain are committed to the slot, and `out_info` (optional) receives the
// non-secret summary. On any error nothing is committed and the previously
// stored identity for that slot is untouched.
//
// NOTE the chain inside a PFX is the CLIENT-ISSUING chain. It is stored as
// WIFI_IDENTITY_ITEM_CHAIN and is never used as the server trust anchor — the
// RADIUS server's CA is usually a different CA entirely (S5-FR-024).
wifi_pfx_result_t wifi_pkcs12_import(const char *src_path, const char *password,
                                     uint8_t slot,
                                     wifi_identity_info_t *out_info);

// Parses and validates without storing anything. Used by the fixture runner and
// to check a password before committing to a slot.
wifi_pfx_result_t wifi_pkcs12_probe(const char *src_path, const char *password,
                                    wifi_identity_info_t *out_info);

// Fixture regression runner (plan Phase 3.2 / S5-TC-010..019): parses every
// *.pfx and *.p12 in `dir` with `password` and logs the outcome class per file.
// Never logs file contents. Returns the number of files processed.
//
// This is also the S5-FR-007 re-verification tool: re-run it after any wolfSSL
// version bump, comparing against fixtures/MANIFEST.md's expected outcomes.
int wifi_pkcs12_run_fixtures(const char *dir, const char *password);

// BRING-UP TOOL. Runs the fixture suite once at Wi-Fi worker start, if and only
// if the trigger file /sdcard/wifi/fixtures/RUN.txt exists — the same
// trigger-file pattern c6_ota uses for the co-processor update.
//
// The trigger file's first line, if non-empty, is the container password to use
// (the password is never logged). An empty file uses the generator's default.
// Delete the file to stop the suite running on subsequent boots.
//
// Nothing is stored: the suite only probes. Remove or Kconfig-gate this before
// production (Stage C closure item).
void wifi_pkcs12_selftest_on_boot(void);

#ifdef __cplusplus
}
#endif
