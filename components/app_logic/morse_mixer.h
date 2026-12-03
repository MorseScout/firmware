#pragma once

#include "morse_qsb.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Receive mixer for simulated on-air stations (QSO Practice, QG-74/QG-75).
 *
 * Up to four independently keyed voices, each with its own pitch, level,
 * keying envelope and QSB, are summed with the receive interference
 * (QRN/QRM) the caller supplies. Semi break-in mutes that received audio from
 * the learner's key-down until a hang time after the last key-up, while the
 * learner's sidetone passes through unchanged. Simulated time keeps running
 * while muted: keying segments and QSB advance as usual.
 *
 * Pure C with no RTOS dependency: the morse_audio task owns one instance and
 * is its only caller, so no locking is needed. Other tasks reach it through
 * the morse_audio API.
 */

#define MORSE_MIXER_MAX_VOICES 4U
#define MORSE_MIXER_MAX_SEGMENTS 64U
#define MORSE_MIXER_SINE_SIZE 256U

typedef struct {
    uint16_t pitch_hz;        // 100..2000; 0 leaves the voice unused
    uint16_t level_permille;  // 1000 = the reference (sidetone) level
    uint8_t qsb_depth;        // 0..100; 0 = no fading
    uint8_t qsb_rate;         // 0..100
    uint8_t tone_style;       // 0 clean sine, 1 Ten-Tec-like harmonic tone
} morse_mixer_voice_config_t;

typedef struct {
    morse_mixer_voice_config_t config;
    uint32_t phase;
    uint32_t phase_inc;
    int32_t amplitude;        // peak at full envelope and no fade
    uint32_t envelope;        // 0..65535
    bool tone;
    uint32_t remaining;       // frames left in the current segment
    uint32_t segments[MORSE_MIXER_MAX_SEGMENTS];
    uint8_t head;
    uint8_t count;
    bool gated;               // live gate: keyed until released
    morse_qsb_state_t qsb;
} morse_mixer_voice_t;

typedef struct {
    morse_mixer_voice_t voices[MORSE_MIXER_MAX_VOICES];
    int32_t reference_peak;
    bool break_in;
    uint32_t hang_frames;
    uint32_t hang_left;
    int32_t receive_gain_q15; // 0..32768 (unity)
    int16_t sine[MORSE_MIXER_SINE_SIZE + 1U];
} morse_mixer_t;

void morse_mixer_init(morse_mixer_t *mixer, uint32_t seed);

/* Peak sample of a level-1000 voice; set before rendering each block. */
void morse_mixer_set_reference(morse_mixer_t *mixer, int32_t peak);

void morse_mixer_configure_voice(morse_mixer_t *mixer, uint8_t voice,
                                 const morse_mixer_voice_config_t *config);

/* Queue one keying segment. False when the voice or its queue is full. */
bool morse_mixer_key_voice(morse_mixer_t *mixer, uint8_t voice, bool tone,
                           uint32_t frames);

/* Drop the voice's queue; a sounding element decays without a click. */
void morse_mixer_silence_voice(morse_mixer_t *mixer, uint8_t voice);
void morse_mixer_silence_all(morse_mixer_t *mixer);

/*
 * Live gate (Computer Link room audio): on drops the voice's queue and keys
 * it until the gate is released, for sources that give edges, not durations.
 * Off decays without a click, like a timeline element.
 */
void morse_mixer_gate_voice(morse_mixer_t *mixer, uint8_t voice, bool on);

/* Semi break-in: mute received audio while keyed and hang_frames after. */
void morse_mixer_set_break_in(morse_mixer_t *mixer, bool enabled,
                              uint32_t hang_frames);

/* Bit n set while voice n is queued, keyed or still decaying. */
uint8_t morse_mixer_busy_mask(const morse_mixer_t *mixer);

/*
 * True when the mixer changes the output: a voice is busy, break-in is on or
 * received audio is still recovering from a mute. While false, the caller
 * may keep its own single-voice path untouched.
 */
bool morse_mixer_engaged(const morse_mixer_t *mixer);

/*
 * One output sample: sidetone plus the muted-or-not received mix of voices
 * and interference, soft limited. learner_key_down is the learner's own
 * keying (sidetone gate) for this sample.
 */
int32_t morse_mixer_mix_sample(morse_mixer_t *mixer, int32_t sidetone,
                               int32_t interference, bool learner_key_down);

/* Block form of morse_mixer_mix_sample(). interference and key may be NULL. */
void morse_mixer_render_block(morse_mixer_t *mixer, const int32_t *sidetone,
                              const int32_t *interference,
                              const uint8_t *learner_key_down,
                              int32_t *out, size_t frames);

#ifdef __cplusplus
}
#endif
