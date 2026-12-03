#pragma once

#include <stdint.h>

// Wire format for the EAP server-certificate probe/pin (Wi-Fi Stage 5,
// "Accept at Runtime" / TOFU).
//
// SHARED BY BOTH PROCESSORS. The P4 host compiles this from
// components/app_logic/include/; the C6 build copies this exact file into
// its staging tree (see c6_firmware/build_c6_firmware.ps1). One definition, two
// builds — a divergence here would corrupt every field silently.
//
// Transport is ESP-Hosted's custom-RPC ("peer data transfer") channel:
//   esp_hosted_send_custom_data(msg_id, data, len)
//   esp_hosted_register_custom_callback(msg_id, cb, ctx)
// which is a first-class, bidirectional Espressif API available on both sides
// (CONFIG_ESP_HOSTED_ENABLE_PEER_DATA_TRANSFER, default y on P4 AND C6).
// No protobuf changes, no new core RPCs.
//
// Both chips are little-endian RISC-V; the structs are packed and use fixed
// widths, so they cross SDIO as-is.
//
// Only the fingerprint and a bounded, non-secret summary ever cross the link —
// never the certificate DER (S5-FR-094).

// Exactly two message IDs, so each side registers ONE callback and stays within
// CONFIG_ESP_HOSTED_MAX_CUSTOM_MSG_HANDLERS (default 3). The command opcode
// lives in the payload rather than burning a message ID per operation.
#define S5_MSG_CERT_CMD    0x53350001u // P4 -> C6   (commands)
#define S5_MSG_CERT_RESULT 0x53350002u // C6 -> P4   (captured certificate)

#define S5_CERT_SHA256_LEN 32
// SHA-1 "thumbprint" — display only, for quick human cross-check against what
// Windows' certificate viewer shows. The ENFORCED pin is always the SHA-256
// value above; SHA-1 is never used for a trust decision.
#define S5_CERT_SHA1_LEN   20
// Holds a full RFC2253-style DN. Real AD/RADIUS subject DNs
// (emailAddress+CN+OU+O+L+ST+C) run ~120 chars in mbedTLS's ", " format; 96 was
// too small and blanked the subject (2026-07-12). 192 gives comfortable margin.
#define S5_CERT_TEXT_LEN   192
#define S5_CERT_DATE_LEN   24

typedef enum {
    // Arm probe mode. The next TLS handshake captures the server's leaf
    // certificate and is then DELIBERATELY failed, so no credential is ever
    // exchanged with a server the user has not accepted.
    S5_CERT_OP_PROBE_START = 1,
    // Ask the C6 to push back whatever the probe captured. Sent after the
    // expected disconnect, from a safe context — the verify callback itself
    // only stores, it never transmits.
    S5_CERT_OP_PROBE_GET,
    // Discard any captured result and disarm probe mode.
    S5_CERT_OP_PROBE_CLEAR,
    // Arm pin enforcement with the accepted fingerprint. The invariant is
    // absolute: no matching pin => no EAP tunnel (S5-FR-095).
    S5_CERT_OP_PIN_SET,
    S5_CERT_OP_PIN_CLEAR,
} s5_cert_op_t;

typedef enum {
    S5_CERT_KEY_UNKNOWN = 0,
    S5_CERT_KEY_RSA,
    S5_CERT_KEY_EC,
} s5_cert_key_t;

typedef struct __attribute__((packed)) {
    uint8_t op;          // s5_cert_op_t
    uint8_t reserved[3];
    // Correlates a result with the attempt that asked for it. A late result
    // from an abandoned attempt must never be shown for a different network.
    uint32_t attempt_id;
    uint8_t pin[S5_CERT_SHA256_LEN]; // S5_CERT_OP_PIN_SET only
} s5_cert_cmd_t;

typedef struct __attribute__((packed)) {
    uint32_t attempt_id;
    uint8_t available;   // 0 = nothing captured (probe never fired)
    uint8_t key_type;    // s5_cert_key_t
    uint8_t self_signed; // subject == issuer
    uint8_t reserved;
    uint16_t key_bits;
    uint16_t reserved2;
    // SHA-256 over the COMPLETE leaf DER — the value the user compares against
    // what their administrator published.
    uint8_t sha256[S5_CERT_SHA256_LEN];
    // SHA-1 thumbprint (display only — see S5_CERT_SHA1_LEN).
    uint8_t sha1[S5_CERT_SHA1_LEN];
    char subject[S5_CERT_TEXT_LEN];
    char issuer[S5_CERT_TEXT_LEN];
    // Display only. Certificate validity is never enforced: the C6's clock is
    // not synchronised, so a date check would fail every first-boot connect
    // (AL-FR-124).
    char not_before[S5_CERT_DATE_LEN];
    char not_after[S5_CERT_DATE_LEN];
} s5_cert_result_t;
