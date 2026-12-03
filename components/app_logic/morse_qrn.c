#include "morse_qrn.h"

#include "board_support.h"
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define QRN_SAMPLE_RATE_HZ BOARD_AUDIO_SAMPLE_RATE_HZ
#define QRN_Q15_ONE        32768

/*
 * Short click resonator, Q30 direct-form recurrence.  Its 0.55 ms amplitude
 * time constant leaves only a dry 2-3 ms receiver-colored tick, not a ring.
 * Coefficients cover 650, 725, 800, and 875 Hz at the 48 kHz audio rate.
 */
static const int32_t s_click_coefficients_q30[] = {
    2060181086, 2058356760, 2056334046, 2054113137,
};
#define QRN_CLICK_FEEDBACK_Q30 (-995402605)

static uint32_t qrn_random(morse_qrn_state_t *state)
{
    /* xorshift32: small, deterministic-cost, and suitable for audio dither/noise. */
    uint32_t value = state->prng;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    state->prng = value == 0U ? 0x6d2b79f5U : value;
    return state->prng;
}

static int32_t approximately_gaussian_noise(morse_qrn_state_t *state)
{
    uint32_t random = qrn_random(state);
    int32_t sum = (int8_t)random +
                  (int8_t)(random >> 8) +
                  (int8_t)(random >> 16) +
                  (int8_t)(random >> 24);
    return sum * 64;
}

static int32_t one_pole(int32_t input, int32_t *filter, int32_t alpha_q15)
{
    *filter += (int32_t)(((int64_t)(input - *filter) * alpha_q15) >> 15);
    return *filter;
}

static int32_t approach(int32_t current, int32_t target, uint8_t shift)
{
    int32_t difference = target - current;
    if (difference == 0) {
        return current;
    }

    int32_t step = difference >> shift;
    if (step == 0) {
        step = difference > 0 ? 1 : -1;
    }
    return current + step;
}

static uint32_t milliseconds_to_samples(uint32_t milliseconds)
{
    uint32_t samples = (milliseconds * QRN_SAMPLE_RATE_HZ) / 1000U;
    return samples == 0U ? 1U : samples;
}

static void select_drift_target(morse_qrn_state_t *state)
{
    uint32_t random = qrn_random(state);

    /* Roughly 200-330 Hz lower and 650-950 Hz upper corners. */
    state->main_low_target = 900 + (int32_t)(random & 0x1ffU);
    state->main_high_target = 2800 + (int32_t)((random >> 9) & 0x3ffU);
    state->drift_countdown = milliseconds_to_samples(
        600U + ((random >> 20) % 1200U));
}

static void select_fade_target(morse_qrn_state_t *state)
{
    uint32_t random = qrn_random(state);

    /* About -18% to +18%, approached gradually rather than stepped. */
    state->fade_target_q15 = 26870 + (int32_t)(random % 11797U);
    state->fade_countdown = milliseconds_to_samples(
        250U + ((random >> 16) % 900U));
}

static void schedule_regular_click(morse_qrn_state_t *state, uint8_t intensity)
{
    uint32_t random = qrn_random(state);
    uint32_t minimum_ms = 160U + ((uint32_t)(100U - intensity) * 2U);
    uint32_t spread_ms = 260U + ((uint32_t)(100U - intensity) * 5U);
    state->click_countdown = milliseconds_to_samples(
        minimum_ms + (random % spread_ms));
}

static int32_t start_click(morse_qrn_state_t *state,
                           uint8_t intensity,
                           bool begin_pair)
{
    uint32_t random = qrn_random(state);
    int32_t strength = 1800 + (int32_t)((random >> 8) % 5701U);

    state->click_coefficient_q30 =
        s_click_coefficients_q30[(random >> 24) & 3U];

    if (begin_pair) {
        uint32_t pair_chance = 3U + ((uint32_t)intensity / 10U);
        state->double_click_remaining =
            ((qrn_random(state) % 100U) < pair_chance) ? 1U : 0U;
    }

    if (state->double_click_remaining > 0U) {
        state->click_countdown = milliseconds_to_samples(
            12U + (qrn_random(state) % 24U));
    } else {
        schedule_regular_click(state, intensity);
    }

    /* A strong tick briefly makes the receiver's noise floor breathe. */
    state->agc_target_q15 = 24500 - ((int32_t)intensity * 20);
    uint32_t attack_samples = milliseconds_to_samples(8U + (random % 13U));
    uint32_t recovery_samples = milliseconds_to_samples(
        150U + ((random >> 12) % 251U));
    state->agc_attack_step_q15 =
        (QRN_Q15_ONE - state->agc_target_q15) / (int32_t)attack_samples;
    state->agc_recovery_step_q15 =
        (QRN_Q15_ONE - state->agc_target_q15) / (int32_t)recovery_samples;
    if (state->agc_attack_step_q15 < 1) {
        state->agc_attack_step_q15 = 1;
    }
    if (state->agc_recovery_step_q15 < 1) {
        state->agc_recovery_step_q15 = 1;
    }
    state->click_agc_countdown = milliseconds_to_samples(4U);

    return (random & 1U) != 0U ? strength : -strength;
}

void morse_qrn_reset(morse_qrn_state_t *state)
{
    if (state == NULL) {
        return;
    }

    uint32_t seed = state->prng;
    memset(state, 0, sizeof(*state));
    state->prng = seed == 0U ? 0x6d2b79f5U : seed;
    state->main_low_alpha = 1150;
    state->main_high_alpha = 3300;
    state->main_low_target = state->main_low_alpha;
    state->main_high_target = state->main_high_alpha;
    state->fade_gain_q15 = QRN_Q15_ONE;
    state->fade_target_q15 = QRN_Q15_ONE;
    state->agc_gain_q15 = QRN_Q15_ONE;
    state->agc_target_q15 = QRN_Q15_ONE;
    state->click_countdown = milliseconds_to_samples(350U);
    state->click_coefficient_q30 = s_click_coefficients_q30[2];
    select_drift_target(state);
    select_fade_target(state);
}

void morse_qrn_init(morse_qrn_state_t *state, uint32_t seed)
{
    if (state == NULL) {
        return;
    }

    memset(state, 0, sizeof(*state));
    state->prng = seed == 0U ? 0x6d2b79f5U : seed;
    morse_qrn_reset(state);
}

int32_t morse_qrn_render_sample(morse_qrn_state_t *state, uint8_t intensity)
{
    if (state == NULL || intensity == 0U) {
        return 0;
    }
    if (intensity > 100U) {
        intensity = 100U;
    }

    if (state->drift_countdown == 0U) {
        select_drift_target(state);
    } else {
        state->drift_countdown--;
    }
    state->main_low_alpha = approach(state->main_low_alpha,
                                     state->main_low_target, 14U);
    state->main_high_alpha = approach(state->main_high_alpha,
                                      state->main_high_target, 14U);

    if (state->fade_countdown == 0U) {
        select_fade_target(state);
    } else {
        state->fade_countdown--;
    }
    state->fade_gain_q15 = approach(state->fade_gain_q15,
                                    state->fade_target_q15, 13U);

    int32_t broad_noise = approximately_gaussian_noise(state);
    int32_t detail_noise = approximately_gaussian_noise(state);

    int32_t main_high = one_pole(broad_noise, &state->main_high,
                                 state->main_high_alpha);
    main_high = one_pole(main_high, &state->main_high_2,
                         state->main_high_alpha);
    int32_t main_low = one_pole(broad_noise, &state->main_low,
                                state->main_low_alpha);
    main_low = one_pole(main_low, &state->main_low_2,
                        state->main_low_alpha);
    int32_t main_band = main_high - main_low;

    int32_t hiss_high = one_pole(detail_noise, &state->hiss_high, 10600);
    int32_t hiss_low = one_pole(detail_noise, &state->hiss_low, 4400);
    int32_t detector_hiss = hiss_high - hiss_low;

    int32_t fry_high = one_pole(detail_noise, &state->fry_high, 1470);
    int32_t fry_low = one_pole(detail_noise, &state->fry_low, 510);
    int32_t frying_texture = fry_high - fry_low;

    /*
     * radio_static2.wav's desirable clicks are single impulses colored by a
     * receiver passband, not millisecond noise bursts.  A randomized bipolar
     * impulse drives the short resonator; the recurrence is always advanced so
     * its small tail decays continuously between irregular events.
     */
    int32_t click_excitation = 0;
    if (state->click_countdown > 0U) {
        state->click_countdown--;
    } else if (state->double_click_remaining > 0U) {
        state->double_click_remaining--;
        click_excitation = start_click(state, intensity, false);
    } else {
        click_excitation = start_click(state, intensity, true);
    }

    int32_t click = click_excitation + (int32_t)(
        (((int64_t)state->click_coefficient_q30 * state->click_previous_1) +
         ((int64_t)QRN_CLICK_FEEDBACK_Q30 * state->click_previous_2)) >> 30);
    state->click_previous_2 = state->click_previous_1;
    state->click_previous_1 = click;

    if (state->click_agc_countdown > 0U) {
        state->click_agc_countdown--;
        if (state->agc_gain_q15 > state->agc_target_q15) {
            state->agc_gain_q15 -= state->agc_attack_step_q15;
            if (state->agc_gain_q15 < state->agc_target_q15) {
                state->agc_gain_q15 = state->agc_target_q15;
            }
        }
    } else if (state->agc_gain_q15 < QRN_Q15_ONE) {
        state->agc_gain_q15 += state->agc_recovery_step_q15;
        if (state->agc_gain_q15 > QRN_Q15_ONE) {
            state->agc_gain_q15 = QRN_Q15_ONE;
        }
    }

    /*
     * The gain constants calibrate intensity 50 near the -22 dBFS reference.
     * Increasing intensity also adds proportionally more detector detail.
     */
    int32_t bed = main_band * 8;
    bed += (detector_hiss * (50 + (int32_t)intensity)) / 1000;
    bed += (frying_texture * (200 + ((int32_t)intensity * 3))) / 1000;
    bed = (int32_t)(((int64_t)bed * state->fade_gain_q15) >> 15);
    bed = (int32_t)(((int64_t)bed * state->agc_gain_q15) >> 15);

    int32_t mixed = bed + click;
    int32_t intensity_gain_q15 =
        ((int32_t)intensity * (int32_t)intensity * 32767) / 10000;
    mixed = (int32_t)(((int64_t)mixed * intensity_gain_q15) >> 15);

    /* Remove slow bias and finish with a roughly 3.2 kHz receiver low-pass. */
    int32_t dc_blocked = mixed - state->dc_previous_input +
        (int32_t)(((int64_t)state->dc_previous_output * 32604) >> 15);
    state->dc_previous_input = mixed;
    state->dc_previous_output = dc_blocked;

    return one_pole(dc_blocked, &state->output_low, 11200);
}
