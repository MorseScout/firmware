#include "c6_firmware.h"
#include "sdkconfig.h"
#include <string.h>

#if CONFIG_APP_BOARD_ELECROW
#include "c6_bundle_manifest.h"
#include "esp_hosted.h"
#include "esp_hosted_misc.h"
#include "wifi_cert_probe_msgs.h"

extern const uint8_t c6_payload_start[] asm("_binary_c6_payload_start");
extern const uint8_t c6_payload_end[] asm("_binary_c6_payload_end");
static const uint8_t s_required_elf[32] = C6_BUNDLE_ELF_SHA256;
#endif

bool c6_firmware_bundle(const uint8_t **data, size_t *size)
{
    if (!data || !size) {
        return false;
    }
    *data = NULL;
    *size = 0;
#if CONFIG_APP_BOARD_ELECROW
    *data = c6_payload_start;
    *size = (size_t)(c6_payload_end - c6_payload_start);
    return *size == C6_BUNDLE_SIZE;
#else
    return false;
#endif
}

const char *c6_firmware_required_version(void)
{
#if CONFIG_APP_BOARD_ELECROW
    return C6_BUNDLE_VERSION;
#else
    return "";
#endif
}

const char *c6_firmware_image_sha256(void)
{
#if CONFIG_APP_BOARD_ELECROW
    return C6_BUNDLE_IMAGE_SHA256;
#else
    return "";
#endif
}

esp_err_t c6_firmware_read_identity(c6_firmware_identity_t *identity)
{
    if (!identity) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(identity, 0, sizeof(*identity));
    identity->descriptor_error = ESP_ERR_NOT_SUPPORTED;
    identity->custom_probe_error = ESP_ERR_NOT_SUPPORTED;
#if CONFIG_APP_BOARD_ELECROW
    esp_hosted_app_desc_t descriptor = {0};
    identity->descriptor_error = esp_hosted_get_coprocessor_app_desc(&descriptor);
    if (identity->descriptor_error == ESP_OK &&
        descriptor.magic_word == ESP_HOSTED_APP_DESC_MAGIC_WORD &&
        memchr(descriptor.version, 0, sizeof(descriptor.version)) &&
        descriptor.version[0]) {
        identity->descriptor_received = true;
        memcpy(identity->version, descriptor.version, sizeof(identity->version));
        if (strcmp(descriptor.version, C6_BUNDLE_VERSION) == 0 &&
            memcmp(descriptor.app_elf_sha256, s_required_elf, sizeof(s_required_elf)) == 0) {
            identity->identity = C6_IDENTITY_MATCH;
            return ESP_OK;
        }
        identity->identity = strncmp(descriptor.version, "MorseScout-C6-", 14) == 0
            ? C6_IDENTITY_MISMATCH : C6_IDENTITY_UNRECOGNIZED;
    } else if (identity->descriptor_error == ESP_OK) {
        identity->descriptor_error = ESP_ERR_INVALID_RESPONSE;
    }

    // A synchronous positive REMOTE acknowledgement proves the custom
    // handler exists. Registering a local callback would prove nothing.
    // GET is deliberately read-only, including when no probe was captured.
    s5_cert_cmd_t request = {.op = S5_CERT_OP_PROBE_GET};
    identity->custom_probe_error = esp_hosted_send_custom_data(
        S5_MSG_CERT_CMD, (uint8_t *)&request, sizeof(request));
    if (identity->custom_probe_error == ESP_OK) {
        identity->custom_handler_confirmed = true;
        if (identity->identity != C6_IDENTITY_MISMATCH) {
            identity->identity = C6_IDENTITY_LEGACY_CUSTOM;
        }
        return ESP_OK;
    }
    if (identity->custom_probe_error == ESP_ERR_NOT_FOUND) {
        // The remote custom-RPC dispatcher explicitly found no handler.
        // This proves a live, unrecognized peer, not a particular factory
        // release. Unlike a timeout, it is positive update-required evidence.
        if (identity->identity == C6_IDENTITY_UNAVAILABLE) {
            identity->identity = C6_IDENTITY_UNRECOGNIZED;
        }
        return ESP_OK;
    }
    // A timeout is not evidence of factory firmware. Keep it unavailable
    // unless a valid application descriptor already proved a live peer.
    return identity->descriptor_received ? ESP_OK : identity->descriptor_error;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
