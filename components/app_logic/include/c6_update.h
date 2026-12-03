#pragma once
#include "c6_firmware.h"
#include "ui_events.h"

// Called by the Wi-Fi worker only; INSTALL requires fresh USB confirmation.
void c6_update_observe(const c6_firmware_identity_t *identity, esp_err_t error);
void c6_update_execute(c6_update_command_t command);
void c6_update_abort(esp_err_t error, const char *message);
// Atomic reservation covers queueing through completion/restart.
bool c6_update_reserve(void);
void c6_update_release(void);
bool c6_update_busy(void);
bool c6_update_enterprise_allowed(void);
