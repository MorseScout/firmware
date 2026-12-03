#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    C6_IDENTITY_UNAVAILABLE,
    C6_IDENTITY_UNRECOGNIZED,
    C6_IDENTITY_LEGACY_CUSTOM,
    C6_IDENTITY_MISMATCH,
    C6_IDENTITY_MATCH,
} c6_identity_t;

typedef struct {
    c6_identity_t identity;
    char version[32];
    bool descriptor_received;
    bool custom_handler_confirmed;
    esp_err_t descriptor_error;
    esp_err_t custom_probe_error;
} c6_firmware_identity_t;

// Read-only flash view. Remains available after an update for recovery.
bool c6_firmware_bundle(const uint8_t **data, size_t *size);
const char *c6_firmware_required_version(void);
const char *c6_firmware_image_sha256(void);

// Transport must already be connected. Call ONLY from its serialized owner;
// never race Wi-Fi, OTA or an active Stage-5 certificate-probe transaction.
// No Wi-Fi configuration or certificate/pin state is modified.
esp_err_t c6_firmware_read_identity(c6_firmware_identity_t *identity);
