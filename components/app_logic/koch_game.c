#include "koch_game.h"

#include "activity_worker.h"
#include "app_morse.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "sanotts_engine.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "koch_game";

enum {
    KOCH_INPUT_QUEUE_LEN = 16,
    KOCH_STANDBY_MS = 2000,
    KOCH_RECOGNITION_MS = 5000,
    KOCH_REVEAL_HOLD_MS = 1000,
    KOCH_NO_ANSWER_MS = 5000,
    KOCH_CORRECT_DISPLAY_MS = 2000,
    KOCH_INCORRECT_REPLAY_GAP_MS = 2000,
    KOCH_TTS_MAX_SECONDS = 12,
    KOCH_TTS_MAX_SAMPLES = SANOTTS_SAMPLE_RATE_HZ * KOCH_TTS_MAX_SECONDS,
    KOCH_TTS_STACK = 64 * 1024,
    KOCH_TTS_PRIORITY = 5,
};

typedef struct {
    const char *display;
    const char *pattern;
    const char *speech;
    uint8_t lesson;
} koch_token_t;

#define LETTER(token, morse, group) { token, morse, token ".", group }
#define DIGIT(token, morse, group)  { token, morse, "Number " token ".", group }

static const koch_token_t KOCH_TOKENS[] = {
    LETTER("R", ".-.", 1), LETTER("E", ".", 1), LETTER("A", ".-", 1),
    LETTER("T", "-", 2), LETTER("I", "..", 2), LETTER("N", "-.", 2),
    LETTER("P", ".--.", 3), LETTER("S", "...", 3), LETTER("G", "--.", 3),
    LETTER("L", ".-..", 4), LETTER("C", "-.-.", 4), LETTER("D", "-..", 4),
    LETTER("H", "....", 5), LETTER("O", "---", 5), LETTER("F", "..-.", 5),
    LETTER("U", "..-", 6), LETTER("W", ".--", 6), LETTER("B", "-...", 6),
    LETTER("K", "-.-", 7), LETTER("M", "--", 7), LETTER("Y", "-.--", 7),
    DIGIT("5", ".....", 8), DIGIT("9", "----.", 8),
    { ",", "--..--", "comma.", 8 },
    LETTER("Q", "--.-", 9), LETTER("X", "-..-", 9), LETTER("V", "...-", 9),
    DIGIT("7", "--...", 10), DIGIT("3", "...--", 10),
    { "?", "..--..", "question mark.", 10 },
    { "<AR>", ".-.-.", "A R, end of message.", 11 },
    { "<SK>", "...-.-", "S K, end of contact.", 11 },
    { "<BT>", "-...-", "B T, break, wait.", 11 },
    DIGIT("1", ".----", 12), DIGIT("6", "-....", 12),
    { ".", ".-.-.-", "period.", 12 },
    LETTER("Z", "--..", 13), LETTER("J", ".---", 13),
    { "/", "-..-.", "slash.", 13 },
    DIGIT("2", "..---", 14), DIGIT("8", "---..", 14),
    { "<BK>", "-...-.-", "B K, break in.", 14 },
    DIGIT("4", "....-", 15), DIGIT("0", "-----", 15),
};

#undef LETTER
#undef DIGIT

typedef struct {
    bool active;
    uint32_t generation;
    uint16_t lesson_mask;
    uint16_t score;
} koch_state_t;

typedef struct {
    const koch_token_t *token;
    char speech[128];
    uint32_t generation;
    int16_t *pcm;
    size_t samples;
    esp_err_t result;
    SemaphoreHandle_t done;
    atomic_bool cancelled;
    bool ready;
} koch_tts_job_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_input_queue;
static koch_state_t s_state;
static atomic_bool s_scoring_answer = false;
static atomic_uint_fast32_t s_answer_open_ms = 0;

static bool lock_state(TickType_t timeout)
{
    return s_lock != NULL && xSemaphoreTake(s_lock, timeout) == pdTRUE;
}

static void unlock_state(void)
{
    xSemaphoreGive(s_lock);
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

static uint16_t current_score(void)
{
    uint16_t score = 0;
    if (lock_state(pdMS_TO_TICKS(20))) {
        score = s_state.score;
        unlock_state();
    }
    return score;
}

static uint16_t update_score(bool correct)
{
    uint16_t score = 0;
    if (lock_state(pdMS_TO_TICKS(20))) {
        if (correct) {
            if (s_state.score < UINT16_MAX) s_state.score++;
        } else {
            s_state.score = 0;
        }
        score = s_state.score;
        unlock_state();
    }
    return score;
}

static uint16_t current_lessons(void)
{
    uint16_t mask = KOCH_GAME_DEFAULT_LESSONS;
    if (lock_state(pdMS_TO_TICKS(20))) {
        mask = s_state.lesson_mask;
        unlock_state();
    }
    return mask;
}

static uint32_t random_below(uint32_t max_value)
{
    if (max_value == 0U) return 0U;
    uint32_t threshold = (uint32_t)(-max_value) % max_value;
    uint32_t value;
    do {
        value = esp_random();
    } while (value < threshold);
    return value % max_value;
}

static bool token_is_enabled(const koch_token_t *token, uint16_t mask)
{
    return (mask & (UINT16_C(1) << (token->lesson - 1U))) != 0U;
}

static const koch_token_t *select_token(uint16_t mask,
                                        const koch_token_t *previous)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(KOCH_TOKENS) / sizeof(KOCH_TOKENS[0]); i++) {
        if (token_is_enabled(&KOCH_TOKENS[i], mask)) count++;
    }
    if (count == 0U) return &KOCH_TOKENS[0];

    bool exclude_previous = count > 1U && previous != NULL &&
                            token_is_enabled(previous, mask);
    size_t candidate_count = count - (exclude_previous ? 1U : 0U);
    size_t selected = random_below((uint32_t)candidate_count);
    for (size_t i = 0; i < sizeof(KOCH_TOKENS) / sizeof(KOCH_TOKENS[0]); i++) {
        if (!token_is_enabled(&KOCH_TOKENS[i], mask) ||
            (exclude_previous && &KOCH_TOKENS[i] == previous)) continue;
        if (selected-- == 0U) return &KOCH_TOKENS[i];
    }
    return &KOCH_TOKENS[0];
}

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0U) return;
    strlcpy(dst, src != NULL ? src : "", dst_size);
}

static void pattern_to_words(const char *pattern, char *out, size_t out_size)
{
    size_t used = 0;
    if (out == NULL || out_size == 0U) return;
    out[0] = '\0';
    for (const char *p = pattern; p != NULL && *p != '\0'; ++p) {
        /* Keep the learner-facing spelling compact and consistent with code
         * talking: a dash is displayed as "Da", while a terminal dot is
         * "Dit" and an internal dot is "Di". */
        const char *word = *p == '.' ? (p[1] == '\0' ? "Dit" : "Di") : "Da";
        int written = snprintf(out + used, out_size - used, "%s%s",
                               used == 0U ? "" : " ", word);
        if (written < 0 || (size_t)written >= out_size - used) {
            out[out_size - 1U] = '\0';
            return;
        }
        used += (size_t)written;
    }
}

static void pattern_to_speech(const char *pattern, char *out, size_t out_size)
{
    size_t used = 0;
    if (out == NULL || out_size == 0U) return;
    out[0] = '\0';
    for (const char *p = pattern; p != NULL && *p != '\0'; ++p) {
        /* Keep code-talking elements joined for TTS so it speaks one rhythmic
         * unit ("didahdit"), without word pauses between elements. The UI
         * uses pattern_to_words() and intentionally retains visible spaces. */
        const char *word = *p == '.' ? (p[1] == '\0' ? "dit" : "di") : "dah";
        int written = snprintf(out + used, out_size - used, "%s", word);
        if (written < 0 || (size_t)written >= out_size - used) {
            out[out_size - 1U] = '\0';
            return;
        }
        used += (size_t)written;
    }
}

static void post_status(const char *call, const char *answer,
                        ui_game_result_t result, ui_game_phase_t phase,
                        ui_game_focus_t focus, ui_game_activity_t activity,
                        uint16_t timer_ms,
                        uint16_t score)
{
    app_settings_t settings;
    app_settings_get(&settings);
    ui_game_status_t status = {
        .running = koch_game_active(),
        .result = result,
        .score = score,
        .wpm = settings.speed.char_wpm,
        .phase = phase,
        .focus = focus,
        .activity = activity,
        .timer_ms = timer_ms,
    };
    copy_text(status.title, sizeof(status.title), "KOCH METHOD");
    copy_text(status.prompt, sizeof(status.prompt), call);
    copy_text(status.answer, sizeof(status.answer), answer);
    ui_event_t event = {
        .type = UI_EVENT_GAME_STATUS,
        .data.game_status = status,
    };
    (void)ui_event_post(&event);
}

static void format_reveal_text(const koch_token_t *token, char *display,
                               size_t display_size, char *speech,
                               size_t speech_size)
{
    const char *kind = "character";
    unsigned char first = (unsigned char)token->display[0];
    if (token->display[1] == '\0' && first >= 'A' && first <= 'Z') {
        kind = "letter";
    } else if (token->display[1] == '\0' && first >= '0' && first <= '9') {
        kind = "number";
    }
    snprintf(display, display_size, "I send %s %s", kind, token->display);
    if (strcmp(token->display, "A") == 0) {
        snprintf(speech, speech_size, "I send letter morselettera.");
    } else if (kind[0] == 'c') {
        snprintf(speech, speech_size, "I send %s", token->speech);
    } else {
        snprintf(speech, speech_size, "I send %s %s.", kind, token->display);
    }
}

static bool sleep_active(uint32_t duration_ms, uint32_t generation)
{
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(duration_ms);
    while (active_for_generation(generation)) {
        TickType_t now = xTaskGetTickCount();
        if ((int32_t)(end - now) <= 0) return true;
        TickType_t remaining = end - now;
        vTaskDelay(remaining > pdMS_TO_TICKS(25) ? pdMS_TO_TICKS(25) : remaining);
    }
    return false;
}

static bool play_pattern(const char *pattern, uint32_t generation)
{
    app_settings_t settings;
    app_settings_get(&settings);
    uint8_t wpm = settings.speed.char_wpm;
    if (wpm < APP_SETTINGS_SPEED_MIN_WPM) wpm = APP_SETTINGS_SPEED_MIN_WPM;
    if (wpm > APP_SETTINGS_SPEED_MAX_WPM) wpm = APP_SETTINGS_SPEED_MAX_WPM;
    uint32_t dit_ms = 1200U / wpm;

    for (size_t i = 0; pattern[i] != '\0'; i++) {
        if (!active_for_generation(generation)) return false;
        uint32_t units = pattern[i] == '-' ? 3U : 1U;
        if (morse_audio_play_tone_ms(units * dit_ms) != ESP_OK) return false;
        if (pattern[i + 1U] != '\0' &&
            morse_audio_play_silence_ms(dit_ms) != ESP_OK) return false;
    }
    return active_for_generation(generation);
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

static bool tts_cancelled(void *context)
{
    koch_tts_job_t *job = context;
    return job == NULL ||
           atomic_load_explicit(&job->cancelled, memory_order_acquire) ||
           !active_for_generation(job->generation);
}

static void tts_task(void *arg)
{
    koch_tts_job_t *job = arg;
    job->result = sanotts_engine_synthesize(job->speech, job->pcm,
        KOCH_TTS_MAX_SAMPLES, &job->samples, NULL, tts_cancelled, job);
    xSemaphoreGive(job->done);
    vTaskDeleteWithCaps(NULL);
}

static bool start_tts(koch_tts_job_t *job, const koch_token_t *token,
                      const char *speech,
                      int16_t *pcm, uint32_t generation)
{
    memset(job, 0, sizeof(*job));
    atomic_init(&job->cancelled, false);
    job->token = token;
    copy_text(job->speech, sizeof(job->speech), speech);
    job->pcm = pcm;
    job->generation = generation;
    job->result = ESP_ERR_INVALID_STATE;
    job->done = xSemaphoreCreateBinary();
    if (job->done == NULL) return false;
    TaskHandle_t task = NULL;
    if (xTaskCreatePinnedToCoreWithCaps(tts_task, "koch_tts", KOCH_TTS_STACK,
            job, KOCH_TTS_PRIORITY, &task, APP_TASK_CORE_APP,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        vSemaphoreDelete(job->done);
        job->done = NULL;
        return false;
    }
    return true;
}

static bool finish_tts(koch_tts_job_t *job)
{
    if (job == NULL || job->done == NULL) return false;
    xSemaphoreTake(job->done, portMAX_DELAY);
    vSemaphoreDelete(job->done);
    job->done = NULL;
    job->ready = job->result == ESP_OK && job->samples > 0U;
    return job->ready;
}

static void cancel_tts(koch_tts_job_t *job)
{
    if (job != NULL && job->done != NULL) {
        atomic_store_explicit(&job->cancelled, true, memory_order_release);
        (void)finish_tts(job);
    }
}

static bool play_tts(koch_tts_job_t *job)
{
    if (!job->ready && !finish_tts(job)) return false;
    if (sanotts_engine_process_pcm(job->pcm, KOCH_TTS_MAX_SAMPLES,
                                   &job->samples) != ESP_OK) return false;
    return morse_audio_play_speech_pcm_24k(job->pcm, job->samples) == ESP_OK &&
           active_for_generation(job->generation);
}

static void flush_input(void)
{
    morse_input_event_t event;
    while (s_input_queue != NULL && xQueueReceive(s_input_queue, &event, 0) == pdTRUE) {
    }
}

static void canonical_answer(const morse_input_event_t *event,
                             char *out, size_t out_size)
{
    if (event == NULL || event->type == MORSE_INPUT_EVENT_UNRECOGNIZED) {
        copy_text(out, out_size, "?");
        return;
    }
    app_morse_decode_result_t decoded = {0};
    app_prosigns_settings_t prosigns = {
        .enabled_mask = APP_PROSIGN_ALL,
        .display_mode = APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE,
    };
    if (app_morse_decode_pattern(event->pattern, &prosigns, &decoded)) {
        copy_text(out, out_size, decoded.text);
    } else {
        copy_text(out, out_size, "?");
    }
}

static bool collect_answer(const koch_token_t *token, char *answer,
                           size_t answer_size, bool *correct,
                           uint32_t generation)
{
    *correct = false;
    answer[0] = '\0';
    flush_input();
    atomic_store_explicit(&s_answer_open_ms,
                          (uint32_t)(esp_timer_get_time() / 1000LL),
                          memory_order_release);
    morse_input_restart_capture(false);
    atomic_store_explicit(&s_scoring_answer, true, memory_order_release);
    int64_t deadline_us = esp_timer_get_time() +
                          (int64_t)KOCH_NO_ANSWER_MS * 1000LL;
    while (active_for_generation(generation)) {
        morse_input_event_t event = {0};
        if (xQueueReceive(s_input_queue, &event, pdMS_TO_TICKS(20)) == pdTRUE) {
            if (event.type == MORSE_INPUT_EVENT_CHARACTER ||
                event.type == MORSE_INPUT_EVENT_UNRECOGNIZED) {
                canonical_answer(&event, answer, answer_size);
                *correct = strcmp(event.pattern, token->pattern) == 0;
                atomic_store_explicit(&s_scoring_answer, false,
                                      memory_order_release);
                return true;
            }
        }
        if (esp_timer_get_time() >= deadline_us) {
            copy_text(answer, answer_size, "?");
            atomic_store_explicit(&s_scoring_answer, false,
                                  memory_order_release);
            return true;
        }
    }
    atomic_store_explicit(&s_scoring_answer, false, memory_order_release);
    return false;
}

static void koch_task(void *arg)
{
    (void)arg;
    uint32_t generation = current_generation();
    bool tts_available = sanotts_engine_init() == ESP_OK;
    int16_t *pcm = NULL;
    if (tts_available) {
        pcm = heap_caps_malloc(KOCH_TTS_MAX_SAMPLES * sizeof(*pcm),
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        tts_available = pcm != NULL;
    }
    if (!tts_available) {
        ESP_LOGW(TAG, "TTS unavailable; continuing in Morse-only mode");
    }

    const koch_token_t *previous_token = NULL;
    while (active_for_generation(generation)) {
        const koch_token_t *token = select_token(current_lessons(), previous_token);
        previous_token = token;
        koch_tts_job_t tts = {0};
        char reveal_text[24];
        char reveal_speech[64];
        format_reveal_text(token, reveal_text, sizeof(reveal_text),
                           reveal_speech, sizeof(reveal_speech));
        bool tts_started = tts_available &&
                           start_tts(&tts, token, reveal_speech, pcm, generation);

        post_status("Get Ready!", "", UI_GAME_RESULT_NONE,
                    UI_GAME_PHASE_SENDING,
                    UI_GAME_FOCUS_CALL, UI_GAME_ACTIVITY_SEND,
                    KOCH_STANDBY_MS,
                    current_score());
        if (!sleep_active(KOCH_STANDBY_MS, generation)) {
            cancel_tts(&tts);
            break;
        }

        if (!play_pattern(token->pattern, generation)) {
            cancel_tts(&tts);
            break;
        }

        post_status("", "What character did I send? Say it!", UI_GAME_RESULT_NONE,
                    UI_GAME_PHASE_ANSWERING, UI_GAME_FOCUS_ANSWER,
                    UI_GAME_ACTIVITY_USER_TALK,
                    KOCH_RECOGNITION_MS, current_score());
        if (!sleep_active(KOCH_RECOGNITION_MS, generation)) {
            cancel_tts(&tts);
            break;
        }

        post_status(reveal_text, "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_SENDING,
                    UI_GAME_FOCUS_CALL, UI_GAME_ACTIVITY_TALK, 0,
                    current_score());
        if (tts_started && !play_tts(&tts) && active_for_generation(generation)) {
            ESP_LOGW(TAG, "TTS failed for %s; continuing with Morse reveal (%s)",
                     token->display, esp_err_to_name(tts.result));
        }
        post_status(reveal_text, "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_SENDING,
                    UI_GAME_FOCUS_CALL, UI_GAME_ACTIVITY_REVEAL_SEND, 0,
                    current_score());
        /* Reinforce the just-spoken answer with the actual Morse rhythm. The
         * reveal is therefore: "I send letter R", followed by Morse R. This
         * is deliberately audio Morse rather than a synthetic di/dah phrase. */
        if (active_for_generation(generation) &&
            !play_pattern(token->pattern, generation)) break;
        if (!sleep_active(KOCH_REVEAL_HOLD_MS, generation)) break;

        char pattern_words[32];
        char result_call[96];
        pattern_to_words(token->pattern, pattern_words, sizeof(pattern_words));
        snprintf(result_call, sizeof(result_call), "The \"%s\" is \"%s\"",
                 token->display, pattern_words);

        char correction_subject[48];
        copy_text(correction_subject, sizeof(correction_subject),
                  strcmp(token->display, "A") == 0 ?
                      "morselettera" : token->speech);
        size_t subject_len = strlen(correction_subject);
        if (subject_len > 0U && correction_subject[subject_len - 1U] == '.') {
            correction_subject[subject_len - 1U] = '\0';
        }
        char pattern_speech[48];
        pattern_to_speech(token->pattern, pattern_speech,
                          sizeof(pattern_speech));
        char correction_speech[128];
        /* Incorrect-answer correction: explain the mapping, then the caller
         * below replays the authentic Morse pattern. */
        snprintf(correction_speech, sizeof(correction_speech),
                 "%s is %s.", correction_subject, pattern_speech);
        koch_tts_job_t correction_tts = {0};
        bool correction_tts_started = tts_available &&
            start_tts(&correction_tts, token, correction_speech, pcm, generation);

        char answer_prompt[160];
        snprintf(answer_prompt, sizeof(answer_prompt), "Send %s back!", token->display);
        post_status("", answer_prompt, UI_GAME_RESULT_NONE,
                    UI_GAME_PHASE_ANSWERING, UI_GAME_FOCUS_ANSWER,
                    UI_GAME_ACTIVITY_SEND,
                    KOCH_NO_ANSWER_MS, current_score());
        char answer[APP_MORSE_TOKEN_TEXT_LEN] = {0};
        bool correct = false;
        if (!collect_answer(token, answer, sizeof(answer), &correct, generation)) {
            cancel_tts(&correction_tts);
            break;
        }

        uint16_t score = update_score(correct);
        if (correct) {
            cancel_tts(&correction_tts);
            copy_text(result_call, sizeof(result_call), "CORRECT!");
            post_status(result_call, "", UI_GAME_RESULT_CORRECT,
                        UI_GAME_PHASE_RESULT, UI_GAME_FOCUS_CALL,
                        UI_GAME_ACTIVITY_CORRECT, 0, score);
            play_feedback(true, generation);
            if (!sleep_active(KOCH_CORRECT_DISPLAY_MS, generation)) break;
        } else {
            post_status(result_call, "", UI_GAME_RESULT_WRONG,
                        UI_GAME_PHASE_RESULT, UI_GAME_FOCUS_CALL,
                        UI_GAME_ACTIVITY_WRONG, 0, score);
            play_feedback(false, generation);
            if (!active_for_generation(generation)) {
                cancel_tts(&correction_tts);
                break;
            }
            post_status(result_call, "", UI_GAME_RESULT_NONE,
                        UI_GAME_PHASE_SENDING, UI_GAME_FOCUS_CALL,
                        UI_GAME_ACTIVITY_WRONG_TALK, 0, score);
            if (correction_tts_started &&
                !play_tts(&correction_tts) && active_for_generation(generation)) {
                ESP_LOGW(TAG, "Correction TTS failed for %s (%s)",
                         token->display, esp_err_to_name(correction_tts.result));
            }
            post_status(result_call, "", UI_GAME_RESULT_NONE,
                        UI_GAME_PHASE_SENDING, UI_GAME_FOCUS_CALL,
                        UI_GAME_ACTIVITY_WRONG_SEND, 0, score);
            if (!active_for_generation(generation) ||
                !play_pattern(token->pattern, generation)) break;
            if (!sleep_active(KOCH_INCORRECT_REPLAY_GAP_MS, generation)) break;
        }
    }

    atomic_store_explicit(&s_scoring_answer, false, memory_order_release);
    morse_input_set_answer_capture(false);
    heap_caps_free(pcm);
}

esp_err_t koch_game_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG,
                            "failed to create state mutex");
    }
    if (s_input_queue == NULL) {
        s_input_queue = xQueueCreate(KOCH_INPUT_QUEUE_LEN,
                                     sizeof(morse_input_event_t));
        ESP_RETURN_ON_FALSE(s_input_queue != NULL, ESP_ERR_NO_MEM, TAG,
                            "failed to create input queue");
    }
    return ESP_OK;
}

esp_err_t koch_game_start(const koch_game_options_t *options)
{
    ESP_RETURN_ON_FALSE(options != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "options are required");
    ESP_RETURN_ON_ERROR(koch_game_init(), TAG, "init failed");
    uint16_t mask = options->lesson_mask & KOCH_GAME_VALID_LESSONS;
    if (mask == 0U) mask = KOCH_GAME_DEFAULT_LESSONS;

    ESP_RETURN_ON_FALSE(lock_state(pdMS_TO_TICKS(100)), ESP_ERR_TIMEOUT, TAG,
                        "state lock timeout");
    s_state.active = true;
    s_state.generation++;
    s_state.lesson_mask = mask;
    s_state.score = 0;
    uint32_t generation = s_state.generation;
    unlock_state();

    flush_input();
    atomic_store_explicit(&s_scoring_answer, false, memory_order_release);
    morse_input_set_answer_capture(true);
    post_status("", "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_IDLE,
                UI_GAME_FOCUS_NONE, UI_GAME_ACTIVITY_IDLE, 0, 0);
    esp_err_t ret = activity_worker_start(koch_task, NULL, pdMS_TO_TICKS(2000));
    if (ret != ESP_OK) {
        if (lock_state(pdMS_TO_TICKS(100))) {
            s_state.active = false;
            s_state.generation++;
            unlock_state();
        }
        return ret;
    }
    ESP_LOGI(TAG, "started lessons=0x%04x generation=%u", mask,
             (unsigned)generation);
    return ESP_OK;
}

void koch_game_stop(void)
{
    if (!lock_state(pdMS_TO_TICKS(100))) return;
    bool was_active = s_state.active;
    s_state.active = false;
    s_state.generation++;
    unlock_state();
    morse_input_set_answer_capture(false);
    flush_input();
    (void)morse_audio_abort();
    post_status("", "", UI_GAME_RESULT_NONE, UI_GAME_PHASE_IDLE,
                UI_GAME_FOCUS_NONE, UI_GAME_ACTIVITY_IDLE, 0, 0);
    if (was_active) ESP_LOGI(TAG, "stopped");
}

void koch_game_handle_morse_event(const morse_input_event_t *event)
{
    if (event == NULL || s_input_queue == NULL || !koch_game_active()) return;
    if (!atomic_load_explicit(&s_scoring_answer, memory_order_acquire)) return;
    if (event->type != MORSE_INPUT_EVENT_CHARACTER &&
        event->type != MORSE_INPUT_EVENT_UNRECOGNIZED) return;
    uint32_t opened = (uint32_t)atomic_load_explicit(&s_answer_open_ms,
                                                     memory_order_acquire);
    if ((int32_t)(event->start_ms - opened) < 0) return;
    if (xQueueSend(s_input_queue, event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "input queue full; dropping event type=%d", (int)event->type);
    }
}

bool koch_game_active(void)
{
    bool active = false;
    if (lock_state(pdMS_TO_TICKS(20))) {
        active = s_state.active;
        unlock_state();
    }
    return active;
}

