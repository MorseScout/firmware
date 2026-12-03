#include "app_morse.h"
#include <ctype.h>
#include <string.h>

typedef struct {
    const char *pattern;
    const char *text;
    char compare_char;
    uint16_t enabled_bit;
} prosign_pattern_t;

typedef struct {
    const char *pattern;
    char value;
} char_pattern_t;

static const char *const LETTER_PATTERNS[] = {
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---",
    "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-",
    "..-", "...-", ".--", "-..-", "-.--", "--..",
};

static const char *const DIGIT_PATTERNS[] = {
    "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...",
    "---..", "----.",
};

static const char_pattern_t PUNCT_PATTERNS[] = {
    { "-.-.--", '!' },
    { ".-..-.", '"' },
    { "...-..-", '$' },
    { ".-...",  '&' },
    { ".----.", '\'' },
    { "-.--.",  '(' },
    { "-.--.-", ')' },
    { ".-.-.",  '+' },
    { "--..--", ',' },
    { "-....-", '-' },
    { ".-.-.-", '.' },
    { "-..-.",  '/' },
    { "---...", ':' },
    { "-.-.-.", ';' },
    { "-...-",  '=' },
    { "..--..", '?' },
    { ".--.-.", '@' },
    { "..--.-", '_' },
};

static const prosign_pattern_t PROSIGN_PATTERNS[] = {
    { ".-.-.",     "<AR>",  '\0', APP_PROSIGN_AR },
    { ".-...",     "<AS>",  '\0', APP_PROSIGN_AS },
    { "-...-",     "<BT>",  '\0', APP_PROSIGN_BT },
    { "-.--.",     "<KN>",  '\0', APP_PROSIGN_KN },
    { "...-.-",    "<SK>",  '\0', APP_PROSIGN_SK },
    { "-.-.-",     "<KA>",  '\0', APP_PROSIGN_KA },
    { "-.-..-..",  "<CL>",  '\0', APP_PROSIGN_CL },
    { "-...-.-",   "<BK>",  '\0', APP_PROSIGN_BK },
    { "...---...", "<SOS>", '\0', APP_PROSIGN_SOS },
};

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        src = "";
    }

    strncpy(dst, src, dst_size - 1U);
    dst[dst_size - 1U] = '\0';
}

static bool decode_prosign(const char *pattern,
                           const app_prosigns_settings_t *settings,
                           app_morse_decode_result_t *out_result)
{
    for (size_t i = 0; i < sizeof(PROSIGN_PATTERNS) / sizeof(PROSIGN_PATTERNS[0]); i++) {
        if (strcmp(pattern, PROSIGN_PATTERNS[i].pattern) == 0 &&
            (settings == NULL ||
             (settings->enabled_mask & PROSIGN_PATTERNS[i].enabled_bit) != 0U)) {
            out_result->compare_char = PROSIGN_PATTERNS[i].compare_char;
            out_result->prosign = true;
            copy_text(out_result->text, sizeof(out_result->text), PROSIGN_PATTERNS[i].text);
            return true;
        }
    }

    return false;
}

bool app_morse_decode_pattern(const char *pattern,
                              const app_prosigns_settings_t *prosigns,
                              app_morse_decode_result_t *out_result)
{
    if (pattern == NULL || pattern[0] == '\0' || out_result == NULL) {
        return false;
    }

    out_result->compare_char = '\0';
    out_result->text[0] = '\0';
    out_result->prosign = false;

    if (decode_prosign(pattern, prosigns, out_result)) {
        return true;
    }

    for (size_t i = 0; i < sizeof(LETTER_PATTERNS) / sizeof(LETTER_PATTERNS[0]); i++) {
        if (strcmp(pattern, LETTER_PATTERNS[i]) == 0) {
            out_result->compare_char = (char)('A' + i);
            out_result->text[0] = out_result->compare_char;
            out_result->text[1] = '\0';
            return true;
        }
    }

    for (size_t i = 0; i < sizeof(DIGIT_PATTERNS) / sizeof(DIGIT_PATTERNS[0]); i++) {
        if (strcmp(pattern, DIGIT_PATTERNS[i]) == 0) {
            out_result->compare_char = (char)('0' + i);
            out_result->text[0] = out_result->compare_char;
            out_result->text[1] = '\0';
            return true;
        }
    }

    for (size_t i = 0; i < sizeof(PUNCT_PATTERNS) / sizeof(PUNCT_PATTERNS[0]); i++) {
        if (strcmp(pattern, PUNCT_PATTERNS[i].pattern) == 0) {
            out_result->compare_char = PUNCT_PATTERNS[i].value;
            out_result->text[0] = out_result->compare_char;
            out_result->text[1] = '\0';
            return true;
        }
    }

    return false;
}

static bool lone_e(const char *text, size_t start, size_t end)
{
    return end == start + 1U && toupper((unsigned char)text[start]) == 'E';
}

bool app_morse_is_closing_gap(const char *text, size_t index)
{
    if (text == NULL || text[index] != ' ' || index == 0U) return false;
    size_t before = index;
    while (before > 0U && text[before - 1U] != ' ') --before;
    size_t after = index + 1U;
    while (text[after] != '\0' && text[after] != ' ') ++after;
    return lone_e(text, before, index) && lone_e(text, index + 1U, after);
}

const char *app_morse_encode_char(char value)
{
    unsigned char ch = (unsigned char)value;

    if (isalpha(ch)) {
        return LETTER_PATTERNS[toupper(ch) - 'A'];
    }

    if (isdigit(ch)) {
        return DIGIT_PATTERNS[ch - '0'];
    }

    for (size_t i = 0; i < sizeof(PUNCT_PATTERNS) / sizeof(PUNCT_PATTERNS[0]); i++) {
        if (PUNCT_PATTERNS[i].value == (char)ch) {
            return PUNCT_PATTERNS[i].pattern;
        }
    }

    return NULL;
}

const char *app_morse_encode_token(const char *text, size_t *consumed)
{
    *consumed = 1U;
    if (text == NULL || text[0] == '\0') return NULL;
    if (text[0] == '<') {
        for (size_t i = 0; i < sizeof(PROSIGN_PATTERNS) / sizeof(PROSIGN_PATTERNS[0]); i++) {
            size_t len = strlen(PROSIGN_PATTERNS[i].text);
            if (strncmp(text, PROSIGN_PATTERNS[i].text, len) == 0) {
                *consumed = len;
                return PROSIGN_PATTERNS[i].pattern;
            }
        }
    }
    return app_morse_encode_char(text[0]);
}

const char *app_morse_encode_codepoint(uint32_t value)
{
    // Treat typographic opening and closing quotation marks as the standard
    // double-quote pattern. ASCII apostrophe remains the .----. entry.
    if (value == 0x2018U || value == 0x2019U ||
        value == 0x201CU || value == 0x201DU) {
        return app_morse_encode_char('"');
    }
    if (value <= UINT8_MAX) {
        return app_morse_encode_char((char)value);
    }
    return NULL;
}
