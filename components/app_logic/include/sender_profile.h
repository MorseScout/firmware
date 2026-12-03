#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Sender profile: how a simulated human operator keys Morse.
 *
 * Renders characters, deliberate bad characters and the correction signal as
 * timed key-down/key-up events. The module has no audio, FreeRTOS or settings
 * dependency, so it compiles on the host; randomness comes from the caller.
 * Receive Words plays these events; QSO Practice stations will reuse them.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* Values match receive_words_sender_key_t / receive_words_sender_skill_t. */
typedef enum {
    SENDER_KEY_PADDLE = 0,
    SENDER_KEY_BUG,
    SENDER_KEY_STRAIGHT,
} sender_key_t;

typedef enum {
    SENDER_SKILL_EXPERT = 0,
    SENDER_SKILL_AVERAGE,
    SENDER_SKILL_NOVICE,
    SENDER_SKILL_CHALLENGE,
} sender_skill_t;

/* Longest event sequence one render call produces: a 9-element character
 * (9 marks, 8 gaps) or a 6-dit correction signal (6 marks, 5 gaps). */
#define SENDER_PROFILE_MAX_EVENTS 17U

typedef struct {
    sender_key_t key;
    sender_skill_t skill;
    uint32_t dit_ms;            /* element unit at character speed */
    uint32_t spacing_ms;        /* character/word gap unit (Farnsworth) */
    uint8_t extra_word_spaces;  /* each adds 7 spacing units to a word gap */
} sender_profile_t;

/* A key-down (mark) or key-up (gap) lasting duration_ms. Sequences start and
 * end with a key-down; gaps between characters and words are not included. */
typedef struct {
    bool key_down;
    uint32_t duration_ms;
} sender_event_t;

/* Returns a uniformly distributed 32-bit value. */
typedef struct {
    uint32_t (*next)(void *ctx);
    void *ctx;
} sender_rng_t;

/* Farnsworth gap unit: the element unit unless farnsworth_wpm is set and
 * slower than char_wpm; never shorter than dit_ms. */
uint32_t sender_profile_spacing_unit_ms(uint8_t char_wpm, uint8_t farnsworth_wpm,
                                        uint32_t dit_ms);

/* Gaps between characters, between words and before a corrected word. */
uint32_t sender_profile_char_gap_ms(const sender_profile_t *profile);
uint32_t sender_profile_word_gap_ms(const sender_profile_t *profile);
uint32_t sender_profile_thinking_gap_ms(const sender_profile_t *profile);

/* Renders one character pattern ('.' and '-'). Returns the event count, 0 for
 * an empty pattern; stops early when out_cap is reached. */
size_t sender_profile_render_pattern(const sender_profile_t *profile,
                                     const char *pattern,
                                     sender_rng_t *rng,
                                     sender_event_t *out, size_t out_cap);

/* Renders a deliberately wrong version of pattern: truncated to half its
 * elements, or one or two elements flipped. */
size_t sender_profile_render_bad_character(const sender_profile_t *profile,
                                           const char *pattern,
                                           sender_rng_t *rng,
                                           sender_event_t *out, size_t out_cap);

/* Renders the correction signal: 4-6 dits with stretched, uneven gaps so it
 * does not sound like H or 5. */
size_t sender_profile_render_correction(const sender_profile_t *profile,
                                        sender_rng_t *rng,
                                        sender_event_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
