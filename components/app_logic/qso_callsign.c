#include "qso_callsign.h"
#include "app_morse.h"
#include <ctype.h>
#include <string.h>

enum { MAX_CALL = QSO_CALLSIGN_LEN - 1U };

size_t qso_callsign_distance(const char *a, const char *b)
{
    size_t n = strnlen(a, MAX_CALL);
    size_t m = strnlen(b, MAX_CALL);
    size_t d[MAX_CALL + 1U][MAX_CALL + 1U];
    for (size_t i = 0; i <= n; ++i) d[i][0] = i;
    for (size_t j = 0; j <= m; ++j) d[0][j] = j;
    for (size_t i = 1; i <= n; ++i) {
        for (size_t j = 1; j <= m; ++j) {
            size_t cost = a[i - 1U] == b[j - 1U] ? 0U : 1U;
            size_t best = d[i - 1U][j] + 1U;
            if (d[i][j - 1U] + 1U < best) best = d[i][j - 1U] + 1U;
            if (d[i - 1U][j - 1U] + cost < best) best = d[i - 1U][j - 1U] + cost;
            if (i > 1U && j > 1U && a[i - 1U] == b[j - 2U] && a[i - 2U] == b[j - 1U] &&
                d[i - 2U][j - 2U] + 1U < best) {
                best = d[i - 2U][j - 2U] + 1U;
            }
            d[i][j] = best;
        }
    }
    return d[n][m];
}

bool qso_callsign_shaped(const char *text, size_t len, qso_callsign_shape_t shape)
{
    if (text == NULL || len < 3U || len > MAX_CALL) return false;
    bool digit = false;
    bool letter = false;
    for (size_t i = 0; i < len; ++i) {
        if (isdigit((unsigned char)text[i])) digit = true;
        else if (isalpha((unsigned char)text[i])) letter = true;
        else return false;
    }
    if (shape == QSO_CALLSIGN_SHAPE_COMPLETE &&
        (!isalpha((unsigned char)text[0]) || !isalpha((unsigned char)text[len - 1U]))) {
        return false;
    }
    return digit && letter;
}

bool qso_callsign_is_bust(const char *sent, const char *call)
{
    if (sent == NULL || call == NULL ||
        !qso_callsign_shaped(sent, strlen(sent), QSO_CALLSIGN_SHAPE_LOOSE)) {
        return false;
    }
    if (strcmp(sent, call) == 0 || strstr(call, sent) != NULL) return false;
    size_t limit = strlen(call) >= 5U ? 2U : 1U;
    return qso_callsign_distance(sent, call) <= limit;
}

static char decode_same_class(const char *pattern, bool digit)
{
    const char *set = digit ? "0123456789" : "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (const char *c = set; *c != '\0'; ++c) {
        const char *p = app_morse_encode_char(*c);
        if (p != NULL && strcmp(p, pattern) == 0) return *c;
    }
    return '\0';
}

/* D41: about 1 bust in 10 changes the prefix, when a plausible swap exists. */
enum { PREFIX_BUST_PERCENT = 10 };

/* The one plausible prefix bust of call (D41), or '\0' when it has none:
 * VA<->VE in Canadian areas 1-7, where both prefixes exist, and W<->A
 * opening a two-letter US prefix whose other form exists (WB7 <-> AB7, never
 * W7 -> A7). K and N are never confused. Returns the new first or second
 * character and sets *pos. */
static char prefix_swap(const char *call, size_t area, size_t *pos)
{
    char area_digit = call[area];
    if (area == 2U && call[0] == 'V' && area_digit >= '1' && area_digit <= '7' &&
        (call[1] == 'A' || call[1] == 'E')) {
        *pos = 1U;
        return call[1] == 'A' ? 'E' : 'A';
    }
    if (area == 2U && (call[0] == 'W' || call[0] == 'A') && call[1] >= 'A' && call[1] <= 'L') {
        *pos = 0U;
        return call[0] == 'W' ? 'A' : 'W';
    }
    return '\0';
}

void qso_callsign_bust(sender_rng_t *rng, const char *call, char out[QSO_CALLSIGN_LEN])
{
    size_t len = strnlen(call, MAX_CALL);
    memcpy(out, call, len);
    out[len] = '\0';
    bool have_rng = rng != NULL && rng->next != NULL;
    /* D41: split at the call area digit (the last digit). Most busts change
     * the suffix; the prefix only by a plausible swap; never the digit. */
    size_t area = len;
    for (size_t i = 0; i < len; ++i) {
        if (isdigit((unsigned char)call[i])) area = i;
    }
    size_t swap_pos = 0U;
    char swap = area < len ? prefix_swap(call, area, &swap_pos) : '\0';
    if (swap != '\0' && have_rng && rng->next(rng->ctx) % 100U < PREFIX_BUST_PERCENT) {
        out[swap_pos] = swap;
        return;
    }
    /* Every single-element variant of every suffix letter (flipped, dropped
     * or added), still a letter, as a mis-copy sounds. A call without a digit
     * or suffix falls back to all of its letters. */
    size_t first = area < len && area + 1U < len ? area + 1U : 0U;
    struct { uint8_t pos; char c; } options[MAX_CALL * 24U];
    size_t count = 0U;
    for (size_t i = first; i < len; ++i) {
        const char *pattern = app_morse_encode_char(call[i]);
        if (pattern == NULL || isdigit((unsigned char)call[i])) continue;
        size_t plen = strlen(pattern);
        char variant[APP_MORSE_MAX_PATTERN_LEN + 2U];
        for (size_t k = 0; k < plen + 3U; ++k) {
            memcpy(variant, pattern, plen + 1U);
            if (k < plen) {
                variant[k] = variant[k] == '.' ? '-' : '.';           /* flipped */
            } else if (k == plen) {
                if (plen < 2U) continue;
                variant[plen - 1U] = '\0';                              /* dropped */
            } else {
                variant[plen] = k == plen + 1U ? '.' : '-';             /* added */
                variant[plen + 1U] = '\0';
            }
            char c = decode_same_class(variant, false);
            if (c != '\0' && c != call[i] && count < sizeof(options) / sizeof(options[0])) {
                options[count].pos = (uint8_t)i;
                options[count].c = c;
                count++;
            }
        }
    }
    if (count == 0U) return;
    size_t pick = have_rng ? rng->next(rng->ctx) % count : 0U;
    out[options[pick].pos] = options[pick].c;
}
