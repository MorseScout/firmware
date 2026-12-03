#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t prng;
    int64_t gain_q31;
    int32_t target_gain_q15;
    uint32_t target_countdown;
    uint8_t last_depth;
    uint8_t last_rate;
} morse_qsb_state_t;

/* Seed once from platform entropy before entering the audio render loop. */
void morse_qsb_init(morse_qsb_state_t *state, uint32_t seed);

/*
 * Advance the fading process by one 48 kHz sample and return a Q15 gain.
 * Intensity controls fade depth and rate; zero always returns unity gain.
 */
int32_t morse_qsb_render_gain(morse_qsb_state_t *state, uint8_t intensity);

/*
 * As morse_qsb_render_gain(), with fade depth and fade rate set separately
 * (each 0..100). Depth zero always returns unity gain. render_gain(i) is
 * render_gain_shaped(i, i).
 */
int32_t morse_qsb_render_gain_shaped(morse_qsb_state_t *state, uint8_t depth,
                                     uint8_t rate);

#ifdef __cplusplus
}
#endif
