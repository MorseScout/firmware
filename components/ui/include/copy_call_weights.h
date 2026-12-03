#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPY_CALL_ORIGIN_COUNT 3U

typedef struct {
    bool enabled[COPY_CALL_ORIGIN_COUNT];
    uint8_t weight[COPY_CALL_ORIGIN_COUNT];
    uint8_t remembered[COPY_CALL_ORIGIN_COUNT];
    int8_t locked_origin;
} copy_call_weights_t;

/* Adjust one enabled origin and proportionally rebalance the others. */
bool copy_call_weights_adjust(copy_call_weights_t *model,
                              uint8_t origin,
                              uint8_t requested_weight);

bool copy_call_weights_normalize(copy_call_weights_t *model);

/* Include or exclude one origin. The last enabled origin cannot be excluded. */
bool copy_call_weights_set_enabled(copy_call_weights_t *model,
                                   uint8_t origin,
                                   bool enabled);

/* Toggle the optional exclusive lock. Returns false for unavailable locks. */
bool copy_call_weights_toggle_lock(copy_call_weights_t *model,
                                   uint8_t origin);

bool copy_call_weights_lock_available(const copy_call_weights_t *model,
                                      uint8_t origin);

uint8_t copy_call_weights_min(const copy_call_weights_t *model,
                              uint8_t origin);

uint8_t copy_call_weights_max(const copy_call_weights_t *model,
                              uint8_t origin);

#ifdef __cplusplus
}
#endif
