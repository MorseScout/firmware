#include "qso_call_areas.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* US call areas 0-9 (the FCC's contiguous-state districts). */
static const char *const US_AREA_0[] = { "CO", "IA", "KS", "MN", "MO", "ND", "NE", "SD" };
static const char *const US_AREA_1[] = { "CT", "MA", "ME", "NH", "RI", "VT" };
static const char *const US_AREA_2[] = { "NJ", "NY" };
static const char *const US_AREA_3[] = { "DC", "DE", "MD", "PA" };
static const char *const US_AREA_4[] = { "AL", "FL", "GA", "KY", "NC", "SC", "TN", "VA" };
static const char *const US_AREA_5[] = { "AR", "LA", "MS", "NM", "OK", "TX" };
static const char *const US_AREA_6[] = { "CA" };
static const char *const US_AREA_7[] = { "AZ", "ID", "MT", "NV", "OR", "UT", "WA", "WY" };
static const char *const US_AREA_8[] = { "MI", "OH", "WV" };
static const char *const US_AREA_9[] = { "IL", "IN", "WI" };

typedef struct {
    const char *const *states;
    size_t count;
} area_t;

#define AREA(list) { list, sizeof(list) / sizeof(list[0]) }

static const area_t US_AREAS[10] = {
    AREA(US_AREA_0), AREA(US_AREA_1), AREA(US_AREA_2), AREA(US_AREA_3),
    AREA(US_AREA_4), AREA(US_AREA_5), AREA(US_AREA_6), AREA(US_AREA_7),
    AREA(US_AREA_8), AREA(US_AREA_9),
};

/* Canadian areas by prefix and digit. VE/VA 1-7 share the provinces. */
static const char *const CA_NS[] = { "NS" };
static const char *const CA_QC[] = { "QC" };
static const char *const CA_ON[] = { "ON" };
static const char *const CA_MB[] = { "MB" };
static const char *const CA_SK[] = { "SK" };
static const char *const CA_AB[] = { "AB" };
static const char *const CA_BC[] = { "BC" };
static const char *const CA_NT[] = { "NT" };
static const char *const CA_NB[] = { "NB" };
static const char *const CA_NL[] = { "NL" };
static const char *const CA_NU[] = { "NU" };
static const char *const CA_YT[] = { "YT" };
static const char *const CA_PE[] = { "PE" };

typedef struct {
    const char *prefix;
    char digit;
    area_t area;
} canadian_area_t;

static const canadian_area_t CA_AREAS[] = {
    { "VE", '1', AREA(CA_NS) }, { "VA", '1', AREA(CA_NS) },
    { "VE", '2', AREA(CA_QC) }, { "VA", '2', AREA(CA_QC) },
    { "VE", '3', AREA(CA_ON) }, { "VA", '3', AREA(CA_ON) },
    { "VE", '4', AREA(CA_MB) }, { "VA", '4', AREA(CA_MB) },
    { "VE", '5', AREA(CA_SK) }, { "VA", '5', AREA(CA_SK) },
    { "VE", '6', AREA(CA_AB) }, { "VA", '6', AREA(CA_AB) },
    { "VE", '7', AREA(CA_BC) }, { "VA", '7', AREA(CA_BC) },
    { "VE", '8', AREA(CA_NT) },
    { "VE", '9', AREA(CA_NB) },
    { "VO", '1', AREA(CA_NL) }, { "VO", '2', AREA(CA_NL) },
    { "VY", '0', AREA(CA_NU) },
    { "VY", '1', AREA(CA_YT) },
    { "VY", '2', AREA(CA_PE) },
};

static uint32_t draw(sender_rng_t *rng, uint32_t bound)
{
    if (rng == NULL || rng->next == NULL || bound == 0U) return 0U;
    return rng->next(rng->ctx) % bound;
}

bool qso_call_areas_is_canadian(const char *callsign)
{
    if (callsign == NULL || toupper((unsigned char)callsign[0]) != 'V') return false;
    char second = (char)toupper((unsigned char)callsign[1]);
    return second == 'A' || second == 'E' || second == 'O' || second == 'Y';
}

bool qso_call_areas_is_us_or_canadian(const char *callsign)
{
    if (callsign == NULL) return false;
    char first = (char)toupper((unsigned char)callsign[0]);
    char second = (char)toupper((unsigned char)callsign[1]);
    if (first == 'K' || first == 'N' || first == 'W') return true;
    if (first == 'A') return second >= 'A' && second <= 'L';
    if (first == 'V') return (second >= 'A' && second <= 'G') || second == 'O' || second == 'Y';
    return false;
}

const char *qso_call_areas_dx_country(const char *callsign)
{
    /* Longest prefix first where two share a letter (GM before G). */
    static const struct { const char *prefix; const char *country; } DX[] = {
        { "GM", "SCOTLAND" }, { "MM", "SCOTLAND" }, { "GW", "WALES" }, { "MW", "WALES" },
        { "G", "ENGLAND" }, { "M", "ENGLAND" }, { "2E", "ENGLAND" },
        { "JA", "JAPAN" }, { "JE", "JAPAN" }, { "JF", "JAPAN" }, { "JG", "JAPAN" },
        { "JH", "JAPAN" }, { "JI", "JAPAN" }, { "JJ", "JAPAN" }, { "JK", "JAPAN" },
        { "JL", "JAPAN" }, { "JM", "JAPAN" }, { "JN", "JAPAN" }, { "JO", "JAPAN" },
        { "JP", "JAPAN" }, { "JQ", "JAPAN" }, { "JR", "JAPAN" }, { "JS", "JAPAN" },
        { "7J", "JAPAN" }, { "7K", "JAPAN" }, { "7L", "JAPAN" }, { "7M", "JAPAN" },
        { "7N", "JAPAN" },
        { "DL", "GERMANY" }, { "DA", "GERMANY" }, { "DB", "GERMANY" }, { "DC", "GERMANY" },
        { "DD", "GERMANY" }, { "DF", "GERMANY" }, { "DG", "GERMANY" }, { "DH", "GERMANY" },
        { "DJ", "GERMANY" }, { "DK", "GERMANY" }, { "DM", "GERMANY" }, { "DO", "GERMANY" },
        { "EA", "SPAIN" }, { "EI", "IRELAND" }, { "CT", "PORTUGAL" }, { "F", "FRANCE" },
        { "I", "ITALY" }, { "ON", "BELGIUM" }, { "PA", "HOLLAND" }, { "PD", "HOLLAND" },
        { "HB", "SWITZERLAND" }, { "OE", "AUSTRIA" }, { "OH", "FINLAND" }, { "OZ", "DENMARK" },
        { "LA", "NORWAY" }, { "SM", "SWEDEN" }, { "SP", "POLAND" }, { "HA", "HUNGARY" },
        { "YO", "ROMANIA" }, { "9A", "CROATIA" }, { "S5", "SLOVENIA" }, { "R", "RUSSIA" },
        { "UA", "RUSSIA" }, { "VK", "AUSTRALIA" }, { "ZL", "NZ" }, { "XE", "MEXICO" },
        { "PY", "BRAZIL" }, { "LU", "ARGENTINA" }, { "HL", "KOREA" }, { "BY", "CHINA" },
    };
    if (callsign == NULL || qso_call_areas_is_us_or_canadian(callsign)) return NULL;
    for (size_t i = 0; i < sizeof(DX) / sizeof(DX[0]); ++i) {
        size_t len = strlen(DX[i].prefix);
        if (strncmp(callsign, DX[i].prefix, len) != 0) continue;
        /* A one-letter prefix needs a digit next (F5ABC, not FR5ABC). */
        if (len == 1U && !isdigit((unsigned char)callsign[1])) continue;
        return DX[i].country;
    }
    return NULL;
}

bool qso_call_areas_is_state_code(const char *code)
{
    static const char *const OTHER[] = { "AK", "HI" };
    if (code == NULL || strlen(code) != 2U) return false;
    for (size_t a = 0; a < sizeof(US_AREAS) / sizeof(US_AREAS[0]); ++a) {
        for (size_t i = 0; i < US_AREAS[a].count; ++i) {
            if (strcmp(US_AREAS[a].states[i], code) == 0) return true;
        }
    }
    for (size_t i = 0; i < sizeof(OTHER) / sizeof(OTHER[0]); ++i) {
        if (strcmp(OTHER[i], code) == 0) return true;
    }
    for (size_t i = 0; i < sizeof(CA_AREAS) / sizeof(CA_AREAS[0]); ++i) {
        if (strcmp(CA_AREAS[i].area.states[0], code) == 0) return true;
    }
    return false;
}

static const char *area_digit(const char *callsign)
{
    /* The call-area numeral is the first digit after the letter prefix. */
    for (const char *p = callsign; p != NULL && *p != '\0'; ++p) {
        if (isdigit((unsigned char)*p)) return p;
    }
    return NULL;
}

size_t qso_call_areas_states(const char *callsign, const char *const **out_states)
{
    if (out_states != NULL) *out_states = NULL;
    const char *digit = area_digit(callsign);
    if (digit == NULL || digit == callsign) return 0U;
    if (qso_call_areas_is_canadian(callsign)) {
        char prefix[3] = { (char)toupper((unsigned char)callsign[0]),
                           (char)toupper((unsigned char)callsign[1]), '\0' };
        for (size_t i = 0; i < sizeof(CA_AREAS) / sizeof(CA_AREAS[0]); ++i) {
            if (CA_AREAS[i].digit == *digit && strcmp(CA_AREAS[i].prefix, prefix) == 0) {
                if (out_states != NULL) *out_states = CA_AREAS[i].area.states;
                return CA_AREAS[i].area.count;
            }
        }
        return 0U;
    }
    const area_t *area = &US_AREAS[*digit - '0'];
    if (out_states != NULL) *out_states = area->states;
    return area->count;
}

static char random_letter(sender_rng_t *rng)
{
    return (char)('A' + draw(rng, 26U));
}

static void append_letters(sender_rng_t *rng, char *out, size_t *len, size_t count)
{
    for (size_t i = 0; i < count; ++i) out[(*len)++] = random_letter(rng);
}

static void generate_us(sender_rng_t *rng, char callsign[QSO_CALLSIGN_LEN])
{
    static const char SINGLE[] = "KNW";
    static const char DOUBLE_FIRST[] = "AKNW";
    size_t len = 0U;
    /* Formats: 1x2, 1x3, 2x1, 2x2 and 2x3, the common US shapes. */
    uint32_t shape = draw(rng, 100U);
    if (shape < 40U) {
        callsign[len++] = SINGLE[draw(rng, 3U)];
    } else {
        char first = DOUBLE_FIRST[draw(rng, 4U)];
        callsign[len++] = first;
        /* AA-AL is the only two-letter A block. */
        callsign[len++] = first == 'A' ? (char)('A' + draw(rng, 12U)) : random_letter(rng);
    }
    callsign[len++] = (char)('0' + draw(rng, 10U));
    size_t suffix;
    if (len == 2U) {
        suffix = draw(rng, 4U) == 0U ? 2U : 3U;
    } else {
        uint32_t s = draw(rng, 10U);
        suffix = s < 2U ? 1U : (s < 5U ? 2U : 3U);
    }
    append_letters(rng, callsign, &len, suffix);
    callsign[len] = '\0';
}

static void generate_canadian(sender_rng_t *rng, char callsign[QSO_CALLSIGN_LEN])
{
    const canadian_area_t *area =
        &CA_AREAS[draw(rng, sizeof(CA_AREAS) / sizeof(CA_AREAS[0]))];
    size_t len = 0U;
    callsign[len++] = area->prefix[0];
    callsign[len++] = area->prefix[1];
    callsign[len++] = area->digit;
    append_letters(rng, callsign, &len, draw(rng, 3U) == 0U ? 2U : 3U);
    callsign[len] = '\0';
}

void qso_call_areas_generate(sender_rng_t *rng, char callsign[QSO_CALLSIGN_LEN],
                             char state[QSO_STATE_LEN])
{
    if (callsign == NULL || state == NULL) return;
    if (draw(rng, 100U) < 85U) {
        generate_us(rng, callsign);
    } else {
        generate_canadian(rng, callsign);
    }
    const char *const *states = NULL;
    size_t count = qso_call_areas_states(callsign, &states);
    if (count == 0U || states == NULL) {
        state[0] = '\0';
        return;
    }
    memcpy(state, states[draw(rng, (uint32_t)count)], QSO_STATE_LEN);
}

void qso_call_areas_park(sender_rng_t *rng, const char *callsign,
                         char park[QSO_PARK_LEN])
{
    if (park == NULL) return;
    const char *country = qso_call_areas_is_canadian(callsign) ? "CA" : "US";
    bool five = draw(rng, 2U) != 0U;
    uint32_t number = five ? 10000U + draw(rng, 90000U) : 1000U + draw(rng, 9000U);
    snprintf(park, QSO_PARK_LEN, "%s-%lu", country, (unsigned long)number);
}
