/*
 * wolfSSL configuration — Wi-Fi Stage 5 PKCS#12 (.pfx) import.
 *
 * Scope (FSD S5-FR-002): this build exists ONLY to parse a PKCS#12 container
 * and convert the results to PEM. It is wolfCrypt-only — no TLS, no OpenSSL
 * compatibility layer. EAP-TLS itself is performed by the ESP-IDF supplicant on
 * the ESP32-C6; mbedTLS remains the TLS stack for everything else on the P4.
 *
 * Keep this file minimal. Every algorithm enabled here is attack surface for a
 * parser fed user-supplied files from an SD card.
 */

#ifndef WOLFSSL_USER_SETTINGS_H
#define WOLFSSL_USER_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- platform */

/* wolfCrypt only: omits the entire TLS/SSL layer (S5-FR-002). */
#define WOLFCRYPT_ONLY

/* The importer runs on the Wi-Fi worker, whose stack is 6 KiB
 * (WIFI_TASK_STACK in wifi_manager.c) and is shared with the whole command
 * chain. wolfCrypt's ASN.1 parsing and RSA/ECC key decode otherwise put large
 * temporaries (sp_int digit arrays, DecodedCert scratch) on that stack, which
 * it cannot absorb. WOLFSSL_SMALL_STACK moves them to the heap instead —
 * slower, and entirely irrelevant for a once-per-import operation. */
#define WOLFSSL_SMALL_STACK

/* The importer runs on one worker task and never shares a wolfCrypt context
 * across tasks, so wolfSSL needs no locking primitives of its own. */
#define SINGLE_THREADED

#define NO_FILESYSTEM        /* callers hand us buffers; we never open files */
#define NO_WOLFSSL_DIR
#define WOLFSSL_NO_SOCK
#define NO_WRITEV
#define NO_MAIN_DRIVER

/* Big-number math: the portable SP implementation in sp_int.c.
 *
 * WOLFSSL_HAVE_SP_RSA / WOLFSSL_HAVE_SP_ECC are deliberately NOT defined. They
 * would route rsa.c/ecc.c into size-specialised routines (sp_RsaPublic_2048,
 * sp_ecc_mulmod_256, ...) that live in sp_c32.c / sp_c64.c — 2 MB of
 * speed-optimised math we do not vendor. Without them, RSA and ECC use the
 * generic sp_int.c path: slower, much smaller, and entirely adequate for
 * decoding one private key during a user-initiated import. */
#define WOLFSSL_SP_MATH_ALL

/* Hardware crypto acceleration is deliberately NOT used: the Espressif port is
 * not vendored. Import is a rare, user-initiated operation where a few hundred
 * milliseconds of software crypto is irrelevant, and avoiding the port removes
 * a whole class of integration risk. Revisit only if profiling demands it. */

/* ------------------------------------------------------------ PKCS#12 core */

#define HAVE_PKCS12          /* wc_PKCS12_parse — the reason this exists       */
#define HAVE_PKCS8           /* shrouded key bags inside the container         */
#define HAVE_PBKDF2          /* PBES2 key derivation                           */
#define WOLFSSL_DER_TO_PEM   /* wc_DerToPem — normalisation for the EAP API    */
#define WOLFSSL_BASE64_ENCODE /* Base64_Encode(): wc_DerToPem needs it, and it
                               * is compiled out by default (decode-only)      */

/* pkcs12.c additionally requires none of NO_ASN / NO_PWDBASED / NO_HMAC /
 * NO_CERTS to be defined; they are not defined below. */

/* ------------------------------------------- algorithms the PFX profile needs */

/* PBES2 (AES-CBC + PBKDF2) — what OpenSSL 3.x and modern enrollment emit.
 * AES key wrap (RFC 3394) is NOT enabled: PKCS#12 uses AES-CBC, not key wrap. */
#define HAVE_AES_CBC
#define WOLFSSL_AES_128
#define WOLFSSL_AES_256

/* SHA-1 stays enabled: PKCS#12 MACs and every legacy PBE depend on it. It is
 * used here only to verify/derive from files the user already possesses, never
 * to make a security decision about a remote peer. */
#define WOLFSSL_SHA512
#define WOLFSSL_SHA384

/* 3DES: Windows / AD CS enrollment exports still default to
 * pbeWithSHA1And3-KeyTripleDES-CBC (S5-FR-003). */
/* (des3.c is enabled by default; NO_DES3 is intentionally NOT defined.) */

/* Client identities are RSA or EC P-256 (S5-FR-015). */
#define HAVE_ECC

/* Side-channel hardening. The private key we handle is the user's long-lived
 * enterprise identity, so the constant-time / blinded paths are worth the
 * cycles even though import is not performance-sensitive. */
#define WC_RSA_BLINDING
#define ECC_TIMING_RESISTANT
#define TFM_TIMING_RESISTANT

/* ----------------------------------------------------- deliberately disabled */

/* RC2 (pbeWithSHA1And40BitRC2-CBC) is NOT enabled — S5-FR-006. wolfSSL can
 * parse it (since 4.6.0, behind WC_RC2), but a 40-bit cipher is not something
 * this product should decrypt. A user's RC2 .pfx must fail with an explicit
 * "unsupported legacy encryption", distinct from a wrong password. Do not
 * define WC_RC2 without re-reading S5-FR-006 first. */

#define NO_RC4
#define NO_MD4
#define NO_DSA
#define NO_DH
#define NO_PSK
#define NO_OLD_TLS

/* No OpenSSL compatibility layer (S5-FR-002): it would drag in a large surface
 * we do not call. */

/* ---------------------------------------------------------------- entropy */

/* wolfCrypt seeds its DRBG through this hook. RSA blinding and EC operations
 * pull from it, so it must be real entropy — backed by esp_fill_random() in
 * wolfssl_esp_glue.c. */
extern int wc_stage5_seed(unsigned char *output, unsigned int sz);
#define CUSTOM_RAND_GENERATE_SEED wc_stage5_seed

#ifdef __cplusplus
}
#endif

#endif /* WOLFSSL_USER_SETTINGS_H */
