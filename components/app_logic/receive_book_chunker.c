#include "receive_book_chunker.h"

#include <ctype.h>
#include <limits.h>
#include <stdbool.h>
#include <string.h>

enum { MAX_SENTENCE_BYTES = 510, MAX_BOUNDARIES = 192 };

typedef struct {
    size_t pos;
    int strength;
} boundary_t;

static bool continuation_byte(unsigned char c)
{
    return c == '"' || c == '\'' || c == ')' || c == ']' || c == '}';
}

static bool abbreviation_period(const char *text, size_t start, size_t dot,
                                size_t limit)
{
    size_t word = dot;
    while (word > start && isalpha((unsigned char)text[word - 1U])) word--;
    size_t letters = dot - word;
    if (letters == 1U) return true; /* Initials such as H. G. Wells. */
    static const char *const common[] = {
        "mr", "mrs", "ms", "dr", "prof", "st", "vs", "etc"
    };
    for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
        if (strlen(common[i]) != letters) continue;
        size_t j = 0;
        while (j < letters &&
               tolower((unsigned char)text[word + j]) == (unsigned char)common[i][j]) j++;
        if (j == letters) return true;
    }
    return dot > start && dot + 1U < limit &&
           isdigit((unsigned char)text[dot - 1U]) &&
           isdigit((unsigned char)text[dot + 1U]);
}

static size_t utf8_previous(const char *text, size_t start, size_t pos)
{
    if (pos <= start) return start;
    pos--;
    while (pos > start && ((unsigned char)text[pos] & 0xc0U) == 0x80U) pos--;
    return pos;
}

static size_t sentence_end(const char *text, size_t length, size_t start)
{
    size_t limit = start + MAX_SENTENCE_BYTES;
    if (limit > length) limit = length;
    for (size_t pos = start; pos < limit;) {
        unsigned char c = (unsigned char)text[pos++];
        if (c == '\n') return pos;
        if (c == '.' && abbreviation_period(text, start, pos - 1U, limit))
            continue;
        if (c == '.' || c == '!' || c == '?') {
            while (pos < limit && continuation_byte((unsigned char)text[pos])) pos++;
            while (pos + 2U < limit && (unsigned char)text[pos] == 0xe2U &&
                   (unsigned char)text[pos + 1U] == 0x80U &&
                   ((unsigned char)text[pos + 2U] == 0x9dU ||
                    (unsigned char)text[pos + 2U] == 0x99U)) pos += 3U;
            return pos;
        }
    }
    if (limit == length) return limit;
    size_t split = limit;
    while (split > start && !isspace((unsigned char)text[split - 1U])) split--;
    return split > start ? split : limit;
}

static bool word_equals(const char *text, size_t pos, size_t end,
                        const char *word)
{
    size_t length = strlen(word);
    if (pos + length > end) return false;
    for (size_t i = 0; i < length; i++)
        if (tolower((unsigned char)text[pos + i]) != (unsigned char)word[i])
            return false;
    return pos + length == end || !isalpha((unsigned char)text[pos + length]);
}

static bool begins_one_of(const char *text, size_t pos, size_t end,
                          const char *const *words, size_t count)
{
    while (pos < end && isspace((unsigned char)text[pos])) pos++;
    for (size_t i = 0; i < count; i++)
        if (word_equals(text, pos, end, words[i])) return true;
    return false;
}

static bool begins_protected_modifier(const char *text, size_t start, size_t end);

static int boundary_strength(const char *text, size_t start, size_t pos,
                             size_t sentence)
{
    static const char *const clauses[] = {
        "which", "who", "that", "because", "when", "while", "although", "if"
    };
    static const char *const prepositions[] = {
        "of", "in", "with", "from", "to", "at", "by", "for", "on", "into"
    };
    if (pos >= sentence) return 100;
    size_t previous = utf8_previous(text, start, pos);
    unsigned char c = (unsigned char)text[previous];
    if (c == ';' || c == ':') return 85;
    if (c == ',' && begins_protected_modifier(text, pos, sentence)) return 1000;
    if (c == ',' || c == '(' || c == ')') return c == ',' ? 70 : 80;
    if (c == 0x94U || c == '-') return 80; /* UTF-8 em dash ends in 0x94. */
    static const char *const conjunctions[] = {"and", "but", "or"};
    if (begins_one_of(text, pos, sentence, conjunctions,
                      sizeof(conjunctions) / sizeof(conjunctions[0]))) {
        size_t before = pos;
        while (before > start && isspace((unsigned char)text[before - 1U])) before--;
        return before > start && (text[before - 1U] == ',' ||
               text[before - 1U] == ';' || text[before - 1U] == ':') ? 60 : 5;
    }
    if (begins_one_of(text, pos, sentence, (const char *const[]){"rather"}, 1U))
        return 100;
    if (begins_one_of(text, pos, sentence, clauses,
                      sizeof(clauses) / sizeof(clauses[0]))) return 55;
    if (begins_one_of(text, pos, sentence, prepositions,
                      sizeof(prepositions) / sizeof(prepositions[0]))) return 45;
    if (begins_protected_modifier(text, pos, sentence)) return 110;
    return 5;
}

static bool begins_protected_modifier(const char *text, size_t start, size_t end)
{
    static const char *const protected_words[] = {
        "a", "an", "the", "this", "that", "these", "those", "my", "your",
        "his", "her", "its", "our", "their", "one", "two", "three",
        "four", "five", "six", "seven", "eight", "nine", "ten", "each",
        "every", "either", "neither", "some", "any", "no", "another",
        "few", "many", "several"
    };
    return begins_one_of(text, start, end, protected_words,
                         sizeof(protected_words) / sizeof(protected_words[0]));
}

static bool ends_protected_modifier(const char *text, size_t start, size_t pos)
{
    while (pos > start && isspace((unsigned char)text[pos - 1U])) pos--;
    size_t word_start = pos;
    while (word_start > start && isalpha((unsigned char)text[word_start - 1U]))
        word_start--;
    return begins_protected_modifier(text, word_start, pos);
}

static size_t previous_word_start(const char *text, size_t start, size_t *end)
{
    while (*end > start && !isalnum((unsigned char)text[*end - 1U])) (*end)--;
    size_t word_start = *end;
    while (word_start > start && isalnum((unsigned char)text[word_start - 1U]))
        word_start--;
    return word_start;
}

static bool ends_incomplete_modifier_phrase(const char *text, size_t start,
                                            size_t end)
{
    size_t last_end = end;
    size_t last_start = previous_word_start(text, start, &last_end);
    if (last_start == last_end) return false;
    size_t previous_end = last_start;
    size_t previous_start = previous_word_start(text, start, &previous_end);
    return previous_start < previous_end &&
           begins_protected_modifier(text, previous_start, previous_end);
}

static bool ends_joining_word(const char *text, size_t start, size_t end)
{
    static const char *const joining_words[] = {
        "and", "but", "or", "of", "in", "with", "from", "to", "at",
        "by", "for", "on", "into", "than"
    };
    while (end > start && !isalnum((unsigned char)text[end - 1U])) end--;
    size_t word_start = end;
    while (word_start > start && isalnum((unsigned char)text[word_start - 1U]))
        word_start--;
    return begins_one_of(text, word_start, end, joining_words,
                         sizeof(joining_words) / sizeof(joining_words[0]));
}

static bool splits_capitalized_name(const char *text, size_t start,
                                    size_t pos, size_t end)
{
    size_t left_end = pos;
    size_t left_start = previous_word_start(text, start, &left_end);
    if (left_start == left_end || !isupper((unsigned char)text[left_start]))
        return false;
    /* The pronoun I followed by a sentence-internal capital is not a name. */
    if (left_end - left_start == 1U && text[left_start] == 'I') return false;

    size_t right = pos;
    while (right < end && !isalnum((unsigned char)text[right])) right++;
    return right < end && isupper((unsigned char)text[right]);
}

static size_t word_count(const char *text, size_t start, size_t end)
{
    size_t count = 0;
    bool in_word = false;
    for (size_t pos = start; pos < end; pos++) {
        bool word = isalnum((unsigned char)text[pos]) != 0;
        if (word && !in_word) count++;
        in_word = word;
    }
    return count;
}

size_t receive_book_chunk_end(const char *text, size_t text_length,
                              size_t start, uint16_t user_wpm,
                              receive_book_chunk_duration_fn duration,
                              void *context)
{
    if (!text || !duration || start >= text_length) return start;
    size_t sentence = sentence_end(text, text_length, start);
    if (sentence <= start) return start;
    uint16_t wpm = user_wpm < RECEIVE_BOOK_CHUNK_MIN_WPM ?
                   RECEIVE_BOOK_CHUNK_MIN_WPM : user_wpm;

    boundary_t cuts[MAX_BOUNDARIES];
    size_t count = 1;
    cuts[0] = (boundary_t){start, 0};
    for (size_t pos = start + 1U; pos < sentence && count + 1U < MAX_BOUNDARIES;) {
        unsigned char c = (unsigned char)text[pos];
        if (isspace(c)) {
            while (pos < sentence && isspace((unsigned char)text[pos])) pos++;
            int strength = boundary_strength(text, start, pos, sentence);
            if (cuts[count - 1U].pos == pos) cuts[count - 1U].strength = strength;
            else cuts[count++] = (boundary_t){pos, strength};
        } else if (c == '(') {
            if (cuts[count - 1U].pos == pos) cuts[count - 1U].strength = 140;
            else cuts[count++] = (boundary_t){pos, 140};
            pos++;
        } else if (c == ')' && begins_one_of(text, pos + 1U, sentence,
                                             (const char *const[]){"and", "but", "or"},
                                             3U)) {
            pos++;
            cuts[count++] = (boundary_t){pos, 100};
        } else if (c == ';' || c == ':' || c == ',' ||
                   (c == '-' && (pos == start || pos + 1U >= sentence ||
                    !isalpha((unsigned char)text[pos - 1U]) ||
                    !isalpha((unsigned char)text[pos + 1U])))) {
            pos++;
            cuts[count++] = (boundary_t){pos,
                boundary_strength(text, start, pos, sentence)};
        } else if (c == 0xe2U && pos + 2U < sentence &&
                   (unsigned char)text[pos + 1U] == 0x80U &&
                   (unsigned char)text[pos + 2U] == 0x94U) {
            pos += 3U;
            cuts[count++] = (boundary_t){pos, 80};
        } else pos++;
    }
    if (cuts[count - 1U].pos == sentence) cuts[count - 1U].strength = 100;
    else cuts[count++] = (boundary_t){sentence, 100};

    int64_t cost[MAX_BOUNDARIES];
    size_t next_cut[MAX_BOUNDARIES];
    for (size_t i = 0; i < count; i++) { cost[i] = INT64_MAX / 4; next_cut[i] = i; }
    cost[count - 1U] = 0;
    for (size_t ri = count - 1U; ri-- > 0;) {
        for (size_t j = ri + 1U; j < count; j++) {
            size_t bytes = cuts[j].pos - cuts[ri].pos;
            uint32_t ms = duration(text, cuts[ri].pos, cuts[j].pos, wpm, context);
            bool single_word = true;
            for (size_t k = cuts[ri].pos; k < cuts[j].pos; k++)
                if (isspace((unsigned char)text[k])) { single_word = false; break; }
            if ((bytes > RECEIVE_BOOK_CHUNK_HARD_MAX_BYTES ||
                 ms > RECEIVE_BOOK_CHUNK_HARD_MAX_MS) && !single_word) break;
            int64_t deviation = (int64_t)ms - RECEIVE_BOOK_CHUNK_TARGET_MS;
            if (deviation < 0) deviation = -deviation;
            int64_t byte_deviation = (int64_t)bytes - 30;
            if (byte_deviation < 0) byte_deviation = -byte_deviation;
            int64_t candidate = cost[j] + deviation / 25 + byte_deviation * 12 -
                                cuts[j].strength * 8;
            if (ms < 12000U && j != count - 1U) candidate += (12000U - ms) / 3;
            if (j == count - 1U && ms < 9000U && ri != 0U)
                candidate += (9000U - ms);
            /* A determiner or quantity belongs with the following noun phrase.
             * Make these cuts prohibitively expensive instead of allowing a
             * strong comma or duration score to win ("an | argumentative",
             * "one | time"). Also keep the first two words of a determiner-led
             * phrase together with its likely noun. */
            if (j != count - 1U &&
                ends_protected_modifier(text, cuts[ri].pos, cuts[j].pos))
                candidate += 50000;
            if (j != count - 1U &&
                ends_incomplete_modifier_phrase(text, cuts[ri].pos,
                                                cuts[j].pos))
                candidate += 50000;
            if (j != count - 1U &&
                ends_joining_word(text, cuts[ri].pos, cuts[j].pos))
                candidate += 50000;
            if (j != count - 1U &&
                splits_capitalized_name(text, cuts[ri].pos, cuts[j].pos,
                                        sentence))
                candidate += 50000;
            if (j != count - 1U &&
                begins_protected_modifier(text, cuts[ri].pos, cuts[j].pos) &&
                word_count(text, cuts[ri].pos, cuts[j].pos) < 3U)
                candidate += 50000;

            /* When this decision forms the penultimate chunk, prefer two
             * similarly sized memory loads over a long chunk followed by a
             * noticeably shorter tail. */
            if (j + 1U < count && next_cut[j] == count - 1U) {
                uint32_t tail_ms = duration(text, cuts[j].pos,
                                            cuts[count - 1U].pos,
                                            wpm, context);
                int64_t imbalance = (int64_t)ms - tail_ms;
                if (imbalance < 0) imbalance = -imbalance;
                candidate += imbalance / 12;
            }
            if (candidate < cost[ri]) { cost[ri] = candidate; next_cut[ri] = j; }
        }
    }
    return next_cut[0] > 0U ? cuts[next_cut[0]].pos : sentence;
}
