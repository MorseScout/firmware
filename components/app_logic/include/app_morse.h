#pragma once

#include "app_settings.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_MORSE_MAX_PATTERN_LEN 9
#define APP_MORSE_TOKEN_TEXT_LEN 16

typedef struct {
    char compare_char;
    char text[APP_MORSE_TOKEN_TEXT_LEN];
    bool prosign;
} app_morse_decode_result_t;

bool app_morse_decode_pattern(const char *pattern,
                              const app_prosigns_settings_t *prosigns,
                              app_morse_decode_result_t *out_result);
const char *app_morse_encode_char(char value);
/* The pattern of the token at text: a prosign written in angle brackets
 * (`<BK>`) as one character, else the single character (NULL when it has no
 * Morse). *consumed is the number of text characters the token takes. */
const char *app_morse_encode_token(const char *text, size_t *consumed);

/*
 * The closing "E E" ("dit dit", QSO Practice D34) is keyed with a short gap:
 * longer than a character gap, shorter than a word gap, at the character
 * speed. True when the space at text[index] separates a lone "E" from a
 * following lone "E".
 */
bool app_morse_is_closing_gap(const char *text, size_t index);
#define APP_MORSE_CLOSING_GAP_UNITS 4U   /* the memory keyer's gap, in dits */
const char *app_morse_encode_codepoint(uint32_t value);

#ifdef __cplusplus
}
#endif
