#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MORSE_QRM_MAX_OPERATORS = 4,
    MORSE_QRM_MAX_TURNS = 16,
    MORSE_QRM_TURN_TEXT_LEN = 256,
    MORSE_QRM_MAX_HARMONICS = 3,
};

typedef enum {
    MORSE_QRM_KEY_BUG = 0,
    MORSE_QRM_KEY_STRAIGHT,
} morse_qrm_key_t;

typedef enum {
    MORSE_QRM_SKILL_NOVICE = 0,
    MORSE_QRM_SKILL_CHALLENGE,
} morse_qrm_skill_t;

typedef struct {
    uint8_t multiple;
    int16_t gain_permille;
    uint32_t phase_offset;
} morse_qrm_harmonic_t;

typedef struct {
    uint16_t frequency_hz;
    uint16_t strength_permille;
    uint32_t phase_increment;
    uint32_t attack_samples;
    uint32_t decay_samples;
    uint8_t wpm;
    morse_qrm_key_t key;
    morse_qrm_skill_t skill;
    uint8_t lowpass_shift;
    uint8_t filter_stages;
    uint8_t harmonic_count;
    morse_qrm_harmonic_t harmonics[MORSE_QRM_MAX_HARMONICS];
} morse_qrm_operator_t;

typedef struct {
    uint8_t operator_index;
    uint16_t gap_after_ms;
    char text[MORSE_QRM_TURN_TEXT_LEN];
} morse_qrm_turn_t;

typedef struct {
    morse_qrm_operator_t operators[MORSE_QRM_MAX_OPERATORS];
    morse_qrm_turn_t turns[MORSE_QRM_MAX_TURNS];
    uint8_t operator_count;
    uint8_t turn_count;
    uint8_t start_turn;
    uint16_t start_char;
} morse_qrm_session_t;

typedef struct {
    const morse_qrm_session_t *session;
    uint32_t prng;
    uint8_t turn_index;
    uint16_t char_index;
    uint8_t active_operator;

    /*
     * Internal copies of session fields the renderer touches every sample.
     * The session itself may live in PSRAM; refreshed when the active
     * operator changes at turn boundaries.
     */
    morse_qrm_operator_t active_profile;
    uint8_t operator_count;

    char active_pattern[10];
    uint8_t pattern_index;
    uint8_t pattern_length;
    uint32_t segment_remaining;
    uint32_t pending_gap_samples;
    bool tone_on;

    uint8_t words_since_correction;
    uint8_t correction_word_target;
    bool correction_pending;

    uint32_t phase[MORSE_QRM_MAX_OPERATORS];
    int32_t filter_1[MORSE_QRM_MAX_OPERATORS];
    int32_t filter_2[MORSE_QRM_MAX_OPERATORS];
    int32_t envelope_q15;

    int32_t qsb_gain_q15[MORSE_QRM_MAX_OPERATORS];
    int32_t qsb_target_q15[MORSE_QRM_MAX_OPERATORS];
    uint32_t qsb_countdown[MORSE_QRM_MAX_OPERATORS];
    uint32_t flutter_phase[MORSE_QRM_MAX_OPERATORS];
    uint32_t flutter_increment[MORSE_QRM_MAX_OPERATORS];
    uint16_t flutter_depth_q15[MORSE_QRM_MAX_OPERATORS];

    int32_t intensity_gain_q15;
} morse_qrm_state_t;

/*
 * Build two coherent LICW-inspired QSOs. This runs from application-worker
 * context, never from the 48 kHz render loop.
 */
esp_err_t morse_qrm_build_session(morse_qrm_session_t *session,
                                  uint32_t seed,
                                  uint16_t avoid_frequency_hz);

/* Attach an immutable prepared session and select its mid-conversation entry. */
void morse_qrm_begin(morse_qrm_state_t *state,
                     const morse_qrm_session_t *session,
                     uint32_t seed);

/*
 * Advance one 48 kHz sample. When audible is false the conversation, operator
 * timing, and QSB continue, but waveform work is minimized and zero is returned.
 */
int32_t morse_qrm_render_sample(morse_qrm_state_t *state,
                                uint8_t intensity,
                                bool audible);

#ifdef __cplusplus
}
#endif
