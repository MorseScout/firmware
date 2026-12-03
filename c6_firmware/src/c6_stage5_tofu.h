#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Registers the EAP server-certificate probe/pin handler on the C6 co-processor
// (Wi-Fi Stage 5, "Accept at Runtime"). Called from the C6 app_main, right
// after esp_hosted_coprocessor_init(), by an injection the C6 build script
// performs on its staged copy of the project.
esp_err_t c6_stage5_tofu_init(void);

#ifdef __cplusplus
}
#endif
