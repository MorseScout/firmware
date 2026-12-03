# wolfCrypt (vendored subset) — Wi-Fi Stage 5 PKCS#12 (.pfx) import.
# Provenance, vendoring rationale and update procedure: see README.md.

set(WOLFCRYPT_SRCS
    # platform / infrastructure
    wolfcrypt/src/wc_port.c
    wolfcrypt/src/memory.c
    wolfcrypt/src/error.c
    wolfcrypt/src/logging.c
    # misc.c is intentionally NOT listed: with inline helpers enabled (the
    # default), it compiles to nothing and warns that it should not be built.
    wolfcrypt/src/hash.c
    wolfcrypt/src/wolfmath.c
    wolfcrypt/src/random.c
    # big-number math (portable SP; no RISC-V asm exists upstream)
    wolfcrypt/src/sp_int.c
    # digests + MAC
    wolfcrypt/src/sha.c
    wolfcrypt/src/sha256.c
    wolfcrypt/src/sha512.c
    wolfcrypt/src/md5.c
    wolfcrypt/src/hmac.c
    # password-based encryption / key derivation
    wolfcrypt/src/pwdbased.c
    # ciphers
    wolfcrypt/src/aes.c
    wolfcrypt/src/des3.c
    # public key
    wolfcrypt/src/rsa.c
    wolfcrypt/src/ecc.c
    # ASN.1 / encoding — asn.c also provides wc_DerToPem
    wolfcrypt/src/asn.c
    wolfcrypt/src/coding.c
    wolfcrypt/src/wc_encrypt.c
    # the target
    wolfcrypt/src/pkcs12.c
    # ESP-IDF entropy hook
    wolfssl_esp_glue.c
)

idf_component_register(
    SRCS ${WOLFCRYPT_SRCS}
    INCLUDE_DIRS "." "include"
    REQUIRES esp_hw_support   # esp_random.h / esp_fill_random()
)

# All wolfSSL headers read configuration from include/user_settings.h. Applied
# PUBLIC so any component that includes a wolfssl header gets the same config —
# a mismatched config between translation units is a silent ABI hazard.
target_compile_definitions(${COMPONENT_LIB} PUBLIC WOLFSSL_USER_SETTINGS)

# Vendored third-party source: do not fail the build on its warnings, but keep
# them visible. Our own components stay at the project's stricter settings.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
