#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    int32_t minimum_raw;
    int32_t maximum_raw;
} app_volume_calibration_t;

// Load the independently persisted hardware calibration. A missing record is
// not an error and leaves the compiled/JSON volume mapping in effect.
esp_err_t app_volume_calibration_init(void);
void app_volume_calibration_get(app_volume_calibration_t *out);

// Persist both endpoints atomically. minimum_raw is the position the user
// designated as 0%; maximum_raw is the position designated as 100%, so an
// electrically inverted potentiometer is supported.
esp_err_t app_volume_calibration_commit(int32_t minimum_raw,
                                        int32_t maximum_raw);

// Returns false when no valid calibration is installed.
bool app_volume_calibration_map_raw(int32_t raw, uint8_t *out_percent);

#ifdef __cplusplus
}
#endif
