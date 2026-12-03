#include "app_callsigns.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "app_callsigns";

enum {
    MAX_ROW_PREFIX_RULES = 1200,
    ROW_CSV_LINE_LEN = 192,
    ROW_CSV_MAX_FIELDS = 10,
    ROW_CSV_FIELD_LEN = 96,
    MAX_SUFFIX_REROLLS = 32,
    VA_PREFIX_PERCENT = 20,
    TWO_LETTER_SUFFIX_PERCENT = 10,
    SPARSE_TWO_LETTER_SUFFIX_PERCENT = 30,
    US_SPECIAL_ENTITY_PER_MILLE = 15,
    INTERNATIONAL_TWO_LETTER_SUFFIX_PERCENT = 15,
};

typedef struct {
    const char *country;
    const char *prefix;
    int8_t fixed_numeral;
    uint16_t weight;
} app_static_prefix_rule_t;

typedef struct {
    char country[APP_CALLSIGN_COUNTRY_TEXT_LEN];
    char prefix[APP_CALLSIGN_PREFIX_TEXT_LEN];
    int8_t fixed_numeral;
    uint16_t weight;
} app_loaded_prefix_rule_t;

typedef struct {
    const char *name;
    uint16_t weight;
    const char *ve_prefix;
    const char *va_prefix;
    const char *static_prefix;
    bool sparse_two_letter_pool;
} app_canadian_region_rule_t;

typedef struct {
    uint8_t district;
    const char *name;
    uint16_t weight;
} app_us_district_rule_t;

typedef struct {
    uint8_t district;
    const char *name;
    const char *prefix;
} app_us_special_entity_rule_t;

typedef enum {
    US_FORMAT_TWO_BY_THREE,
    US_FORMAT_TWO_BY_TWO,
    US_FORMAT_ONE_BY_THREE,
    US_FORMAT_ONE_BY_TWO,
    US_FORMAT_TWO_BY_ONE,
} app_us_format_t;

typedef enum {
    INTL_ENTITY_JAPAN,
    INTL_ENTITY_CHINA,
    INTL_ENTITY_THAILAND,
    INTL_ENTITY_UNITED_KINGDOM,
    INTL_ENTITY_WEIGHTED_COUNTRY,
    INTL_ENTITY_REST_OF_WORLD,
} app_international_entity_t;

typedef struct {
    app_international_entity_t entity;
    const char *name;
    const char *prefix_country;
    uint32_t weight;
} app_weighted_country_rule_t;

// One row per Canadian call-sign district/territory. weight is a relative
// (not percentage) share of licensees used by select_region()'s weighted
// pick, so the generated mix roughly tracks real population density
// (Ontario/Quebec/BC dominate; the northern territories are rare). Each
// region ties to a VE (most common) and/or VA (vanity, see VA_PREFIX_PERCENT)
// prefix, or a fixed static_prefix for territories/provinces ISED assigns a
// single distinct prefix instead of VE+VA (e.g. Newfoundland's VO1).
static const app_canadian_region_rule_t REGION_RULES[] = {
    { "Ontario",              3080, "VE3", "VA3", NULL, false },
    { "Quebec",               2520, "VE2", "VA2", NULL, false },
    { "British Columbia",     2100, "VE7", "VA7", NULL, false },
    { "Alberta",               890, "VE6", "VA6", NULL, false },
    { "Nova Scotia",           380, "VE1", "VA1", NULL, false },
    { "New Brunswick",         280, NULL, NULL, "VE9", false },
    { "Manitoba",              270, "VE4", "VA4", NULL, false },
    { "Saskatchewan",          220, "VE5", "VA5", NULL, false },
    { "Newfoundland",          180, NULL, NULL, "VO1", false },
    { "Prince Edward Island",   50, NULL, NULL, "VY2", false },
    { "Yukon",                  15, NULL, NULL, "VY1", false },
    { "Northwest Territories",   10, NULL, NULL, "VE8", true  },
    { "Labrador",                5, NULL, NULL, "VO2", false },
    { "Nunavut",                 2, NULL, NULL, "VY0", true  },
};

static const app_us_district_rule_t US_DISTRICT_RULES[] = {
    { 4, "Southeast",              22 },
    { 7, "Pacific NW and Rockies", 16 },
    { 6, "California and Hawaii",  12 },
    { 5, "South Central",          12 },
    { 0, "Plains and Midwest",      9 },
    { 8, "Great Lakes",             7 },
    { 9, "Midwest",                 6 },
    { 2, "New York and New Jersey", 6 },
    { 1, "New England",             5 },
    { 3, "Mid-Atlantic",            5 },
};

static const app_us_special_entity_rule_t US_SPECIAL_ENTITY_RULES[] = {
    { 7, "Alaska",      "KL" },
    { 6, "Hawaii",      "KH" },
    { 4, "Puerto Rico", "KP" },
};

static const app_weighted_country_rule_t GLOBAL_ENTITY_RULES[] = {
    { INTL_ENTITY_JAPAN,          "Japan",            "Japan",                 589097 },
    { INTL_ENTITY_THAILAND,       "Thailand",         "Thailand",              238347 },
    { INTL_ENTITY_CHINA,          "China",            "China",                 203137 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Taiwan",          "Taiwan",                 83963 },
    { INTL_ENTITY_UNITED_KINGDOM, "England",          "United Kingdom",         81255 },
    { INTL_ENTITY_UNITED_KINGDOM, "Wales",            "United Kingdom",         81255 },
    { INTL_ENTITY_UNITED_KINGDOM, "Scotland",         "United Kingdom",         81255 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Spain",           "Spain",                  78546 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Indonesia",       "Indonesia",              67712 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Brazil",          "Brazil",                 56878 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"European Russia", "Russian Federation",     51461 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Asiatic Russia",  "Russian Federation",     51461 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Italy",           "Italy",                  47399 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Ukraine",         "Ukraine",                23022 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Argentina",       "Argentina",              21668 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"India",           "India",                  21668 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Australia",       "Australia",              20314 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"France",          "France",                 18959 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Poland",          "Poland",                 17605 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Netherlands",     "Netherlands",            17605 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Sweden",          "Sweden",                 14897 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Czech Republic",  "Czech Republic",          9480 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Finland",         "Finland",                 8125 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"New Zealand",     "New Zealand",             8125 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"South Africa",    "South Africa",            8125 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Belgium",         "Belgium",                 7448 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Switzerland",     "Switzerland",             6771 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Norway",          "Norway",                  6771 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Austria",         "Austria",                 6771 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Chile",           "Chile",                   6094 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Denmark",         "Denmark",                 5417 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Portugal",        "Portugal",                5417 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Colombia",        "Colombia",                4740 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Venezuela",       "Venezuela",               4063 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Mexico",          "Mexico",                  4063 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Hungary",         "Hungary",                 3386 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Greece",          "Greece",                  3386 },
    { INTL_ENTITY_WEIGHTED_COUNTRY,"Ireland",         "Ireland",                 2708 },
    { INTL_ENTITY_REST_OF_WORLD,   "Other DXCC",       NULL,                   181482 },
};

static const app_static_prefix_rule_t BUILTIN_ROW_PREFIX_RULES[] = {
    { "Australia",      "VK", -1, 90 },
    { "Russia",        "R",  -1, 70 },
    { "Russia",        "RA", -1, 45 },
    { "Brazil",        "PY", -1, 55 },
    { "Italy",         "I",  -1, 50 },
    { "France",        "F",  -1, 50 },
    { "Spain",         "EA", -1, 45 },
    { "Indonesia",     "YB", -1, 40 },
    { "Netherlands",   "PA", -1, 32 },
    { "India",         "VU", -1, 30 },
    { "South Korea",   "HL", -1, 28 },
    { "New Zealand",   "ZL", -1, 26 },
    { "Mexico",        "XE", -1, 24 },
    { "Argentina",     "LU", -1, 22 },
    { "Sweden",        "SM", -1, 22 },
    { "Poland",        "SP", -1, 22 },
    { "Norway",        "LA", -1, 18 },
    { "Finland",       "OH", -1, 18 },
    { "Belgium",       "ON", -1, 16 },
    { "Austria",       "OE", -1, 16 },
    { "Switzerland",   "HB",  9, 16 },
    { "Czech Republic","OK", -1, 16 },
    { "Portugal",      "CT", -1, 14 },
    { "Greece",        "SV", -1, 14 },
    { "Turkey",        "TA", -1, 14 },
    { "Chile",         "CE", -1, 12 },
    { "South Africa",  "ZS", -1, 12 },
    { "Israel",        "4X", -1, 10 },
    { "Israel",        "4Z", -1,  8 },
    { "Philippines",   "DU", -1, 10 },
    { "Malaysia",      "9M", -1, 10 },
    { "Slovenia",      "S5", -1,  8 },
    { "Singapore",     "9V",  1,  8 },
    { "Fiji",          "3D",  2,  4 },
    { "Eswatini",      "3DA", 0,  3 },
    { "United Arab Emirates", "A6", -1, 6 },
    { "Saudi Arabia",  "HZ", -1,  6 },
};

static app_loaded_prefix_rule_t *s_row_prefix_rules;
static size_t s_row_prefix_rule_count;
static char s_row_prefix_source[64] = "not loaded";
static bool s_init_attempted;

static uint32_t random_below(uint32_t upper_exclusive)
{
    if (upper_exclusive == 0U) {
        return 0U;
    }
    return esp_random() % upper_exclusive;
}

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    size_t i = 0;

    if (dst == NULL || dst_size == 0U) {
        return;
    }

    dst[0] = '\0';
    if (src == NULL) {
        return;
    }

    while (i < dst_size - 1U && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static char upper_ascii(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static bool equal_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }

    while (*a != '\0' && *b != '\0') {
        if (upper_ascii(*a) != upper_ascii(*b)) {
            return false;
        }
        a++;
        b++;
    }

    return *a == '\0' && *b == '\0';
}

static char random_from(const char *values)
{
    size_t count = values != NULL ? strlen(values) : 0U;
    if (count == 0U) {
        return 'A';
    }
    return values[random_below((uint32_t)count)];
}

static char random_suffix_letter(void)
{
    return (char)('A' + random_below(26));
}

static void generate_suffix(char *suffix, uint8_t suffix_len)
{
    if (suffix == NULL) {
        return;
    }

    for (uint8_t i = 0; i < suffix_len; i++) {
        suffix[i] = random_suffix_letter();
    }
    suffix[suffix_len] = '\0';
}

// Real amateur radio authorities never issue these letter combinations, and a
// generated callsign is meant to be typical, so keep it out of the pool.
static bool suffix_in_blocklist(const char *suffix)
{
    static const char *const BLOCKED[] = {
        "ASS", "CUM", "FUC", "FUK", "SEX", "WTF",
    };

    if (suffix == NULL) {
        return false;
    }

    for (size_t i = 0; i < sizeof(BLOCKED) / sizeof(BLOCKED[0]); i++) {
        if (strcmp(suffix, BLOCKED[i]) == 0) {
            return true;
        }
    }
    return false;
}

// Only 3-letter suffixes are constrained (2-letter suffixes are all vanity
// grants and none of these collide). A leading 'Q' would look like a Q-code
// (QRM, QSB, ...), and SOS/PAN/TTT/XXX are Morse/voice distress and safety
// signals (Mayday, Pan-Pan, urgency, silence) that a receive-practice caller
// must never be made to send by accident.
static bool suffix_allowed(const char *suffix, uint8_t suffix_len)
{
    if (suffix == NULL || suffix_len != 3U) {
        return true;
    }

    return suffix[0] != 'Q' &&
           strcmp(suffix, "SOS") != 0 &&
           strcmp(suffix, "PAN") != 0 &&
           strcmp(suffix, "TTT") != 0 &&
           strcmp(suffix, "XXX") != 0 &&
           !suffix_in_blocklist(suffix);
}

static void generate_allowed_suffix(char *suffix, uint8_t suffix_len)
{
    for (uint8_t attempt = 0; attempt < MAX_SUFFIX_REROLLS; attempt++) {
        generate_suffix(suffix, suffix_len);
        if (suffix_allowed(suffix, suffix_len)) {
            return;
        }
    }

    copy_text(suffix, 4, suffix_len == 2U ? "AA" : "AAA");
}

// xF prefixes (AF/KF/NF/WF) are the block the FCC carves out for FEMA-related
// amateur stations; paired with an "EMA" suffix below, the callsign would read
// as one of those reserved emergency-management calls rather than an ordinary
// licensee's, so that specific combination is excluded from the game pool.
static bool prefix_is_fema_reserved_family(const char *prefix)
{
    return strcmp(prefix, "AF") == 0 ||
           strcmp(prefix, "KF") == 0 ||
           strcmp(prefix, "NF") == 0 ||
           strcmp(prefix, "WF") == 0;
}

// US-specific suffix exclusions layered on top of suffix_allowed(). Two rules,
// both about avoiding calls that read as something other than an ordinary
// licensee's:
//  - a two-letter prefix (K_/N_/W_) with an "EMA" suffix from the FEMA-
//    reserved xF family (see prefix_is_fema_reserved_family)
//  - any two-letter prefix with a suffix starting 'X': the FCC never issues
//    2x3 calls with an X-leading suffix (that pattern is reserved for special
//    event / experimental use), so it would not look like a real license
static bool us_suffix_allowed(const char *prefix, const char *suffix, uint8_t suffix_len)
{
    if (prefix == NULL || suffix == NULL) {
        return false;
    }

    if (suffix_len == 3U) {
        if (!suffix_allowed(suffix, suffix_len)) {
            return false;
        }
        if (prefix_is_fema_reserved_family(prefix) && strcmp(suffix, "EMA") == 0) {
            return false;
        }
        if (strlen(prefix) == 2U && suffix[0] == 'X') {
            return false;
        }
    }

    return true;
}

static const app_canadian_region_rule_t *select_region(void)
{
    uint32_t total = 0;
    for (size_t i = 0; i < sizeof(REGION_RULES) / sizeof(REGION_RULES[0]); i++) {
        total += REGION_RULES[i].weight;
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < sizeof(REGION_RULES) / sizeof(REGION_RULES[0]); i++) {
        if (pick < REGION_RULES[i].weight) {
            return &REGION_RULES[i];
        }
        pick -= REGION_RULES[i].weight;
    }

    return &REGION_RULES[0];
}

static const char *select_canadian_prefix(const app_canadian_region_rule_t *rule)
{
    if (rule->static_prefix != NULL) {
        return rule->static_prefix;
    }
    if (rule->va_prefix != NULL && random_below(100) < VA_PREFIX_PERCENT) {
        return rule->va_prefix;
    }
    return rule->ve_prefix;
}

// Most Canadian calls use a 3-letter suffix; a minority use an older/shorter
// 2-letter suffix. Territories with very few licensees (sparse_two_letter_pool
// — the Arctic regions in REGION_RULES) draw from a much smaller assigned
// 2-letter pool historically, so they get a higher chance of a 2-letter
// suffix than the general population.
static uint8_t select_canadian_suffix_len(const app_canadian_region_rule_t *rule)
{
    uint16_t percent = rule->sparse_two_letter_pool ?
                       SPARSE_TWO_LETTER_SUFFIX_PERCENT :
                       TWO_LETTER_SUFFIX_PERCENT;
    return random_below(100) < percent ? 2U : 3U;
}

static const app_us_district_rule_t *select_us_district(void)
{
    uint32_t total = 0;
    for (size_t i = 0; i < sizeof(US_DISTRICT_RULES) / sizeof(US_DISTRICT_RULES[0]); i++) {
        total += US_DISTRICT_RULES[i].weight;
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < sizeof(US_DISTRICT_RULES) / sizeof(US_DISTRICT_RULES[0]); i++) {
        if (pick < US_DISTRICT_RULES[i].weight) {
            return &US_DISTRICT_RULES[i];
        }
        pick -= US_DISTRICT_RULES[i].weight;
    }

    return &US_DISTRICT_RULES[0];
}

static const app_us_special_entity_rule_t *select_us_special_entity(void)
{
    if (random_below(1000) >= US_SPECIAL_ENTITY_PER_MILLE) {
        return NULL;
    }

    size_t count = sizeof(US_SPECIAL_ENTITY_RULES) / sizeof(US_SPECIAL_ENTITY_RULES[0]);
    return &US_SPECIAL_ENTITY_RULES[random_below((uint32_t)count)];
}

// Weights approximate the real distribution of US license call sign formats:
// 2x3 (e.g. KD7ABC) is what General class licensees are issued by default and
// dominates at 70%; 2x2 and 1x3 are common upgrade/reissue formats. 1x2 (e.g.
// K7A) and 2x1 are the shortest, rarest vanity formats — only available to
// Amateur Extra licensees — so together they get the remaining 5%.
static app_us_format_t select_us_format(void)
{
    uint32_t pick = random_below(100);
    if (pick < 70U) {
        return US_FORMAT_TWO_BY_THREE;
    }
    if (pick < 85U) {
        return US_FORMAT_TWO_BY_TWO;
    }
    if (pick < 95U) {
        return US_FORMAT_ONE_BY_THREE;
    }
    return random_below(2) == 0U ? US_FORMAT_ONE_BY_TWO : US_FORMAT_TWO_BY_ONE;
}

static uint8_t us_suffix_len(app_us_format_t format)
{
    switch (format) {
    case US_FORMAT_TWO_BY_THREE:
    case US_FORMAT_ONE_BY_THREE:
        return 3U;
    case US_FORMAT_TWO_BY_TWO:
    case US_FORMAT_ONE_BY_TWO:
        return 2U;
    case US_FORMAT_TWO_BY_ONE:
    default:
        return 1U;
    }
}

// K/N/W are always valid first letters for a US two-letter prefix, but 'A' is
// only available in the AA-AL block (the rest of the A-prefix range is
// allocated to other ITU member countries), so an 'A' first letter must be
// followed by a second letter no later than 'L'. The 2x3 format
// (allow_all_us_first_letters=false) skips 'A' entirely because the FCC does
// not issue that group in the 2x3 format.
static void generate_us_two_letter_prefix(char *prefix, bool allow_all_us_first_letters)
{
    char first = allow_all_us_first_letters ? random_from("AKNW") : random_from("KW");
    prefix[0] = first;
    prefix[1] = first == 'A' ? random_from("ABCDEFGHIJKL") : random_suffix_letter();
    prefix[2] = '\0';
}

static void generate_us_prefix(app_us_format_t format,
                               const app_us_special_entity_rule_t *special,
                               char *prefix)
{
    if (special != NULL) {
        copy_text(prefix, APP_CALLSIGN_PREFIX_TEXT_LEN, special->prefix);
        return;
    }

    switch (format) {
    case US_FORMAT_TWO_BY_THREE:
        generate_us_two_letter_prefix(prefix, false);
        break;
    case US_FORMAT_TWO_BY_TWO:
    case US_FORMAT_TWO_BY_ONE:
        generate_us_two_letter_prefix(prefix, true);
        break;
    case US_FORMAT_ONE_BY_THREE:
    case US_FORMAT_ONE_BY_TWO:
    default:
        prefix[0] = random_from("KNW");
        prefix[1] = '\0';
        break;
    }
}

static bool compose_plain_callsign(char *out, size_t out_size,
                                   const char *prefix, const char *suffix)
{
    size_t need;

    if (out == NULL || out_size == 0U || prefix == NULL || suffix == NULL) {
        return false;
    }

    need = strlen(prefix) + strlen(suffix) + 1U;
    if (need > out_size) {
        out[0] = '\0';
        return false;
    }

    strcpy(out, prefix);
    strcat(out, suffix);
    return true;
}

static bool compose_numbered_callsign(char *out, size_t out_size,
                                      const char *prefix, uint8_t numeral,
                                      const char *suffix)
{
    size_t prefix_len;
    size_t need;

    if (out == NULL || out_size == 0U || prefix == NULL || suffix == NULL ||
        numeral > 9U) {
        return false;
    }

    prefix_len = strlen(prefix);
    need = prefix_len + 1U + strlen(suffix) + 1U;
    if (need > out_size) {
        out[0] = '\0';
        return false;
    }

    strcpy(out, prefix);
    out[prefix_len] = (char)('0' + numeral);
    out[prefix_len + 1U] = '\0';
    strcat(out, suffix);
    return true;
}

static void trim_in_place(char *text)
{
    char *start;
    size_t len;

    if (text == NULL) {
        return;
    }

    start = text;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') {
        start++;
    }
    if (start != text) {
        memmove(text, start, strlen(start) + 1U);
    }

    len = strlen(text);
    while (len > 0U) {
        char c = text[len - 1U];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            break;
        }
        text[--len] = '\0';
    }
}

/*
 * --- Optional user-supplied prefix table (CSV) ---
 *
 * BUILTIN_ROW_PREFIX_RULES above covers a couple dozen countries. A user can
 * drop a much larger ITU/DXCC-style "country, prefix" table on the SD card
 * (see load_row_prefix_rules_from_path()) to widen the rest-of-world pool
 * without a firmware rebuild. Because such tables are copy-pasted from
 * different published sources, the loader is deliberately tolerant:
 * header_matches()/find_header_column() recognize many spellings of the
 * "country" and "prefix" columns (or fall back to column position when no
 * header is recognized — see looks_like_simple_prefix_field()), and
 * parse_csv_line() handles quoted fields. A prefix field may itself list
 * several space/comma/slash/pipe-separated allocations for one country
 * (add_csv_prefix_field() splits them), and each token may carry a trailing
 * fixed digit or an ITU-style range punctuation that normalize_prefix_token()
 * strips down to a plain prefix.
 */
static bool header_matches(const char *field, const char *name)
{
    char compact[ROW_CSV_FIELD_LEN];
    char expected[ROW_CSV_FIELD_LEN];
    size_t n = 0;

    if (field == NULL || name == NULL) {
        return false;
    }

    for (size_t i = 0; field[i] != '\0' && n < sizeof(compact) - 1U; i++) {
        char c = field[i];
        if (c == ' ' || c == '_' || c == '-' || c == '/') {
            continue;
        }
        compact[n++] = upper_ascii(c);
    }
    compact[n] = '\0';

    n = 0;
    for (size_t i = 0; name[i] != '\0' && n < sizeof(expected) - 1U; i++) {
        char c = name[i];
        if (c == ' ' || c == '_' || c == '-' || c == '/') {
            continue;
        }
        expected[n++] = upper_ascii(c);
    }
    expected[n] = '\0';

    return strcmp(compact, expected) == 0;
}

static int find_header_column(char fields[][ROW_CSV_FIELD_LEN], size_t field_count,
                              const char *const *names, size_t name_count)
{
    for (size_t i = 0; i < field_count; i++) {
        for (size_t j = 0; j < name_count; j++) {
            if (header_matches(fields[i], names[j])) {
                return (int)i;
            }
        }
    }
    return -1;
}

static size_t parse_csv_line(char *line,
                             char fields[][ROW_CSV_FIELD_LEN],
                             size_t max_fields)
{
    size_t field = 0;
    size_t out = 0;
    bool quoted = false;

    if (line == NULL || fields == NULL || max_fields == 0U) {
        return 0U;
    }

    for (size_t i = 0; line[i] != '\0' && field < max_fields; i++) {
        char c = line[i];

        if (c == '"') {
            if (quoted && line[i + 1U] == '"') {
                if (out < ROW_CSV_FIELD_LEN - 1U) {
                    fields[field][out++] = '"';
                }
                i++;
            } else {
                quoted = !quoted;
            }
            continue;
        }

        if (c == ',' && !quoted) {
            fields[field][out] = '\0';
            trim_in_place(fields[field]);
            field++;
            out = 0;
            if (field < max_fields) {
                fields[field][0] = '\0';
            }
            continue;
        }

        if (c == '\r' || c == '\n') {
            continue;
        }
        if (out < ROW_CSV_FIELD_LEN - 1U) {
            fields[field][out++] = c;
        }
    }

    if (field < max_fields) {
        fields[field][out] = '\0';
        trim_in_place(fields[field]);
        field++;
    }

    return field;
}

static bool looks_like_csv_header(char fields[][ROW_CSV_FIELD_LEN], size_t field_count)
{
    static const char *const COUNTRY_NAMES[] = {
        "country", "country name", "country entity", "countryentity",
        "country territory entity", "country / territory / entity",
        "entity", "entity name", "dxcc", "name",
    };
    static const char *const PREFIX_NAMES[] = {
        "prefix", "prefixes", "itu prefix", "itu prefixes",
        "callsign prefix", "call sign prefix", "block", "allocation",
        "itu allocation", "prefix allocation", "prefix block",
    };

    return find_header_column(fields, field_count, COUNTRY_NAMES,
                              sizeof(COUNTRY_NAMES) / sizeof(COUNTRY_NAMES[0])) >= 0 &&
           find_header_column(fields, field_count, PREFIX_NAMES,
                              sizeof(PREFIX_NAMES) / sizeof(PREFIX_NAMES[0])) >= 0;
}

static bool looks_like_simple_prefix_field(const char *field)
{
    size_t len = 0;
    bool has_letter = false;

    if (field == NULL || field[0] == '\0') {
        return false;
    }

    for (size_t i = 0; field[i] != '\0'; i++) {
        char c = field[i];
        if (c == ' ' || c == '\t') {
            continue;
        }
        if (!isalnum((unsigned char)c)) {
            return false;
        }
        if (isalpha((unsigned char)c)) {
            has_letter = true;
        }
        len++;
    }

    return has_letter && len > 0U && len <= 3U;
}

static bool add_row_prefix_rule(const char *country, const char *prefix,
                                int32_t fixed_numeral, uint32_t weight)
{
    app_loaded_prefix_rule_t *rule;

    if (s_row_prefix_rules == NULL || country == NULL || prefix == NULL ||
        country[0] == '\0' || prefix[0] == '\0' || weight == 0U ||
        strlen(prefix) + 1U > APP_CALLSIGN_PREFIX_TEXT_LEN ||
        fixed_numeral < -1 || fixed_numeral > 9 ||
        s_row_prefix_rule_count >= MAX_ROW_PREFIX_RULES) {
        return false;
    }

    rule = &s_row_prefix_rules[s_row_prefix_rule_count++];
    copy_text(rule->country, sizeof(rule->country), country);
    copy_text(rule->prefix, sizeof(rule->prefix), prefix);
    rule->fixed_numeral = (int8_t)fixed_numeral;
    rule->weight = (uint16_t)(weight > UINT16_MAX ? UINT16_MAX : weight);
    return true;
}

// Reduces one raw CSV prefix token to a plain alphabetic prefix plus an
// optional trailing fixed digit. Published ITU/DXCC tables often write an
// allocation as a range ("3DA0-3DA9") or use a Unicode en-dash for that same
// range ("3DA0" then dash "3DA9", encoded as 0xE2 0x80 0x93 in UTF-8) - this
// stops at the first '-' or at that dash's lead byte (0xE2) so only the first
// (representative) prefix of the range is kept, never a garbled tail.
static void normalize_prefix_token(const char *token, char *prefix, size_t prefix_size,
                                   int32_t default_fixed_numeral,
                                   int32_t *fixed_numeral)
{
    char compact[12];
    size_t n = 0;

    if (prefix == NULL || prefix_size == 0U || fixed_numeral == NULL) {
        return;
    }

    prefix[0] = '\0';
    *fixed_numeral = default_fixed_numeral;
    if (token == NULL) {
        return;
    }

    for (size_t i = 0; token[i] != '\0' && n < sizeof(compact) - 1U; i++) {
        unsigned char uc = (unsigned char)token[i];
        char c = token[i];
        if (c == '-' || uc == 0xE2U) {
            break;
        }
        if (isalnum(uc)) {
            compact[n++] = upper_ascii(c);
        }
    }
    compact[n] = '\0';

    if (n == 0U) {
        return;
    }

    if (n > 1U && compact[n - 1U] >= '0' && compact[n - 1U] <= '9') {
        *fixed_numeral = compact[n - 1U] - '0';
        compact[--n] = '\0';
    }

    if (n + 1U > prefix_size) {
        return;
    }
    copy_text(prefix, prefix_size, compact);
}

static void add_csv_prefix_field(const char *country, const char *prefix_field,
                                 int32_t fixed_numeral, uint32_t weight)
{
    char token[ROW_CSV_FIELD_LEN];
    size_t token_len = 0;

    if (country == NULL || prefix_field == NULL) {
        return;
    }

    for (size_t i = 0;; i++) {
        char c = prefix_field[i];
        bool separator = c == '\0' || c == ';' || c == '|' || c == '/' ||
                         c == ',' || c == ' ' || c == '\t';

        if (separator) {
            if (token_len > 0U) {
                char prefix[APP_CALLSIGN_PREFIX_TEXT_LEN];
                int32_t parsed_fixed = fixed_numeral;
                token[token_len] = '\0';
                normalize_prefix_token(token, prefix, sizeof(prefix),
                                       fixed_numeral, &parsed_fixed);
                (void)add_row_prefix_rule(country, prefix, parsed_fixed, weight);
                token_len = 0;
            }
            if (c == '\0') {
                break;
            }
            continue;
        }

        if (token_len < sizeof(token) - 1U) {
            token[token_len++] = c;
        }
    }
}

static void clear_row_prefix_rules(void)
{
    s_row_prefix_rule_count = 0;
    if (s_row_prefix_rules != NULL) {
        memset(s_row_prefix_rules, 0, sizeof(s_row_prefix_rules[0]) * MAX_ROW_PREFIX_RULES);
    }
}

static esp_err_t ensure_row_prefix_storage(void)
{
    if (s_row_prefix_rules != NULL) {
        return ESP_OK;
    }

    s_row_prefix_rules = (app_loaded_prefix_rule_t *)heap_caps_calloc(
        MAX_ROW_PREFIX_RULES, sizeof(s_row_prefix_rules[0]),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_row_prefix_rules == NULL) {
        s_row_prefix_rules = (app_loaded_prefix_rule_t *)heap_caps_calloc(
            MAX_ROW_PREFIX_RULES, sizeof(s_row_prefix_rules[0]), MALLOC_CAP_8BIT);
    }
    if (s_row_prefix_rules == NULL) {
        ESP_LOGE(TAG, "No RAM for callsign prefix table (%u rules)",
                 (unsigned)MAX_ROW_PREFIX_RULES);
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

static esp_err_t load_builtin_row_prefix_rules(void)
{
    ESP_RETURN_ON_ERROR(ensure_row_prefix_storage(), TAG, "prefix table alloc failed");

    clear_row_prefix_rules();
    for (size_t i = 0; i < sizeof(BUILTIN_ROW_PREFIX_RULES) / sizeof(BUILTIN_ROW_PREFIX_RULES[0]); i++) {
        (void)add_row_prefix_rule(BUILTIN_ROW_PREFIX_RULES[i].country,
                                  BUILTIN_ROW_PREFIX_RULES[i].prefix,
                                  BUILTIN_ROW_PREFIX_RULES[i].fixed_numeral,
                                  BUILTIN_ROW_PREFIX_RULES[i].weight);
    }
    copy_text(s_row_prefix_source, sizeof(s_row_prefix_source), "built-in defaults");
    return s_row_prefix_rule_count > 0U ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static bool read_csv_line(FILE *file, char *line, size_t line_size)
{
    size_t len = 0;
    int ch;

    if (file == NULL || line == NULL || line_size == 0U) {
        return false;
    }

    while ((ch = fgetc(file)) != EOF) {
        char c = (char)ch;
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            if (len == 0U) {
                continue;
            }
            break;
        }
        if (len < line_size - 1U) {
            line[len++] = c;
        }
    }

    line[len] = '\0';
    return len > 0U;
}

// Countries already carrying their own dedicated weighted treatment
// elsewhere (GLOBAL_ENTITY_RULES, plus the US/Canada-specific generators).
// select_rest_of_world_rule() excludes these from the "Other DXCC" pool
// pulled from a loaded CSV, so a large imported DXCC table does not
// double-count them: once at their deliberately-tuned weight in
// GLOBAL_ENTITY_RULES, and again at whatever share the raw CSV happens to
// give them. If excluding leaves the pool empty (e.g. the built-in table,
// which is nothing but high-weight countries), the exclusion is dropped so
// rest-of-world generation still has candidates to pick from.
static bool country_is_high_weight_country(const char *country)
{
    static const char *const HIGH_WEIGHT[] = {
        "USA", "United States", "United States of America",
        "Canada", "Canada (Newfoundland)",
        "Japan", "Thailand", "China", "People's Republic of China", "Taiwan",
        "United Kingdom", "United Kingdom (Overseas territories)", "UK", "Great Britain",
        "England", "Wales", "Scotland", "Northern Ireland",
        "Spain", "Indonesia", "Brazil", "Russia", "Russian Federation",
        "European Russia", "Asiatic Russia",
        "Italy", "Ukraine", "Argentina", "India", "Australia", "France",
        "France (Overseas territories)", "Poland", "Netherlands", "Sweden",
        "Czech Republic", "Finland", "New Zealand", "South Africa", "Belgium",
        "Switzerland", "Norway", "Austria", "Chile", "Denmark", "Portugal",
        "Colombia", "Venezuela", "Mexico", "Hungary", "Greece", "Ireland",
    };

    if (country == NULL) {
        return false;
    }

    for (size_t i = 0; i < sizeof(HIGH_WEIGHT) / sizeof(HIGH_WEIGHT[0]); i++) {
        if (equal_ci(country, HIGH_WEIGHT[i])) {
            return true;
        }
    }
    return false;
}

static bool prefix_country_matches(const char *rule_country, const char *requested)
{
    if (rule_country == NULL || requested == NULL) {
        return false;
    }
    if (equal_ci(rule_country, requested)) {
        return true;
    }
    if (equal_ci(requested, "China")) {
        return equal_ci(rule_country, "People's Republic of China");
    }
    if (equal_ci(requested, "France")) {
        return equal_ci(rule_country, "France (Overseas territories)");
    }
    if (equal_ci(requested, "European Russia") || equal_ci(requested, "Asiatic Russia")) {
        return equal_ci(rule_country, "Russia") || equal_ci(rule_country, "Russian Federation");
    }
    if (equal_ci(requested, "Republic of Korea")) {
        return equal_ci(rule_country, "South Korea");
    }
    if (equal_ci(requested, "DPR of Korea")) {
        return equal_ci(rule_country, "North Korea");
    }
    if (equal_ci(requested, "Kingdom of Eswatini")) {
        return equal_ci(rule_country, "Swaziland");
    }
    if (equal_ci(requested, "Dem. Rep. of the Congo")) {
        return equal_ci(rule_country, "Democratic Republic of the Congo");
    }
    if (equal_ci(requested, "Republic of the Congo")) {
        return equal_ci(rule_country, "Congo");
    }
    if (equal_ci(requested, "West Malaysia") || equal_ci(requested, "East Malaysia")) {
        return equal_ci(rule_country, "Malaysia");
    }
    return false;
}

static esp_err_t load_row_prefix_rules_from_path(const char *path)
{
    FILE *file;
    char line[ROW_CSV_LINE_LEN];
    char fields[ROW_CSV_MAX_FIELDS][ROW_CSV_FIELD_LEN];
    int country_col = -1;
    int prefix_col = -1;
    int fixed_col = -1;
    int weight_col = -1;
    bool header_seen = false;

    static const char *const COUNTRY_NAMES[] = {
        "country", "country name", "country entity", "countryentity",
        "country territory entity", "country / territory / entity",
        "entity", "entity name", "dxcc", "name",
    };
    static const char *const PREFIX_NAMES[] = {
        "prefix", "prefixes", "itu prefix", "itu prefixes",
        "callsign prefix", "call sign prefix", "block", "allocation",
        "itu allocation", "prefix allocation", "prefix block",
    };
    static const char *const FIXED_NAMES[] = {
        "fixedNumeral", "fixed numeral", "fixed number", "numeral", "number",
    };
    static const char *const WEIGHT_NAMES[] = {
        "weight", "probability", "share",
    };

    if (path == NULL || path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    ESP_RETURN_ON_ERROR(ensure_row_prefix_storage(), TAG, "prefix table alloc failed");

    file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    clear_row_prefix_rules();
    while (read_csv_line(file, line, sizeof(line))) {
        size_t field_count;
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }

        field_count = parse_csv_line(line, fields, ROW_CSV_MAX_FIELDS);
        if (field_count == 0U) {
            continue;
        }

        if (!header_seen) {
            if (looks_like_csv_header(fields, field_count)) {
                country_col = find_header_column(fields, field_count, COUNTRY_NAMES,
                                                 sizeof(COUNTRY_NAMES) / sizeof(COUNTRY_NAMES[0]));
                prefix_col = find_header_column(fields, field_count, PREFIX_NAMES,
                                                sizeof(PREFIX_NAMES) / sizeof(PREFIX_NAMES[0]));
                fixed_col = find_header_column(fields, field_count, FIXED_NAMES,
                                               sizeof(FIXED_NAMES) / sizeof(FIXED_NAMES[0]));
                weight_col = find_header_column(fields, field_count, WEIGHT_NAMES,
                                                sizeof(WEIGHT_NAMES) / sizeof(WEIGHT_NAMES[0]));
                header_seen = true;
                continue;
            }

            bool prefix_first = field_count > 1U &&
                                looks_like_simple_prefix_field(fields[0]) &&
                                !looks_like_simple_prefix_field(fields[1]);
            if (prefix_first) {
                prefix_col = 0;
                country_col = 1;
                fixed_col = -1;
                weight_col = field_count > 2U ? 2 : -1;
            } else {
                country_col = 0;
                prefix_col = field_count > 1U ? 1 : -1;
                fixed_col = field_count > 2U ? 2 : -1;
                weight_col = field_count > 3U ? 3 : -1;
            }
            header_seen = true;
        }

        if (country_col < 0 || prefix_col < 0 ||
            (size_t)country_col >= field_count || (size_t)prefix_col >= field_count) {
            continue;
        }

        int32_t fixed_numeral = -1;
        uint32_t weight = 1;
        if (fixed_col >= 0 && (size_t)fixed_col < field_count &&
            fields[fixed_col][0] != '\0') {
            fixed_numeral = strtol(fields[fixed_col], NULL, 10);
        }
        if (weight_col >= 0 && (size_t)weight_col < field_count &&
            fields[weight_col][0] != '\0') {
            long parsed = strtol(fields[weight_col], NULL, 10);
            if (parsed > 0) {
                weight = (uint32_t)parsed;
            }
        }

        add_csv_prefix_field(fields[country_col], fields[prefix_col],
                             fixed_numeral, weight);
    }

    fclose(file);

    if (s_row_prefix_rule_count == 0U) {
        ESP_LOGW(TAG, "No usable callsign prefix rules in %s", path);
        return ESP_ERR_NOT_FOUND;
    }

    copy_text(s_row_prefix_source, sizeof(s_row_prefix_source), path);
    ESP_LOGI(TAG, "Loaded %u callsign prefix rules from %s",
             (unsigned)s_row_prefix_rule_count, path);
    return ESP_OK;
}

static esp_err_t ensure_row_prefix_rules_loaded(void)
{
    esp_err_t ret;

    if (s_row_prefix_rule_count > 0U) {
        return ESP_OK;
    }

    ret = app_callsigns_init();
    if (ret == ESP_OK || s_row_prefix_rule_count > 0U) {
        return ESP_OK;
    }

    return ret;
}

static uint8_t select_international_suffix_len(void)
{
    return random_below(100) < INTERNATIONAL_TWO_LETTER_SUFFIX_PERCENT ? 2U : 3U;
}

static void fill_common(app_callsign_t *out, app_callsign_source_t source,
                        const char *country, const char *prefix,
                        uint8_t numeral, uint8_t suffix_len)
{
    memset(out, 0, sizeof(*out));
    out->source = source;
    out->numeral = numeral;
    out->suffix_len = suffix_len;
    copy_text(out->country, sizeof(out->country), country);
    copy_text(out->prefix, sizeof(out->prefix), prefix);
}

static esp_err_t fill_international_call(app_callsign_t *out,
                                         const char *country,
                                         const char *prefix,
                                         int8_t fixed_numeral)
{
    uint8_t suffix_len;
    uint8_t numeral;
    char suffix[4];

    if (out == NULL || country == NULL || prefix == NULL ||
        strlen(prefix) + 1U > APP_CALLSIGN_PREFIX_TEXT_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    suffix_len = select_international_suffix_len();
    numeral = fixed_numeral >= 0 ? (uint8_t)fixed_numeral : (uint8_t)random_below(10);
    generate_allowed_suffix(suffix, suffix_len);
    fill_common(out, APP_CALLSIGN_SOURCE_INTERNATIONAL, country, prefix, numeral, suffix_len);

    return compose_numbered_callsign(out->text, sizeof(out->text), prefix, numeral, suffix) ?
           ESP_OK : ESP_ERR_INVALID_SIZE;
}

static const app_weighted_country_rule_t *select_global_entity(void)
{
    uint32_t total = 0;
    for (size_t i = 0; i < sizeof(GLOBAL_ENTITY_RULES) / sizeof(GLOBAL_ENTITY_RULES[0]); i++) {
        total += GLOBAL_ENTITY_RULES[i].weight;
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < sizeof(GLOBAL_ENTITY_RULES) / sizeof(GLOBAL_ENTITY_RULES[0]); i++) {
        if (pick < GLOBAL_ENTITY_RULES[i].weight) {
            return &GLOBAL_ENTITY_RULES[i];
        }
        pick -= GLOBAL_ENTITY_RULES[i].weight;
    }
    return &GLOBAL_ENTITY_RULES[0];
}

static esp_err_t generate_japan_callsign(app_callsign_t *out)
{
    char prefix[APP_CALLSIGN_PREFIX_TEXT_LEN];
    if (random_below(100) < 80U) {
        prefix[0] = 'J';
        prefix[1] = (char)('A' + random_below(19));
        prefix[2] = '\0';
    } else {
        prefix[0] = random_from("78");
        prefix[1] = random_from("JKLMN");
        prefix[2] = '\0';
    }
    return fill_international_call(out, "Japan", prefix, -1);
}

static esp_err_t generate_china_callsign(app_callsign_t *out)
{
    uint32_t pick = random_below(100);
    const char *prefix = "BG";
    if (pick < 45U) {
        prefix = "BG";
    } else if (pick < 80U) {
        prefix = "BH";
    } else if (pick < 90U) {
        prefix = "BD";
    } else if (pick < 95U) {
        prefix = "BA";
    } else {
        prefix = "BI";
    }
    return fill_international_call(out, "China", prefix, -1);
}

static esp_err_t generate_thailand_callsign(app_callsign_t *out)
{
    return fill_international_call(out, "Thailand",
                                   random_below(100) < 85U ? "HS" : "E2", -1);
}

static esp_err_t generate_taiwan_callsign(app_callsign_t *out)
{
    static const char *const TAIWAN_PREFIXES[] = {
        "BM", "BN", "BO", "BP", "BQ", "BU", "BV", "BW", "BX",
    };
    return fill_international_call(out, "Taiwan",
                                   TAIWAN_PREFIXES[random_below(sizeof(TAIWAN_PREFIXES) /
                                                                sizeof(TAIWAN_PREFIXES[0]))],
                                   -1);
}

static esp_err_t fill_from_weighted_prefix_rules(app_callsign_t *out,
                                                 const char *country,
                                                 const app_static_prefix_rule_t *rules,
                                                 size_t rule_count)
{
    uint32_t total = 0;

    for (size_t i = 0; i < rule_count; i++) {
        total += rules[i].weight;
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < rule_count; i++) {
        if (pick < rules[i].weight) {
            return fill_international_call(out, country,
                                           rules[i].prefix,
                                           rules[i].fixed_numeral);
        }
        pick -= rules[i].weight;
    }

    return ESP_ERR_NOT_FOUND;
}

static esp_err_t generate_uk_callsign(app_callsign_t *out, const char *display_country)
{
    static const app_static_prefix_rule_t ENGLAND_PREFIX_RULES[] = {
        { "England", "M",  -1, 45 },
        { "England", "G",  -1, 35 },
        { "England", "2E",  0, 20 },
    };
    static const app_static_prefix_rule_t SCOTLAND_PREFIX_RULES[] = {
        { "Scotland", "GM", -1, 50 },
        { "Scotland", "MM", -1, 40 },
        { "Scotland", "2M",  0, 10 },
    };
    static const app_static_prefix_rule_t WALES_PREFIX_RULES[] = {
        { "Wales", "GW", -1, 50 },
        { "Wales", "MW", -1, 40 },
        { "Wales", "2W",  0, 10 },
    };
    static const app_static_prefix_rule_t NORTHERN_IRELAND_PREFIX_RULES[] = {
        { "Northern Ireland", "GI", -1, 50 },
        { "Northern Ireland", "MI", -1, 40 },
        { "Northern Ireland", "2I",  0, 10 },
    };
    static const app_static_prefix_rule_t UK_PREFIX_RULES[] = {
        { "United Kingdom", "M",  -1, 35 },
        { "United Kingdom", "G",  -1, 25 },
        { "United Kingdom", "2E",  0, 10 },
        { "United Kingdom", "GM", -1,  6 },
        { "United Kingdom", "MM", -1,  6 },
        { "United Kingdom", "GW", -1,  4 },
        { "United Kingdom", "MW", -1,  4 },
        { "United Kingdom", "GI", -1,  2 },
        { "United Kingdom", "MI", -1,  2 },
        { "United Kingdom", "GD", -1,  2 },
        { "United Kingdom", "MD", -1,  2 },
        { "United Kingdom", "GU", -1,  1 },
        { "United Kingdom", "MU", -1,  1 },
    };

    if (equal_ci(display_country, "England")) {
        return fill_from_weighted_prefix_rules(out, "England", ENGLAND_PREFIX_RULES,
                                               sizeof(ENGLAND_PREFIX_RULES) / sizeof(ENGLAND_PREFIX_RULES[0]));
    }
    if (equal_ci(display_country, "Scotland")) {
        return fill_from_weighted_prefix_rules(out, "Scotland", SCOTLAND_PREFIX_RULES,
                                               sizeof(SCOTLAND_PREFIX_RULES) / sizeof(SCOTLAND_PREFIX_RULES[0]));
    }
    if (equal_ci(display_country, "Wales")) {
        return fill_from_weighted_prefix_rules(out, "Wales", WALES_PREFIX_RULES,
                                               sizeof(WALES_PREFIX_RULES) / sizeof(WALES_PREFIX_RULES[0]));
    }
    if (equal_ci(display_country, "Northern Ireland")) {
        return fill_from_weighted_prefix_rules(out, "Northern Ireland", NORTHERN_IRELAND_PREFIX_RULES,
                                               sizeof(NORTHERN_IRELAND_PREFIX_RULES) / sizeof(NORTHERN_IRELAND_PREFIX_RULES[0]));
    }

    return fill_from_weighted_prefix_rules(out, "United Kingdom", UK_PREFIX_RULES,
                                           sizeof(UK_PREFIX_RULES) / sizeof(UK_PREFIX_RULES[0]));
}

static const app_loaded_prefix_rule_t *select_rest_of_world_rule(void)
{
    uint32_t total = 0;
    bool exclude_high_weight = true;

    (void)ensure_row_prefix_rules_loaded();
    for (size_t i = 0; i < s_row_prefix_rule_count; i++) {
        if (!country_is_high_weight_country(s_row_prefix_rules[i].country)) {
            total += s_row_prefix_rules[i].weight;
        }
    }

    if (total == 0U) {
        exclude_high_weight = false;
        for (size_t i = 0; i < s_row_prefix_rule_count; i++) {
            total += s_row_prefix_rules[i].weight;
        }
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < s_row_prefix_rule_count; i++) {
        if (exclude_high_weight && country_is_high_weight_country(s_row_prefix_rules[i].country)) {
            continue;
        }
        if (pick < s_row_prefix_rules[i].weight) {
            return &s_row_prefix_rules[i];
        }
        pick -= s_row_prefix_rules[i].weight;
    }

    return s_row_prefix_rule_count > 0U ? &s_row_prefix_rules[0] : NULL;
}

static esp_err_t generate_rest_of_world_callsign(app_callsign_t *out)
{
    const app_loaded_prefix_rule_t *rule = select_rest_of_world_rule();
    if (rule == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    return fill_international_call(out, rule->country, rule->prefix, rule->fixed_numeral);
}

static bool select_country_prefix_rule(const app_weighted_country_rule_t *country,
                                       app_loaded_prefix_rule_t *out)
{
    uint32_t total = 0;

    if (country == NULL || country->prefix_country == NULL || out == NULL) {
        return false;
    }
    (void)ensure_row_prefix_rules_loaded();

    for (size_t i = 0; i < s_row_prefix_rule_count; i++) {
        if (prefix_country_matches(s_row_prefix_rules[i].country, country->prefix_country)) {
            total += s_row_prefix_rules[i].weight;
        }
    }
    if (total == 0U) {
        return false;
    }

    uint32_t pick = random_below(total);
    for (size_t i = 0; i < s_row_prefix_rule_count; i++) {
        if (!prefix_country_matches(s_row_prefix_rules[i].country, country->prefix_country)) {
            continue;
        }
        if (pick < s_row_prefix_rules[i].weight) {
            *out = s_row_prefix_rules[i];
            return true;
        }
        pick -= s_row_prefix_rules[i].weight;
    }
    return false;
}

static esp_err_t generate_weighted_country_callsign(app_callsign_t *out,
                                                    const app_weighted_country_rule_t *country)
{
    app_loaded_prefix_rule_t prefix_rule;

    if (equal_ci(country->name, "Taiwan")) {
        return generate_taiwan_callsign(out);
    }
    if (!select_country_prefix_rule(country, &prefix_rule)) {
        return generate_rest_of_world_callsign(out);
    }

    return fill_international_call(out, country->name,
                                   prefix_rule.prefix,
                                   prefix_rule.fixed_numeral);
}

esp_err_t app_callsigns_init(void)
{
    static const char *const SEARCH_PATHS[] = {
        "/spiflash/callsign-countries.csv",
        "/sdcard/callsign-countries.csv",
    };
    esp_err_t last_ret = ESP_ERR_NOT_FOUND;

    if (s_init_attempted && s_row_prefix_rule_count > 0U) {
        return ESP_OK;
    }
    s_init_attempted = true;

    for (size_t i = 0; i < sizeof(SEARCH_PATHS) / sizeof(SEARCH_PATHS[0]); i++) {
        last_ret = load_row_prefix_rules_from_path(SEARCH_PATHS[i]);
        if (last_ret == ESP_OK) {
            return ESP_OK;
        }
    }

    last_ret = load_builtin_row_prefix_rules();
    if (last_ret == ESP_OK) {
        ESP_LOGW(TAG, "Using %u built-in callsign prefix rules; CSV not found",
                 (unsigned)s_row_prefix_rule_count);
    }
    return last_ret;
}

esp_err_t app_callsigns_generate_canadian(app_callsign_t *out)
{
    const app_canadian_region_rule_t *region;
    const char *prefix;
    uint8_t suffix_len;
    char suffix[4];
    char country[APP_CALLSIGN_COUNTRY_TEXT_LEN];

    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    region = select_region();
    prefix = select_canadian_prefix(region);
    suffix_len = select_canadian_suffix_len(region);
    generate_allowed_suffix(suffix, suffix_len);

    snprintf(country, sizeof(country), "Canada, %s", region->name);
    fill_common(out, APP_CALLSIGN_SOURCE_CANADA, country, prefix, 0, suffix_len);

    return compose_plain_callsign(out->text, sizeof(out->text), prefix, suffix) ?
           ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t app_callsigns_generate_us(app_callsign_t *out)
{
    const app_us_special_entity_rule_t *special;
    const app_us_district_rule_t *district;
    app_us_format_t format;
    uint8_t suffix_len;
    uint8_t numeral;
    char prefix[APP_CALLSIGN_PREFIX_TEXT_LEN];
    char suffix[4];
    char country[APP_CALLSIGN_COUNTRY_TEXT_LEN];

    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    special = select_us_special_entity();
    district = select_us_district();
    format = select_us_format();
    suffix_len = us_suffix_len(format);
    numeral = special != NULL ? special->district : district->district;

    generate_us_prefix(format, special, prefix);
    for (uint8_t attempt = 0; attempt < MAX_SUFFIX_REROLLS; attempt++) {
        generate_suffix(suffix, suffix_len);
        if (us_suffix_allowed(prefix, suffix, suffix_len)) {
            break;
        }
    }
    if (!us_suffix_allowed(prefix, suffix, suffix_len)) {
        copy_text(suffix, sizeof(suffix),
                  suffix_len == 1U ? "A" : (suffix_len == 2U ? "AA" : "AAA"));
    }

    snprintf(country, sizeof(country), "USA, %s", special != NULL ? special->name : district->name);
    fill_common(out, APP_CALLSIGN_SOURCE_US, country, prefix, numeral, suffix_len);

    return compose_numbered_callsign(out->text, sizeof(out->text), prefix, numeral, suffix) ?
           ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t app_callsigns_generate_international(app_callsign_t *out)
{
    const app_weighted_country_rule_t *entity;

    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    ESP_RETURN_ON_ERROR(ensure_row_prefix_rules_loaded(), TAG, "callsign table not loaded");

    entity = select_global_entity();
    switch (entity->entity) {
    case INTL_ENTITY_JAPAN:
        return generate_japan_callsign(out);
    case INTL_ENTITY_CHINA:
        return generate_china_callsign(out);
    case INTL_ENTITY_THAILAND:
        return generate_thailand_callsign(out);
    case INTL_ENTITY_UNITED_KINGDOM:
        return generate_uk_callsign(out, entity->name);
    case INTL_ENTITY_WEIGHTED_COUNTRY:
        return generate_weighted_country_callsign(out, entity);
    case INTL_ENTITY_REST_OF_WORLD:
    default:
        return generate_rest_of_world_callsign(out);
    }
}

esp_err_t app_callsigns_generate(const app_callsign_options_t *options,
                                 app_callsign_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    app_callsign_source_t source;
    ESP_RETURN_ON_ERROR(app_callsigns_select_source(options,
                                                    (uint8_t)random_below(100),
                                                    &source),
                        TAG, "invalid origin weights");
    switch (source) {
    case APP_CALLSIGN_SOURCE_US:
        return app_callsigns_generate_us(out);
    case APP_CALLSIGN_SOURCE_CANADA:
        return app_callsigns_generate_canadian(out);
    case APP_CALLSIGN_SOURCE_INTERNATIONAL:
        return app_callsigns_generate_international(out);
    default:
        return ESP_ERR_INVALID_STATE;
    }
}

size_t app_callsigns_international_rule_count(void)
{
    (void)ensure_row_prefix_rules_loaded();
    return s_row_prefix_rule_count;
}

const char *app_callsigns_international_source(void)
{
    (void)ensure_row_prefix_rules_loaded();
    return s_row_prefix_source;
}

const char *app_callsign_source_name(app_callsign_source_t source)
{
    switch (source) {
    case APP_CALLSIGN_SOURCE_US:
        return "US";
    case APP_CALLSIGN_SOURCE_CANADA:
        return "Canada";
    case APP_CALLSIGN_SOURCE_INTERNATIONAL:
        return "International";
    default:
        return "Unknown";
    }
}
