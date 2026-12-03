#include "morse_qrm.h"

#include "app_callsigns.h"
#include "app_morse.h"
#include "app_sidetone_presets.h"
#include "board_support.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * QRM ("man-made interference") simulates one or two other stations having a
 * real QSO (contact) nearby in frequency while the trainee is trying to copy
 * a different signal. Unlike morse_qrn.c (atmospheric noise, a texture) and
 * morse_qsb.c (fading, a gain envelope), this is a full narrative: each
 * simulated station gets randomized identity "facts" (callsign, name, QTH,
 * rig, ...) from generate_facts(), a keying profile (bug vs. straight key,
 * novice vs. "challenge" skill — see build_operator_profile()) that biases
 * element timing realistically, and a scripted exchange built turn-by-turn in
 * add_qso()/add_turn(). choose_frequency() keeps simultaneous stations far
 * enough apart in the synthetic audio spectrum that they do not beat against
 * each other or the trainee's own sidetone.
 */

#define QRM_SAMPLE_RATE_HZ BOARD_AUDIO_SAMPLE_RATE_HZ
#define QRM_Q15_ONE        32768

static const int16_t s_sine_table[64] = {
    0, 3212, 6393, 9512, 12539, 15446, 18204, 20787,
    23170, 25329, 27245, 28898, 30273, 31357, 32137, 32610,
    32767, 32610, 32137, 31357, 30273, 28898, 27245, 25329,
    23170, 20787, 18204, 15446, 12539, 9512, 6393, 3212,
    0, -3212, -6393, -9512, -12539, -15446, -18204, -20787,
    -23170, -25329, -27245, -28898, -30273, -31357, -32137, -32610,
    -32767, -32610, -32137, -31357, -30273, -28898, -27245, -25329,
    -23170, -20787, -18204, -15446, -12539, -9512, -6393, -3212,
};

typedef struct {
    app_callsign_t call;
    const char *name;
    const char *qth;
    const char *rig;
    const char *antenna;
    const char *weather;
    const char *occupation;
    const char *rst;
    uint16_t power_w;
    uint8_t antenna_height_ft;
    uint8_t temperature_f;
    uint8_t age;
    uint8_t ham_years;
} qrm_operator_facts_t;

static const char *const s_names[] = {
    "SAM", "LEE", "BOB", "ANN", "JIM", "MARY", "JOHN", "SUE",
    "DAVE", "KIM", "TOM", "PAT", "MIKE", "JANE", "ED", "LIZ",
};

static const char *const s_us_qths[] = {
    "SEATTLE WA", "DENVER CO", "SPOKANE WA", "DALLAS TX",
    "PORTLAND OR", "PHOENIX AZ", "ATLANTA GA", "BOSTON MA",
    "BOISE ID", "TAMPA FL", "AUSTIN TX", "OMAHA NE",
};

static const char *const s_canada_qths[] = {
    "TORONTO ON", "VANCOUVER BC", "CALGARY AB", "OTTAWA ON",
    "HALIFAX NS", "WINNIPEG MB", "VICTORIA BC", "MONTREAL QC",
};

static const char *const s_rigs[] = {
    "K3", "KX3", "IC7300", "IC705", "TS590", "FTDX10", "FT891",
};

static const char *const s_antennas[] = {
    "DIPOLE", "VERTICAL", "END FED", "INVERTED V", "LOOP", "YAGI",
};

static const char *const s_weather[] = {
    "SUNNY", "CLOUDY", "RAIN", "WINDY", "FOGGY", "CLEAR",
};

static const char *const s_occupations[] = {
    "ENGINEER", "TEACHER", "MECHANIC", "ELECTRICIAN",
    "NURSE", "PILOT", "FARMER", "RETIRED",
};

static const char *const s_rsts[] = {
    "359", "559", "569", "579", "589", "599",
};

static uint32_t qrm_random(uint32_t *state)
{
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value == 0U ? 0x9e3779b9U : value;
    return *state;
}

static uint32_t random_below(uint32_t *state, uint32_t limit)
{
    return limit == 0U ? 0U : qrm_random(state) % limit;
}

static uint32_t phase_increment(uint16_t frequency_hz)
{
    return (uint32_t)(((uint64_t)frequency_hz << 32) / QRM_SAMPLE_RATE_HZ);
}

static uint32_t phase_offset_from_degrees(int16_t degrees)
{
    int32_t normalized = degrees % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    return (uint32_t)(((uint64_t)(uint32_t)normalized << 32) / 360ULL);
}

static uint32_t milliseconds_to_samples(uint32_t milliseconds)
{
    uint32_t samples = (milliseconds * QRM_SAMPLE_RATE_HZ) / 1000U;
    return samples == 0U ? 1U : samples;
}

static uint32_t scale_percent(uint32_t value, uint32_t percent)
{
    uint64_t scaled = ((uint64_t)value * percent) / 100ULL;
    return scaled == 0U ? 1U : (uint32_t)scaled;
}

static uint32_t jitter_percent(uint32_t value, uint32_t jitter, uint32_t *prng)
{
    uint32_t span = (2U * jitter) + 1U;
    int32_t offset = (int32_t)random_below(prng, span) - (int32_t)jitter;
    int64_t adjusted = (int64_t)value + (((int64_t)value * offset) / 100);
    return adjusted > 0 ? (uint32_t)adjusted : 1U;
}

static uint32_t dit_samples(const morse_qrm_operator_t *profile)
{
    return (QRM_SAMPLE_RATE_HZ * 1200U) /
           (1000U * (profile->wpm == 0U ? 12U : profile->wpm));
}

// Models the two classic keying imperfections a trainee learns to recognize:
// a mechanical bug's weighted dahs (electromechanically driven, so dahs run
// long — stretched further at "challenge" skill, i.e. a less careful/faster
// operator) and slightly-short dits (92%); a straight key run at speed
// instead drifts the other way, with dahs a bit long (106%) and dits a bit
// short (97%) simply from manual timing variance. jitter_percent() then adds
// random per-element noise on top (wider for "challenge" operators), so no
// two elements from the same simulated station are ever identical.
// These formulas duplicate sender_profile.c in sample units with QRM's own
// skill tiers; they may move onto sender_profile later (#88).
static uint32_t element_samples(const morse_qrm_operator_t *profile,
                                uint32_t units,
                                uint32_t *prng)
{
    uint32_t value = dit_samples(profile) * units;

    if (profile->key == MORSE_QRM_KEY_BUG) {
        if (units == 3U) {
            value = scale_percent(value,
                profile->skill == MORSE_QRM_SKILL_CHALLENGE ? 160U : 150U);
        } else {
            value = scale_percent(value, 92U);
        }
    } else {
        value = scale_percent(value, units == 3U ? 106U : 97U);
    }

    return jitter_percent(value,
        profile->skill == MORSE_QRM_SKILL_CHALLENGE ? 25U : 20U, prng);
}

// Gaps get the opposite bias from element_samples(): a bug's automatic dah
// paddle also shortens the gap between elements within a character (90%),
// while a straight key's manual release tends to run character/word gaps a
// touch long (105%) rather than short.
static uint32_t intra_gap_samples(const morse_qrm_operator_t *profile)
{
    uint32_t value = dit_samples(profile);
    return profile->key == MORSE_QRM_KEY_BUG ?
           scale_percent(value, 90U) : value;
}

static uint32_t character_gap_samples(const morse_qrm_operator_t *profile)
{
    uint32_t value = dit_samples(profile) * 3U;
    return profile->key == MORSE_QRM_KEY_STRAIGHT ?
           scale_percent(value, 105U) : value;
}

static uint32_t word_gap_samples(const morse_qrm_operator_t *profile)
{
    uint32_t value = dit_samples(profile) * 7U;
    return profile->key == MORSE_QRM_KEY_STRAIGHT ?
           scale_percent(value, 105U) : value;
}

static void choose_qth(const app_callsign_t *call, uint32_t *prng,
                       char *buffer, size_t buffer_size)
{
    const char *source = NULL;

    if (call->source == APP_CALLSIGN_SOURCE_US) {
        source = s_us_qths[random_below(prng,
            sizeof(s_us_qths) / sizeof(s_us_qths[0]))];
    } else if (call->source == APP_CALLSIGN_SOURCE_CANADA) {
        source = s_canada_qths[random_below(prng,
            sizeof(s_canada_qths) / sizeof(s_canada_qths[0]))];
    } else {
        source = call->country[0] != '\0' ? call->country : "DX";
    }

    snprintf(buffer, buffer_size, "%s", source);
}

static void generate_facts(qrm_operator_facts_t *facts,
                           char *qth_buffer,
                           size_t qth_buffer_size,
                           uint32_t *prng)
{
    app_callsign_options_t options = {
        .include_us = true,
        .include_canada = true,
        .include_international = true,
    };

    if (app_callsigns_generate(&options, &facts->call) != ESP_OK ||
        facts->call.text[0] == '\0') {
        snprintf(facts->call.text, sizeof(facts->call.text),
                 "K%uQRM", (unsigned)random_below(prng, 10U));
        facts->call.source = APP_CALLSIGN_SOURCE_US;
    }

    choose_qth(&facts->call, prng, qth_buffer, qth_buffer_size);
    facts->qth = qth_buffer;
    facts->name = s_names[random_below(prng,
        sizeof(s_names) / sizeof(s_names[0]))];
    facts->rig = s_rigs[random_below(prng,
        sizeof(s_rigs) / sizeof(s_rigs[0]))];
    facts->antenna = s_antennas[random_below(prng,
        sizeof(s_antennas) / sizeof(s_antennas[0]))];
    facts->weather = s_weather[random_below(prng,
        sizeof(s_weather) / sizeof(s_weather[0]))];
    facts->occupation = s_occupations[random_below(prng,
        sizeof(s_occupations) / sizeof(s_occupations[0]))];
    facts->rst = s_rsts[random_below(prng,
        sizeof(s_rsts) / sizeof(s_rsts[0]))];
    facts->power_w = (uint16_t[]){5, 10, 25, 50, 80, 100}
        [random_below(prng, 6U)];
    facts->antenna_height_ft = (uint8_t)(20U +
        (random_below(prng, 7U) * 5U));
    facts->temperature_f = (uint8_t)(35U + random_below(prng, 56U));
    facts->age = (uint8_t)(24U + random_below(prng, 52U));
    uint8_t maximum_years = facts->age > 18U ? facts->age - 18U : 3U;
    facts->ham_years = (uint8_t)(3U + random_below(prng,
        maximum_years > 3U ? maximum_years - 2U : 1U));
}

// Picks a random tone in the 420-840 Hz sidetone range, then pushes it away
// from avoid_hz (the trainee's own sidetone, or the first QRM station's
// frequency when placing a second one) by at least 90 Hz — closer than that
// and two CW tones become difficult to tell apart by ear. The push is 140 Hz,
// not just past the 90 Hz threshold, so the result also clears the far edge
// of avoid_hz's own exclusion zone instead of landing exactly on its boundary.
static uint16_t choose_frequency(uint32_t *prng, uint16_t avoid_hz)
{
    uint16_t candidate = (uint16_t)(420U + random_below(prng, 421U));
    if (candidate + 90U > avoid_hz && candidate < avoid_hz + 90U) {
        candidate = candidate < avoid_hz ?
                    (uint16_t)(candidate > 140U ? candidate - 140U : 420U) :
                    (uint16_t)(candidate + 140U);
    }
    if (candidate > 950U) {
        candidate = 950U;
    }
    return candidate;
}

static void build_operator_profile(morse_qrm_operator_t *profile,
                                   uint32_t *prng,
                                   uint16_t avoid_hz,
                                   bool dominant,
                                   int preset_index)
{
    const app_sidetone_preset_t *preset =
        app_sidetone_preset_get((size_t)preset_index);
    memset(profile, 0, sizeof(*profile));

    // "Dominant" is the closer/louder of two simultaneous QRM stations
    // (33.0-48.0% relative strength, 12-14 wpm) versus a quieter, slightly
    // faster background one (26.0-38.0%, 14-16 wpm) — loud enough to be
    // clearly audible but never so loud it masks the target signal entirely,
    // and slow enough to still be individually followable if the trainee's
    // attention drifts to it. Key type and skill tier are chosen
    // independently of dominance: ~55% of profiles use a bug (see
    // element_samples() for its timing signature) and ~30% land in the
    // "challenge" skill tier (see element_samples()/jitter_percent() for
    // what that widens).
    profile->frequency_hz = choose_frequency(prng, avoid_hz);
    profile->strength_permille = (uint16_t)((dominant ? 330U : 260U) +
        random_below(prng, dominant ? 151U : 121U));
    profile->wpm = (uint8_t)((dominant ? 12U : 14U) +
        random_below(prng, 3U));
    profile->key = random_below(prng, 100U) < 55U ?
                   MORSE_QRM_KEY_BUG : MORSE_QRM_KEY_STRAIGHT;
    profile->skill = random_below(prng, 100U) < 30U ?
                     MORSE_QRM_SKILL_CHALLENGE : MORSE_QRM_SKILL_NOVICE;

    if (preset == NULL) {
        profile->attack_samples = milliseconds_to_samples(6U);
        profile->decay_samples = milliseconds_to_samples(10U);
        profile->harmonic_count = 1U;
        profile->harmonics[0] = (morse_qrm_harmonic_t){1U, 1000, 0U};
    } else {
        profile->attack_samples =
            milliseconds_to_samples(preset->envelope.dit_attack_ms);
        profile->decay_samples =
            milliseconds_to_samples(preset->envelope.dit_decay_ms);
        profile->lowpass_shift = preset->filter.lowpass_shift;
        profile->filter_stages = preset->filter.stages;
        profile->harmonic_count = preset->harmonic_count;
        if (profile->harmonic_count > MORSE_QRM_MAX_HARMONICS) {
            profile->harmonic_count = MORSE_QRM_MAX_HARMONICS;
        }
        for (uint8_t i = 0U; i < profile->harmonic_count; i++) {
            profile->harmonics[i].multiple = preset->harmonics[i].multiple;
            profile->harmonics[i].gain_permille =
                preset->harmonics[i].gain_permille;
            profile->harmonics[i].phase_offset =
                phase_offset_from_degrees(preset->harmonics[i].phase_degrees);
        }
    }
    profile->phase_increment = phase_increment(profile->frequency_hz);
}

static void add_turn(morse_qrm_session_t *session,
                     uint8_t operator_index,
                     uint16_t gap_after_ms,
                     const char *format,
                     ...)
{
    if (session->turn_count >= MORSE_QRM_MAX_TURNS) {
        return;
    }

    morse_qrm_turn_t *turn = &session->turns[session->turn_count++];
    turn->operator_index = operator_index;
    turn->gap_after_ms = gap_after_ms;

    va_list args;
    va_start(args, format);
    vsnprintf(turn->text, sizeof(turn->text), format, args);
    va_end(args);
}

static void add_qso(morse_qrm_session_t *session,
                    uint8_t first_operator,
                    const qrm_operator_facts_t *a,
                    const qrm_operator_facts_t *b,
                    const char *greeting,
                    uint32_t *prng)
{
    uint8_t second_operator = first_operator + 1U;

    add_turn(session, first_operator,
             (uint16_t)(1800U + random_below(prng, 2600U)),
             "QRL? QRL? CQ CQ DE %s %s K", a->call.text, a->call.text);
    add_turn(session, second_operator,
             (uint16_t)(900U + random_below(prng, 1200U)),
             "%s DE %s %s K", a->call.text, b->call.text, b->call.text);
    add_turn(session, first_operator,
             (uint16_t)(1200U + random_below(prng, 1800U)),
             "%s DE %s %s ES TNX FER CALL UR RST %s %s "
             "QTH %s %s NAME %s %s = "
             "RIG HR %s ES PWR %uW ANT %s UP %u FT "
             "WX %s ES TEMP %uF HW? <AR> %s DE %s K",
             b->call.text, a->call.text, greeting, b->rst, b->rst,
             a->qth, a->qth, a->name, a->name,
             a->rig, (unsigned)a->power_w, a->antenna,
             (unsigned)a->antenna_height_ft, a->weather,
             (unsigned)a->temperature_f, b->call.text, a->call.text);
    add_turn(session, second_operator,
             (uint16_t)(800U + random_below(prng, 1400U)),
             "%s DE %s R R %s %s TNX FER RPRT "
             "UR RST %s NAME %s QTH %s "
             "RIG %s %uW TO %s BK",
             a->call.text, b->call.text, greeting, a->name,
             a->rst, b->name, b->qth, b->rig,
             (unsigned)b->power_w, b->antenna);
    add_turn(session, first_operator,
             (uint16_t)(1000U + random_below(prng, 1800U)),
             "BK FB %s TNX INFO GUD CPY "
             "BEEN HAM FER %u YRS AGE HR %u "
             "WRK AS %s = ANT HR %s UP %u FT "
             "CONDX FAIR ES SOME QSB TODAY "
             "WX %s TEMP %uF HW? BK",
             b->name, (unsigned)a->ham_years, (unsigned)a->age,
             a->occupation, a->antenna, (unsigned)a->antenna_height_ft,
             a->weather, (unsigned)a->temperature_f);
    add_turn(session, second_operator,
             (uint16_t)(700U + random_below(prng, 1000U)),
             "BK R R FB %s SOLID CPY TNX INFO "
             "UR %s SOUNDS FB PSE GO AHEAD BK",
             a->name, a->rig);
    add_turn(session, first_operator,
             (uint16_t)(900U + random_below(prng, 1400U)),
             "BK OK %s FB ON UR %s "
             "BEEN NICE QSO ES ENJOYED CW CHAT "
             "TNX FER FB QSO ES HPE CUAGN "
             "73 <AR> %s DE %s TU <SK>",
             b->name, b->rig, b->call.text, a->call.text);
    add_turn(session, second_operator,
             (uint16_t)(6000U + random_below(prng, 9000U)),
             "BK TNX %s ES QSO 73 CUAGN <AR> "
             "%s DE %s TU <SK> E E",
             a->name, a->call.text, b->call.text);
}

static uint16_t random_word_boundary(const char *text, uint32_t *prng)
{
    size_t length = strlen(text);
    if (length < 24U) {
        return 0U;
    }

    size_t target = 8U + random_below(prng, (uint32_t)(length - 8U));
    while (target < length && text[target] != ' ') {
        target++;
    }
    while (target < length && text[target] == ' ') {
        target++;
    }
    return target < length ? (uint16_t)target : 0U;
}

esp_err_t morse_qrm_build_session(morse_qrm_session_t *session,
                                  uint32_t seed,
                                  uint16_t avoid_frequency_hz)
{
    if (session == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t prng = seed == 0U ? 0x9e3779b9U : seed;
    qrm_operator_facts_t facts[MORSE_QRM_MAX_OPERATORS] = {0};
    char qths[MORSE_QRM_MAX_OPERATORS][48];
    memset(session, 0, sizeof(*session));

    for (uint8_t i = 0U; i < MORSE_QRM_MAX_OPERATORS; i++) {
        generate_facts(&facts[i], qths[i], sizeof(qths[i]), &prng);
    }

    static const int preset_choices[] = {0, 1, 2, 3, 5};
    for (uint8_t pair = 0U; pair < 2U; pair++) {
        int first_preset = preset_choices[random_below(&prng,
            sizeof(preset_choices) / sizeof(preset_choices[0]))];
        int second_preset = first_preset;
        while (second_preset == first_preset) {
            second_preset = preset_choices[random_below(&prng,
                sizeof(preset_choices) / sizeof(preset_choices[0]))];
        }

        uint8_t first = pair * 2U;
        build_operator_profile(&session->operators[first], &prng,
                               avoid_frequency_hz, true, first_preset);
        build_operator_profile(&session->operators[first + 1U], &prng,
                               session->operators[first].frequency_hz,
                               false, second_preset);

        uint16_t separation = (uint16_t)(60U + random_below(&prng, 121U));
        uint16_t base_frequency = session->operators[first].frequency_hz;
        uint16_t paired_frequency =
            base_frequency + separation <= 1000U ?
            (uint16_t)(base_frequency + separation) :
            (uint16_t)(base_frequency - separation);
        session->operators[first + 1U].frequency_hz = paired_frequency;
        session->operators[first + 1U].phase_increment =
            phase_increment(paired_frequency);

        const char *greeting = (const char *[]){"GM", "GA", "GE"}
            [random_below(&prng, 3U)];
        add_qso(session, first, &facts[first], &facts[first + 1U],
                greeting, &prng);
    }

    session->operator_count = MORSE_QRM_MAX_OPERATORS;
    uint8_t qso_base = random_below(&prng, 2U) == 0U ? 0U : 8U;
    uint32_t entry = random_below(&prng, 100U);
    session->start_turn = (uint8_t)(qso_base +
        (entry < 20U ? 0U : entry < 45U ? 2U :
         entry < 75U ? 4U : entry < 95U ? 6U : 7U));
    session->start_char =
        (session->start_turn % 8U == 2U ||
         session->start_turn % 8U == 4U ||
         session->start_turn % 8U == 6U) ?
        random_word_boundary(session->turns[session->start_turn].text, &prng) :
        0U;

    return session->turn_count > 0U ? ESP_OK : ESP_FAIL;
}

static void select_qsb_target(morse_qrm_state_t *state, uint8_t operator_index)
{
    uint32_t random = qrm_random(&state->prng);
    bool deep_fade = (random % 100U) < 38U;

    if (deep_fade) {
        state->qsb_target_q15[operator_index] =
            500 + (int32_t)((random >> 8) % 5501U);
        state->qsb_countdown[operator_index] = milliseconds_to_samples(
            1200U + ((random >> 16) % 3801U));
    } else {
        state->qsb_target_q15[operator_index] =
            12000 + (int32_t)((random >> 8) % 20769U);
        state->qsb_countdown[operator_index] = milliseconds_to_samples(
            2500U + ((random >> 16) % 6501U));
    }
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

/*
 * Copy the active operator's profile out of the (possibly PSRAM-resident)
 * session so the per-sample render path only reads internal memory.
 */
static void cache_active_profile(morse_qrm_state_t *state)
{
    state->active_profile =
        state->session->operators[state->active_operator];
}

void morse_qrm_begin(morse_qrm_state_t *state,
                     const morse_qrm_session_t *session,
                     uint32_t seed)
{
    if (state == NULL) {
        return;
    }

    memset(state, 0, sizeof(*state));
    state->session = session;
    state->prng = seed == 0U ? 0x9e3779b9U : seed;
    state->intensity_gain_q15 = 0;

    if (session == NULL || session->turn_count == 0U) {
        return;
    }

    state->turn_index = session->start_turn < session->turn_count ?
                        session->start_turn : 0U;
    state->char_index = session->start_char;
    state->active_operator =
        session->turns[state->turn_index].operator_index;
    state->operator_count = session->operator_count;
    cache_active_profile(state);
    state->correction_word_target =
        (uint8_t)(15U + random_below(&state->prng, 16U));

    for (uint8_t i = 0U; i < session->operator_count; i++) {
        state->qsb_gain_q15[i] =
            9000 + (int32_t)random_below(&state->prng, 23769U);
        state->qsb_target_q15[i] = state->qsb_gain_q15[i];
        state->qsb_countdown[i] = 1U;
        state->flutter_increment[i] = phase_increment(
            (uint16_t)(1U + random_below(&state->prng, 2U)));
        state->flutter_depth_q15[i] =
            (uint16_t)(700U + random_below(&state->prng, 1501U));
    }
}

static bool token_pattern(const char *text, uint16_t *char_index,
                          char *pattern, size_t pattern_size)
{
    struct {
        const char *token;
        const char *pattern;
    } tokens[] = {
        {"<AR>", ".-.-."},
        {"<SK>", "...-.-"},
        {"<BT>", "-...-"},
    };

    const char *cursor = &text[*char_index];
    for (size_t i = 0U; i < sizeof(tokens) / sizeof(tokens[0]); i++) {
        size_t token_len = strlen(tokens[i].token);
        if (strncmp(cursor, tokens[i].token, token_len) == 0) {
            snprintf(pattern, pattern_size, "%s", tokens[i].pattern);
            *char_index = (uint16_t)(*char_index + token_len);
            return true;
        }
    }
    return false;
}

static void load_pattern(morse_qrm_state_t *state, const char *pattern)
{
    snprintf(state->active_pattern, sizeof(state->active_pattern), "%s", pattern);
    state->pattern_length = (uint8_t)strlen(state->active_pattern);
    state->pattern_index = 0U;
}

static bool prepare_next_pattern(morse_qrm_state_t *state)
{
    if (state->session == NULL || state->session->turn_count == 0U) {
        return false;
    }

    const morse_qrm_turn_t *turn = &state->session->turns[state->turn_index];
    if (state->active_operator != turn->operator_index) {
        state->active_operator = turn->operator_index;
        cache_active_profile(state);
    }
    const morse_qrm_operator_t *profile = &state->active_profile;
    const char *text = turn->text;

    if (state->correction_pending) {
        uint8_t dits = (uint8_t)(4U + random_below(&state->prng, 3U));
        memset(state->active_pattern, '.', dits);
        state->active_pattern[dits] = '\0';
        state->pattern_length = dits;
        state->pattern_index = 0U;
        state->correction_pending = false;
        return true;
    }

    if (text[state->char_index] == '\0') {
        state->tone_on = false;
        state->segment_remaining =
            milliseconds_to_samples(turn->gap_after_ms);
        state->turn_index++;
        if (state->turn_index >= state->session->turn_count) {
            state->turn_index = 0U;
        }
        state->char_index = 0U;
        return true;
    }

    if (isspace((unsigned char)text[state->char_index])) {
        while (isspace((unsigned char)text[state->char_index])) {
            state->char_index++;
        }
        state->tone_on = false;
        state->segment_remaining = word_gap_samples(profile);
        return true;
    }

    if (text[state->char_index] == '<' &&
        token_pattern(text, &state->char_index,
                      state->active_pattern,
                      sizeof(state->active_pattern))) {
        state->pattern_length = (uint8_t)strlen(state->active_pattern);
        state->pattern_index = 0U;
        return true;
    }

    char value = (char)toupper((unsigned char)text[state->char_index++]);
    const char *pattern = app_morse_encode_char(value);
    if (pattern != NULL) {
        load_pattern(state, pattern);
        return true;
    }

    return prepare_next_pattern(state);
}

static void schedule_next_segment(morse_qrm_state_t *state)
{
    if (state->pending_gap_samples > 0U) {
        state->tone_on = false;
        state->segment_remaining = state->pending_gap_samples;
        state->pending_gap_samples = 0U;
        return;
    }

    while (state->pattern_index >= state->pattern_length) {
        state->pattern_index = 0U;
        state->pattern_length = 0U;
        if (!prepare_next_pattern(state)) {
            state->tone_on = false;
            state->segment_remaining = 1U;
            return;
        }
        if (state->segment_remaining > 0U) {
            return;
        }
    }

    const morse_qrm_operator_t *profile = &state->active_profile;
    char element = state->active_pattern[state->pattern_index++];
    state->tone_on = true;
    state->segment_remaining = element_samples(
        profile, element == '-' ? 3U : 1U, &state->prng);
    if (state->pattern_index < state->pattern_length) {
        state->pending_gap_samples = intra_gap_samples(profile);
    } else {
        const morse_qrm_turn_t *turn =
            &state->session->turns[state->turn_index];
        bool followed_by_space =
            isspace((unsigned char)turn->text[state->char_index]);
        state->pending_gap_samples =
            followed_by_space ?
            word_gap_samples(profile) : character_gap_samples(profile);
        while (isspace((unsigned char)turn->text[state->char_index])) {
            state->char_index++;
        }
        if (followed_by_space) {
            state->words_since_correction++;
            if (profile->skill == MORSE_QRM_SKILL_CHALLENGE &&
                state->words_since_correction >=
                    state->correction_word_target) {
                state->words_since_correction = 0U;
                state->correction_word_target =
                    (uint8_t)(15U + random_below(&state->prng, 16U));
                state->correction_pending = true;
            }
        }
    }
}

/* Only ever called for the active operator, whose profile is cached. */
static int32_t synth_operator_sample(morse_qrm_state_t *state,
                                     uint8_t operator_index)
{
    const morse_qrm_operator_t *profile = &state->active_profile;
    int32_t sample = 0;
    uint32_t base_phase = state->phase[operator_index];

    for (uint8_t i = 0U; i < profile->harmonic_count; i++) {
        const morse_qrm_harmonic_t *harmonic = &profile->harmonics[i];
        uint32_t phase = (uint32_t)((uint64_t)base_phase *
                         harmonic->multiple) + harmonic->phase_offset;
        int32_t wave = s_sine_table[(phase >> 26) & 63U];
        sample += (wave * harmonic->gain_permille) / 1000;
    }

    if (profile->lowpass_shift > 0U && profile->filter_stages > 0U) {
        state->filter_1[operator_index] +=
            (sample - state->filter_1[operator_index]) >>
            profile->lowpass_shift;
        sample = state->filter_1[operator_index];
        if (profile->filter_stages > 1U) {
            state->filter_2[operator_index] +=
                (sample - state->filter_2[operator_index]) >>
                profile->lowpass_shift;
            sample = state->filter_2[operator_index];
        }
    }
    return sample;
}

int32_t morse_qrm_render_sample(morse_qrm_state_t *state,
                                uint8_t intensity,
                                bool audible)
{
    /* operator_count is only nonzero after begin() accepted a session. */
    if (state == NULL || state->operator_count == 0U) {
        return 0;
    }
    if (intensity > 100U) {
        intensity = 100U;
    }

    for (uint8_t i = 0U; i < state->operator_count; i++) {
        if (state->qsb_countdown[i] == 0U) {
            select_qsb_target(state, i);
        } else {
            state->qsb_countdown[i]--;
        }
        state->qsb_gain_q15[i] = approach(
            state->qsb_gain_q15[i], state->qsb_target_q15[i], 15U);
        state->flutter_phase[i] += state->flutter_increment[i];
    }

    int32_t target_intensity =
        ((int32_t)intensity * (int32_t)intensity * 32767) / 10000;
    state->intensity_gain_q15 = approach(
        state->intensity_gain_q15, target_intensity, 12U);

    if (state->segment_remaining == 0U) {
        schedule_next_segment(state);
    }
    if (state->segment_remaining > 0U) {
        state->segment_remaining--;
    }

    const morse_qrm_operator_t *profile = &state->active_profile;
    int32_t envelope_target = state->tone_on ? QRM_Q15_ONE : 0;
    uint32_t ramp_samples =
        state->tone_on ? profile->attack_samples : profile->decay_samples;
    int32_t envelope_step = QRM_Q15_ONE / (int32_t)ramp_samples;
    if (envelope_step < 1) {
        envelope_step = 1;
    }
    if (state->envelope_q15 < envelope_target) {
        state->envelope_q15 += envelope_step;
        if (state->envelope_q15 > envelope_target) {
            state->envelope_q15 = envelope_target;
        }
    } else if (state->envelope_q15 > envelope_target) {
        state->envelope_q15 -= envelope_step;
        if (state->envelope_q15 < envelope_target) {
            state->envelope_q15 = envelope_target;
        }
    }

    state->phase[state->active_operator] +=
        profile->phase_increment;

    if (!audible || state->intensity_gain_q15 == 0) {
        return 0;
    }

    int32_t sample = synth_operator_sample(state, state->active_operator);
    sample = (int32_t)(((int64_t)sample * state->envelope_q15) >> 15);

    int32_t flutter = s_sine_table[
        (state->flutter_phase[state->active_operator] >> 26) & 63U];
    int32_t flutter_gain = QRM_Q15_ONE +
        (int32_t)(((int64_t)flutter *
                   state->flutter_depth_q15[state->active_operator]) >> 15);
    sample = (int32_t)(((int64_t)sample * flutter_gain) >> 15);
    sample = (int32_t)(((int64_t)sample *
        state->qsb_gain_q15[state->active_operator]) >> 15);
    sample = (sample * profile->strength_permille) / 1000;
    sample = (int32_t)(((int64_t)sample *
        state->intensity_gain_q15) >> 15);
    return sample;
}
