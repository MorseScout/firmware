#include "receive_words.h"
#include "activity_worker.h"
#include "app_task_config.h"
#include "app_morse.h"
#include "app_settings.h"
#include "cw_abbreviations.h"
#include "morse_audio.h"
#include "receive_words_lists.h"
#include "sanotts_engine.h"
#include "sender_profile.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "receive_words";

enum {
    RECEIVE_WORDS_STOP_POLL_MS = 5,
    RECEIVE_WORDS_PAUSE_POLL_MS = 10,
    RECEIVE_WORDS_PRE_CUE_DELAY_MS = 1000,
    RECEIVE_WORDS_POST_CUE_DELAY_MS = 600,
    RECEIVE_WORDS_LINE_CHARS = 42,
    RECEIVE_WORDS_ERROR_WINDOW_WORDS = 10,
    RECEIVE_WORDS_RECENT_ENTRY_COUNT = 5,
    RECEIVE_WORDS_LIST_NAME_MAX = 64,
    RECEIVE_WORDS_ERROR_SECOND_PER_WINDOW_PERCENT = 35,
    RECEIVE_WORDS_TTS_MAX_SECONDS = 30,
    RECEIVE_WORDS_TTS_MAX_SAMPLES = SANOTTS_SAMPLE_RATE_HZ * RECEIVE_WORDS_TTS_MAX_SECONDS,
    RECEIVE_WORDS_TTS_TEXT_MAX = 512,
    RECEIVE_WORDS_TTS_STACK = 64 * 1024,
    RECEIVE_WORDS_TTS_PRIORITY = 5,
};

/* entries points into the single mutable file buffer after line splitting;
 * individual strings are not separate allocations. Retain buffer while any
 * entry is in use and free the pointer table separately when unloading. */
typedef struct {
    char name[RECEIVE_WORDS_LIST_NAME_MAX];
    char filename[RECEIVE_WORDS_LIST_FILENAME_MAX];
    char path[RECEIVE_WORDS_LIST_PATH_MAX];
    char *buffer;
    char **entries;
    size_t count;
    bool load_attempted;
} receive_words_list_t;

typedef struct {
    const char *recent[RECEIVE_WORDS_RECENT_ENTRY_COUNT];
    size_t count;
} receive_words_selector_t;

static receive_words_list_t s_word_lists[RECEIVE_WORDS_LISTS_MAX];
static size_t s_word_list_count;

static const char *const FALLBACK_WORDS[] = {
    "RADIO", "SIGNAL", "ANTENNA", "BATTERY", "TUNING", "PADDLE",
    "MORSE", "RECEIVE", "SENDER", "FILTER", "BEACON", "CONTACT",
};

static SemaphoreHandle_t s_lock = NULL;
/* Low bit = active, remaining bits = generation. Full-token comparison lets
 * playback distinguish a restarted session from the session it began in;
 * a plain active boolean would allow stale audio completion to affect it. */
static atomic_uint s_session_state = 0;
static atomic_bool s_paused = false;
static atomic_llong s_pause_started_us = 0;
static atomic_llong s_pause_extension_us = 0;
static atomic_int s_navigation_request = 0;
static atomic_bool s_say_before = false;
static atomic_bool s_say_after = true;
static atomic_bool s_next_cue_playing = false;
static bool s_clear_on_next_start = true;
static bool s_settings_loaded = false;
static uint8_t s_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
static uint8_t s_line_chars = 0;
static uint8_t s_challenge_error_window_pos = 0;
static bool s_challenge_error_slots[RECEIVE_WORDS_ERROR_WINDOW_WORDS];
static bool s_challenge_first_word_pending = true;
static bool s_challenge_last_word_error = false;
static bool s_suppress_receive_text = false;
static receive_words_options_t s_options = {
    .list_index = 0,
    .sender_key = RECEIVE_WORDS_KEY_PADDLE,
    .sender_skill = RECEIVE_WORDS_SKILL_EXPERT,
    .duration_minutes = 5,
    .recognition_time_s = 2,
    .explain_abbreviations = false,
    .say_before = false,
    .say_after = true,
};

static bool lock_state(TickType_t timeout)
{
    return s_lock != NULL && xSemaphoreTake(s_lock, timeout) == pdTRUE;
}

static bool session_state_is_active(uint32_t state)
{
    return (state & 1U) != 0U;
}

static uint32_t load_session_state(void)
{
    return atomic_load_explicit(&s_session_state, memory_order_acquire);
}

static uint32_t set_session_active(bool active)
{
    uint32_t old_state = load_session_state();
    uint32_t new_state;

    do {
        new_state = ((old_state & ~1U) + 2U) | (active ? 1U : 0U);
    } while (!atomic_compare_exchange_weak_explicit(&s_session_state,
                                                    &old_state,
                                                    new_state,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire));

    return new_state;
}

static uint8_t clamp_wpm(uint8_t wpm)
{
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM) {
        return APP_SETTINGS_SPEED_MIN_WPM;
    }
    if (wpm > APP_SETTINGS_SPEED_MAX_WPM) {
        return APP_SETTINGS_SPEED_MAX_WPM;
    }
    return wpm;
}

static uint8_t clamp_list_index(uint8_t list_index)
{
    if (list_index >= s_word_list_count) {
        return 0;
    }
    return list_index;
}

static receive_words_sender_key_t clamp_sender_key(receive_words_sender_key_t key)
{
    if (key > RECEIVE_WORDS_KEY_STRAIGHT) {
        return RECEIVE_WORDS_KEY_PADDLE;
    }
    return key;
}

static receive_words_sender_skill_t clamp_sender_skill(receive_words_sender_skill_t skill)
{
    if (skill > RECEIVE_WORDS_SKILL_CHALLENGE) {
        return RECEIVE_WORDS_SKILL_EXPERT;
    }
    return skill;
}

static receive_words_options_t normalize_options(const receive_words_options_t *options)
{
    receive_words_options_t normalized = {
        .list_index = 0,
        .sender_key = RECEIVE_WORDS_KEY_PADDLE,
        .sender_skill = RECEIVE_WORDS_SKILL_EXPERT,
        .duration_minutes = 5,
        .recognition_time_s = 2,
        .explain_abbreviations = false,
        .say_before = false,
        .say_after = true,
    };
    if (options != NULL) {
        normalized = *options;
    }

    normalized.list_index = clamp_list_index(normalized.list_index);
    normalized.sender_key = clamp_sender_key(normalized.sender_key);
    normalized.sender_skill = clamp_sender_skill(normalized.sender_skill);
    if (normalized.duration_minutes == 0U) normalized.duration_minutes = 1U;
    if (normalized.duration_minutes > 60U) normalized.duration_minutes = 60U;
    if (normalized.recognition_time_s > 10U) normalized.recognition_time_s = 10U;
    return normalized;
}

static char *trim_line(char *line)
{
    while (*line != '\0' && isspace((unsigned char)*line)) {
        line++;
    }

    char *end = line + strlen(line);
    while (end > line && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
    return line;
}

static size_t count_lines(const char *buffer)
{
    if (buffer == NULL || buffer[0] == '\0') {
        return 0;
    }

    size_t count = 1;
    for (const char *p = buffer; *p != '\0'; p++) {
        if (*p == '\n') {
            count++;
        }
    }
    return count;
}

static void receive_words_free_list(receive_words_list_t *list)
{
    if (list == NULL) {
        return;
    }

    free(list->entries);
    free(list->buffer);
    list->entries = NULL;
    list->buffer = NULL;
    list->count = 0;
}

static esp_err_t receive_words_refresh_lists(void)
{
    if (session_state_is_active(load_session_state())) {
        return ESP_ERR_INVALID_STATE;
    }

    for (size_t i = 0; i < s_word_list_count; i++) {
        receive_words_free_list(&s_word_lists[i]);
    }
    memset(s_word_lists, 0, sizeof(s_word_lists));
    s_word_list_count = 0U;

    ESP_RETURN_ON_ERROR(receive_words_lists_refresh(), TAG,
                        "source-list discovery failed");
    s_word_list_count = receive_words_lists_count();
    if (s_word_list_count > RECEIVE_WORDS_LISTS_MAX) {
        s_word_list_count = RECEIVE_WORDS_LISTS_MAX;
    }
    for (size_t i = 0; i < s_word_list_count; i++) {
        strlcpy(s_word_lists[i].name, receive_words_lists_name(i),
                sizeof(s_word_lists[i].name));
        strlcpy(s_word_lists[i].filename, receive_words_lists_filename(i),
                sizeof(s_word_lists[i].filename));
        strlcpy(s_word_lists[i].path, receive_words_lists_path(i),
                sizeof(s_word_lists[i].path));
    }
    return ESP_OK;
}

static void *receive_words_alloc(size_t size)
{
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void *receive_words_calloc(size_t count, size_t size)
{
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static esp_err_t receive_words_load_from_path(receive_words_list_t *list,
                                              const char *path)
{
    if (list == NULL || path == NULL || path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return ESP_FAIL;
    }

    long file_size = ftell(file);
    if (file_size <= 0) {
        fclose(file);
        return ESP_ERR_INVALID_SIZE;
    }
    rewind(file);

    char *buffer = (char *)receive_words_alloc((size_t)file_size + 1U);
    if (buffer == NULL) {
        fclose(file);
        ESP_LOGE(TAG, "No PSRAM for Receive Words list buffer (%ld bytes)",
                 file_size + 1L);
        return ESP_ERR_NO_MEM;
    }

    size_t bytes_read = fread(buffer, 1, (size_t)file_size, file);
    fclose(file);
    buffer[bytes_read] = '\0';

    size_t max_entries = count_lines(buffer);
    char **entries = (char **)receive_words_calloc(max_entries, sizeof(entries[0]));
    if (entries == NULL) {
        free(buffer);
        ESP_LOGE(TAG, "No PSRAM for Receive Words entry index (%u entries)",
                 (unsigned)max_entries);
        return ESP_ERR_NO_MEM;
    }

    size_t entry_count = 0;
    char *line = buffer;
    while (line != NULL && *line != '\0') {
        char *next = strchr(line, '\n');
        if (next != NULL) {
            *next = '\0';
            next++;
        }

        char *trimmed = trim_line(line);
        if (trimmed[0] != '\0' && trimmed[0] != '#') {
            entries[entry_count++] = trimmed;
        }

        line = next;
    }

    if (entry_count == 0) {
        free(entries);
        free(buffer);
        return ESP_ERR_NOT_FOUND;
    }

    receive_words_free_list(list);
    list->buffer = buffer;
    list->entries = entries;
    list->count = entry_count;

    ESP_LOGI(TAG, "Loaded %u Receive Words entries from %s",
             (unsigned)entry_count, path);
    return ESP_OK;
}

static esp_err_t receive_words_load_list(receive_words_list_t *list)
{
    if (list == NULL || list->load_attempted) {
        return (list != NULL && list->count > 0U) ? ESP_OK : ESP_ERR_NOT_FOUND;
    }

    list->load_attempted = true;
    esp_err_t ret = receive_words_load_from_path(list, list->path);
    if (ret == ESP_OK) {
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Receive Words list '%s' not found at %s",
             list->filename, list->path);
    return ESP_ERR_NOT_FOUND;
}

static bool is_active_locked(void)
{
    return session_state_is_active(load_session_state());
}

static uint32_t current_generation(void)
{
    return load_session_state();
}

static bool active_for_generation(uint32_t generation)
{
    return current_generation() == generation && session_state_is_active(generation);
}

static bool is_paused(void)
{
    return atomic_load_explicit(&s_paused, memory_order_acquire);
}

static bool navigation_pending(void)
{
    return atomic_load_explicit(&s_navigation_request, memory_order_acquire) != 0;
}

static bool wait_while_paused(uint32_t generation)
{
    while (active_for_generation(generation) && is_paused()) {
        morse_audio_set_gate(false);
        vTaskDelay(pdMS_TO_TICKS(RECEIVE_WORDS_PAUSE_POLL_MS));
    }

    return active_for_generation(generation);
}

static uint8_t current_wpm(void)
{
    uint8_t wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;

    if (lock_state(pdMS_TO_TICKS(20))) {
        wpm = s_wpm;
        xSemaphoreGive(s_lock);
    }

    return wpm;
}

static receive_words_options_t current_options(void)
{
    receive_words_options_t options = {
        .list_index = 0,
        .sender_key = RECEIVE_WORDS_KEY_PADDLE,
        .sender_skill = RECEIVE_WORDS_SKILL_EXPERT,
    };

    if (lock_state(pdMS_TO_TICKS(20))) {
        options = s_options;
        xSemaphoreGive(s_lock);
    }

    return normalize_options(&options);
}

static app_speed_settings_t current_speed_settings(void)
{
    app_settings_t settings;
    app_settings_get(&settings);
    settings.speed.char_wpm = clamp_wpm(current_wpm());
    app_settings_normalize(&settings);
    return settings.speed;
}

_Static_assert((int)RECEIVE_WORDS_KEY_PADDLE == (int)SENDER_KEY_PADDLE &&
               (int)RECEIVE_WORDS_KEY_BUG == (int)SENDER_KEY_BUG &&
               (int)RECEIVE_WORDS_KEY_STRAIGHT == (int)SENDER_KEY_STRAIGHT,
               "Receive Words sender keys map onto sender_profile keys");
_Static_assert((int)RECEIVE_WORDS_SKILL_EXPERT == (int)SENDER_SKILL_EXPERT &&
               (int)RECEIVE_WORDS_SKILL_AVERAGE == (int)SENDER_SKILL_AVERAGE &&
               (int)RECEIVE_WORDS_SKILL_NOVICE == (int)SENDER_SKILL_NOVICE &&
               (int)RECEIVE_WORDS_SKILL_CHALLENGE == (int)SENDER_SKILL_CHALLENGE,
               "Receive Words sender skills map onto sender_profile skills");

static uint32_t sender_random(void *ctx)
{
    (void)ctx;
    return esp_random();
}

static sender_rng_t s_sender_rng = { sender_random, NULL };

static sender_profile_t entry_sender_profile(receive_words_options_t options,
                                             const app_speed_settings_t *speed)
{
    uint32_t dit_ms = app_settings_dit_ms(speed);
    return (sender_profile_t){
        .key = (sender_key_t)options.sender_key,
        .skill = (sender_skill_t)options.sender_skill,
        .dit_ms = dit_ms,
        .spacing_ms = sender_profile_spacing_unit_ms(speed->char_wpm,
                                                     speed->farnsworth_wpm,
                                                     dit_ms),
        .extra_word_spaces = speed->extra_word_spaces,
    };
}

static esp_err_t persist_current_wpm(uint8_t wpm)
{
    app_settings_t settings;
    app_settings_get(&settings);

    settings.speed.char_wpm = clamp_wpm(wpm);
    if (settings.speed.farnsworth_wpm > settings.speed.char_wpm) {
        settings.speed.farnsworth_wpm = settings.speed.char_wpm;
    }

    return app_settings_apply(&settings, true);
}

static void post_receive_clear(void)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_TEXT_CLEAR,
    };
    (void)ui_event_post(&event);
}

static void post_receive_text(const char *text)
{
    if (s_suppress_receive_text) return;
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_TEXT_APPEND,
    };

    if (text == NULL) {
        text = "";
    }

    strncpy(event.data.receive_text.text, text, sizeof(event.data.receive_text.text) - 1U);
    event.data.receive_text.text[sizeof(event.data.receive_text.text) - 1U] = '\0';
    (void)ui_event_post(&event);
}

static void post_receive_recolor_last_word(void)
{
    if (s_suppress_receive_text) return;
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_RECOLOR_LAST_WORD,
    };
    (void)ui_event_post(&event);
}

static void post_receive_status(void)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_STATUS,
    };

    if (lock_state(pdMS_TO_TICKS(20))) {
        event.data.receive_status.running =
            is_active_locked();
        event.data.receive_status.wpm = s_wpm;
        xSemaphoreGive(s_lock);
    } else {
        event.data.receive_status.running = false;
        event.data.receive_status.wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    }

    (void)ui_event_post(&event);
}

static uint32_t remaining_seconds(int64_t deadline_us)
{
    int64_t now_us = esp_timer_get_time();
    int64_t extension_us = atomic_load_explicit(&s_pause_extension_us,
                                                memory_order_acquire);
    int64_t pause_started_us = atomic_load_explicit(&s_pause_started_us,
                                                    memory_order_acquire);
    if (pause_started_us > 0) {
        extension_us += now_us - pause_started_us;
    }
    int64_t remaining_us = deadline_us + extension_us - now_us;
    return remaining_us > 0 ? (uint32_t)((remaining_us + 999999) / 1000000) : 0U;
}

static int64_t effective_deadline_us(int64_t deadline_us)
{
    int64_t extension_us = atomic_load_explicit(&s_pause_extension_us,
                                                memory_order_acquire);
    int64_t pause_started_us = atomic_load_explicit(&s_pause_started_us,
                                                    memory_order_acquire);
    if (pause_started_us > 0) {
        extension_us += esp_timer_get_time() - pause_started_us;
    }
    return deadline_us + extension_us;
}

static void post_receive_words_progress(ui_receive_words_stage_t stage,
                                        uint8_t copy_percent,
                                        int64_t deadline_us)
{
    ui_event_t event = {
        .type = UI_EVENT_RECEIVE_WORDS_PROGRESS,
        .data.receive_words_progress = {
            .stage = stage,
            .copy_percent = copy_percent,
            .remaining_seconds = remaining_seconds(deadline_us),
            .deadline_us = effective_deadline_us(deadline_us),
            .paused = is_paused(),
            .say_before = atomic_load_explicit(&s_say_before, memory_order_acquire),
            .say_after = atomic_load_explicit(&s_say_after, memory_order_acquire),
        },
    };
    (void)ui_event_post(&event);
}

static bool wait_copy_interval(uint32_t delay_ms, uint32_t generation,
                               int64_t deadline_us)
{
    uint32_t elapsed_ms = 0;
    post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_COPY, 0, deadline_us);
    while (elapsed_ms < delay_ms) {
        if (!active_for_generation(generation) || navigation_pending()) return false;
        if (is_paused()) {
            vTaskDelay(pdMS_TO_TICKS(RECEIVE_WORDS_PAUSE_POLL_MS));
            continue;
        }
        uint32_t step_ms = delay_ms - elapsed_ms;
        if (step_ms > 50U) step_ms = 50U;
        vTaskDelay(pdMS_TO_TICKS(step_ms));
        elapsed_ms += step_ms;
        uint8_t percent = delay_ms == 0U ? 100U :
            (uint8_t)((elapsed_ms * 100U) / delay_ms);
        post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_COPY, percent, deadline_us);
    }
    return active_for_generation(generation) && !navigation_pending();
}

static bool sleep_while_active(uint32_t delay_ms, uint32_t generation)
{
    uint32_t remaining_ms = delay_ms;

    while (remaining_ms > 0U) {
        if (!active_for_generation(generation) || navigation_pending()) {
            morse_audio_set_gate(false);
            return false;
        }

        if (is_paused()) {
            morse_audio_set_gate(false);
            vTaskDelay(pdMS_TO_TICKS(RECEIVE_WORDS_PAUSE_POLL_MS));
            continue;
        }

        uint32_t step_ms = remaining_ms > RECEIVE_WORDS_STOP_POLL_MS ?
                           RECEIVE_WORDS_STOP_POLL_MS : remaining_ms;
        vTaskDelay(pdMS_TO_TICKS(step_ms));
        remaining_ms -= step_ms;
    }

    return true;
}

static bool play_next_entry_cue(uint32_t generation, int64_t deadline_us)
{
    if (!wait_while_paused(generation) || navigation_pending()) {
        return false;
    }
    if (esp_timer_get_time() >= effective_deadline_us(deadline_us)) {
        return true;
    }

    atomic_store_explicit(&s_next_cue_playing, true, memory_order_release);
    esp_err_t ret = morse_audio_play_next_cue();
    atomic_store_explicit(&s_next_cue_playing, false, memory_order_release);

    if (ret == ESP_OK) {
        return active_for_generation(generation) && !navigation_pending();
    }
    if (!active_for_generation(generation) || navigation_pending()) {
        return false;
    }
    if (is_paused()) {
        return wait_while_paused(generation);
    }

    ESP_LOGW(TAG, "Next-entry cue failed (%s); continuing",
             esp_err_to_name(ret));
    return true;
}

static bool play_audio_delay(bool tone, uint32_t delay_ms, uint32_t generation)
{
    if (!wait_while_paused(generation)) {
        morse_audio_set_gate(false);
        return false;
    }

    if (!active_for_generation(generation)) {
        morse_audio_set_gate(false);
        return false;
    }

    esp_err_t ret = tone ? morse_audio_play_tone_ms(delay_ms) :
                           morse_audio_play_silence_ms(delay_ms);
    if (ret != ESP_OK) {
        if (navigation_pending() && active_for_generation(generation)) {
            return false;
        }
        uint32_t expected = generation;
        uint32_t inactive = (generation & ~1U) + 2U;
        if (atomic_compare_exchange_strong_explicit(
                &s_session_state, &expected, inactive,
                memory_order_acq_rel, memory_order_acquire)) {
            morse_audio_set_gate(false);
            post_receive_status();
            ESP_LOGW(TAG, "Receive Words stopped after audio failure (%s)",
                     esp_err_to_name(ret));
        }
        return false;
    }

    return active_for_generation(generation);
}

static bool play_events(const sender_event_t *events, size_t count,
                        uint32_t generation)
{
    if (count == 0U) {
        return false;
    }

    for (size_t i = 0; i < count; i++) {
        if (!play_audio_delay(events[i].key_down, events[i].duration_ms,
                              generation)) {
            return false;
        }
    }

    return true;
}

static bool play_pattern(const char *pattern, const sender_profile_t *profile,
                         uint32_t generation)
{
    sender_event_t events[SENDER_PROFILE_MAX_EVENTS];
    size_t count = sender_profile_render_pattern(profile, pattern, &s_sender_rng,
                                                 events, SENDER_PROFILE_MAX_EVENTS);
    return play_events(events, count, generation);
}

static bool play_challenge_correction_signal(const sender_profile_t *profile,
                                             uint32_t generation)
{
    sender_event_t events[SENDER_PROFILE_MAX_EVENTS];
    size_t count = sender_profile_render_correction(profile, &s_sender_rng,
                                                    events, SENDER_PROFILE_MAX_EVENTS);
    return play_events(events, count, generation);
}

static bool play_challenge_bad_character(const char *pattern,
                                         const sender_profile_t *profile,
                                         uint32_t generation)
{
    sender_event_t events[SENDER_PROFILE_MAX_EVENTS];
    size_t count = sender_profile_render_bad_character(profile, pattern,
                                                       &s_sender_rng, events,
                                                       SENDER_PROFILE_MAX_EVENTS);
    return play_events(events, count, generation);
}

/*
 * "Challenge" skill sends occasional mid-word sending mistakes (a wrong
 * character corrected with an error signal — see play_challenge_bad_character())
 * to mimic a real, slightly fallible operator. The mistakes are scheduled
 * ahead of time into a fixed RECEIVE_WORDS_ERROR_WINDOW_WORDS-word window
 * rather than rolled independently per word, so they land with realistic
 * irregular spacing instead of either clustering or (with a per-word coin
 * flip) sometimes not appearing across an entire long session:
 *  - always exactly one error in slots 1-4 of the window (slots 2-4 if the
 *    previous window's error fell on its very last word, so two error words
 *    never sit back-to-back across a window boundary)
 *  - a second, independent error in slots 6-9 with
 *    RECEIVE_WORDS_ERROR_SECOND_PER_WINDOW_PERCENT probability, nudged away
 *    from the slot immediately after the first so the two never sit adjacent
 *    either
 * challenge_next_word_should_error() additionally refuses to fire on the very
 * first word of a session or immediately after another error word, so a
 * trainee always gets at least one clean word to recover their copy.
 */
static void plan_challenge_error_window(void)
{
    memset(s_challenge_error_slots, 0, sizeof(s_challenge_error_slots));

    uint8_t first_min = s_challenge_last_word_error ? 2U : 1U;
    uint8_t first_slot = first_min + (uint8_t)(esp_random() % (5U - first_min));
    s_challenge_error_slots[first_slot] = true;

    if ((esp_random() % 100U) < RECEIVE_WORDS_ERROR_SECOND_PER_WINDOW_PERCENT) {
        uint8_t second_slot = 6U + (uint8_t)(esp_random() % 4U);
        if (second_slot == (uint8_t)(first_slot + 1U)) {
            second_slot++;
        }
        if (second_slot >= RECEIVE_WORDS_ERROR_WINDOW_WORDS) {
            second_slot = RECEIVE_WORDS_ERROR_WINDOW_WORDS - 1U;
        }
        if (second_slot > 0U && !s_challenge_error_slots[second_slot - 1U]) {
            s_challenge_error_slots[second_slot] = true;
        }
    }
}

static void reset_challenge_error_scheduler(void)
{
    s_challenge_error_window_pos = 0;
    s_challenge_first_word_pending = true;
    s_challenge_last_word_error = false;
    plan_challenge_error_window();
}

static bool challenge_next_word_should_error(bool allow_error)
{
    bool inject = s_challenge_error_slots[s_challenge_error_window_pos] &&
                  !s_challenge_first_word_pending &&
                  !s_challenge_last_word_error &&
                  allow_error;

    s_challenge_first_word_pending = false;
    s_challenge_last_word_error = inject;
    s_challenge_error_window_pos++;
    if (s_challenge_error_window_pos >= RECEIVE_WORDS_ERROR_WINDOW_WORDS) {
        s_challenge_error_window_pos = 0;
        plan_challenge_error_window();
    }

    return inject;
}

static void post_entry_prefix(size_t entry_len);
static void post_entry_newline_if_needed(void);
static void post_answer_char(char ch);

static size_t count_sendable_words(const char *entry)
{
    size_t count = 0;
    bool in_word = false;
    bool word_sendable = false;

    if (entry == NULL) {
        return 0;
    }

    for (size_t i = 0;; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (raw != '\0' && raw != ' ') {
            in_word = true;
            if (app_morse_encode_char((char)toupper(raw)) != NULL) {
                word_sendable = true;
            }
            continue;
        }

        if (in_word && word_sendable) {
            count++;
        }
        if (raw == '\0') {
            break;
        }
        in_word = false;
        word_sendable = false;
    }

    return count;
}

static bool find_sendable_word(const char *entry,
                               size_t target_word,
                               size_t *start,
                               size_t *end)
{
    size_t word_index = 0;
    bool in_word = false;
    bool word_sendable = false;
    size_t word_start = 0;

    if (entry == NULL || start == NULL || end == NULL) {
        return false;
    }

    for (size_t i = 0;; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (raw != '\0' && raw != ' ') {
            if (!in_word) {
                in_word = true;
                word_sendable = false;
                word_start = i;
            }
            if (app_morse_encode_char((char)toupper(raw)) != NULL) {
                word_sendable = true;
            }
            continue;
        }

        if (in_word && word_sendable) {
            if (word_index == target_word) {
                *start = word_start;
                *end = i;
                return true;
            }
            word_index++;
        }

        if (raw == '\0') {
            break;
        }
        in_word = false;
        word_sendable = false;
    }

    return false;
}

static bool select_challenge_error_word(const char *entry,
                                        receive_words_sender_skill_t skill,
                                        size_t *target_word)
{
    if (skill != RECEIVE_WORDS_SKILL_CHALLENGE || target_word == NULL) {
        return false;
    }

    size_t word_count = count_sendable_words(entry);
    bool selected = false;

    for (size_t i = 0; i < word_count; i++) {
        if (challenge_next_word_should_error(!selected)) {
            *target_word = i;
            selected = true;
        }
    }

    return selected;
}

static size_t count_sendable_chars_range(const char *entry, size_t start, size_t end)
{
    size_t count = 0;

    for (size_t i = start; i < end; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (app_morse_encode_char((char)toupper(raw)) != NULL) {
            count++;
        }
    }

    return count;
}

static bool range_has_later_sendable_char(const char *entry, size_t start, size_t end)
{
    for (size_t i = start; i < end; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (app_morse_encode_char((char)toupper(raw)) != NULL) {
            return true;
        }
    }

    return false;
}

static bool play_normal_word_range(const char *entry,
                                   size_t start,
                                   size_t end,
                                   const sender_profile_t *profile,
                                   uint32_t generation)
{
    for (size_t i = start; i < end; i++) {
        unsigned char raw = (unsigned char)entry[i];
        char ch = (char)toupper(raw);
        const char *pattern = app_morse_encode_char(ch);
        if (pattern == NULL) {
            continue;
        }

        if (!active_for_generation(generation)) {
            return false;
        }
        post_answer_char(ch);
        if (!play_pattern(pattern, profile, generation)) {
            return false;
        }

        if (range_has_later_sendable_char(entry, i + 1U, end) &&
            !play_audio_delay(false,
                              sender_profile_char_gap_ms(profile),
                              generation)) {
            return false;
        }
    }

    return true;
}

static bool post_space_and_play_word_gap(const char *entry,
                                         size_t *index,
                                         const sender_profile_t *profile,
                                         uint32_t generation)
{
    if (index == NULL) {
        return false;
    }

    post_answer_char(' ');
    while (entry[*index + 1U] == ' ') {
        (*index)++;
    }

    if (entry[*index + 1U] != '\0' &&
        !play_audio_delay(false,
                          sender_profile_word_gap_ms(profile),
                          generation)) {
        return false;
    }

    return true;
}

static bool play_challenge_error_entry(const char *entry,
                                       size_t target_word,
                                       const sender_profile_t *profile,
                                       uint32_t generation)
{
    size_t word_count = count_sendable_words(entry);
    if (word_count == 0U) {
        return true;
    }

    size_t target_start = 0;
    size_t target_end = 0;
    if (!find_sendable_word(entry, target_word, &target_start, &target_end)) {
        return true;
    }

    size_t target_sendable = count_sendable_chars_range(entry, target_start, target_end);
    if (target_sendable == 0U) {
        return true;
    }

    size_t fail_index = esp_random() % target_sendable;
    size_t sendable_index = 0;
    size_t entry_len = strlen(entry);
    bool phrase = strchr(entry, ' ') != NULL;

    if (phrase) {
        post_entry_newline_if_needed();
    } else {
        post_entry_prefix(entry_len);
    }

    for (size_t i = 0; entry[i] != '\0'; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (raw == ' ') {
            if (!post_space_and_play_word_gap(entry, &i, profile, generation)) {
                return false;
            }
            continue;
        }

        if (i < target_start || i >= target_end) {
            char ch = (char)toupper(raw);
            const char *pattern = app_morse_encode_char(ch);
            if (pattern == NULL) {
                continue;
            }

            if (!active_for_generation(generation)) {
                return false;
            }
            post_answer_char(ch);
            if (!play_pattern(pattern, profile, generation)) {
                return false;
            }

            if (entry[i + 1U] != '\0' && entry[i + 1U] != ' ' &&
                !play_audio_delay(false,
                                  sender_profile_char_gap_ms(profile),
                                  generation)) {
                return false;
            }
            continue;
        }

        while (i < target_end) {
            raw = (unsigned char)entry[i];
            char ch = (char)toupper(raw);
            const char *pattern = app_morse_encode_char(ch);
            if (pattern == NULL) {
                i++;
                continue;
            }

            if (sendable_index == fail_index) {
                post_answer_char('?');
                if (!play_challenge_bad_character(pattern, profile, generation)) {
                    return false;
                }
                if (!play_audio_delay(false,
                                      sender_profile_char_gap_ms(profile),
                                      generation)) {
                    return false;
                }
                post_answer_char(' ');
                if (!play_challenge_correction_signal(profile, generation)) {
                    return false;
                }
                post_receive_recolor_last_word();
                if (!play_audio_delay(false,
                                      sender_profile_thinking_gap_ms(profile),
                                      generation)) {
                    return false;
                }
                if (!play_normal_word_range(entry, target_start, target_end,
                                            profile, generation)) {
                    return false;
                }
                i = target_end - 1U;
                break;
            }

            if (!play_pattern(pattern, profile, generation)) {
                return false;
            }
            post_answer_char(ch);

            sendable_index++;
            if (sendable_index <= fail_index &&
                range_has_later_sendable_char(entry, i + 1U, target_end) &&
                !play_audio_delay(false,
                                  sender_profile_char_gap_ms(profile),
                                  generation)) {
                return false;
            }
            i++;
        }
    }

    if (phrase && active_for_generation(generation)) {
        post_receive_text("\n");
        s_line_chars = 0;
    }

    return true;
}

static void post_entry_prefix(size_t entry_len)
{
    if (s_line_chars > 0U && (s_line_chars + 1U + entry_len) > RECEIVE_WORDS_LINE_CHARS) {
        post_receive_text("\n");
        s_line_chars = 0;
    } else if (s_line_chars > 0U) {
        post_receive_text(" ");
        s_line_chars++;
    }
}

static void post_entry_newline_if_needed(void)
{
    if (s_line_chars > 0U) {
        post_receive_text("\n");
        s_line_chars = 0;
    }
}

static void post_answer_char(char ch)
{
    char text[2] = { ch, '\0' };
    post_receive_text(text);
    if (s_line_chars < UINT8_MAX) {
        s_line_chars++;
    }
}

static bool selector_contains(const receive_words_selector_t *selector,
                              const char *entry, size_t recent_count)
{
    if (selector == NULL || entry == NULL) {
        return false;
    }

    if (recent_count > selector->count) {
        recent_count = selector->count;
    }
    for (size_t i = 0; i < recent_count; i++) {
        if (strcmp(selector->recent[i], entry) == 0) {
            return true;
        }
    }
    return false;
}

static void selector_remember(receive_words_selector_t *selector,
                              const char *entry)
{
    if (selector == NULL || entry == NULL) {
        return;
    }

    size_t move_count = selector->count;
    if (move_count >= RECEIVE_WORDS_RECENT_ENTRY_COUNT) {
        move_count = RECEIVE_WORDS_RECENT_ENTRY_COUNT - 1U;
    } else {
        selector->count++;
    }
    memmove(&selector->recent[1], &selector->recent[0],
            move_count * sizeof(selector->recent[0]));
    selector->recent[0] = entry;
}

static const char *select_entry(const char *const *entries, size_t entry_count,
                                const receive_words_selector_t *selector)
{
    if (entries == NULL || entry_count == 0U) {
        return NULL;
    }

    size_t recent_count = selector != NULL ? selector->count : 0U;
    for (;;) {
        const char *selected = NULL;
        size_t eligible_count = 0U;

        // Reservoir sampling keeps every eligible entry equally likely while
        // avoiding an allocation proportional to the (potentially large) list.
        for (size_t i = 0; i < entry_count; i++) {
            if (selector_contains(selector, entries[i], recent_count)) {
                continue;
            }
            eligible_count++;
            if ((esp_random() % eligible_count) == 0U) {
                selected = entries[i];
            }
        }
        if (selected != NULL) {
            return selected;
        }

        // A tiny or duplicate-heavy list may not contain an entry outside the
        // full history. Drop the oldest restriction first, but never fail.
        if (recent_count == 0U) {
            return entries[esp_random() % entry_count];
        }
        recent_count--;
    }
}

static const char *next_entry(receive_words_options_t options,
                              const receive_words_selector_t *selector)
{
    options = normalize_options(&options);
    receive_words_list_t *list = &s_word_lists[options.list_index];

    if (list->count > 0U) {
        return select_entry((const char *const *)list->entries, list->count,
                            selector);
    }

    return select_entry(FALLBACK_WORDS,
                        sizeof(FALLBACK_WORDS) / sizeof(FALLBACK_WORDS[0]),
                        selector);
}

static bool play_entry(const char *entry, uint32_t generation,
                       bool allow_challenge, bool show_text)
{
    if (entry == NULL || entry[0] == '\0') {
        return true;
    }

    receive_words_options_t options = current_options();
    app_speed_settings_t speed = current_speed_settings();
    sender_profile_t sender = entry_sender_profile(options, &speed);
    const sender_profile_t *profile = &sender;
    size_t entry_len = strlen(entry);
    bool phrase = strchr(entry, ' ') != NULL;
    size_t challenge_error_word = 0;
    bool inject_error = allow_challenge &&
        select_challenge_error_word(entry, options.sender_skill, &challenge_error_word);
    uint8_t saved_line_chars = s_line_chars;
    s_suppress_receive_text = !show_text;

    if (!active_for_generation(generation)) {
        return false;
    }

    if (inject_error) {
        return play_challenge_error_entry(entry,
                                          challenge_error_word,
                                          profile,
                                          generation);
    }

    if (phrase) {
        post_entry_newline_if_needed();
    } else {
        post_entry_prefix(entry_len);
    }

    for (size_t i = 0; entry[i] != '\0'; i++) {
        unsigned char raw = (unsigned char)entry[i];
        if (raw == ' ') {
            if (!active_for_generation(generation)) {
                return false;
            }
            post_answer_char(' ');
            while (entry[i + 1U] == ' ') {
                i++;
            }
            if (entry[i + 1U] != '\0' &&
                !play_audio_delay(false,
                                  sender_profile_word_gap_ms(profile),
                                  generation)) {
                return false;
            }
            continue;
        }

        char ch = (char)toupper(raw);
        const char *pattern = app_morse_encode_char(ch);
        if (pattern == NULL) {
            continue;
        }

        if (!active_for_generation(generation)) {
            return false;
        }
        post_answer_char(ch);
        if (!play_pattern(pattern, profile, generation)) {
            return false;
        }

        if (entry[i + 1U] != '\0' && entry[i + 1U] != ' ' &&
            !play_audio_delay(false,
                              sender_profile_char_gap_ms(profile),
                              generation)) {
            return false;
        }
    }

    if (phrase && active_for_generation(generation)) {
        post_receive_text("\n");
        s_line_chars = 0;
    }

    bool active = active_for_generation(generation);
    s_suppress_receive_text = false;
    if (!show_text) s_line_chars = saved_line_chars;
    return active;
}

typedef struct {
    char text[RECEIVE_WORDS_TTS_TEXT_MAX];
    int16_t *pcm;
    size_t samples;
    esp_err_t result;
    SemaphoreHandle_t done;
    uint32_t generation;
    atomic_bool cancelled;
    bool ready;
    bool conditioned;
} receive_words_tts_job_t;

static bool receive_words_tts_cancelled(void *context)
{
    const receive_words_tts_job_t *job = context;
    return job == NULL ||
           atomic_load_explicit(&job->cancelled, memory_order_acquire) ||
           !active_for_generation(job->generation);
}

static void receive_words_tts_task(void *arg)
{
    receive_words_tts_job_t *job = arg;
    job->result = sanotts_engine_synthesize(job->text, job->pcm,
        RECEIVE_WORDS_TTS_MAX_SAMPLES, &job->samples, NULL,
        receive_words_tts_cancelled, job);
    xSemaphoreGive(job->done);
    vTaskDeleteWithCaps(NULL);
}

static bool start_tts_job(receive_words_tts_job_t *job, const char *text,
                          int16_t *pcm, uint32_t generation,
                          bool explain_abbreviations)
{
    memset(job, 0, sizeof(*job));
    atomic_init(&job->cancelled, false);
    esp_err_t format_result = cw_abbreviations_format_speech(
        text, explain_abbreviations, job->text, sizeof(job->text) - 2U);
    if (format_result != ESP_OK) {
        ESP_LOGW(TAG, "Cannot prepare TTS phrase \"%s\" (%s)", text,
                 esp_err_to_name(format_result));
        return false;
    }
    size_t length = strlen(job->text);
    if (length == 0U || length + 2U > sizeof(job->text)) return false;
    bool terminal = job->text[length - 1U] == '.' ||
                    job->text[length - 1U] == '!' ||
                    job->text[length - 1U] == '?';
    if (!terminal) job->text[length++] = '.';
    job->text[length] = '\0';
    ESP_LOGD(TAG, "TTS phrase: \"%s\" -> \"%s\" explain=%d", text,
             job->text, explain_abbreviations);
    job->pcm = pcm; job->generation = generation;
    job->result = ESP_ERR_INVALID_STATE;
    job->done = xSemaphoreCreateBinary();
    if (job->done == NULL) return false;
    TaskHandle_t task = NULL;
    if (xTaskCreatePinnedToCoreWithCaps(receive_words_tts_task, "words_tts",
            RECEIVE_WORDS_TTS_STACK, job, RECEIVE_WORDS_TTS_PRIORITY, &task,
            APP_TASK_CORE_APP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        vSemaphoreDelete(job->done); job->done = NULL; return false;
    }
    return true;
}

static void cancel_tts_job(receive_words_tts_job_t *job)
{
    if (job != NULL && job->done != NULL) {
        atomic_store_explicit(&job->cancelled, true, memory_order_release);
    }
}

static bool speech_requested(void)
{
    return atomic_load_explicit(&s_say_before, memory_order_acquire) ||
           atomic_load_explicit(&s_say_after, memory_order_acquire);
}

static bool finish_tts_job(receive_words_tts_job_t *job)
{
    if (job == NULL || job->done == NULL) return false;
    xSemaphoreTake(job->done, portMAX_DELAY);
    vSemaphoreDelete(job->done); job->done = NULL;
    job->ready = job->result == ESP_OK && job->samples > 0U;
    if (!job->ready && active_for_generation(job->generation))
        ESP_LOGW(TAG, "TTS synthesis failed (%s)", esp_err_to_name(job->result));
    return job->ready;
}

static bool play_tts_job(receive_words_tts_job_t *job)
{
    if (!job->ready && !finish_tts_job(job)) return false;
    if (!job->conditioned) {
        if (sanotts_engine_process_pcm(job->pcm,
                                       RECEIVE_WORDS_TTS_MAX_SAMPLES,
                                       &job->samples) != ESP_OK) return false;
        job->conditioned = true;
    }
    esp_err_t ret = morse_audio_play_speech_pcm_24k(job->pcm, job->samples);
    if (ret != ESP_OK) ESP_LOGW(TAG, "speech playback failed (%s)", esp_err_to_name(ret));
    return ret == ESP_OK && active_for_generation(job->generation);
}

static void receive_words_task(void *arg)
{
    (void)arg;
    uint32_t generation = current_generation();
    bool clear_text = false;
    if (lock_state(pdMS_TO_TICKS(20))) {
        clear_text = s_clear_on_next_start;
        s_clear_on_next_start = false;
        xSemaphoreGive(s_lock);
    }
    if (clear_text) {
        s_line_chars = 0;
        post_receive_clear();
    }

    receive_words_options_t options = current_options();
    const bool speech_enabled = true;
    int16_t *pcm[2] = {NULL, NULL};
    bool tts_available = false;
    if (speech_enabled && sanotts_engine_init() == ESP_OK) {
        pcm[0] = heap_caps_malloc(RECEIVE_WORDS_TTS_MAX_SAMPLES * sizeof(int16_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        pcm[1] = heap_caps_malloc(RECEIVE_WORDS_TTS_MAX_SAMPLES * sizeof(int16_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        tts_available = pcm[0] != NULL && pcm[1] != NULL;
    }
    if (speech_enabled && !tts_available)
        ESP_LOGW(TAG, "Speech unavailable; continuing Receive Words in Morse-only mode");

    const int64_t deadline_us = esp_timer_get_time() +
        (int64_t)options.duration_minutes * 60LL * 1000000LL;
    receive_words_selector_t selector = {0};
    const char *previous = NULL;
    const char *entry = next_entry(options, &selector);
    receive_words_tts_job_t jobs[2] = {0};
    unsigned slot = 0;

    while (active_for_generation(generation)) {
        if (esp_timer_get_time() >= effective_deadline_us(deadline_us)) break;
        selector_remember(&selector, entry);
        atomic_store_explicit(&s_navigation_request, 0, memory_order_release);
        bool job_started = jobs[slot].done != NULL || jobs[slot].ready;
        if (!job_started && tts_available && speech_requested()) {
            job_started = start_tts_job(&jobs[slot], entry, pcm[slot],
                                        generation,
                                        options.explain_abbreviations);
        }
        ESP_LOGD(TAG, "send \"%s\" at %u WPM, recognition=%us before=%d after=%d",
                 entry, (unsigned)current_wpm(),
                 (unsigned)options.recognition_time_s,
                 atomic_load_explicit(&s_say_before, memory_order_acquire),
                 atomic_load_explicit(&s_say_after, memory_order_acquire));

        if (atomic_load_explicit(&s_say_before, memory_order_acquire) && job_started) {
            post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_SAY_BEFORE, 0, deadline_us);
            if (!play_tts_job(&jobs[slot])) goto entry_interrupted;
        }
        post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_MORSE_FIRST, 0, deadline_us);
        if (!play_entry(entry, generation, true, true)) goto entry_interrupted;
        if (!wait_copy_interval((uint32_t)options.recognition_time_s * 1000U,
                                generation, deadline_us)) goto entry_interrupted;
        if (atomic_load_explicit(&s_say_after, memory_order_acquire) && job_started) {
            post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_SAY_AFTER, 100, deadline_us);
            if (!play_tts_job(&jobs[slot])) goto entry_interrupted;
        }

        /* Prepare the following entry while the current entry is repeated in
         * Morse and during the natural inter-entry pause. The alternate PCM
         * slot remains owned by this speculative job until it is consumed or
         * explicitly cancelled on navigation/session shutdown. */
        const char *next = NULL;
        unsigned next_slot = slot ^ 1U;
        if (esp_timer_get_time() < effective_deadline_us(deadline_us)) {
            next = next_entry(options, &selector);
            if (tts_available && speech_requested()) {
                (void)start_tts_job(&jobs[next_slot], next, pcm[next_slot],
                                    generation,
                                    options.explain_abbreviations);
            }
        }

        post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_MORSE_REPEAT, 100, deadline_us);
        if (!play_entry(entry, generation, false, false)) goto entry_interrupted;

        if (jobs[slot].done != NULL) (void)finish_tts_job(&jobs[slot]);
        memset(&jobs[slot], 0, sizeof(jobs[slot]));
        previous = entry;
        if (esp_timer_get_time() >= effective_deadline_us(deadline_us) || next == NULL) break;
        entry = next;
        slot = next_slot;
        if (!sleep_while_active(RECEIVE_WORDS_PRE_CUE_DELAY_MS, generation)) {
            if (navigation_pending()) goto entry_interrupted;
            break;
        }
        if (esp_timer_get_time() >= effective_deadline_us(deadline_us)) break;
        if (!play_next_entry_cue(generation, deadline_us)) {
            if (navigation_pending()) goto entry_interrupted;
            break;
        }
        if (esp_timer_get_time() >= effective_deadline_us(deadline_us)) break;
        if (!sleep_while_active(RECEIVE_WORDS_POST_CUE_DELAY_MS, generation)) {
            if (navigation_pending()) goto entry_interrupted;
            break;
        }
        continue;

entry_interrupted:
        for (unsigned i = 0; i < 2; i++) cancel_tts_job(&jobs[i]);
        for (unsigned i = 0; i < 2; i++) {
            if (jobs[i].done != NULL) (void)finish_tts_job(&jobs[i]);
            memset(&jobs[i], 0, sizeof(jobs[i]));
        }
        if (!active_for_generation(generation)) break;
        int navigation = atomic_exchange_explicit(&s_navigation_request, 0,
                                                   memory_order_acq_rel);
        if (navigation == RECEIVE_WORDS_NAV_PREVIOUS && previous != NULL) {
            entry = previous;
        } else if (navigation == RECEIVE_WORDS_NAV_NEXT) {
            previous = entry;
            entry = next_entry(options, &selector);
        }
        slot ^= 1U;
    }

    for (unsigned i = 0; i < 2; i++) cancel_tts_job(&jobs[i]);
    for (unsigned i = 0; i < 2; i++) {
        if (jobs[i].done != NULL) (void)finish_tts_job(&jobs[i]);
        heap_caps_free(pcm[i]);
    }
    if (active_for_generation(generation)) {
        (void)set_session_active(false);
        morse_audio_set_gate(false);
        post_receive_status();
    }
    post_receive_words_progress(UI_RECEIVE_WORDS_STAGE_IDLE, 0, deadline_us);
}
esp_err_t receive_words_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            ESP_LOGE(TAG, "failed to create receive_words mutex");
            return ESP_ERR_NO_MEM;
        }
    }

    if (!s_settings_loaded) {
        app_settings_t settings;
        app_settings_get(&settings);

        if (lock_state(pdMS_TO_TICKS(50))) {
            s_wpm = clamp_wpm(settings.speed.char_wpm);
            s_settings_loaded = true;
            xSemaphoreGive(s_lock);
        }
    }

    if (s_word_list_count == 0U) {
        ESP_RETURN_ON_ERROR(receive_words_refresh_lists(), TAG,
                            "receive words list discovery failed");
    }

    return ESP_OK;
}

esp_err_t receive_words_start(const receive_words_options_t *options, bool clear_text)
{
    ESP_RETURN_ON_ERROR(receive_words_init(), TAG, "receive words init failed");
    ESP_RETURN_ON_ERROR(receive_words_refresh_lists(), TAG,
                        "receive words list refresh failed");

    receive_words_options_t normalized = normalize_options(options);
    receive_words_list_t *list = &s_word_lists[normalized.list_index];
    esp_err_t load_ret = receive_words_load_list(list);
    if (load_ret != ESP_OK && list->count == 0U) {
        ESP_LOGW(TAG, "Receive Words using built-in fallback words for list '%s'",
                 list->name);
    }

    uint8_t start_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;
    if (lock_state(pdMS_TO_TICKS(50))) {
        app_settings_t settings;
        app_settings_get(&settings);
        s_wpm = clamp_wpm(settings.speed.char_wpm);
        start_wpm = s_wpm;
        s_options = normalized;
        reset_challenge_error_scheduler();
        s_clear_on_next_start = clear_text;
        xSemaphoreGive(s_lock);
    } else {
        return ESP_ERR_TIMEOUT;
    }

    atomic_store_explicit(&s_paused, false, memory_order_release);
    atomic_store_explicit(&s_pause_started_us, 0, memory_order_release);
    atomic_store_explicit(&s_pause_extension_us, 0, memory_order_release);
    atomic_store_explicit(&s_navigation_request, 0, memory_order_release);
    atomic_store_explicit(&s_say_before, normalized.say_before, memory_order_release);
    atomic_store_explicit(&s_say_after, normalized.say_after, memory_order_release);
    (void)set_session_active(true);
    post_receive_status();
    esp_err_t worker_ret = activity_worker_start(
        receive_words_task, NULL, pdMS_TO_TICKS(2000));
    if (worker_ret != ESP_OK) {
        (void)set_session_active(false);
        return worker_ret;
    }
    ESP_LOGI(TAG, "Receive Words started: global=%u WPM active=%u WPM from %s (%u entries)",
             (unsigned)start_wpm, (unsigned)current_wpm(),
             list->name, (unsigned)list->count);
    return ESP_OK;
}

void receive_words_stop(void)
{
    (void)set_session_active(false);
    atomic_store_explicit(&s_paused, false, memory_order_release);
    atomic_store_explicit(&s_pause_started_us, 0, memory_order_release);
    atomic_store_explicit(&s_pause_extension_us, 0, memory_order_release);
    (void)morse_audio_abort();
    morse_audio_set_gate(false);
    post_receive_status();
    ESP_LOGI(TAG, "Receive Words stopped");
}

void receive_words_set_paused(bool paused)
{
    bool was_paused = atomic_exchange_explicit(&s_paused, paused,
                                               memory_order_acq_rel);
    if (paused && !was_paused) {
        atomic_store_explicit(&s_pause_started_us, esp_timer_get_time(),
                              memory_order_release);
    } else if (!paused && was_paused) {
        int64_t started_us = atomic_exchange_explicit(&s_pause_started_us, 0,
                                                      memory_order_acq_rel);
        if (started_us > 0) {
            atomic_fetch_add_explicit(&s_pause_extension_us,
                                      esp_timer_get_time() - started_us,
                                      memory_order_acq_rel);
        }
    }
    if (paused) {
        if (atomic_load_explicit(&s_next_cue_playing, memory_order_acquire)) {
            (void)morse_audio_abort();
        }
        morse_audio_set_gate(false);
    }
}

void receive_words_navigate(receive_words_navigation_t navigation)
{
    if (navigation < RECEIVE_WORDS_NAV_RESTART || navigation > RECEIVE_WORDS_NAV_NEXT) return;
    atomic_store_explicit(&s_navigation_request, navigation, memory_order_release);
    (void)morse_audio_abort();
}

void receive_words_set_say_before(bool enabled)
{
    atomic_store_explicit(&s_say_before, enabled, memory_order_release);
}

void receive_words_set_say_after(bool enabled)
{
    atomic_store_explicit(&s_say_after, enabled, memory_order_release);
}

bool receive_words_active(void)
{
    return is_active_locked();
}

uint8_t receive_words_get_wpm(void)
{
    return current_wpm();
}

esp_err_t receive_words_set_wpm(uint8_t wpm)
{
    wpm = clamp_wpm(wpm);

    if (!lock_state(pdMS_TO_TICKS(50))) {
        return ESP_ERR_TIMEOUT;
    }

    s_wpm = wpm;
    xSemaphoreGive(s_lock);

    post_receive_status();
    ESP_LOGI(TAG, "Receive Words speed set to %u WPM", (unsigned)wpm);
    return ESP_OK;
}

esp_err_t receive_words_adjust_wpm(int delta)
{
    uint8_t next_wpm = APP_SETTINGS_SPEED_DEFAULT_WPM;

    if (!lock_state(pdMS_TO_TICKS(50))) {
        return ESP_ERR_TIMEOUT;
    }

    int adjusted = (int)s_wpm + delta;
    if (adjusted < APP_SETTINGS_SPEED_MIN_WPM) {
        adjusted = APP_SETTINGS_SPEED_MIN_WPM;
    } else if (adjusted > APP_SETTINGS_SPEED_MAX_WPM) {
        adjusted = APP_SETTINGS_SPEED_MAX_WPM;
    }

    s_wpm = (uint8_t)adjusted;
    next_wpm = s_wpm;
    xSemaphoreGive(s_lock);

    esp_err_t persist_ret = persist_current_wpm(next_wpm);
    if (persist_ret != ESP_OK) {
        ESP_LOGW(TAG, "Receive Words speed persistence failed (%s)",
                 esp_err_to_name(persist_ret));
    }

    post_receive_status();
    ESP_LOGI(TAG, "Receive Words speed adjusted to %u WPM", (unsigned)next_wpm);
    return persist_ret;
}
