#include "morse_qsb.h"

#include "board_support.h"
#include <stddef.h>
#include <string.h>

#define QSB_SAMPLE_RATE_HZ BOARD_AUDIO_SAMPLE_RATE_HZ
#define QSB_Q15_ONE 32767

/*
 * Minimum received-signal gains from 0 to 100% intensity in 10% steps.
 * The endpoints correspond to no fade and about -40 dB respectively.
 */
static const int32_t s_min_gain_q15[] = {
    32767, 26029, 20675, 14636, 10362, 6538,
    4125, 2603, 1304, 653, 328,
};

static uint32_t qsb_random(morse_qsb_state_t *state)
{
    uint32_t value = state->prng;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    state->prng = value == 0U ? 0x7f4a7c15U : value;
    return state->prng;
}

static uint32_t milliseconds_to_samples(uint32_t milliseconds)
{
    uint32_t samples = (milliseconds * QSB_SAMPLE_RATE_HZ) / 1000U;
    return samples == 0U ? 1U : samples;
}

static int32_t minimum_gain_for_intensity(uint8_t intensity)
{
    uint8_t index = intensity / 10U;
    uint8_t remainder = intensity % 10U;
    if (index >= 10U) {
        return s_min_gain_q15[10];
    }

    int32_t upper = s_min_gain_q15[index];
    int32_t lower = s_min_gain_q15[index + 1U];
    return upper + ((lower - upper) * remainder) / 10;
}

static void select_fade_target(morse_qsb_state_t *state, uint8_t depth,
                               uint8_t rate)
{
    uint32_t random = qsb_random(state);
    int32_t minimum_gain = minimum_gain_for_intensity(depth);
    int32_t available_depth = QSB_Q15_ONE - minimum_gain;

    /* Squaring makes shallow fades common and deep fades occasional. */
    int32_t random_q15 = (int32_t)(random & 0x7fffU);
    int32_t depth_fraction_q15 =
        (int32_t)(((int64_t)random_q15 * random_q15) >> 15);
    state->target_gain_q15 = QSB_Q15_ONE -
        (int32_t)(((int64_t)available_depth * depth_fraction_q15) >> 15);

    /* Map rate to approximately 5..40 independently changing fades/min. */
    uint32_t maximum_interval_ms =
        12000U - (((uint32_t)rate * 10000U) / 100U);
    uint32_t minimum_interval_ms = maximum_interval_ms / 2U;
    uint32_t interval_span_ms = maximum_interval_ms - minimum_interval_ms;
    state->target_countdown = milliseconds_to_samples(
        minimum_interval_ms + ((random >> 16) % (interval_span_ms + 1U)));
}

void morse_qsb_init(morse_qsb_state_t *state, uint32_t seed)
{
    if (state == NULL) {
        return;
    }

    memset(state, 0, sizeof(*state));
    state->prng = seed == 0U ? 0x7f4a7c15U : seed;
    state->gain_q31 = (int64_t)QSB_Q15_ONE << 16;
    state->target_gain_q15 = QSB_Q15_ONE;
    state->last_depth = UINT8_MAX;
    state->last_rate = UINT8_MAX;
}

int32_t morse_qsb_render_gain_shaped(morse_qsb_state_t *state, uint8_t depth,
                                     uint8_t rate)
{
    if (state == NULL) {
        return QSB_Q15_ONE;
    }
    if (depth > 100U) {
        depth = 100U;
    }
    if (rate > 100U) {
        rate = 100U;
    }

    if (depth != state->last_depth || rate != state->last_rate) {
        state->last_depth = depth;
        state->last_rate = rate;
        state->target_countdown = 0U;
    }

    if (depth == 0U) {
        state->gain_q31 = (int64_t)QSB_Q15_ONE << 16;
        state->target_gain_q15 = QSB_Q15_ONE;
        return QSB_Q15_ONE;
    }

    if (state->target_countdown == 0U) {
        select_fade_target(state, depth, rate);
    } else {
        state->target_countdown--;
    }

    int64_t target_q31 = (int64_t)state->target_gain_q15 << 16;
    int64_t difference = target_q31 - state->gain_q31;
    if (difference != 0) {
        /* About 1.4 s at a low rate and 0.34 s at the maximum rate. */
        uint8_t smoothing_shift = rate < 34U ? 16U :
                                  rate < 67U ? 15U : 14U;
        int64_t step = difference >> smoothing_shift;
        if (step == 0) {
            step = difference > 0 ? 1 : -1;
        }
        state->gain_q31 += step;
    }

    int64_t minimum_q31 = (int64_t)s_min_gain_q15[10] << 16;
    int64_t unity_q31 = (int64_t)QSB_Q15_ONE << 16;
    if (state->gain_q31 < minimum_q31) {
        state->gain_q31 = minimum_q31;
    } else if (state->gain_q31 > unity_q31) {
        state->gain_q31 = unity_q31;
    }
    return (int32_t)(state->gain_q31 >> 16);
}

int32_t morse_qsb_render_gain(morse_qsb_state_t *state, uint8_t intensity)
{
    return morse_qsb_render_gain_shaped(state, intensity, intensity);
}
