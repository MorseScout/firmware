#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Procedural CW-receiver noise state.
 *
 * The morse_audio task owns one instance.  Keeping the complete filter, PRNG,
 * impulse, and pseudo-AGC state in that task avoids locks in the 48 kHz render
 * loop and makes it impossible for the UI task to mutate synthesis state.
 */
typedef struct {
    uint32_t prng;

    int32_t main_low;
    int32_t main_low_2;
    int32_t main_high;
    int32_t main_high_2;
    int32_t hiss_low;
    int32_t hiss_high;
    int32_t fry_low;
    int32_t fry_high;
    int32_t output_low;
    int32_t dc_previous_input;
    int32_t dc_previous_output;

    int32_t main_low_alpha;
    int32_t main_high_alpha;
    int32_t main_low_target;
    int32_t main_high_target;
    uint32_t drift_countdown;

    int32_t fade_gain_q15;
    int32_t fade_target_q15;
    uint32_t fade_countdown;

    uint32_t click_countdown;
    int32_t click_previous_1;
    int32_t click_previous_2;
    int32_t click_coefficient_q30;
    uint32_t click_agc_countdown;
    uint8_t double_click_remaining;

    int32_t agc_gain_q15;
    int32_t agc_target_q15;
    int32_t agc_attack_step_q15;
    int32_t agc_recovery_step_q15;
} morse_qrn_state_t;

/* Seed once from platform entropy before entering the audio render loop. */
void morse_qrn_init(morse_qrn_state_t *state, uint32_t seed);

/* Clear audible/filter history while preserving the non-zero PRNG sequence. */
void morse_qrn_reset(morse_qrn_state_t *state);

/* Render one mono sample at logical intensity 0..100. */
int32_t morse_qrn_render_sample(morse_qrn_state_t *state, uint8_t intensity);

#ifdef __cplusplus
}
#endif
