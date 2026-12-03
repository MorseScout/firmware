#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Validate and consume any retained deep-sleep checkpoint into normal RAM.
// Call once during boot before deciding whether to show the startup animation.
void ui_resume_prepare_boot(void);
bool ui_resume_should_skip_startup_animation(void);

// Capture the current stable UI/activity state before destructive shutdown.
esp_err_t ui_resume_capture_before_sleep(void);

// Reconstruct the captured state after app/UI tasks and dependencies are ready.
esp_err_t ui_resume_restore_after_startup(void);

// Invalidate a capture when sleep preparation is rolled back.
void ui_resume_discard(const char *reason);

#ifdef __cplusplus
}
#endif
