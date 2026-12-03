#pragma once

#include "esp_err.h"
#include "ui_events.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t app_adv_presets_init(void);
const ui_adv_preset_model_t *app_adv_presets_model(void);
esp_err_t app_adv_presets_post_model(void);
esp_err_t app_adv_presets_apply(uint8_t preset_id);
esp_err_t app_adv_presets_clear_override(void);
bool app_adv_presets_override_active(void);

#ifdef __cplusplus
}
#endif
