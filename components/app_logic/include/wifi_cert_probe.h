#pragma once

#include "esp_err.h"
#include "wifi_cert_probe_msgs.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Host side of "Accept at Runtime" — the trust-on-first-use server-certificate
// probe and pin (Wi-Fi Stage 5, Phase 5). It drives the C6 TOFU engine
// (c6_firmware/src/c6_stage5_tofu.c) over the ESP-Hosted custom-RPC
// channel.
//
// The flow, all on the Wi-Fi worker:
//   1. wifi_cert_probe_arm()      — tell the C6 to capture the next server cert
//   2. (worker starts an enterprise attempt with NO credentials; it fails)
//   3. wifi_cert_probe_fetch()    — pull the captured certificate back
//   4. user reviews the fingerprint and accepts / rejects
//   5. wifi_cert_pin_set()        — arm pin enforcement, then reconnect for real
//
// Nothing here parses TLS or holds a private key; it only moves fixed-size
// control messages. The certificate DER never crosses the link — only its
// SHA-256 and a bounded, non-secret summary.

// Registers the custom-RPC result callback. Call once, after the ESP-Hosted
// transport is up. Idempotent.
esp_err_t wifi_cert_probe_init(void);

// True once a probe result for `attempt_id` has arrived from the C6. The C6
// pushes the result asynchronously after the probe handshake fails, so callers
// poll this (bounded) rather than blocking the worker on the transport.
bool wifi_cert_probe_result_ready(uint32_t attempt_id);

// Arms probe capture on the C6 for a fresh attempt. Returns the attempt_id to
// correlate the eventual result, so a late result from an abandoned attempt is
// never shown for a different network.
esp_err_t wifi_cert_probe_arm(uint32_t *out_attempt_id);

// Asks the C6 to push whatever the probe captured. Send after the probe
// attempt's expected disconnect.
esp_err_t wifi_cert_probe_request_result(uint32_t attempt_id);

// Copies the captured certificate summary for `attempt_id` if ready. Returns
// ESP_ERR_NOT_FOUND until the matching result has arrived.
esp_err_t wifi_cert_probe_get(uint32_t attempt_id, s5_cert_result_t *out);

// Disarms probe mode and discards any captured result on the C6.
esp_err_t wifi_cert_probe_clear(void);

// Arms pin enforcement on the C6 with an accepted SHA-256 leaf fingerprint. The
// next enterprise attempt then connects only if the server presents exactly
// this certificate (S5-FR-095). Cleared as part of eap_teardown().
esp_err_t wifi_cert_pin_set(const uint8_t sha256[S5_CERT_SHA256_LEN]);
esp_err_t wifi_cert_pin_clear(void);

#ifdef __cplusplus
}
#endif
