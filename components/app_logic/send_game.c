#include "send_game.h"
#include "activity_worker.h"
#include "app_callsigns.h"
#include "app_morse.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "ui_events.h"
#include "ui_palette.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "send_game";

#define SEND_GAME_PROMPT_LEN          24U
#define SEND_GAME_ANSWER_LEN          96U
#define SEND_GAME_SCORED_ANSWER_LEN   160U
#define SEND_GAME_QUEUE_LEN           16U
#define SEND_GAME_PRE_SEND_GAP_MS     300U
#define SEND_GAME_ROUND_GAP_MS        500U
#define SEND_GAME_COUNTRY_DISPLAY_MS  2000U
#define SEND_GAME_INFO_DISPLAY_MS     3500U
#define SEND_GAME_RESULT_DISPLAY_MS   900U
#define SEND_GAME_GAP_MAX_DITS        6U
#define SEND_GAME_GAP_ALLOWANCE_MS    10U
#define SEND_GAME_MAX_WORDS           192U
#define SEND_GAME_WORD_TEXT_LEN       13U
#define SEND_GAME_MAX_ABBREVIATIONS   192U
#define SEND_GAME_ABBR_TEXT_LEN       8U
#define SEND_GAME_ABBR_MEANING_LEN    64U
#define SEND_GAME_MAX_Q_CODES         192U
#define SEND_GAME_Q_CODE_TEXT_LEN     8U
#define SEND_GAME_Q_CODE_MEANING_LEN  64U
#define SEND_GAME_EXCLUSION_WINDOW    8U
#define SEND_GAME_UNKNOWN_CHAR        '\x01'

static const char *const BUILTIN_WORDS[] = {
    "ABLE", "ABOUT", "ABOVE", "ACID", "ACROSS", "ACT", "ADD", "AFTER",
    "AGAIN", "AIR", "ALL", "ALSO", "AM", "AMONG", "AND", "ANIMAL",
    "ANSWER", "ANY", "ARE", "AROUND", "ASK", "AT", "BACK", "BASE",
    "BE", "BECAUSE", "BEEN", "BEFORE", "BEGAN", "BEGIN", "BELOW",
    "BEST", "BETWEEN", "BIG", "BIRD", "BLACK", "BODY", "BOOK", "BOTH",
    "BOY", "BRING", "BUILD", "BUSY", "CALL", "CAME", "CAN", "CAR",
    "CARE", "CARRY", "CHANGE", "CHECK", "CITY", "CLOSE", "CODE",
    "COME", "COMMON", "COPY", "COUNTRY", "DAY", "DIFFER", "DO", "DOG",
    "DONE", "DOWN", "EACH", "EARLY", "EARTH", "EASE", "EAST", "EAT",
    "END", "ENOUGH", "EVERY", "EXAMPLE", "EYE", "FACE", "FACT", "FALL",
    "FAR", "FAST", "FEW", "FIND", "FIRE", "FIRST", "FISH", "FOLLOW",
    "FOOD", "FORM", "FOUND", "FOUR", "FRIEND", "FROM", "GAME", "GET",
    "GIVE", "GOOD", "GREAT", "GROUP", "HAND", "HARD", "HAS", "HAVE",
    "HEAD", "HEAR", "HELP", "HERE", "HIGH", "HOME", "HOUSE", "IDEA",
    "IMPORTANT", "KEEP", "KEY", "KIND", "KNOW", "LAND", "LARGE",
    "LAST", "LEARN", "LEFT", "LETTER", "LIGHT", "LINE", "LISTEN",
    "LITTLE", "LONG", "LOOK", "MADE", "MAKE", "MAN", "MANY", "MAY",
    "MEAN", "MEN", "MIGHT", "MORE", "MOST", "MOTHER", "MOVE", "MUCH",
    "MUST", "NAME", "NEAR", "NEED", "NEVER", "NEW", "NEXT", "NIGHT",
    "NUMBER", "OFF", "OFTEN", "OLD", "ONLY", "OPEN", "OTHER", "OVER",
    "OWN", "PAGE", "PART", "PEOPLE", "PLACE", "PLANT", "PLAY", "POINT",
    "PORT", "PRACTICE", "PUT", "QUESTION", "RADIO", "READ", "RIGHT",
    "ROOM", "ROUND", "SAID", "SAME", "SAW", "SAY", "SCHOOL", "SEA",
    "SEE", "SEEM", "SEND", "SENT", "SET", "SIDE", "SIGNAL", "SMALL",
    "SOUND", "SPELL", "STILL", "STUDY", "SUCH", "TAKE", "TELL", "TEST",
    "THAN", "THAT", "THE", "THEIR", "THEM", "THEN", "THERE", "THESE",
    "THING", "THINK", "THIS", "THOSE", "TIME", "TOGETHER", "TRY",
    "TURN", "TWO", "UNDER", "UNTIL", "UP", "USE", "VERY", "WANT",
    "WATER", "WAY", "WELL", "WENT", "WERE", "WHAT", "WHEN", "WHERE",
    "WHICH", "WHILE", "WHITE", "WHO", "WHY", "WILL", "WITH", "WORD",
    "WORK", "WORLD", "WRITE", "YEAR", "YES", "YET", "YOU", "YOUNG",
};

static const char *const COPY_WORD_LIST_FILES[] = {
    "1-3_Letter_Words.txt",
    "1-4_Letter_Words.txt",
    "1-5_Letter_Words.txt",
    "1-6_Letter_Words.txt",
    "1-7_Letter_Words.txt",
    "1-8_Letter_Words.txt",
    "1-9_Letter_Words.txt",
    "2_Letter_Words.txt",
};

typedef struct {
    bool active;
    uint32_t generation;
    send_game_options_t options;
    uint16_t score;
} send_game_state_t;

typedef struct {
    char prompt[SEND_GAME_PROMPT_LEN];
    char country[APP_CALLSIGN_COUNTRY_TEXT_LEN];
} send_game_round_t;

typedef struct {
    char text[SEND_GAME_ABBR_TEXT_LEN];
    char meaning[SEND_GAME_ABBR_MEANING_LEN];
    bool common;
} send_game_abbreviation_t;

typedef struct {
    char text[SEND_GAME_Q_CODE_TEXT_LEN];
    char meaning[SEND_GAME_Q_CODE_MEANING_LEN];
    bool common;
} send_game_q_code_t;

static SemaphoreHandle_t s_lock = NULL;
static QueueHandle_t s_input_queue = NULL;
static send_game_state_t s_state = {0};
static char (*s_words)[SEND_GAME_WORD_TEXT_LEN] = NULL;
static size_t s_word_count = 0;
static bool s_words_loaded = false;
static send_game_abbreviation_t *s_abbreviations = NULL;
static size_t s_abbreviation_count = 0;
static size_t s_common_abbreviation_count = 0;
static size_t s_uncommon_abbreviation_count = 0;
static bool s_abbreviations_loaded = false;
static send_game_q_code_t *s_q_codes = NULL;
static size_t s_q_code_count = 0;
static size_t s_common_q_code_count = 0;
static size_t s_uncommon_q_code_count = 0;
static bool s_q_codes_loaded = false;
static size_t s_exclusion_ring[SEND_GAME_EXCLUSION_WINDOW];
static size_t s_exclusion_head = 0U;
static const char *mode_title(send_game_mode_t mode)
{
    switch (mode) {
    case SEND_GAME_COPY_TWO:
        return "COPY TWO";
    case SEND_GAME_COPY_WORD:
        return "COPY WORD";
    case SEND_GAME_COPY_CALL:
        return "COPY CALL";
    case SEND_GAME_COPY_ABBREVIATION:
        return "COPY ABBREVIATION";
    case SEND_GAME_COPY_Q_CODE:
        return "COPY Q-CODE";
    case SEND_GAME_COPY_ONE:
    default:
        return "COPY ONE";
    }
}

static uint32_t random_below(uint32_t max_value)
{
    if (max_value == 0U) {
        return 0;
    }

    uint32_t threshold = (uint32_t)(-max_value) % max_value;
    uint32_t value;
    do {
        value = esp_random();
    } while (value < threshold);
    return value % max_value;
}

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0U) {
        return;
    }
    if (src == NULL) {
        src = "";
    }

    size_t i = 0;
    for (; i < (dst_size - 1U) && src[i] != '\0'; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

static bool lock_state(TickType_t timeout)
{
    return s_lock != NULL && xSemaphoreTake(s_lock, timeout) == pdTRUE;
}

static void unlock_state(void)
{
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

static bool active_for_generation(uint32_t generation)
{
    bool active = false;
    if (lock_state(pdMS_TO_TICKS(20))) {
        active = s_state.active && s_state.generation == generation;
        unlock_state();
    }
    return active;
}

static uint32_t current_generation(void)
{
    uint32_t generation = 0;
    if (lock_state(pdMS_TO_TICKS(20))) {
        generation = s_state.generation;
        unlock_state();
    }
    return generation;
}

static void get_options(send_game_options_t *out_options)
{
    if (out_options == NULL) {
        return;
    }
    if (lock_state(pdMS_TO_TICKS(20))) {
        *out_options = s_state.options;
        unlock_state();
    } else {
        *out_options = (send_game_options_t) {
            .mode = SEND_GAME_COPY_ONE,
            .include_us = true,
            .include_canada = true,
            .include_international = true,
            .show_info = false,
        };
    }
}

static void flush_input_queue(void)
{
    if (s_input_queue == NULL) {
        return;
    }

    morse_input_event_t discarded;
    while (xQueueReceive(s_input_queue, &discarded, 0) == pdTRUE) {
    }
}

static void post_game_status(const send_game_round_t *round,
                             const char *answer,
                             ui_game_result_t result,
                             ui_game_phase_t phase,
                             uint16_t score,
                             bool reveal_country)
{
    app_settings_t settings;
    app_settings_get(&settings);

    send_game_options_t options;
    get_options(&options);

    ui_game_status_t status = {
        .running = send_game_active(),
        .result = result,
        .score = score,
        .wpm = settings.speed.char_wpm,
        .phase = phase,
        .focus = UI_GAME_FOCUS_NONE,
        .activity = UI_GAME_ACTIVITY_IDLE,
    };

    if (!reveal_country) {
        if (result == UI_GAME_RESULT_CORRECT) {
            status.focus = UI_GAME_FOCUS_ANSWER;
            status.activity = UI_GAME_ACTIVITY_COPY_CORRECT;
        } else if (result == UI_GAME_RESULT_WRONG) {
            status.focus = UI_GAME_FOCUS_ANSWER;
            status.activity = UI_GAME_ACTIVITY_COPY_WRONG;
        } else if (phase == UI_GAME_PHASE_SENDING) {
            status.focus = UI_GAME_FOCUS_CALL;
            status.activity = UI_GAME_ACTIVITY_COPY_SCOUT_SENDS;
        } else if (phase == UI_GAME_PHASE_ANSWERING) {
            status.focus = UI_GAME_FOCUS_ANSWER;
            status.activity = UI_GAME_ACTIVITY_COPY_USER_SENDS;
        }
    }
    copy_text(status.title,
              sizeof(status.title),
              mode_title(options.mode));

    if (round != NULL) {
        copy_text(status.prompt,
                  sizeof(status.prompt),
                  round->prompt);
        bool info_unlocked = options.show_info ||
                             options.mode == SEND_GAME_COPY_ABBREVIATION ||
                             options.mode == SEND_GAME_COPY_Q_CODE;
        if (reveal_country && info_unlocked && round->country[0] != '\0') {
            copy_text(status.info,
                      sizeof(status.info),
                      round->country);
        }
    }
    copy_text(status.answer,
              sizeof(status.answer),
              answer);

    ui_event_t event = {
        .type = UI_EVENT_GAME_STATUS,
        .data = {
            .game_status = status,
        },
    };
    (void)ui_event_post(&event);
}

static uint32_t dit_ms_for_wpm(uint8_t wpm)
{
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM) {
        wpm = APP_SETTINGS_SPEED_MIN_WPM;
    } else if (wpm > APP_SETTINGS_SPEED_MAX_WPM) {
        wpm = APP_SETTINGS_SPEED_MAX_WPM;
    }
    return 1200U / (uint32_t)wpm;
}

static uint32_t farnsworth_dit_ms(const app_speed_settings_t *speed)
{
    uint8_t wpm = speed != NULL ? speed->farnsworth_wpm : APP_SETTINGS_SPEED_DEFAULT_WPM;
    if (wpm == 0U) {
        wpm = speed != NULL ? speed->char_wpm : APP_SETTINGS_SPEED_DEFAULT_WPM;
    }
    return dit_ms_for_wpm(wpm);
}

static bool play_delay(bool tone, uint32_t duration_ms, uint32_t generation)
{
    if (!active_for_generation(generation)) {
        return false;
    }

    esp_err_t ret = tone ? morse_audio_play_tone_ms(duration_ms) :
                           morse_audio_play_silence_ms(duration_ms);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "game audio %s delay failed (%s)",
                 tone ? "tone" : "silence", esp_err_to_name(ret));
        return false;
    }

    return active_for_generation(generation);
}

static bool play_pattern(const char *pattern, uint32_t dit_ms, uint32_t generation)
{
    if (pattern == NULL || pattern[0] == '\0') {
        return false;
    }

    for (size_t i = 0; pattern[i] != '\0'; i++) {
        uint32_t units = pattern[i] == '-' ? 3U : 1U;
        if (!play_delay(true, units * dit_ms, generation)) {
            return false;
        }
        if (pattern[i + 1U] != '\0' &&
            !play_delay(false, dit_ms, generation)) {
            return false;
        }
    }

    return true;
}

static bool play_text(const char *text, uint32_t generation)
{
    app_settings_t settings;
    app_settings_get(&settings);
    uint32_t dit_ms = dit_ms_for_wpm(settings.speed.char_wpm);
    uint32_t gap_dit_ms = farnsworth_dit_ms(&settings.speed);
    uint32_t extra_word_ms =
        (uint32_t)settings.speed.extra_word_spaces * 7U * gap_dit_ms;

    if (!play_delay(false, SEND_GAME_PRE_SEND_GAP_MS, generation)) {
        return false;
    }

    for (size_t i = 0; text != NULL && text[i] != '\0'; i++) {
        if (text[i] == ' ') {
            if (!play_delay(false, (7U * gap_dit_ms) + extra_word_ms, generation)) {
                return false;
            }
            continue;
        }

        const char *pattern = app_morse_encode_char(text[i]);
        if (pattern == NULL) {
            continue;
        }

        if (!play_pattern(pattern, dit_ms, generation)) {
            return false;
        }

        if (text[i + 1U] != '\0' && text[i + 1U] != ' ' &&
            !play_delay(false, 3U * gap_dit_ms, generation)) {
            return false;
        }
    }

    return true;
}

static void play_feedback(bool correct, uint32_t generation)
{
    if (!active_for_generation(generation)) return;
    esp_err_t err = morse_audio_play_game_feedback(correct);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "%s feedback playback failed (%s)",
                 correct ? "success" : "error", esp_err_to_name(err));
    }
}

static void sleep_active(uint32_t duration_ms, uint32_t generation)
{
    uint32_t remaining = duration_ms;
    while (remaining > 0U && active_for_generation(generation)) {
        uint32_t step = remaining > 50U ? 50U : remaining;
        vTaskDelay(pdMS_TO_TICKS(step));
        remaining -= step;
    }
}

static void generate_letters(char *out, size_t out_size, size_t count)
{
    if (out == NULL || out_size == 0U) {
        return;
    }

    size_t limit = count < (out_size - 1U) ? count : (out_size - 1U);
    for (size_t i = 0; i < limit; i++) {
        out[i] = (char)('A' + random_below(26U));
    }
    out[limit] = '\0';
}

// Rejects any word containing a character with no Morse pattern (app_morse.c
// only encodes letters, digits, and a fixed punctuation set) so the game
// never prompts the trainee to send something that cannot actually be keyed.
static bool word_is_sendable(const char *word)
{
    if (word == NULL || word[0] == '\0') {
        return false;
    }
    for (const char *p = word; *p != '\0'; p++) {
        if (app_morse_encode_char(*p) == NULL) {
            return false;
        }
    }
    return true;
}

static bool add_word(const char *word)
{
    if (word == NULL || s_words == NULL ||
        s_word_count >= SEND_GAME_MAX_WORDS) {
        return false;
    }

    char clean[SEND_GAME_WORD_TEXT_LEN];
    size_t len = 0;
    for (const char *p = word; *p != '\0' && len < (sizeof(clean) - 1U); p++) {
        unsigned char ch = (unsigned char)*p;
        if (isalpha(ch) || isdigit(ch)) {
            clean[len++] = (char)toupper(ch);
        }
    }
    clean[len] = '\0';

    if (!word_is_sendable(clean)) {
        return false;
    }

    copy_text(s_words[s_word_count], sizeof(s_words[s_word_count]), clean);
    s_word_count++;
    return true;
}

static bool ensure_word_cache(void)
{
    if (s_words != NULL) {
        return true;
    }

    const size_t word_bytes = SEND_GAME_MAX_WORDS * sizeof(s_words[0]);
    s_words = heap_caps_calloc(SEND_GAME_MAX_WORDS, sizeof(s_words[0]),
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_words == NULL) {
        ESP_LOGE(TAG, "No PSRAM for Copy Word cache (%u bytes)",
                 (unsigned)word_bytes);
        return false;
    }

    ESP_LOGI(TAG, "Copy Word PSRAM cache allocated: %u bytes",
             (unsigned)word_bytes);
    return true;
}

static esp_err_t load_words_from_path(const char *path)
{
    if (!ensure_word_cache()) {
        return ESP_ERR_NO_MEM;
    }

    size_t before = s_word_count;
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    char line[80];
    while (fgets(line, sizeof(line), file) != NULL && s_word_count < SEND_GAME_MAX_WORDS) {
        char *token = line;
        while (*token != '\0') {
            while (*token != '\0' && !isalnum((unsigned char)*token)) {
                token++;
            }
            char *start = token;
            while (*token != '\0' && isalnum((unsigned char)*token)) {
                token++;
            }
            char saved = *token;
            *token = '\0';
            (void)add_word(start);
            if (saved == '\0') {
                break;
            }
            *token++ = saved;
        }
    }

    fclose(file);
    if (s_word_count == before) {
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Loaded %u Copy Word entries from %s",
             (unsigned)(s_word_count - before), path);
    return ESP_OK;
}

static esp_err_t load_words_from_lists_root(const char *root)
{
    if (root == NULL || root[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    size_t before = s_word_count;
    for (size_t i = 0; i < (sizeof(COPY_WORD_LIST_FILES) / sizeof(COPY_WORD_LIST_FILES[0])); i++) {
        if (s_word_count >= SEND_GAME_MAX_WORDS) {
            break;
        }

        char path[96];
        int written = snprintf(path, sizeof(path), "%s/%s", root, COPY_WORD_LIST_FILES[i]);
        if (written <= 0 || (size_t)written >= sizeof(path)) {
            continue;
        }
        (void)load_words_from_path(path);
    }

    return (s_word_count > before) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

// Loading order: the internal flash image (always present, ships with the
// firmware) first, then the TF card (user-replaceable without reflashing) as
// a fallback only if flash has nothing, and finally BUILTIN_WORDS (compiled
// in) if neither filesystem has list files at all — see generate_word(),
// which reads BUILTIN_WORDS directly once s_word_count stays 0 here. Loaded
// once per boot: later calls are a no-op via s_words_loaded, so a list file
// edited on the SD card takes effect only after a restart.
static void ensure_words_loaded(void)
{
    if (s_words_loaded) {
        return;
    }

    s_word_count = 0;
    if (!ensure_word_cache()) {
        s_words_loaded = true;
        return;
    }

    if (load_words_from_lists_root("/spiflash/lists") != ESP_OK &&
        load_words_from_lists_root("/sdcard/lists") != ESP_OK) {
        ESP_LOGI(TAG, "Copy Word list files not found; using %u built-in words",
                 (unsigned)(sizeof(BUILTIN_WORDS) / sizeof(BUILTIN_WORDS[0])));
    }
    s_words_loaded = true;
}

static void generate_word(char *out, size_t out_size)
{
    if (s_word_count > 0U) {
        copy_text(out, out_size, s_words[random_below((uint32_t)s_word_count)]);
        return;
    }

    for (uint8_t attempts = 0; attempts < 8U; attempts++) {
        const char *candidate =
            BUILTIN_WORDS[random_below(sizeof(BUILTIN_WORDS) / sizeof(BUILTIN_WORDS[0]))];
        if (word_is_sendable(candidate)) {
            copy_text(out, out_size, candidate);
            return;
        }
    }

    generate_letters(out, out_size, 1U);
}

static const char *skip_utf8_bom(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    if (p != NULL && p[0] == 0xEFU && p[1] == 0xBBU && p[2] == 0xBFU) {
        return text + 3;
    }
    return text;
}

static bool csv_next_field(const char **cursor, char *out, size_t out_size)
{
    if (cursor == NULL || *cursor == NULL || out == NULL || out_size == 0U) {
        return false;
    }

    const char *p = *cursor;
    size_t used = 0;
    bool quoted = false;

    if (*p == '"') {
        quoted = true;
        p++;
    }

    while (*p != '\0') {
        char ch = *p;
        if (quoted) {
            if (ch == '"') {
                if (p[1] == '"') {
                    if (used < out_size - 1U) {
                        out[used++] = '"';
                    }
                    p += 2;
                    continue;
                }
                p++;
                break;
            }
        } else if (ch == ',' || ch == '\r' || ch == '\n') {
            break;
        }

        if (used < out_size - 1U) {
            out[used++] = ch;
        }
        p++;
    }

    out[used] = '\0';
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == ',') {
        p++;
    }
    *cursor = p;
    return true;
}

static void trim_text(char *text)
{
    if (text == NULL) {
        return;
    }

    char *start = text;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != text) {
        memmove(text, start, strlen(start) + 1U);
    }

    size_t len = strlen(text);
    while (len > 0U && isspace((unsigned char)text[len - 1U])) {
        text[--len] = '\0';
    }
}

static bool parse_bool_field(const char *text)
{
    if (text == NULL) {
        return false;
    }

    return strcasecmp(text, "true") == 0 ||
           strcmp(text, "1") == 0 ||
           strcasecmp(text, "yes") == 0;
}

static bool abbreviation_is_sendable(const char *abbr)
{
    if (abbr == NULL || abbr[0] == '\0') {
        return false;
    }
    for (const char *p = abbr; *p != '\0'; p++) {
        if (app_morse_encode_char(*p) == NULL) {
            return false;
        }
    }
    return true;
}

static bool add_abbreviation(const char *abbr, const char *meaning, bool common)
{
    if (abbr == NULL || meaning == NULL ||
        s_abbreviations == NULL ||
        s_abbreviation_count >= SEND_GAME_MAX_ABBREVIATIONS) {
        return false;
    }

    send_game_abbreviation_t entry = {0};
    size_t len = 0;
    for (const char *p = abbr; *p != '\0' && len < (sizeof(entry.text) - 1U); p++) {
        unsigned char ch = (unsigned char)*p;
        if (!isspace(ch)) {
            entry.text[len++] = (char)toupper(ch);
        }
    }
    entry.text[len] = '\0';
    copy_text(entry.meaning, sizeof(entry.meaning), meaning);
    trim_text(entry.meaning);
    entry.common = common;

    if (!abbreviation_is_sendable(entry.text) || entry.meaning[0] == '\0') {
        return false;
    }

    s_abbreviations[s_abbreviation_count++] = entry;
    if (entry.common) {
        s_common_abbreviation_count++;
    } else {
        s_uncommon_abbreviation_count++;
    }
    return true;
}

static esp_err_t load_abbreviations_from_path(const char *path)
{
    if (path == NULL || s_abbreviations == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t before = s_abbreviation_count;
    char line[192];
    bool header_seen = false;
    while (fgets(line, sizeof(line), file) != NULL &&
           s_abbreviation_count < SEND_GAME_MAX_ABBREVIATIONS) {
        const char *cursor = skip_utf8_bom(line);
        char abbr[SEND_GAME_ABBR_TEXT_LEN] = {0};
        char meaning[SEND_GAME_ABBR_MEANING_LEN] = {0};
        char common_text[16] = {0};

        if (!csv_next_field(&cursor, abbr, sizeof(abbr)) ||
            !csv_next_field(&cursor, meaning, sizeof(meaning)) ||
            !csv_next_field(&cursor, common_text, sizeof(common_text))) {
            continue;
        }

        trim_text(abbr);
        trim_text(meaning);
        trim_text(common_text);
        if (!header_seen &&
            strcasecmp(abbr, "abbreviation") == 0) {
            header_seen = true;
            continue;
        }
        header_seen = true;

        (void)add_abbreviation(abbr, meaning, parse_bool_field(common_text));
    }

    fclose(file);
    if (s_abbreviation_count == before) {
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Loaded %u Copy Abbreviation entries from %s (%u common, %u uncommon)",
             (unsigned)(s_abbreviation_count - before),
             path,
             (unsigned)s_common_abbreviation_count,
             (unsigned)s_uncommon_abbreviation_count);
    return ESP_OK;
}

static void add_builtin_abbreviations(void)
{
    (void)add_abbreviation("CQ", "Calling any station", true);
    (void)add_abbreviation("DE", "From", true);
    (void)add_abbreviation("K", "Over", true);
    (void)add_abbreviation("PSE", "Please", true);
    (void)add_abbreviation("QTH", "Location", true);
    (void)add_abbreviation("AGN", "Again", true);
    (void)add_abbreviation("BK", "Break in", true);
    (void)add_abbreviation("ADEE", "Addressee", false);
}

static void ensure_abbreviations_loaded(void)
{
    if (s_abbreviations_loaded) {
        return;
    }

    s_abbreviations_loaded = true;
    s_abbreviation_count = 0;
    s_common_abbreviation_count = 0;
    s_uncommon_abbreviation_count = 0;

    if (s_abbreviations == NULL) {
        s_abbreviations = (send_game_abbreviation_t *)heap_caps_calloc(
            SEND_GAME_MAX_ABBREVIATIONS,
            sizeof(s_abbreviations[0]),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_abbreviations == NULL) {
            ESP_LOGE(TAG, "No PSRAM for Copy Abbreviation table");
            return;
        }
    }

    if (load_abbreviations_from_path("/spiflash/cw_abbreviations.csv") != ESP_OK &&
        load_abbreviations_from_path("/sdcard/cw_abbreviations.csv") != ESP_OK) {
        ESP_LOGW(TAG, "Copy Abbreviation CSV not found; using built-in fallback entries");
        add_builtin_abbreviations();
    }
}

static bool q_code_is_sendable(const char *code)
{
    if (code == NULL || code[0] == '\0') {
        return false;
    }
    for (const char *p = code; *p != '\0'; p++) {
        if (app_morse_encode_char(*p) == NULL) {
            return false;
        }
    }
    return true;
}

static bool add_q_code(const char *code, const char *meaning, bool common)
{
    if (code == NULL || meaning == NULL ||
        s_q_codes == NULL ||
        s_q_code_count >= SEND_GAME_MAX_Q_CODES) {
        return false;
    }

    send_game_q_code_t entry = {0};
    size_t len = 0;
    for (const char *p = code; *p != '\0' && len < (sizeof(entry.text) - 1U); p++) {
        unsigned char ch = (unsigned char)*p;
        if (!isspace(ch)) {
            entry.text[len++] = (char)toupper(ch);
        }
    }
    entry.text[len] = '\0';
    copy_text(entry.meaning, sizeof(entry.meaning), meaning);
    trim_text(entry.meaning);
    entry.common = common;

    if (!q_code_is_sendable(entry.text) || entry.meaning[0] == '\0') {
        return false;
    }

    s_q_codes[s_q_code_count++] = entry;
    if (entry.common) {
        s_common_q_code_count++;
    } else {
        s_uncommon_q_code_count++;
    }
    return true;
}

static esp_err_t load_q_codes_from_path(const char *path)
{
    if (path == NULL || s_q_codes == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t before = s_q_code_count;
    char line[192];
    bool header_seen = false;
    while (fgets(line, sizeof(line), file) != NULL &&
           s_q_code_count < SEND_GAME_MAX_Q_CODES) {
        const char *cursor = skip_utf8_bom(line);
        char code[SEND_GAME_Q_CODE_TEXT_LEN] = {0};
        char meaning[SEND_GAME_Q_CODE_MEANING_LEN] = {0};
        char common_text[16] = {0};

        if (!csv_next_field(&cursor, code, sizeof(code)) ||
            !csv_next_field(&cursor, meaning, sizeof(meaning)) ||
            !csv_next_field(&cursor, common_text, sizeof(common_text))) {
            continue;
        }

        trim_text(code);
        trim_text(meaning);
        trim_text(common_text);
        if (!header_seen && strcasecmp(code, "q_code") == 0) {
            header_seen = true;
            continue;
        }
        header_seen = true;

        (void)add_q_code(code, meaning, parse_bool_field(common_text));
    }

    fclose(file);
    if (s_q_code_count == before) {
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Loaded %u Copy Q-Code entries from %s (%u common, %u uncommon)",
             (unsigned)(s_q_code_count - before),
             path,
             (unsigned)s_common_q_code_count,
             (unsigned)s_uncommon_q_code_count);
    return ESP_OK;
}

static void add_builtin_q_codes(void)
{
    (void)add_q_code("QRL", "I am busy. Please do not interfere.", true);
    (void)add_q_code("QRM", "Your transmission is being interfered with.", true);
    (void)add_q_code("QRN", "I am troubled with static.", true);
    (void)add_q_code("QRO", "Increase your transmitter power.", true);
    (void)add_q_code("QRP", "Decrease your transmitter power.", true);
    (void)add_q_code("QRS", "Send more slowly.", true);
    (void)add_q_code("QRT", "Stop sending.", true);
    (void)add_q_code("QRZ", "You are being called by _.", true);
    (void)add_q_code("QSB", "Your signals are fading.", true);
    (void)add_q_code("QSL", "I am acknowledging receipt.", true);
    (void)add_q_code("QSO", "I can communicate with _ direct.", true);
    (void)add_q_code("QTH", "My location is _.", true);
    (void)add_q_code("QRA", "The name of your station is _.", false);
    (void)add_q_code("QRG", "Your exact frequency is _ kHz.", false);
}

static void ensure_q_codes_loaded(void)
{
    if (s_q_codes_loaded) {
        return;
    }

    s_q_codes_loaded = true;
    s_q_code_count = 0;
    s_common_q_code_count = 0;
    s_uncommon_q_code_count = 0;

    if (s_q_codes == NULL) {
        s_q_codes = (send_game_q_code_t *)heap_caps_calloc(
            SEND_GAME_MAX_Q_CODES,
            sizeof(s_q_codes[0]),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_q_codes == NULL) {
            ESP_LOGE(TAG, "No PSRAM for Copy Q-Code table");
            return;
        }
    }

    if (load_q_codes_from_path("/spiflash/q_codes.csv") != ESP_OK &&
        load_q_codes_from_path("/sdcard/q_codes.csv") != ESP_OK) {
        ESP_LOGW(TAG, "Copy Q-Code CSV not found; using built-in fallback entries");
        add_builtin_q_codes();
    }
}

// Fixed-size circular buffer of the last SEND_GAME_EXCLUSION_WINDOW picked
// pool indices (shared sequentially by abbreviations and Q-codes — whichever
// round type is active owns its contents until the mode changes). A plain
// ring is enough to answer "was this picked recently?": no timestamps needed,
// pushing the newest index naturally evicts the oldest via the wrapping head.
static void exclusion_ring_clear(void)
{
    for (size_t i = 0U; i < SEND_GAME_EXCLUSION_WINDOW; i++) {
        s_exclusion_ring[i] = SIZE_MAX;
    }
    s_exclusion_head = 0U;
}

static bool exclusion_ring_contains(size_t idx)
{
    for (size_t i = 0U; i < SEND_GAME_EXCLUSION_WINDOW; i++) {
        if (s_exclusion_ring[i] == idx) {
            return true;
        }
    }
    return false;
}

static void exclusion_ring_push(size_t idx)
{
    s_exclusion_ring[s_exclusion_head] = idx;
    s_exclusion_head = (s_exclusion_head + 1U) % SEND_GAME_EXCLUSION_WINDOW;
}

// Returns the global index into s_abbreviations[], or SIZE_MAX on failure.
// Avoids repeating any abbreviation seen within the last SEND_GAME_EXCLUSION_WINDOW
// rounds. When the pool is smaller than 2× the window the effective window is
// capped to pool_size/2 so we can always find a candidate.
static size_t select_abbreviation_index_from_pool(bool common)
{
    size_t pool_count = common ? s_common_abbreviation_count : s_uncommon_abbreviation_count;
    if (pool_count == 0U || s_abbreviations == NULL) {
        return SIZE_MAX;
    }

    // Cap window so at least half the pool is always reachable.
    size_t window = SEND_GAME_EXCLUSION_WINDOW;
    if (window >= pool_count) {
        window = pool_count / 2U;
    }

    // Try up to pool_count times to land on a non-excluded entry.
    for (size_t attempt = 0U; attempt < pool_count; attempt++) {
        size_t target = random_below((uint32_t)pool_count);
        for (size_t i = 0U; i < s_abbreviation_count; i++) {
            if (s_abbreviations[i].common != common) {
                continue;
            }
            if (target == 0U) {
                if (window == 0U || !exclusion_ring_contains(i)) {
                    return i;
                }
                break; // excluded — retry with a new random draw
            }
            target--;
        }
    }

    // All attempts hit the exclusion window (pool very small); pick unrestricted.
    size_t target = random_below((uint32_t)pool_count);
    for (size_t i = 0U; i < s_abbreviation_count; i++) {
        if (s_abbreviations[i].common == common) {
            if (target == 0U) {
                return i;
            }
            target--;
        }
    }
    return SIZE_MAX;
}

static void generate_abbreviation_round(send_game_round_t *round)
{
    ensure_abbreviations_loaded();
    if (round == NULL) {
        return;
    }

    bool prefer_common = random_below(100U) < 80U;
    size_t idx = select_abbreviation_index_from_pool(prefer_common);
    if (idx == SIZE_MAX) {
        idx = select_abbreviation_index_from_pool(!prefer_common);
    }

    if (idx == SIZE_MAX || s_abbreviations == NULL) {
        generate_letters(round->prompt, sizeof(round->prompt), 2U);
        copy_text(round->country, sizeof(round->country), "CSV not loaded");
        return;
    }

    exclusion_ring_push(idx);
    copy_text(round->prompt, sizeof(round->prompt), s_abbreviations[idx].text);
    copy_text(round->country, sizeof(round->country), s_abbreviations[idx].meaning);
}

// Returns the global index into s_q_codes[], or SIZE_MAX on failure.
static size_t select_q_code_index_from_pool(bool common)
{
    size_t pool_count = common ? s_common_q_code_count : s_uncommon_q_code_count;
    if (pool_count == 0U || s_q_codes == NULL) {
        return SIZE_MAX;
    }

    size_t window = SEND_GAME_EXCLUSION_WINDOW;
    if (window >= pool_count) {
        window = pool_count / 2U;
    }

    for (size_t attempt = 0U; attempt < pool_count; attempt++) {
        size_t target = random_below((uint32_t)pool_count);
        for (size_t i = 0U; i < s_q_code_count; i++) {
            if (s_q_codes[i].common != common) {
                continue;
            }
            if (target == 0U) {
                if (window == 0U || !exclusion_ring_contains(i)) {
                    return i;
                }
                break;
            }
            target--;
        }
    }

    size_t target = random_below((uint32_t)pool_count);
    for (size_t i = 0U; i < s_q_code_count; i++) {
        if (s_q_codes[i].common == common) {
            if (target == 0U) {
                return i;
            }
            target--;
        }
    }
    return SIZE_MAX;
}

static void generate_q_code_round(send_game_round_t *round)
{
    ensure_q_codes_loaded();
    if (round == NULL) {
        return;
    }

    bool prefer_common = random_below(100U) < 80U;
    size_t idx = select_q_code_index_from_pool(prefer_common);
    if (idx == SIZE_MAX) {
        idx = select_q_code_index_from_pool(!prefer_common);
    }

    if (idx == SIZE_MAX || s_q_codes == NULL) {
        generate_letters(round->prompt, sizeof(round->prompt), 2U);
        copy_text(round->country, sizeof(round->country), "CSV not loaded");
        return;
    }

    exclusion_ring_push(idx);
    copy_text(round->prompt, sizeof(round->prompt), s_q_codes[idx].text);
    copy_text(round->country, sizeof(round->country), s_q_codes[idx].meaning);
}

static void generate_round(const send_game_options_t *options, send_game_round_t *round)
{
    memset(round, 0, sizeof(*round));

    switch (options->mode) {
    case SEND_GAME_COPY_TWO:
        generate_letters(round->prompt, sizeof(round->prompt), 2U);
        break;
    case SEND_GAME_COPY_WORD:
        generate_word(round->prompt, sizeof(round->prompt));
        break;
    case SEND_GAME_COPY_ABBREVIATION:
        generate_abbreviation_round(round);
        break;
    case SEND_GAME_COPY_Q_CODE:
        generate_q_code_round(round);
        break;
    case SEND_GAME_COPY_CALL:
    {
        app_callsign_t callsign = {0};
        app_callsign_options_t call_options = {
            .include_us = options->include_us,
            .include_canada = options->include_canada,
            .include_international = options->include_international,
            .us_weight = options->us_weight,
            .canada_weight = options->canada_weight,
            .international_weight = options->international_weight,
        };
        if (app_callsigns_generate(&call_options, &callsign) == ESP_OK &&
            callsign.text[0] != '\0') {
            copy_text(round->prompt, sizeof(round->prompt), callsign.text);
            copy_text(round->country, sizeof(round->country), callsign.country);
        } else {
            ESP_LOGW(TAG, "call sign generation failed; using fallback letters");
            generate_letters(round->prompt, sizeof(round->prompt), 2U);
        }
        break;
    }
    case SEND_GAME_COPY_ONE:
    default:
        generate_letters(round->prompt, sizeof(round->prompt), 1U);
        break;
    }
}

static char decode_game_char(const morse_input_event_t *event)
{
    if (event == NULL) {
        return SEND_GAME_UNKNOWN_CHAR;
    }
    if (event->type == MORSE_INPUT_EVENT_UNRECOGNIZED) {
        return SEND_GAME_UNKNOWN_CHAR;
    }
    if (event->type != MORSE_INPUT_EVENT_CHARACTER) {
        return '\0';
    }

    app_morse_decode_result_t decoded = {0};
    app_prosigns_settings_t prosigns = {
        .enabled_mask = 0,
        .display_mode = APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE,
    };

    if (app_morse_decode_pattern(event->pattern, &prosigns, &decoded) &&
        decoded.compare_char != '\0') {
        return (char)toupper((unsigned char)decoded.compare_char);
    }

    return SEND_GAME_UNKNOWN_CHAR;
}

static void append_answer_char(char *answer, size_t answer_size, char ch)
{
    size_t len = strnlen(answer, answer_size);
    if (len >= (answer_size - 1U)) {
        return;
    }
    answer[len] = ch;
    answer[len + 1U] = '\0';
}

static bool answer_matches(const char *prompt, const char *answer)
{
    size_t prompt_len = strlen(prompt);
    if (strlen(answer) != prompt_len) {
        return false;
    }

    for (size_t i = 0; i < prompt_len; i++) {
        if (answer[i] == SEND_GAME_UNKNOWN_CHAR) {
            return false;
        }
        if ((char)toupper((unsigned char)answer[i]) !=
            (char)toupper((unsigned char)prompt[i])) {
            return false;
        }
    }
    return true;
}

static void append_answer_text(char *out, size_t out_size, const char *text)
{
    if (out == NULL || out_size == 0U || text == NULL) {
        return;
    }

    size_t used = strnlen(out, out_size);
    if (used >= (out_size - 1U)) {
        return;
    }

    for (size_t i = 0; text[i] != '\0' && used < (out_size - 1U); i++) {
        out[used++] = text[i];
    }
    out[used] = '\0';
}

static void append_scored_char(char *out, size_t out_size, char ch,
                               bool highlighted, const char *highlight_markup)
{
    char display_ch = (ch == SEND_GAME_UNKNOWN_CHAR) ? '?' : ch;
    char token[2] = { display_ch, '\0' };
    if (ch == SEND_GAME_UNKNOWN_CHAR) {
        highlighted = true;
    }
    if (highlighted) {
        append_answer_text(out, out_size, highlight_markup);
    }
    append_answer_text(out, out_size, token);
    if (highlighted) {
        append_answer_text(out, out_size, "#");
    }
}

static void build_live_answer(const char *answer, char *out, size_t out_size)
{
    // While keying, red flags characters the decoder could not resolve; the
    // scored answer uses another color because its panel can turn red.
    char unknown_markup[UI_PALETTE_MARKUP_SIZE];
    ui_palette_markup(COLOR_ID_RED, unknown_markup);

    if (out == NULL || out_size == 0U) {
        return;
    }

    out[0] = '\0';
    if (answer == NULL) {
        return;
    }

    for (size_t i = 0; answer[i] != '\0'; i++) {
        char ch = answer[i];
        bool red = ch == SEND_GAME_UNKNOWN_CHAR || ch == '_';
        append_scored_char(out, out_size, ch, red, unknown_markup);
    }
}

static void build_scored_answer(const char *prompt,
                                const char *answer,
                                char *out,
                                size_t out_size)
{
    // Errors in the scored answer are light yellow, which contrasts with the
    // red result panel (named color yellow_text_light).
    char error_markup[UI_PALETTE_MARKUP_SIZE];
    ui_palette_markup(COLOR_ID_YELLOW_TEXT_LIGHT, error_markup);

    if (out == NULL || out_size == 0U) {
        return;
    }

    out[0] = '\0';
    if (answer == NULL || answer[0] == '\0') {
        append_answer_text(out, out_size, error_markup);
        append_answer_text(out, out_size, "?#");
        return;
    }

    size_t prompt_index = 0;
    size_t prompt_len = prompt != NULL ? strlen(prompt) : 0U;

    for (size_t i = 0; answer[i] != '\0'; i++) {
        char ch = answer[i];
        if (ch == '_') {
            append_scored_char(out, out_size, ch, true, error_markup);
            continue;
        }

        bool incorrect = true;
        if (prompt_index < prompt_len) {
            incorrect = (char)toupper((unsigned char)ch) !=
                        (char)toupper((unsigned char)prompt[prompt_index]);
        }
        append_scored_char(out, out_size, ch, incorrect, error_markup);
        prompt_index++;
    }
}

static void update_score(bool correct)
{
    if (!lock_state(pdMS_TO_TICKS(20))) {
        return;
    }

    if (correct) {
        if (s_state.score < UINT16_MAX) {
            s_state.score++;
        }
    } else {
        s_state.score = 0;
    }

    unlock_state();
}

static uint16_t current_score(void)
{
    uint16_t score = 0;
    if (lock_state(pdMS_TO_TICKS(20))) {
        score = s_state.score;
        unlock_state();
    }
    return score;
}

static bool collect_answer(const send_game_round_t *round,
                           char *answer,
                           size_t answer_size,
                           bool *out_correct,
                           uint32_t generation)
{
    size_t expected_len = strlen(round->prompt);
    uint32_t previous_end_ms = 0;
    bool timing_error = false;
    app_settings_t settings;
    app_settings_get(&settings);
    uint32_t max_gap_ms =
        (SEND_GAME_GAP_MAX_DITS * farnsworth_dit_ms(&settings.speed)) +
        SEND_GAME_GAP_ALLOWANCE_MS;

    answer[0] = '\0';
    *out_correct = false;
    flush_input_queue();

    while (active_for_generation(generation)) {
        morse_input_event_t event = {0};
        if (xQueueReceive(s_input_queue, &event, pdMS_TO_TICKS(50)) != pdTRUE) {
            continue;
        }

        size_t current_len = strlen(answer);
        if (event.type == MORSE_INPUT_EVENT_WORD_SPACE) {
            if (current_len > 0U && current_len < expected_len) {
                timing_error = true;
                append_answer_char(answer, answer_size, '_');
                char live_answer[SEND_GAME_SCORED_ANSWER_LEN];
                build_live_answer(answer, live_answer, sizeof(live_answer));
                post_game_status(round, live_answer, UI_GAME_RESULT_NONE,
                                 UI_GAME_PHASE_ANSWERING, current_score(), false);
                *out_correct = false;
                return true;
            }
            continue;
        }

        char ch = decode_game_char(&event);
        if (ch == '\0') {
            continue;
        }

        if (previous_end_ms != 0U &&
            event.start_ms > previous_end_ms &&
            (event.start_ms - previous_end_ms) > max_gap_ms) {
            timing_error = true;
            append_answer_char(answer, answer_size, '_');
        }
        previous_end_ms = event.end_ms;

        append_answer_char(answer, answer_size, ch);
        char live_answer[SEND_GAME_SCORED_ANSWER_LEN];
        build_live_answer(answer, live_answer, sizeof(live_answer));
        post_game_status(round, live_answer, UI_GAME_RESULT_NONE,
                         UI_GAME_PHASE_ANSWERING, current_score(), false);

        size_t answer_len = strlen(answer);
        if (timing_error || answer_len >= expected_len) {
            *out_correct = !timing_error && answer_matches(round->prompt, answer);
            return true;
        }
    }

    return false;
}

static void send_game_task(void *arg)
{
    (void)arg;
    exclusion_ring_clear();

    uint32_t generation = current_generation();
    while (active_for_generation(generation)) {
            send_game_options_t options;
            send_game_round_t round;
            char answer[SEND_GAME_ANSWER_LEN];
            bool correct = false;

            get_options(&options);
            generate_round(&options, &round);
            post_game_status(&round, "", UI_GAME_RESULT_NONE,
                             UI_GAME_PHASE_SENDING, current_score(), false);

            if (!play_text(round.prompt, generation)) {
                break;
            }

            post_game_status(&round, "", UI_GAME_RESULT_NONE,
                             UI_GAME_PHASE_ANSWERING, current_score(), false);

            if (!collect_answer(&round, answer, sizeof(answer), &correct, generation)) {
                break;
            }

            update_score(correct);
            uint16_t score = current_score();
            char scored_answer[SEND_GAME_SCORED_ANSWER_LEN];
            if (correct) {
                copy_text(scored_answer, sizeof(scored_answer), answer);
            } else {
                build_scored_answer(round.prompt, answer,
                                    scored_answer, sizeof(scored_answer));
            }
            post_game_status(&round, scored_answer,
                             correct ? UI_GAME_RESULT_CORRECT : UI_GAME_RESULT_WRONG,
                             UI_GAME_PHASE_RESULT,
                             score,
                             false);
            play_feedback(correct, generation);
            sleep_active(SEND_GAME_RESULT_DISPLAY_MS, generation);
            bool reveal_info =
                (options.mode == SEND_GAME_COPY_CALL && options.show_info) ||
                options.mode == SEND_GAME_COPY_ABBREVIATION ||
                options.mode == SEND_GAME_COPY_Q_CODE;
            if (reveal_info && round.country[0] != '\0') {
                post_game_status(&round, scored_answer, UI_GAME_RESULT_NONE,
                                 UI_GAME_PHASE_RESULT, score, true);
                sleep_active((options.mode == SEND_GAME_COPY_ABBREVIATION ||
                              options.mode == SEND_GAME_COPY_Q_CODE) ?
                             SEND_GAME_INFO_DISPLAY_MS :
                             SEND_GAME_COUNTRY_DISPLAY_MS,
                             generation);
            }
            post_game_status(&round, "", UI_GAME_RESULT_NONE,
                             UI_GAME_PHASE_IDLE, score, false);
            sleep_active(SEND_GAME_ROUND_GAP_MS, generation);
    }
}

esp_err_t send_game_init(void)
{
    ensure_words_loaded();
    ensure_abbreviations_loaded();
    ensure_q_codes_loaded();

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            ESP_LOGE(TAG, "failed to create state mutex");
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_input_queue == NULL) {
        s_input_queue = xQueueCreate(SEND_GAME_QUEUE_LEN, sizeof(morse_input_event_t));
        if (s_input_queue == NULL) {
            ESP_LOGE(TAG, "failed to create input queue");
            return ESP_ERR_NO_MEM;
        }
    }

    return ESP_OK;
}

esp_err_t send_game_start(const send_game_options_t *options)
{
    if (options == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(send_game_init(), TAG, "init failed");

    send_game_options_t normalized = *options;
    app_callsign_source_t ignored_source;
    app_callsign_options_t call_options = {
        .include_us = normalized.include_us,
        .include_canada = normalized.include_canada,
        .include_international = normalized.include_international,
        .us_weight = normalized.us_weight,
        .canada_weight = normalized.canada_weight,
        .international_weight = normalized.international_weight,
    };
    if (normalized.mode == SEND_GAME_COPY_CALL &&
        app_callsigns_select_source(&call_options, 0U, &ignored_source) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!normalized.include_us &&
        !normalized.include_canada &&
        !normalized.include_international) {
        normalized.include_us = true;
        normalized.include_canada = true;
        normalized.include_international = true;
    }

    if (!lock_state(pdMS_TO_TICKS(100))) {
        return ESP_ERR_TIMEOUT;
    }

    s_state.options = normalized;
    s_state.active = true;
    s_state.score = 0;
    s_state.generation++;
    uint32_t generation = s_state.generation;
    unlock_state();

    flush_input_queue();
    post_game_status(NULL, "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_IDLE, 0, false);
    esp_err_t worker_ret = activity_worker_start(
        send_game_task, NULL, pdMS_TO_TICKS(2000));
    if (worker_ret != ESP_OK) {
        if (lock_state(pdMS_TO_TICKS(100))) {
            s_state.active = false;
            s_state.generation++;
            unlock_state();
        }
        return worker_ret;
    }

    ESP_LOGI(TAG, "%s active (generation %u)",
             mode_title(normalized.mode), (unsigned)generation);
    return ESP_OK;
}

void send_game_stop(void)
{
    if (!lock_state(pdMS_TO_TICKS(100))) {
        return;
    }

    bool was_active = s_state.active;
    s_state.active = false;
    s_state.generation++;
    unlock_state();

    flush_input_queue();
    (void)morse_audio_abort();
    post_game_status(NULL, "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_IDLE, 0, false);

    if (was_active) {
        ESP_LOGI(TAG, "Send Game stopped");
    }
}

/* Router-context ingress only: copy to the game queue and return without
 * waiting for scoring/playback. The activity worker consumes these events;
 * blocking here would also stall routing of subsequent decoded input. */
void send_game_handle_morse_event(const morse_input_event_t *event)
{
    if (event == NULL || s_input_queue == NULL || !send_game_active()) {
        return;
    }

    if (xQueueSend(s_input_queue, event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "input queue full; dropping game Morse event '%s'", event->text);
    }
}

bool send_game_active(void)
{
    bool active = false;
    if (lock_state(pdMS_TO_TICKS(20))) {
        active = s_state.active;
        unlock_state();
    }
    return active;
}
