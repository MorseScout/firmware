#pragma once

#include "ui_app.h"

#ifdef __cplusplus
extern "C" {
#endif

void app_settings_ui_handle_action(const ui_app_action_event_t *event);
void app_settings_ui_post_prosign_display_mode(void);

#ifdef __cplusplus
}
#endif
