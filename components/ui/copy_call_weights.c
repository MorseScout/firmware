#include "copy_call_weights.h"

#include <stddef.h>

static uint8_t enabled_count(const copy_call_weights_t *model)
{
    uint8_t count = 0U;
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        if (model->enabled[i]) ++count;
    }
    return count;
}

static bool valid_lock(const copy_call_weights_t *model)
{
    return model->locked_origin >= 0 &&
           model->locked_origin < (int8_t)COPY_CALL_ORIGIN_COUNT &&
           model->enabled[(uint8_t)model->locked_origin];
}

/* Redistribute all enabled origins except up to two fixed values. */
static bool redistribute(copy_call_weights_t *model,
                         int8_t fixed_a,
                         uint8_t value_a,
                         int8_t fixed_b,
                         uint8_t value_b)
{
    uint8_t count = enabled_count(model);
    if (count == 0U) return false;

    uint16_t fixed_total = 0U;
    uint8_t free_count = count;
    if (fixed_a >= 0) {
        model->weight[(uint8_t)fixed_a] = value_a;
        fixed_total += value_a;
        --free_count;
    }
    if (fixed_b >= 0 && fixed_b != fixed_a) {
        model->weight[(uint8_t)fixed_b] = value_b;
        fixed_total += value_b;
        --free_count;
    }
    if (fixed_total + free_count > 100U) return false;

    uint8_t distributable = (uint8_t)(100U - fixed_total - free_count);
    uint16_t base_total = 0U;
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        if (!model->enabled[i]) {
            model->weight[i] = 0U;
        } else if ((int8_t)i != fixed_a && (int8_t)i != fixed_b &&
                   model->weight[i] > 1U) {
            base_total += model->weight[i] - 1U;
        }
    }

    uint8_t assigned = 0U;
    uint16_t fraction[COPY_CALL_ORIGIN_COUNT] = {0U, 0U, 0U};
    for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
        if (!model->enabled[i] || (int8_t)i == fixed_a || (int8_t)i == fixed_b) continue;
        uint16_t numerator = base_total > 0U ?
            (uint16_t)(model->weight[i] - 1U) * distributable : distributable;
        uint16_t denominator = base_total > 0U ? base_total : free_count;
        uint8_t share = denominator > 0U ? (uint8_t)(numerator / denominator) : 0U;
        fraction[i] = denominator > 0U ? (uint16_t)(numerator % denominator) : 0U;
        model->weight[i] = (uint8_t)(1U + share);
        assigned = (uint8_t)(assigned + share);
    }

    uint8_t remaining = (uint8_t)(distributable - assigned);
    while (remaining-- > 0U) {
        uint8_t best = COPY_CALL_ORIGIN_COUNT;
        for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
            if (!model->enabled[i] || (int8_t)i == fixed_a || (int8_t)i == fixed_b) continue;
            if (best == COPY_CALL_ORIGIN_COUNT || fraction[i] > fraction[best]) best = i;
        }
        if (best == COPY_CALL_ORIGIN_COUNT) return false;
        ++model->weight[best];
        fraction[best] = 0U;
    }
    return true;
}

bool copy_call_weights_normalize(copy_call_weights_t *model)
{
    if (model == NULL) return false;
    uint8_t count = enabled_count(model);
    if (count == 0U) return false;
    if (count == 1U) {
        model->locked_origin = -1;
        return redistribute(model, -1, 0U, -1, 0U);
    }
    int8_t lock = valid_lock(model) ? model->locked_origin : -1;
    return redistribute(model, lock, lock >= 0 ? model->weight[(uint8_t)lock] : 0U,
                        -1, 0U);
}

uint8_t copy_call_weights_min(const copy_call_weights_t *model, uint8_t origin)
{
    return model != NULL && origin < COPY_CALL_ORIGIN_COUNT && model->enabled[origin] ? 1U : 0U;
}

uint8_t copy_call_weights_max(const copy_call_weights_t *model,
                              uint8_t origin)
{
    if (model == NULL || origin >= COPY_CALL_ORIGIN_COUNT ||
        !model->enabled[origin]) {
        return 0U;
    }
    uint8_t count = enabled_count(model);
    if (count == 0U) return 0U;
    uint8_t reserved = (uint8_t)(count - 1U);
    if (valid_lock(model) && model->locked_origin != (int8_t)origin) {
        reserved = (uint8_t)(reserved - 1U + model->weight[(uint8_t)model->locked_origin]);
    }
    return (uint8_t)(100U - reserved);
}

bool copy_call_weights_adjust(copy_call_weights_t *model,
                              uint8_t origin,
                              uint8_t requested_weight)
{
    if (model == NULL || origin >= COPY_CALL_ORIGIN_COUNT ||
        !model->enabled[origin]) {
        return false;
    }

    if (valid_lock(model) && model->locked_origin == (int8_t)origin) return false;
    uint8_t count = enabled_count(model);
    if (count == 0U) return false;
    if (count == 1U) {
        for (uint8_t i = 0U; i < COPY_CALL_ORIGIN_COUNT; ++i) {
            model->weight[i] = model->enabled[i] ? 100U : 0U;
        }
        return true;
    }

    uint8_t maximum = copy_call_weights_max(model, origin);
    uint8_t target = requested_weight < 1U ? 1U : requested_weight;
    if (target > maximum) target = maximum;
    int8_t lock = valid_lock(model) ? model->locked_origin : -1;
    return redistribute(model, (int8_t)origin, target, lock,
                        lock >= 0 ? model->weight[(uint8_t)lock] : 0U);
}

bool copy_call_weights_set_enabled(copy_call_weights_t *model,
                                   uint8_t origin,
                                   bool enabled)
{
    if (model == NULL || origin >= COPY_CALL_ORIGIN_COUNT ||
        model->enabled[origin] == enabled) return false;
    if (!enabled) {
        if (enabled_count(model) == 1U) return false;
        model->remembered[origin] = model->weight[origin];
        model->enabled[origin] = false;
        model->weight[origin] = 0U;
        if (model->locked_origin == (int8_t)origin) model->locked_origin = -1;
        return copy_call_weights_normalize(model);
    }

    model->enabled[origin] = true;
    uint8_t desired = model->remembered[origin] > 0U ? model->remembered[origin] : 1U;
    uint8_t maximum = copy_call_weights_max(model, origin);
    if (desired > maximum) desired = maximum;
    int8_t lock = valid_lock(model) ? model->locked_origin : -1;
    return redistribute(model, (int8_t)origin, desired, lock,
                        lock >= 0 ? model->weight[(uint8_t)lock] : 0U);
}

bool copy_call_weights_toggle_lock(copy_call_weights_t *model, uint8_t origin)
{
    if (!copy_call_weights_lock_available(model, origin)) return false;
    model->locked_origin = model->locked_origin == (int8_t)origin ? -1 : (int8_t)origin;
    return true;
}

bool copy_call_weights_lock_available(const copy_call_weights_t *model,
                                      uint8_t origin)
{
    return model != NULL && origin < COPY_CALL_ORIGIN_COUNT &&
           model->enabled[origin] && enabled_count(model) > 1U;
}
