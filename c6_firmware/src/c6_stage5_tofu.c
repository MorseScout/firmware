/*
 * ESP32-C6 co-processor: EAP server-certificate probe and pin (Wi-Fi Stage 5,
 * "Accept at Runtime" / trust-on-first-use).
 *
 * WHY THIS EXISTS
 * ---------------
 * ESP-IDF's EAP client exposes no way to see the RADIUS server's certificate.
 * Its mbedTLS adapter (wpa_supplicant/esp_supplicant/src/crypto/tls_mbedtls.c)
 * offers exactly two behaviours:
 *
 *     ca_cert supplied  -> MBEDTLS_SSL_VERIFY_REQUIRED
 *     no ca_cert        -> MBEDTLS_SSL_VERIFY_NONE     (line ~509)
 *
 * VERIFY_NONE does not merely skip the trust decision, it skips verification
 * entirely — so a verify callback would never even be invoked. There is no hook
 * to install one, and no API to retrieve the peer certificate.
 *
 * HOW, WITHOUT FORKING ESP-IDF
 * ----------------------------
 * Both branches above call mbedtls_ssl_conf_authmode(&tls->conf, ...). We
 * intercept that single symbol at link time:
 *
 *     -Wl,--wrap=mbedtls_ssl_conf_authmode
 *
 * The wrapper receives the mbedtls_ssl_config* — the one thing we could not
 * otherwise reach — and when probe or pin mode is armed it installs a verify
 * callback and forces VERIFY_OPTIONAL, so mbedTLS runs the chain and hands each
 * certificate to us while leaving the trust decision ours to make. Otherwise it
 * delegates untouched. Not a single line of ESP-IDF is patched.
 *
 * (The upstream C6 project's CMakeLists already wraps esp_wifi_init the same way, so the
 * technique is proven in this exact build.)
 *
 * SAFETY
 * ------
 * A probe never sends a credential. The host arms probe mode and then starts an
 * attempt with NO client certificate and NO password, and this callback fails
 * the handshake the instant the server's certificate arrives — before the point
 * where we would present our own. The user decides whether to trust the server
 * BEFORE anything of theirs is exposed to it.
 *
 * The verify callback runs in the supplicant's task and must not block, so it
 * only hashes and stores. The result is pushed to the host later, from the
 * RPC-handler context, when the host asks for it.
 */

#include "c6_stage5_tofu.h"
#include "wifi_cert_probe_msgs.h"

#include "esp_hosted_peer_data.h"
#include "esp_log.h"

#include "mbedtls/md.h"
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include <string.h>

static const char *TAG = "s5_tofu";

// Declared by the linker's --wrap: the original function we are shadowing.
extern void __real_mbedtls_ssl_conf_authmode(mbedtls_ssl_config *conf,
                                             int authmode);

static struct {
    bool probe_armed;
    bool pin_armed;
    uint32_t attempt_id;
    uint8_t pin[S5_CERT_SHA256_LEN];
    // Filled by the verify callback (supplicant task), read by the RPC handler
    // (RPC task). Only ever written while a probe is armed and read after it
    // has completed, so the single `captured` flag is sufficient hand-off.
    volatile bool captured;
    s5_cert_result_t result;
} s_tofu;

// Constant-time compare: a pin check must not leak how much of the fingerprint
// matched.
static bool ct_equal(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

// Render an X.509 DN into a bounded display field. mbedtls_x509_dn_gets is
// all-or-nothing: if the formatted DN does not fit the destination it returns
// MBEDTLS_ERR_X509_BUFFER_TOO_SMALL and writes no usable string — it does NOT
// truncate. A real AD/RADIUS subject DN overflowed the old 96-byte field, so
// the subject came back blank. Render into a generous scratch buffer, then
// copy-truncate into the wire field so an over-long DN degrades to a truncation
// instead of an empty "Issued to".
static void dn_to_field(char *dst, size_t dstsz, const mbedtls_x509_name *dn)
{
    char scratch[384];
    int n = mbedtls_x509_dn_gets(scratch, sizeof(scratch), dn);
    if (n < 0) {
        strlcpy(dst, "(unavailable)", dstsz); // longer than scratch, or malformed
    } else if (scratch[0] == '\0') {
        strlcpy(dst, "(none)", dstsz);
    } else {
        strlcpy(dst, scratch, dstsz); // truncates safely if still longer than dst
    }
}

// Prefer the Common Name for display. The full DN lists C/ST/L/O/OU/emailAddress
// the operator does not need; the CN is the human-recognisable host/server name
// (e.g. "radius.example.lan"), and it is present in both AD/RADIUS server certs
// and Windows machine certs. Falls back to the complete DN when there is no CN.
static void dn_cn_to_field(char *dst, size_t dstsz, const mbedtls_x509_name *dn)
{
    for (const mbedtls_x509_name *name = dn; name != NULL; name = name->next) {
        if (name->oid.p == NULL) {
            continue;
        }
        if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &name->oid) == 0 &&
            name->val.p != NULL && name->val.len > 0) {
            size_t n = name->val.len;
            if (n > dstsz - 1) {
                n = dstsz - 1;
            }
            memcpy(dst, name->val.p, n);
            dst[n] = '\0';
            return;
        }
    }
    dn_to_field(dst, dstsz, dn); // no CN — show the full DN rather than nothing
}

static void capture_leaf(const mbedtls_x509_crt *crt, const uint8_t *sha256)
{
    s5_cert_result_t *r = &s_tofu.result;
    memset(r, 0, sizeof(*r));

    r->attempt_id = s_tofu.attempt_id;
    r->available = 1;
    memcpy(r->sha256, sha256, S5_CERT_SHA256_LEN);

    // SHA-1 "thumbprint" over the same leaf DER, DISPLAY ONLY so the operator can
    // cross-check against Windows' certificate viewer. Never a trust decision —
    // the enforced pin is the SHA-256 above. Best-effort: leave zeroed on error.
    const mbedtls_md_info_t *sha1 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (sha1 != NULL) {
        (void)mbedtls_md(sha1, crt->raw.p, crt->raw.len, r->sha1);
    }

    dn_cn_to_field(r->subject, sizeof(r->subject), &crt->subject);
    dn_cn_to_field(r->issuer, sizeof(r->issuer), &crt->issuer);
    r->self_signed = (strcmp(r->subject, r->issuer) == 0) ? 1 : 0;

    snprintf(r->not_before, sizeof(r->not_before), "%04d-%02d-%02d",
             crt->valid_from.year, crt->valid_from.mon, crt->valid_from.day);
    snprintf(r->not_after, sizeof(r->not_after), "%04d-%02d-%02d",
             crt->valid_to.year, crt->valid_to.mon, crt->valid_to.day);

    // Key type/bits are display-only (the fingerprint is the security value).
    // mbedTLS 4.x moved the legacy mbedtls_pk_can_do()/MBEDTLS_PK_* enum into a
    // private header; the sanctioned public query is PSA-based. A public key
    // that can verify with an RSA algorithm is RSA; one that can verify with
    // ECDSA is EC.
    mbedtls_pk_context *pk = (mbedtls_pk_context *)&crt->pk;
    if (mbedtls_pk_can_do_psa(pk, PSA_ALG_RSA_PKCS1V15_SIGN_RAW,
                              PSA_KEY_USAGE_VERIFY_HASH)) {
        r->key_type = S5_CERT_KEY_RSA;
    } else if (mbedtls_pk_can_do_psa(pk, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH),
                                     PSA_KEY_USAGE_VERIFY_HASH)) {
        r->key_type = S5_CERT_KEY_EC;
    } else {
        r->key_type = S5_CERT_KEY_UNKNOWN;
    }
    r->key_bits = (uint16_t)mbedtls_pk_get_bitlen(pk);

    s_tofu.captured = true;
}

// mbedTLS calls this for every certificate in the chain, deepest (root) first,
// leaf last (depth 0).
static int tofu_verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth,
                          uint32_t *flags)
{
    (void)ctx;

    if (depth != 0) {
        // Chain certificates are irrelevant here. In probe and pin mode the
        // ONLY trust decision is the exact leaf fingerprint, so ordinary
        // chain-of-trust complaints (unknown CA, expired intermediate) must not
        // be allowed to decide the outcome — clearing them keeps the leaf check
        // authoritative rather than letting mbedTLS reject first.
        *flags = 0;
        return 0;
    }

    uint8_t hash[S5_CERT_SHA256_LEN];
    // SHA-256 over the complete leaf DER — the value the user's administrator
    // will have published. The MD one-shot is the stable API in mbedTLS 4.x
    // (the legacy mbedtls_sha256.h moved under a private/ path).
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (md == NULL || mbedtls_md(md, crt->raw.p, crt->raw.len, hash) != 0) {
        *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
        return -1;
    }

    if (s_tofu.probe_armed) {
        capture_leaf(crt, hash);
        ESP_LOGW(TAG, "probe captured server certificate; failing handshake "
                      "deliberately (nothing of ours has been sent)");
        // Deliberate failure. The user has not accepted this server yet, so the
        // handshake must not proceed one step further.
        *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
        return -1;
    }

    if (s_tofu.pin_armed) {
        if (ct_equal(hash, s_tofu.pin, S5_CERT_SHA256_LEN)) {
            // The accepted certificate, and only that certificate.
            *flags = 0;
            return 0;
        }
        ESP_LOGE(TAG, "server certificate does not match the accepted pin; "
                      "refusing before the EAP tunnel completes");
        *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
        return -1;
    }

    // Not our business: leave whatever mbedTLS decided.
    return 0;
}

// --wrap target. Every path in tls_mbedtls.c that sets an authmode comes
// through here, and hands us the ssl_config we need.
void __wrap_mbedtls_ssl_conf_authmode(mbedtls_ssl_config *conf, int authmode)
{
    if (conf != NULL && (s_tofu.probe_armed || s_tofu.pin_armed)) {
        // VERIFY_OPTIONAL, not REQUIRED: mbedTLS runs the chain and calls us for
        // every certificate, but does not abort on its own verdict — the
        // callback's return value is the trust decision. Under VERIFY_NONE
        // (what the adapter would otherwise choose with no CA configured) the
        // callback would never be invoked at all.
        mbedtls_ssl_conf_verify(conf, tofu_verify_cb, NULL);
        __real_mbedtls_ssl_conf_authmode(conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
        ESP_LOGI(TAG, "TLS verify hooked (%s mode)",
                 s_tofu.probe_armed ? "probe" : "pin");
        return;
    }
    __real_mbedtls_ssl_conf_authmode(conf, authmode);
}

static void send_result(void)
{
    // Runs in the RPC-handler task, never in the TLS callback: transmitting
    // from inside the handshake would block the supplicant.
    if (!s_tofu.captured) {
        s5_cert_result_t empty = { .attempt_id = s_tofu.attempt_id,
                                   .available = 0 };
        (void)esp_hosted_send_custom_data(S5_MSG_CERT_RESULT,
                                          (const uint8_t *)&empty,
                                          sizeof(empty));
        return;
    }
    (void)esp_hosted_send_custom_data(S5_MSG_CERT_RESULT,
                                      (const uint8_t *)&s_tofu.result,
                                      sizeof(s_tofu.result));
}

static void cert_cmd_cb(uint32_t msg_id, const uint8_t *data, size_t len,
                        void *ctx)
{
    (void)msg_id;
    (void)ctx;

    if (data == NULL || len < sizeof(s5_cert_cmd_t)) {
        ESP_LOGE(TAG, "malformed command (%u bytes)", (unsigned)len);
        return;
    }
    s5_cert_cmd_t cmd;
    memcpy(&cmd, data, sizeof(cmd)); // the payload may be unaligned

    switch ((s5_cert_op_t)cmd.op) {
    case S5_CERT_OP_PROBE_START:
        s_tofu.attempt_id = cmd.attempt_id;
        s_tofu.captured = false;
        memset(&s_tofu.result, 0, sizeof(s_tofu.result));
        s_tofu.pin_armed = false; // probe and pin are mutually exclusive
        s_tofu.probe_armed = true;
        ESP_LOGW(TAG, "probe armed (attempt %u)", (unsigned)cmd.attempt_id);
        break;

    case S5_CERT_OP_PROBE_GET:
        send_result();
        break;

    case S5_CERT_OP_PROBE_CLEAR:
        s_tofu.probe_armed = false;
        s_tofu.captured = false;
        memset(&s_tofu.result, 0, sizeof(s_tofu.result));
        ESP_LOGI(TAG, "probe cleared");
        break;

    case S5_CERT_OP_PIN_SET:
        memcpy(s_tofu.pin, cmd.pin, S5_CERT_SHA256_LEN);
        s_tofu.probe_armed = false;
        s_tofu.pin_armed = true;
        ESP_LOGW(TAG, "pin armed");
        break;

    case S5_CERT_OP_PIN_CLEAR:
        s_tofu.pin_armed = false;
        memset(s_tofu.pin, 0, sizeof(s_tofu.pin));
        ESP_LOGI(TAG, "pin cleared");
        break;

    default:
        ESP_LOGE(TAG, "unknown opcode %u", (unsigned)cmd.op);
        break;
    }
}

esp_err_t c6_stage5_tofu_init(void)
{
    memset(&s_tofu, 0, sizeof(s_tofu));
    esp_err_t ret = esp_hosted_register_custom_callback(S5_MSG_CERT_CMD,
                                                        cert_cmd_cb, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "could not register custom RPC callback (%d)", (int)ret);
        return ret;
    }
    ESP_LOGI(TAG, "certificate probe/pin ready (msg 0x%08x)",
             (unsigned)S5_MSG_CERT_CMD);
    return ESP_OK;
}
