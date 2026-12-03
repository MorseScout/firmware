#include "sender_profile.h"

#include <string.h>

/*
 * Extracted from receive_words.c (#88) with unchanged constants and random
 * draw order. morse_qrm.c still carries its own copy of the key/skill
 * formulas, driven by its private PRNG; it may move here later.
 */

enum {
    SENDER_CORRECTION_MIN_DITS = 4,
    SENDER_CORRECTION_MAX_DITS = 6,
    SENDER_THINKING_UNITS = 10,
    SENDER_BAD_CHARACTER_MAX_ELEMENTS = 7,
};

typedef struct {
    sender_event_t *out;
    size_t cap;
    size_t count;
} event_sink_t;

static uint32_t draw(sender_rng_t *rng)
{
    return rng->next(rng->ctx);
}

static bool push(event_sink_t *sink, bool key_down, uint32_t duration_ms)
{
    if (sink->count >= sink->cap) {
        return false;
    }
    sink->out[sink->count].key_down = key_down;
    sink->out[sink->count].duration_ms = duration_ms;
    sink->count++;
    return true;
}

static uint32_t scale_percent(uint32_t value, uint32_t percent)
{
    uint64_t scaled = ((uint64_t)value * (uint64_t)percent) / 100ULL;
    if (scaled == 0ULL) {
        return 1U;
    }
    if (scaled > UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)scaled;
}

static uint32_t jitter_percent(uint32_t value, uint32_t jitter_pct, sender_rng_t *rng)
{
    if (jitter_pct == 0U) {
        return value;
    }

    uint32_t rand_val = draw(rng) % (2U * jitter_pct + 1U);
    int32_t offset_pct = (int32_t)rand_val - (int32_t)jitter_pct;
    int32_t adjusted = (int32_t)value + ((int32_t)value * offset_pct) / 100;
    return (adjusted > 0) ? (uint32_t)adjusted : 1U;
}

static uint32_t key_scale_element(uint32_t value, uint32_t units,
                                  sender_key_t key, sender_skill_t skill)
{
    switch (key) {
    case SENDER_KEY_BUG:
        if (units == 3U) {
            switch (skill) {
            case SENDER_SKILL_CHALLENGE:
                return scale_percent(value, 160U);
            case SENDER_SKILL_NOVICE:
                return scale_percent(value, 150U);
            case SENDER_SKILL_AVERAGE:
                return scale_percent(value, 135U);
            case SENDER_SKILL_EXPERT:
            default:
                return scale_percent(value, 125U);
            }
        }
        return scale_percent(value, 92U);
    case SENDER_KEY_STRAIGHT:
        return scale_percent(value, units == 3U ? 106U : 97U);
    case SENDER_KEY_PADDLE:
    default:
        return value;
    }
}

static uint32_t key_scale_intra_gap(uint32_t value, sender_key_t key)
{
    return key == SENDER_KEY_BUG ? scale_percent(value, 90U) : value;
}

static uint32_t key_scale_char_word_gap(uint32_t value, sender_key_t key)
{
    return key == SENDER_KEY_STRAIGHT ? scale_percent(value, 105U) : value;
}

/* Skill adds per-element jitter only; it never slows the headline WPM. */
static uint32_t skill_jitter_pct(sender_skill_t skill)
{
    switch (skill) {
    case SENDER_SKILL_CHALLENGE:
        return 25U;
    case SENDER_SKILL_NOVICE:
        return 20U;
    case SENDER_SKILL_AVERAGE:
        return 10U;
    case SENDER_SKILL_EXPERT:
    default:
        return 5U;
    }
}

static uint32_t element_ms(const sender_profile_t *profile, uint32_t units,
                           sender_rng_t *rng)
{
    uint32_t adjusted = key_scale_element(units * profile->dit_ms, units,
                                          profile->key, profile->skill);
    return jitter_percent(adjusted, skill_jitter_pct(profile->skill), rng);
}

static uint32_t intra_gap_ms(const sender_profile_t *profile)
{
    return key_scale_intra_gap(profile->dit_ms, profile->key);
}

static void render_elements(const sender_profile_t *profile, const char *pattern,
                            size_t max_elements, sender_rng_t *rng,
                            event_sink_t *sink)
{
    for (size_t i = 0; pattern[i] != '\0' && i < max_elements; i++) {
        uint32_t units = pattern[i] == '-' ? 3U : 1U;

        if (!push(sink, true, element_ms(profile, units, rng))) {
            return;
        }
        if (pattern[i + 1U] != '\0' && (i + 1U) < max_elements &&
            !push(sink, false, intra_gap_ms(profile))) {
            return;
        }
    }
}

static uint32_t correction_gap_ms(uint32_t dit_ms, uint32_t gap_index,
                                  sender_rng_t *rng)
{
    uint32_t pct = 100U + (draw(rng) % 101U);
    if ((gap_index & 1U) == 0U) {
        pct = (pct > 35U) ? pct - 35U : 65U;
    } else {
        pct += 25U;
    }

    if (pct < 60U) {
        pct = 60U;
    } else if (pct > 190U) {
        pct = 190U;
    }

    return scale_percent(2U * dit_ms, pct);
}

uint32_t sender_profile_spacing_unit_ms(uint8_t char_wpm, uint8_t farnsworth_wpm,
                                        uint32_t dit_ms)
{
    if (farnsworth_wpm >= char_wpm || farnsworth_wpm == 0U || char_wpm == 0U) {
        return dit_ms;
    }

    // Mirrors the legacy receive generator: element timing stays at character
    // speed; inter-character and word gaps expand for Farnsworth copy speed.
    int32_t spacing = (3158 / (int32_t)farnsworth_wpm) - (1958 / (int32_t)char_wpm);

    if (spacing < (int32_t)dit_ms) {
        spacing = (int32_t)dit_ms;
    }
    return (uint32_t)spacing;
}

uint32_t sender_profile_char_gap_ms(const sender_profile_t *profile)
{
    return key_scale_char_word_gap(3U * profile->spacing_ms, profile->key);
}

uint32_t sender_profile_word_gap_ms(const sender_profile_t *profile)
{
    uint32_t units = 7U + (7U * (uint32_t)profile->extra_word_spaces);
    return key_scale_char_word_gap(units * profile->spacing_ms, profile->key);
}

uint32_t sender_profile_thinking_gap_ms(const sender_profile_t *profile)
{
    return key_scale_char_word_gap(SENDER_THINKING_UNITS * profile->spacing_ms,
                                   profile->key);
}

size_t sender_profile_render_pattern(const sender_profile_t *profile,
                                     const char *pattern,
                                     sender_rng_t *rng,
                                     sender_event_t *out, size_t out_cap)
{
    event_sink_t sink = { out, out_cap, 0U };
    if (pattern != NULL) {
        render_elements(profile, pattern, SIZE_MAX, rng, &sink);
    }
    return sink.count;
}

size_t sender_profile_render_bad_character(const sender_profile_t *profile,
                                           const char *pattern,
                                           sender_rng_t *rng,
                                           sender_event_t *out, size_t out_cap)
{
    event_sink_t sink = { out, out_cap, 0U };
    size_t len = pattern != NULL ? strlen(pattern) : 0U;
    if (len == 0U) {
        return 0U;
    }

    if ((draw(rng) & 1U) == 0U && len > 1U) {
        render_elements(profile, pattern, len / 2U, rng, &sink);
        return sink.count;
    }

    char mutated[SENDER_BAD_CHARACTER_MAX_ELEMENTS + 1];
    size_t copy_len = len < SENDER_BAD_CHARACTER_MAX_ELEMENTS ?
                      len : SENDER_BAD_CHARACTER_MAX_ELEMENTS;
    memcpy(mutated, pattern, copy_len);
    mutated[copy_len] = '\0';

    uint32_t flips = copy_len > 1U ? 1U + (draw(rng) % 2U) : 1U;
    for (uint32_t i = 0; i < flips; i++) {
        size_t pos = draw(rng) % copy_len;
        mutated[pos] = mutated[pos] == '-' ? '.' : '-';
    }

    render_elements(profile, mutated, SIZE_MAX, rng, &sink);
    return sink.count;
}

size_t sender_profile_render_correction(const sender_profile_t *profile,
                                        sender_rng_t *rng,
                                        sender_event_t *out, size_t out_cap)
{
    event_sink_t sink = { out, out_cap, 0U };
    uint32_t dit_count =
        SENDER_CORRECTION_MIN_DITS +
        (draw(rng) % (SENDER_CORRECTION_MAX_DITS - SENDER_CORRECTION_MIN_DITS + 1U));

    for (uint32_t i = 0; i < dit_count; i++) {
        if (!push(&sink, true, element_ms(profile, 1U, rng))) {
            break;
        }
        if (i + 1U < dit_count &&
            !push(&sink, false, correction_gap_ms(profile->dit_ms, i, rng))) {
            break;
        }
    }
    return sink.count;
}
