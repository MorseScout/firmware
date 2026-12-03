#pragma once

#include "system_config.h"

void system_config_set_defaults(system_config_t *config);
bool system_config_validate_hardware(const system_config_hardware_t *hardware);
