#include "cw_abbreviations.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "cw_abbreviations";

enum {
    CW_ABBREVIATION_MAX_ENTRIES = 160,
    CW_ABBREVIATION_TEXT_LEN = 8,
    CW_ABBREVIATION_MEANING_LEN = 48,
    CW_ABBREVIATION_CSV_LINE_LEN = 192,
};

typedef struct {
    char text[CW_ABBREVIATION_TEXT_LEN];
    char meaning[CW_ABBREVIATION_MEANING_LEN];
} cw_abbreviation_t;

static cw_abbreviation_t *s_entries;
static size_t s_entry_count;
static bool s_load_attempted;

static bool output_put(char *output, size_t capacity, size_t *used,
                       const char *text, size_t length)
{
    if (length >= capacity - *used) return false;
    memcpy(output + *used, text, length);
    *used += length;
    output[*used] = '\0';
    return true;
}

static bool csv_next_field(const char **cursor, char *output, size_t capacity)
{
    const char *p = *cursor;
    size_t used = 0;
    bool quoted = *p == '"';
    if (quoted) p++;
    while (*p != '\0') {
        if (quoted) {
            if (*p == '"') {
                if (p[1] == '"') {
                    if (used + 1U < capacity) output[used++] = '"';
                    p += 2;
                    continue;
                }
                p++;
                break;
            }
        } else if (*p == ',' || *p == '\r' || *p == '\n') {
            break;
        }
        if (used + 1U < capacity) output[used++] = *p;
        p++;
    }
    output[used] = '\0';
    while (*p == ' ' || *p == '\t') p++;
    if (*p == ',') p++;
    *cursor = p;
    return true;
}

static void trim(char *text)
{
    char *start = text;
    while (isspace((unsigned char)*start)) start++;
    if (start != text) memmove(text, start, strlen(start) + 1U);
    size_t length = strlen(text);
    while (length > 0U && isspace((unsigned char)text[length - 1U]))
        text[--length] = '\0';
}

static void keep_primary_meaning(char *meaning)
{
    char *separator = strchr(meaning, ';');
    if (separator != NULL) *separator = '\0';
    trim(meaning);
}

static esp_err_t load_csv(const char *path)
{
    FILE *file = fopen(path, "r");
    if (file == NULL) return ESP_ERR_NOT_FOUND;
    char line[CW_ABBREVIATION_CSV_LINE_LEN];
    while (fgets(line, sizeof(line), file) != NULL &&
           s_entry_count < CW_ABBREVIATION_MAX_ENTRIES) {
        const char *cursor = line;
        if ((unsigned char)cursor[0] == 0xefU &&
            (unsigned char)cursor[1] == 0xbbU &&
            (unsigned char)cursor[2] == 0xbfU) cursor += 3;
        char abbreviation[CW_ABBREVIATION_TEXT_LEN] = {0};
        char meaning[CW_ABBREVIATION_MEANING_LEN] = {0};
        (void)csv_next_field(&cursor, abbreviation, sizeof(abbreviation));
        (void)csv_next_field(&cursor, meaning, sizeof(meaning));
        trim(abbreviation);
        trim(meaning);
        if (strcasecmp(abbreviation, "abbreviation") == 0) continue;
        keep_primary_meaning(meaning);
        if (abbreviation[0] == '\0' || meaning[0] == '\0') continue;
        cw_abbreviation_t *entry = &s_entries[s_entry_count++];
        snprintf(entry->text, sizeof(entry->text), "%s", abbreviation);
        snprintf(entry->meaning, sizeof(entry->meaning), "%s", meaning);
    }
    fclose(file);
    return s_entry_count > 0U ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static void add_fallback(const char *text, const char *meaning)
{
    if (s_entry_count >= CW_ABBREVIATION_MAX_ENTRIES) return;
    cw_abbreviation_t *entry = &s_entries[s_entry_count++];
    snprintf(entry->text, sizeof(entry->text), "%s", text);
    snprintf(entry->meaning, sizeof(entry->meaning), "%s", meaning);
}

esp_err_t cw_abbreviations_init(void)
{
    if (s_load_attempted) return s_entry_count > 0U ? ESP_OK : ESP_FAIL;
    s_load_attempted = true;
    s_entries = heap_caps_calloc(CW_ABBREVIATION_MAX_ENTRIES,
                                 sizeof(s_entries[0]),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_entries == NULL) return ESP_ERR_NO_MEM;
    esp_err_t result = load_csv("/spiflash/cw_abbreviations.csv");
    if (result != ESP_OK) result = load_csv("/sdcard/cw_abbreviations.csv");
    if (result != ESP_OK) {
        add_fallback("73", "Best regards");
        add_fallback("FB", "Fine business");
        add_fallback("HR", "Here");
        add_fallback("VY", "Very");
        add_fallback("CQ", "Calling any station");
        ESP_LOGW(TAG, "CW abbreviation CSV unavailable; using fallback table");
    } else {
        ESP_LOGI(TAG, "Loaded %u CW abbreviations", (unsigned)s_entry_count);
    }
    return ESP_OK;
}

static const cw_abbreviation_t *find_entry(const char *token, size_t length)
{
    /* Lowercase "am" is grammatical in phrase lists. Uppercase "AM" is the
     * CW abbreviation for amplitude modulation and must remain available. */
    if (length == 2U && token[0] == 'a' && token[1] == 'm') return NULL;
    for (size_t i = 0; i < s_entry_count; i++) {
        if (strlen(s_entries[i].text) == length &&
            strncasecmp(s_entries[i].text, token, length) == 0)
            return &s_entries[i];
    }
    return NULL;
}

static const char *safe_spoken_override(const char *token, size_t length)
{
    /* The radio abbreviation CUM means "come".  Passing the abbreviation to
     * nano_lex selects the unintended potentially offensive word, while the
     * intended spelling selects the correct vowel.  Keep this independent of
     * the CSV so a missing or older flash image cannot regress pronunciation. */
    if (length == 3U && strncasecmp(token, "CUM", length) == 0) {
        return "Come";
    }
    return NULL;
}

static bool put_spelled_abbreviation(char *output, size_t capacity,
                                     size_t *used, const char *token,
                                     size_t length)
{
    bool digits_only = true;
    for (size_t i = 0; i < length; i++)
        digits_only &= isdigit((unsigned char)token[i]) != 0;
    if (digits_only) return output_put(output, capacity, used, token, length);
    bool emitted = false;
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)token[i];
        const char *word = NULL;
        char character[2] = {(char)toupper(ch), '\0'};
        if (ch == '/') word = "slash";
        else if (isalnum(ch)) word = character;
        else continue;
        if (emitted && !output_put(output, capacity, used, " ", 1U))
            return false;
        if (!output_put(output, capacity, used, word, strlen(word)))
            return false;
        emitted = true;
    }
    return emitted;
}

esp_err_t cw_abbreviations_format_speech(const char *input, bool explain,
                                         char *output, size_t capacity)
{
    if (input == NULL || output == NULL || capacity == 0U)
        return ESP_ERR_INVALID_ARG;
    esp_err_t init_result = cw_abbreviations_init();
    if (init_result != ESP_OK) return init_result;
    size_t used = 0;
    output[0] = '\0';
    for (size_t i = 0; input[i] != '\0';) {
        if (!isalnum((unsigned char)input[i])) {
            if (!output_put(output, capacity, &used, input + i, 1U))
                return ESP_ERR_INVALID_SIZE;
            i++;
            continue;
        }
        size_t start = i;
        while (isalnum((unsigned char)input[i]) || input[i] == '/') i++;
        size_t length = i - start;
        const char *spoken_override = safe_spoken_override(input + start,
                                                            length);
        if (spoken_override != NULL) {
            if (!output_put(output, capacity, &used, spoken_override,
                            strlen(spoken_override)))
                return ESP_ERR_INVALID_SIZE;
            continue;
        }
        const cw_abbreviation_t *entry = find_entry(input + start, length);
        if (entry == NULL) {
            if (!output_put(output, capacity, &used, input + start, length))
                return ESP_ERR_INVALID_SIZE;
            continue;
        }
        if (!put_spelled_abbreviation(output, capacity, &used,
                                      input + start, length))
            return ESP_ERR_INVALID_SIZE;
        if (explain &&
            (!output_put(output, capacity, &used, ", ", 2U) ||
             !output_put(output, capacity, &used, entry->meaning,
                         strlen(entry->meaning))))
            return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}
