#include "wifi_pkcs12_import.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "system_config.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

// wolfCrypt: import/conversion layer only (see components/wolfssl/README.md).
#include "wolfssl/wolfcrypt/settings.h"
#include "wolfssl/wolfcrypt/asn.h"
#include "wolfssl/wolfcrypt/asn_public.h"
#include "wolfssl/wolfcrypt/ecc.h"
#include "wolfssl/wolfcrypt/error-crypt.h"
#include "wolfssl/wolfcrypt/pkcs12.h"
#include "wolfssl/wolfcrypt/rsa.h"

static const char *TAG = "wifi_pfx";

// SD reads land in internal RAM a chunk at a time: SDMMC DMA into PSRAM is
// corrupt on this board with flash encryption active (the erratum that forced
// the ESP-Hosted transport buffers internal, and that load_ca_file() in
// wifi_manager.c already works around). Everything else — the PFX itself, the
// wolfCrypt working set, the PEM outputs — lives in PSRAM, so a 32 KiB import
// costs the tight internal heap nothing but this one small bounce buffer.
#define PFX_BOUNCE_BYTES 4096

const char *wifi_pkcs12_error_text(wifi_pfx_result_t result)
{
    switch (result) {
    case WIFI_PFX_OK:                   return "Imported";
    case WIFI_PFX_ERR_FILE:             return "Unreadable file";
    case WIFI_PFX_ERR_EMPTY:            return "Empty file";
    case WIFI_PFX_ERR_TOO_LARGE:        return "File too large (max 32 KB)";
    case WIFI_PFX_ERR_NOT_PKCS12:       return "Not a .pfx certificate file";
    case WIFI_PFX_ERR_WRONG_PASSWORD:   return "Wrong password";
    case WIFI_PFX_ERR_UNSUPPORTED_ALGO: return "Unsupported legacy encryption";
    case WIFI_PFX_ERR_NO_IDENTITY:      return "No certificate and key inside";
    case WIFI_PFX_ERR_KEY_MISMATCH:     return "Certificate/key mismatch";
    case WIFI_PFX_ERR_UNSUPPORTED_KEY:  return "Unsupported key type";
    case WIFI_PFX_ERR_LEAF_IS_CA:       return "Not a client certificate";
    case WIFI_PFX_ERR_KEY_USAGE:        return "Certificate not valid for client login";
    case WIFI_PFX_ERR_KEY_TOO_LARGE:    return "Private key too large (max 4 KB)";
    case WIFI_PFX_ERR_CERT_TOO_LARGE:   return "Certificate too large";
    case WIFI_PFX_ERR_CHAIN_TOO_LARGE:  return "Certificate chain too large";
    case WIFI_PFX_ERR_NO_MEM:           return "Out of memory";
    case WIFI_PFX_ERR_STORE:            return "Could not save certificate";
    }
    return "Import failed";
}

// Maps a wolfCrypt error to an outcome class. The important distinction is
// wrong-password (the PKCS#12 MAC is verified BEFORE anything is decrypted, so a
// bad password always lands here) versus an algorithm we deliberately did not
// compile in — RC2 above all (S5-FR-006). Telling a user "wrong password" when
// their password is fine and the file is simply RC2-encrypted would send them
// chasing the wrong problem forever.
static wifi_pfx_result_t map_wolf_error(int err)
{
    switch (err) {
    case MAC_CMP_FAILED_E:
        // The MAC is keyed by the password and is checked before any content is
        // decrypted, so this is the authoritative wrong-password signal.
        return WIFI_PFX_ERR_WRONG_PASSWORD;

    case ALGO_ID_E:
    case NOT_COMPILED_IN:
        // The container names a cipher this build does not implement. Both the
        // key-derivation and the decrypt switch in wc_encrypt.c return ALGO_ID_E
        // from their default case, which is exactly what an RC2-40 container
        // hits with WC_RC2 left undefined (S5-FR-006). Because the MAC is
        // verified first, a correct password on an RC2 file lands HERE, and a
        // wrong password on it lands on MAC_CMP_FAILED_E above — the two stay
        // distinguishable, which is the whole point.
        return WIFI_PFX_ERR_UNSUPPORTED_ALGO;

    case MEMORY_E:
        return WIFI_PFX_ERR_NO_MEM;

    default:
        // ASN_PARSE_E, ASN_INPUT_E, BUFFER_E, ASN_OBJECT_ID_E, ...
        return WIFI_PFX_ERR_NOT_PKCS12;
    }
}

// Reads the whole file into a PSRAM buffer through a small internal bounce
// buffer. Caller frees with free() after zeroing. *out_len excludes nothing —
// it is the exact file size.
static uint8_t *load_pfx(const char *path, size_t *out_len,
                         wifi_pfx_result_t *err)
{
    struct stat st;
    if (path == NULL || path[0] == '\0' || stat(path, &st) != 0 ||
        !S_ISREG(st.st_mode)) {
        *err = WIFI_PFX_ERR_FILE;
        return NULL;
    }
    if (st.st_size <= 0) {
        *err = WIFI_PFX_ERR_EMPTY;
        return NULL;
    }
    if (st.st_size > WIFI_PFX_MAX_BYTES) {
        // Refused on size, before a single byte is parsed (S5-FR-011).
        *err = WIFI_PFX_ERR_TOO_LARGE;
        return NULL;
    }

    size_t size = (size_t)st.st_size;
    uint8_t *dst = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *bounce = heap_caps_malloc(PFX_BOUNCE_BYTES,
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    FILE *f = (dst != NULL && bounce != NULL) ? fopen(path, "rb") : NULL;
    if (dst == NULL || bounce == NULL || f == NULL) {
        *err = (dst == NULL || bounce == NULL) ? WIFI_PFX_ERR_NO_MEM
                                               : WIFI_PFX_ERR_FILE;
        goto fail;
    }

    for (size_t done = 0; done < size;) {
        size_t want = size - done;
        if (want > PFX_BOUNCE_BYTES) {
            want = PFX_BOUNCE_BYTES;
        }
        if (fread(bounce, 1, want, f) != want) {
            *err = WIFI_PFX_ERR_FILE;
            fclose(f);
            goto fail;
        }
        memcpy(dst + done, bounce, want);
        done += want;
    }
    fclose(f);

    memset(bounce, 0, PFX_BOUNCE_BYTES);
    free(bounce);
    *out_len = size;
    return dst;

fail:
    if (bounce != NULL) {
        memset(bounce, 0, PFX_BOUNCE_BYTES);
        free(bounce);
    }
    if (dst != NULL) {
        memset(dst, 0, size);
        free(dst);
    }
    return NULL;
}

// DER -> NUL-terminated PEM in a freshly allocated PSRAM buffer.
// *out_len excludes the NUL; the EAP API wants (len + 1) — see AL-FR-126.
static char *der_to_pem(const uint8_t *der, size_t der_len, int pem_type,
                        size_t *out_len, wifi_pfx_result_t *err)
{
    // Base64 inflates by 4/3, plus header/footer/newlines. Ask wolfCrypt for the
    // exact size rather than guessing at the envelope.
    int needed = wc_DerToPem(der, (word32)der_len, NULL, 0, pem_type);
    if (needed <= 0) {
        *err = WIFI_PFX_ERR_NOT_PKCS12;
        return NULL;
    }

    char *pem = heap_caps_malloc((size_t)needed + 1,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (pem == NULL) {
        *err = WIFI_PFX_ERR_NO_MEM;
        return NULL;
    }

    int written = wc_DerToPem(der, (word32)der_len, (byte *)pem,
                              (word32)needed, pem_type);
    if (written <= 0) {
        memset(pem, 0, (size_t)needed + 1);
        free(pem);
        *err = WIFI_PFX_ERR_NOT_PKCS12;
        return NULL;
    }
    pem[written] = '\0'; // wc_DerToPem does not terminate; the EAP API requires it
    *out_len = (size_t)written;
    return pem;
}

// Everything the parse produced, so cleanup has exactly one exit path.
typedef struct {
    WC_PKCS12 *p12;
    byte *key_der;
    word32 key_len;
    byte *cert_der;
    word32 cert_len;
    WC_DerCertList *ca_list;
    DecodedCert cert;
    bool cert_decoded;
    char *cert_pem;
    size_t cert_pem_len;
    char *key_pem;
    size_t key_pem_len;
    char *chain_pem;
    size_t chain_pem_len;
    uint8_t *raw;
    size_t raw_len;
} pfx_ctx_t;

static void pfx_cleanup(pfx_ctx_t *c)
{
    // Every buffer that held key material is zeroed before it is freed. PSRAM is
    // included deliberately: it survives a warm reset (S5-FR-020).
    if (c->cert_decoded) {
        FreeDecodedCert(&c->cert);
        c->cert_decoded = false;
    }
    // Free with the same dynamic types wc_PKCS12_parse allocated them under:
    // the key with DYNAMIC_TYPE_PUBLIC_KEY, and the certificate with
    // DYNAMIC_TYPE_PKCS (it is handed over from a WC_DerCertList node's buffer).
    // The default allocator ignores the tag, but a tracking allocator would not.
    if (c->key_der != NULL) {
        memset(c->key_der, 0, c->key_len);
        XFREE(c->key_der, NULL, DYNAMIC_TYPE_PUBLIC_KEY);
        c->key_der = NULL;
    }
    if (c->cert_der != NULL) {
        XFREE(c->cert_der, NULL, DYNAMIC_TYPE_PKCS);
        c->cert_der = NULL;
    }
    if (c->ca_list != NULL) {
        wc_FreeCertList(c->ca_list, NULL);
        c->ca_list = NULL;
    }
    if (c->p12 != NULL) {
        wc_PKCS12_free(c->p12);
        c->p12 = NULL;
    }
    if (c->key_pem != NULL) {
        memset(c->key_pem, 0, c->key_pem_len + 1);
        free(c->key_pem);
        c->key_pem = NULL;
    }
    if (c->cert_pem != NULL) {
        free(c->cert_pem);
        c->cert_pem = NULL;
    }
    if (c->chain_pem != NULL) {
        free(c->chain_pem);
        c->chain_pem = NULL;
    }
    if (c->raw != NULL) {
        memset(c->raw, 0, c->raw_len);
        free(c->raw);
        c->raw = NULL;
    }
}

// Decodes the private key with the decoder matching the certificate's public-key
// algorithm. This both proves the key is well-formed and yields its real modulus
// /curve size — never inferred from the file name or the DER length (S5-FR-015).
//
// RsaKey and ecc_key MUST be heap-allocated. With SP math they carry full
// multi-precision digit arrays: RsaKey is ~6.2 KB and ecc_key ~3.1 KB on this
// target, against a 6 KiB worker stack (WIFI_TASK_STACK). A single RsaKey local
// is therefore larger than the entire stack it would sit on — not a tight fit,
// a guaranteed overflow. This was found the hard way: a stack-protection panic
// in wifi_mgr on the first fixture that reached this function.
static wifi_pfx_result_t key_size_bits(const pfx_ctx_t *c,
                                       wifi_identity_key_type_t type,
                                       uint16_t *out_bits)
{
    word32 idx = 0;

    if (type == WIFI_IDENTITY_KEY_RSA) {
        RsaKey *rsa = heap_caps_malloc(sizeof(*rsa),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (rsa == NULL) {
            return WIFI_PFX_ERR_NO_MEM;
        }
        if (wc_InitRsaKey(rsa, NULL) != 0) {
            free(rsa);
            return WIFI_PFX_ERR_NO_MEM;
        }
        int ret = wc_RsaPrivateKeyDecode(c->key_der, &idx, rsa, c->key_len);
        if (ret == 0) {
            int sz = wc_RsaEncryptSize(rsa);
            *out_bits = (sz > 0) ? (uint16_t)(sz * 8) : 0;
        }
        wc_FreeRsaKey(rsa);
        // Held key material.
        memset(rsa, 0, sizeof(*rsa));
        free(rsa);
        return (ret == 0) ? WIFI_PFX_OK : WIFI_PFX_ERR_UNSUPPORTED_KEY;
    }

    ecc_key *ecc = heap_caps_malloc(sizeof(*ecc),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ecc == NULL) {
        return WIFI_PFX_ERR_NO_MEM;
    }
    if (wc_ecc_init(ecc) != 0) {
        free(ecc);
        return WIFI_PFX_ERR_NO_MEM;
    }
    int ret = wc_EccPrivateKeyDecode(c->key_der, &idx, ecc, c->key_len);
    if (ret == 0) {
        int sz = wc_ecc_size(ecc);
        *out_bits = (sz > 0) ? (uint16_t)(sz * 8) : 0;
    }
    wc_ecc_free(ecc);
    memset(ecc, 0, sizeof(*ecc));
    free(ecc);
    return (ret == 0) ? WIFI_PFX_OK : WIFI_PFX_ERR_UNSUPPORTED_KEY;
}

// Parse + validate + normalise. Leaves the PEM results in *c on success.
static wifi_pfx_result_t parse_and_validate(const char *src_path,
                                            const char *password, pfx_ctx_t *c,
                                            wifi_identity_info_t *out_info)
{
    wifi_pfx_result_t err = WIFI_PFX_OK;

    c->raw = load_pfx(src_path, &c->raw_len, &err);
    if (c->raw == NULL) {
        return err;
    }

    c->p12 = wc_PKCS12_new();
    if (c->p12 == NULL) {
        return WIFI_PFX_ERR_NO_MEM;
    }

    int ret = wc_d2i_PKCS12(c->raw, (word32)c->raw_len, c->p12);
    if (ret != 0) {
        return map_wolf_error(ret);
    }

    // Verifies the PKCS#12 MAC before decrypting anything, then pairs the private
    // key with its certificate. The key comes back DECRYPTED, as traditional DER.
    ret = wc_PKCS12_parse(c->p12, password, &c->key_der, &c->key_len,
                          &c->cert_der, &c->cert_len, &c->ca_list);
    if (ret != 0) {
        return map_wolf_error(ret);
    }
    if (c->key_der == NULL || c->key_len == 0) {
        return WIFI_PFX_ERR_NO_IDENTITY; // no private key in the container
    }
    if (c->cert_der == NULL || c->cert_len == 0) {
        // A key came back, but no certificate in the container belongs to it.
        //
        // The obvious reading is "mismatched bundle" — and usually it is. But
        // wc_PKCS12_parse pairs key to certificate INTERNALLY, using the very
        // same wc_CheckPrivateKeyCert (pkcs12.c), and that check fails outright
        // for a key SP math cannot handle. So an over-large key (RSA-8192)
        // arrives here looking exactly like a mismatch, and the user would be
        // told their certificate and key don't match when the pair is perfect
        // and the real problem is a key we cannot use. Size-check before
        // blaming them.
        //
        // The key type is unknown here (that comes from the certificate we do
        // not have), but wc_DerToPem's size is type-independent to within the
        // few bytes of the header string, so any private-key type serves for a
        // size query.
        int need = wc_DerToPem(c->key_der, c->key_len, NULL, 0,
                               PRIVATEKEY_TYPE);
        if (need > 0 && (size_t)need > WIFI_IDENTITY_KEY_MAX) {
            return WIFI_PFX_ERR_KEY_TOO_LARGE;
        }
        return WIFI_PFX_ERR_KEY_MISMATCH;
    }

    InitDecodedCert(&c->cert, c->cert_der, c->cert_len, NULL);
    c->cert_decoded = true;
    // NO_VERIFY: we are not building a chain of trust here, only reading the
    // certificate's own contents. Whether the RADIUS server accepts this identity
    // is decided by the RADIUS server.
    if (ParseCert(&c->cert, CERT_TYPE, NO_VERIFY, NULL) != 0) {
        return WIFI_PFX_ERR_NOT_PKCS12;
    }

    // --- validation (S5-FR-015/016) ---

    wifi_identity_key_type_t key_type;
    if (c->cert.keyOID == RSAk) {
        key_type = WIFI_IDENTITY_KEY_RSA;
    } else if (c->cert.keyOID == ECDSAk) {
        key_type = WIFI_IDENTITY_KEY_EC;
    } else {
        return WIFI_PFX_ERR_UNSUPPORTED_KEY;
    }

    // Size-gate the private key BEFORE any crypto touches it.
    //
    // Order matters. An over-large key (RSA-8192) fails wc_CheckPrivateKeyCert
    // and the SP-math decoders outright, which would surface as "Certificate/key
    // mismatch" — a real user staring at a perfectly well-matched pair. Asking
    // wc_DerToPem for the required buffer size costs nothing (no crypto, just a
    // base64 length calculation) and lets the oversized key be reported for what
    // it is, and never be handed to SP math at all.
    const int key_pem_type = (key_type == WIFI_IDENTITY_KEY_RSA)
                                 ? PRIVATEKEY_TYPE
                                 : ECC_PRIVATEKEY_TYPE;
    int key_pem_needed = wc_DerToPem(c->key_der, c->key_len, NULL, 0,
                                     key_pem_type);
    if (key_pem_needed <= 0) {
        return WIFI_PFX_ERR_UNSUPPORTED_KEY;
    }
    if ((size_t)key_pem_needed > WIFI_IDENTITY_KEY_MAX) {
        // The ESP-IDF EAP API caps the private key at 4096 bytes INCLUDING the
        // NUL (S5-FR-018).
        return WIFI_PFX_ERR_KEY_TOO_LARGE;
    }

    // The private key must actually belong to this certificate. wc_PKCS12_parse
    // pairs them by bag, which is not proof; this compares the public keys.
    if (wc_CheckPrivateKeyCert(c->key_der, c->key_len, &c->cert, 0, NULL) != 1) {
        return WIFI_PFX_ERR_KEY_MISMATCH;
    }

    uint16_t bits = 0;
    wifi_pfx_result_t kres = key_size_bits(c, key_type, &bits);
    if (kres != WIFI_PFX_OK) {
        return kres;
    }

    // Importing a CA by mistake is a real user error: it parses, it stores, and
    // it then fails authentication in a way that looks like a server problem.
    if (c->cert.isCA) {
        return WIFI_PFX_ERR_LEAF_IS_CA;
    }
    // keyUsage / EKU are only checked when the certificate actually asserts them.
    // An absent extension means "unconstrained", not "forbidden".
    if (c->cert.extKeyUsageSet &&
        !(c->cert.extKeyUsage & KEYUSE_DIGITAL_SIG)) {
        return WIFI_PFX_ERR_KEY_USAGE;
    }
    if (c->cert.extExtKeyUsageSet &&
        !(c->cert.extExtKeyUsage & EXTKEYUSE_CLIENT_AUTH)) {
        return WIFI_PFX_ERR_KEY_USAGE;
    }

    // --- normalise to PEM (S5-FR-017) ---

    c->cert_pem = der_to_pem(c->cert_der, c->cert_len, CERT_TYPE,
                             &c->cert_pem_len, &err);
    if (c->cert_pem == NULL) {
        return err;
    }
    c->key_pem = der_to_pem(c->key_der, c->key_len,
                            key_type == WIFI_IDENTITY_KEY_RSA
                                ? PRIVATEKEY_TYPE
                                : ECC_PRIVATEKEY_TYPE,
                            &c->key_pem_len, &err);
    if (c->key_pem == NULL) {
        return err;
    }

    // Bounds are checked on the PEM, not the DER: base64 adds ~1/3 (S5-FR-018).
    // The private key limit is the ESP-IDF EAP API's own 4096 bytes INCLUDING the
    // NUL we are about to count in.
    if (c->key_pem_len + 1 > WIFI_IDENTITY_KEY_MAX + 1) {
        return WIFI_PFX_ERR_KEY_TOO_LARGE;
    }
    if (c->cert_pem_len > WIFI_IDENTITY_CERT_MAX) {
        return WIFI_PFX_ERR_CERT_TOO_LARGE;
    }

    // --- client-issuing chain (optional) ---
    //
    // These are the intermediates that issued OUR certificate. They prove who WE
    // are to the RADIUS server. They say NOTHING about whether the server is who
    // it claims to be, and they must never be used to verify it (S5-FR-024): the
    // server's certificate is, in the general case, signed by a different CA
    // entirely, which the user imports separately through the CA flow.
    //
    // Seeding the server trust anchor from this chain would appear to work on any
    // bench where one CA signs both sides — and would silently trust the wrong
    // issuer everywhere else. The identity store has no CA slot precisely so this
    // cannot be wired up by accident; see wifi_identity_store.h.
    _Static_assert(WIFI_IDENTITY_ITEM_COUNT == 3,
                   "identity store must hold only CERT/KEY/CHAIN — a CA item "
                   "here would invite seeding server trust from the client "
                   "chain (S5-FR-024)");
    int chain_count = 0;
    for (WC_DerCertList *n = c->ca_list; n != NULL; n = n->next) {
        chain_count++;
    }
    if (chain_count > WIFI_PFX_MAX_CHAIN_CERTS) {
        return WIFI_PFX_ERR_CHAIN_TOO_LARGE;
    }

    if (chain_count > 0) {
        c->chain_pem = heap_caps_malloc(WIFI_IDENTITY_CHAIN_MAX + 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (c->chain_pem == NULL) {
            return WIFI_PFX_ERR_NO_MEM;
        }
        c->chain_pem[0] = '\0';
        size_t used = 0;
        for (WC_DerCertList *n = c->ca_list; n != NULL; n = n->next) {
            size_t one_len = 0;
            char *one = der_to_pem(n->buffer, n->bufferSz, CERT_TYPE, &one_len,
                                   &err);
            if (one == NULL) {
                return err;
            }
            if (used + one_len > WIFI_IDENTITY_CHAIN_MAX) {
                free(one);
                return WIFI_PFX_ERR_CHAIN_TOO_LARGE;
            }
            memcpy(c->chain_pem + used, one, one_len);
            used += one_len;
            c->chain_pem[used] = '\0';
            free(one);
        }
        c->chain_pem_len = used;
    }

    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->present = true;
        out_info->key_type = key_type;
        out_info->key_bits = bits;
        out_info->has_chain = c->chain_pem_len > 0;
        // Suggested EAP identity. Prefer the subject emailAddress when present:
        // it is a valid username form (no whitespace), whereas a personal cert's
        // CN is often a display name ("Firstname Lastname") that RADIUS rejects
        // outright (filter_username). The user can still edit it (S5-FR-052).
        //
        // wolfCrypt's subjectCN/subjectEmail point INTO the decoded cert and are
        // NOT NUL-terminated, so the copy must be bounded by the matching *Len
        // field (a plain strlcpy runs past the field into adjacent DER bytes).
        const char *id_src = NULL;
        int id_len = 0;
#if !defined(IGNORE_NAME_CONSTRAINTS) || defined(WOLFSSL_CERT_EXT) || \
    defined(WOLFSSL_CERT_GEN)
        if (c->cert.subjectEmail != NULL && c->cert.subjectEmailLen > 0) {
            id_src = c->cert.subjectEmail;
            id_len = c->cert.subjectEmailLen;
        }
#endif
        if (id_src == NULL && c->cert.subjectCN != NULL &&
            c->cert.subjectCNLen > 0) {
            id_src = c->cert.subjectCN;
            id_len = c->cert.subjectCNLen;
        }
        if (id_src != NULL) {
            size_t n = strnlen(id_src, (size_t)id_len);
            if (n >= sizeof(out_info->subject)) {
                n = sizeof(out_info->subject) - 1;
            }
            memcpy(out_info->subject, id_src, n);
            out_info->subject[n] = '\0';
        }
    }
    return WIFI_PFX_OK;
}

// pfx_ctx_t must never live on the caller's stack: it embeds a wolfSSL
// DecodedCert (~1 KB on this target), and the only caller is the Wi-Fi worker,
// whose 6 KiB stack is already shared with the entire command chain. Combined
// with wolfCrypt's own parsing temporaries that is an overflow, not a tight fit.
// PSRAM costs nothing here and the import is not performance-sensitive.
static pfx_ctx_t *pfx_ctx_alloc(void)
{
    pfx_ctx_t *ctx = heap_caps_calloc(1, sizeof(*ctx),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ctx;
}

static void pfx_ctx_free(pfx_ctx_t *ctx)
{
    if (ctx != NULL) {
        pfx_cleanup(ctx);
        // The context itself held pointers to key material; the buffers are
        // already wiped by pfx_cleanup(), but zero the struct too.
        memset(ctx, 0, sizeof(*ctx));
        free(ctx);
    }
}

wifi_pfx_result_t wifi_pkcs12_probe(const char *src_path, const char *password,
                                    wifi_identity_info_t *out_info)
{
    pfx_ctx_t *ctx = pfx_ctx_alloc();
    if (ctx == NULL) {
        return WIFI_PFX_ERR_NO_MEM;
    }
    wifi_pfx_result_t res = parse_and_validate(src_path, password, ctx,
                                               out_info);
    pfx_ctx_free(ctx);
    return res;
}

wifi_pfx_result_t wifi_pkcs12_import(const char *src_path, const char *password,
                                     uint8_t slot,
                                     wifi_identity_info_t *out_info)
{
    wifi_identity_info_t info;
    pfx_ctx_t *ctx = pfx_ctx_alloc();
    if (ctx == NULL) {
        return WIFI_PFX_ERR_NO_MEM;
    }

    wifi_pfx_result_t res = parse_and_validate(src_path, password, ctx, &info);
    if (res != WIFI_PFX_OK) {
        pfx_ctx_free(ctx);
        return res;
    }

    // Transactional store: the previously committed identity for this slot stays
    // live until commit() succeeds, so a failure here (or a power loss) never
    // leaves the slot half-written (S5-FR-034).
    uint8_t gen = 0;
    esp_err_t sret = wifi_identity_begin(slot, &gen);
    if (sret == ESP_OK) {
        sret = wifi_identity_write(slot, gen, WIFI_IDENTITY_ITEM_CERT,
                                   ctx->cert_pem, ctx->cert_pem_len);
    }
    if (sret == ESP_OK) {
        sret = wifi_identity_write(slot, gen, WIFI_IDENTITY_ITEM_KEY,
                                   ctx->key_pem, ctx->key_pem_len);
    }
    if (sret == ESP_OK && ctx->chain_pem_len > 0) {
        sret = wifi_identity_write(slot, gen, WIFI_IDENTITY_ITEM_CHAIN,
                                   ctx->chain_pem, ctx->chain_pem_len);
    }
    if (sret == ESP_OK) {
        sret = wifi_identity_set_info(slot, gen, info.key_type, info.key_bits,
                                      info.subject);
    }
    if (sret == ESP_OK) {
        sret = wifi_identity_commit(slot, gen);
    }

    if (sret != ESP_OK) {
        wifi_identity_abort(slot, gen);
        res = WIFI_PFX_ERR_STORE;
    } else if (out_info != NULL) {
        *out_info = info;
    }

    pfx_ctx_free(ctx);
    memset(&info, 0, sizeof(info));

    if (res == WIFI_PFX_OK) {
        // Sizes and key type only — never the subject, and never any contents.
        ESP_LOGI(TAG, "identity imported to slot %u", (unsigned)slot);
    }
    return res;
}

#define PFX_FIXTURE_DIR     "/sdcard/wifi/fixtures"
#define PFX_FIXTURE_TRIGGER PFX_FIXTURE_DIR "/RUN.txt"
// Matches GOOD_PW in tools/gen_fixtures.py. Not a secret: it protects bench
// fixtures, not anything real.
#define PFX_FIXTURE_DEFAULT_PW "bench-pass"

void wifi_pkcs12_selftest_on_boot(void)
{
#if defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) && CONFIG_APP_DEVELOPMENT_SELF_TESTS
    const system_config_t *config = system_config_get();
    if (config == NULL || !config->diagnostics.enabled ||
        !config->diagnostics.self_tests.pkcs12_fixtures) {
        return;
    }

    struct stat st;
    if (stat(PFX_FIXTURE_TRIGGER, &st) != 0 || !S_ISREG(st.st_mode)) {
        return; // no trigger file: normal boot, nothing to do
    }

    // First line of the trigger file is the password to test with, so the
    // suite can be re-run against the empty- and non-ASCII-password fixtures
    // without a rebuild. The value itself is never logged (S5-FR-021).
    char password[65];
    strlcpy(password, PFX_FIXTURE_DEFAULT_PW, sizeof(password));
    bool from_file = false;

    FILE *f = fopen(PFX_FIXTURE_TRIGGER, "r");
    if (f != NULL) {
        char line[65];
        if (fgets(line, sizeof(line), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            // An empty first line means "use the default"; a whitespace-only
            // line would be a real (if odd) password, so only \0 is special.
            if (line[0] != '\0') {
                strlcpy(password, line, sizeof(password));
                from_file = true;
            }
        }
        memset(line, 0, sizeof(line));
        fclose(f);
    }

    ESP_LOGW(TAG, "fixture trigger found; running suite with the %s password",
             from_file ? "trigger-file" : "default");
    (void)wifi_pkcs12_run_fixtures(PFX_FIXTURE_DIR, password);
    memset(password, 0, sizeof(password));
    ESP_LOGW(TAG, "delete %s to stop this running at boot",
             PFX_FIXTURE_TRIGGER);
#endif
}

int wifi_pkcs12_run_fixtures(const char *dir, const char *password)
{
#if !defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) || !CONFIG_APP_DEVELOPMENT_SELF_TESTS
    (void)dir;
    (void)password;
    return 0;
#else
    DIR *d = opendir(dir);
    if (d == NULL) {
        ESP_LOGE(TAG, "fixture dir %s not found", dir);
        return 0;
    }

    ESP_LOGW(TAG, "--- PKCS#12 fixture run: %s ---", dir);
    int count = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *dot = strrchr(e->d_name, '.');
        if (dot == NULL || (strcasecmp(dot, ".pfx") != 0 &&
                            strcasecmp(dot, ".p12") != 0)) {
            continue;
        }
        char path[192];
        if (snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >=
            (int)sizeof(path)) {
            continue;
        }

        wifi_identity_info_t info;
        wifi_pfx_result_t r = wifi_pkcs12_probe(path, password, &info);
        // Outcome class only. Compare against fixtures/MANIFEST.md.
        ESP_LOGW(TAG, "%-28s -> %s", e->d_name, wifi_pkcs12_error_text(r));
        memset(&info, 0, sizeof(info));
        count++;
    }
    closedir(d);
    ESP_LOGW(TAG, "--- %d fixtures processed ---", count);
    return count;
#endif
}
