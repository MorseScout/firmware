#include "flashcard_game.h"

#include "activity_worker.h"
#include "app_morse.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "flashcard_game";

enum { FC_QUEUE_LEN = 8, FC_RESULT_MS = 3000 };

typedef struct {
    const char *token;
    const char *pattern;
    flashcard_set_t set;
    uint8_t group;
} flashcard_t;

#define FC(token_, set_, group_) { token_, NULL, set_, group_ }
#define FCP(token_, pattern_, set_, group_) { token_, pattern_, set_, group_ }
static const flashcard_t CARDS[] = {
    FC("A", FLASHCARD_SET_LETTERS, 1), FC("B", FLASHCARD_SET_LETTERS, 6),
    FC("C", FLASHCARD_SET_LETTERS, 4), FC("D", FLASHCARD_SET_LETTERS, 4),
    FC("E", FLASHCARD_SET_LETTERS, 1), FC("F", FLASHCARD_SET_LETTERS, 5),
    FC("G", FLASHCARD_SET_LETTERS, 3), FC("H", FLASHCARD_SET_LETTERS, 5),
    FC("I", FLASHCARD_SET_LETTERS, 2), FC("J", FLASHCARD_SET_LETTERS, 13),
    FC("K", FLASHCARD_SET_LETTERS, 7), FC("L", FLASHCARD_SET_LETTERS, 4),
    FC("M", FLASHCARD_SET_LETTERS, 7), FC("N", FLASHCARD_SET_LETTERS, 2),
    FC("O", FLASHCARD_SET_LETTERS, 5), FC("P", FLASHCARD_SET_LETTERS, 3),
    FC("Q", FLASHCARD_SET_LETTERS, 9), FC("R", FLASHCARD_SET_LETTERS, 1),
    FC("S", FLASHCARD_SET_LETTERS, 3), FC("T", FLASHCARD_SET_LETTERS, 2),
    FC("U", FLASHCARD_SET_LETTERS, 6), FC("V", FLASHCARD_SET_LETTERS, 9),
    FC("W", FLASHCARD_SET_LETTERS, 6), FC("X", FLASHCARD_SET_LETTERS, 9),
    FC("Y", FLASHCARD_SET_LETTERS, 7), FC("Z", FLASHCARD_SET_LETTERS, 13),
    FC("5", FLASHCARD_SET_LETTERS, 8), FC("9", FLASHCARD_SET_LETTERS, 8),
    FC(",", FLASHCARD_SET_LETTERS, 8), FC("7", FLASHCARD_SET_LETTERS, 10),
    FC("3", FLASHCARD_SET_LETTERS, 10), FC("?", FLASHCARD_SET_LETTERS, 10),
    FCP("<AR>", ".-.-.", FLASHCARD_SET_LETTERS, 11),
    FCP("<SK>", "...-.-", FLASHCARD_SET_LETTERS, 11),
    FCP("<BT>", "-...-", FLASHCARD_SET_LETTERS, 11),
    FC("1", FLASHCARD_SET_LETTERS, 12), FC("6", FLASHCARD_SET_LETTERS, 12),
    FC(".", FLASHCARD_SET_LETTERS, 12), FC("/", FLASHCARD_SET_LETTERS, 13),
    FC("2", FLASHCARD_SET_LETTERS, 14), FC("8", FLASHCARD_SET_LETTERS, 14),
    FCP("<BK>", "-...-.-", FLASHCARD_SET_LETTERS, 14),
    FC("4", FLASHCARD_SET_LETTERS, 15), FC("0", FLASHCARD_SET_LETTERS, 15),
    FC("0", FLASHCARD_SET_NUMBERS, 10), FC("1", FLASHCARD_SET_NUMBERS, 1),
    FC("2", FLASHCARD_SET_NUMBERS, 2), FC("3", FLASHCARD_SET_NUMBERS, 3),
    FC("4", FLASHCARD_SET_NUMBERS, 4), FC("5", FLASHCARD_SET_NUMBERS, 5),
    FC("6", FLASHCARD_SET_NUMBERS, 6), FC("7", FLASHCARD_SET_NUMBERS, 7),
    FC("8", FLASHCARD_SET_NUMBERS, 8), FC("9", FLASHCARD_SET_NUMBERS, 9),
    FC(".", FLASHCARD_SET_PUNCTUATION, 1), FC(",", FLASHCARD_SET_PUNCTUATION, 2),
    FC("?", FLASHCARD_SET_PUNCTUATION, 3), FC("/", FLASHCARD_SET_PUNCTUATION, 4),
    FC("-", FLASHCARD_SET_PUNCTUATION, 5),
    FC("QTH", FLASHCARD_SET_Q_CODES, 0), FC("QSB", FLASHCARD_SET_Q_CODES, 0),
    FC("QRM", FLASHCARD_SET_Q_CODES, 0), FC("QRN", FLASHCARD_SET_Q_CODES, 0),
    FC("QRS", FLASHCARD_SET_Q_CODES, 0), FC("QRQ", FLASHCARD_SET_Q_CODES, 0),
    FC("CQ", FLASHCARD_SET_ABBREVIATIONS, 0), FC("AGN", FLASHCARD_SET_ABBREVIATIONS, 0),
    FC("RPT", FLASHCARD_SET_ABBREVIATIONS, 0), FC("TNX", FLASHCARD_SET_ABBREVIATIONS, 0),
    FC("73", FLASHCARD_SET_ABBREVIATIONS, 0), FC("DE", FLASHCARD_SET_ABBREVIATIONS, 0),
};
#undef FCP
#undef FC

typedef enum { FC_CMD_PLAY, FC_CMD_REPLAY, FC_CMD_ANSWER, FC_CMD_STOP } fc_cmd_type_t;
typedef struct {
    fc_cmd_type_t type;
    uint8_t answer;
    uint32_t generation;
    uint32_t round;
} fc_cmd_t;
typedef struct {
    bool active;
    bool playing;
    bool awaiting_answer;
    uint32_t generation;
    uint32_t round;
    flashcard_game_options_t options;
    uint16_t score;
    uint16_t current;
    uint16_t choices[4];
    uint8_t correct_index;
} fc_state_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_queue;
static fc_state_t s_state;

static bool lock_state(void) { return s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) == pdTRUE; }
static void unlock_state(void) { xSemaphoreGive(s_lock); }
static uint32_t random_below(uint32_t n) { return n ? esp_random() % n : 0; }

static bool active_for_generation(uint32_t generation)
{
    bool active = false;
    if (lock_state()) {
        active = s_state.active && s_state.generation == generation;
        unlock_state();
    }
    return active;
}

static bool eligible(size_t index, const flashcard_game_options_t *options)
{
    const flashcard_t *card = &CARDS[index];
    if (card->set != options->set) return false;
    return card->group == 0U ||
           (options->selection_mask & (UINT16_C(1) << (card->group - 1U))) != 0U;
}

static size_t collect_eligible(uint16_t *indices, size_t capacity,
                               const flashcard_game_options_t *options)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(CARDS) / sizeof(CARDS[0]) && count < capacity; i++) {
        if (eligible(i, options)) indices[count++] = (uint16_t)i;
    }
    return count;
}

static size_t collect_set(uint16_t *indices, size_t capacity, flashcard_set_t set)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(CARDS) / sizeof(CARDS[0]) && count < capacity; i++) {
        if (CARDS[i].set == set) indices[count++] = (uint16_t)i;
    }
    return count;
}

static void post_status(ui_flashcard_phase_t phase, ui_game_result_t result,
                        int8_t selected)
{
    ui_event_t event = { .type = UI_EVENT_FLASHCARD_STATUS };
    ui_flashcard_status_t *status = &event.data.flashcard;
    if (!lock_state()) return;
    status->phase = phase;
    status->result = result;
    status->score = s_state.score;
    status->selected_index = selected;
    status->correct_index = (int8_t)s_state.correct_index;
    status->running = s_state.active;
    app_settings_t settings;
    app_settings_get(&settings);
    status->wpm = settings.speed.char_wpm;
    for (size_t i = 0; i < 4U; i++) {
        strlcpy(status->answers[i], CARDS[s_state.choices[i]].token,
                sizeof(status->answers[i]));
    }
    unlock_state();
    (void)ui_event_post(&event);
}

static bool play_current(void)
{
    char token[12];
    const char *joined_pattern;
    uint32_t generation;
    if (!lock_state()) return false;
    if (!s_state.active) {
        unlock_state();
        return false;
    }
    generation = s_state.generation;
    strlcpy(token, CARDS[s_state.current].token, sizeof(token));
    joined_pattern = CARDS[s_state.current].pattern;
    s_state.playing = true;
    s_state.awaiting_answer = false;
    unlock_state();
    post_status(UI_FLASHCARD_PHASE_PLAYING, UI_GAME_RESULT_NONE, -1);

    app_settings_t settings;
    app_settings_get(&settings);
    uint8_t wpm = settings.speed.char_wpm ? settings.speed.char_wpm : 20U;
    uint32_t dit = 1200U / wpm;
    bool ok = true;
    size_t token_length = strlen(token);
    size_t unit_count = joined_pattern != NULL ? 1U : token_length;
    for (size_t c = 0; c < unit_count && ok; c++) {
        const char *pattern = joined_pattern != NULL ? joined_pattern :
                              app_morse_encode_char(token[c]);
        if (pattern == NULL) { ok = false; break; }
        for (size_t i = 0; pattern[i]; i++) {
            if (!active_for_generation(generation)) { ok = false; break; }
            ok = morse_audio_play_tone_ms((pattern[i] == '-' ? 3U : 1U) * dit) == ESP_OK;
            if (ok && pattern[i + 1] && active_for_generation(generation))
                ok = morse_audio_play_silence_ms(dit) == ESP_OK;
        }
        if (ok && joined_pattern == NULL && c + 1U < token_length &&
            active_for_generation(generation))
            ok = morse_audio_play_silence_ms(3U * dit) == ESP_OK;
    }
    if (!lock_state()) return false;
    bool current = s_state.active && s_state.generation == generation;
    s_state.playing = false;
    s_state.awaiting_answer = current && ok;
    unlock_state();
    if (current) post_status(ok ? UI_FLASHCARD_PHASE_ANSWERING : UI_FLASHCARD_PHASE_READY,
                             UI_GAME_RESULT_NONE, -1);
    return current && ok;
}

static bool prepare_round(void)
{
    uint16_t targets[64];
    uint16_t pool[64];
    flashcard_game_options_t options;
    uint16_t previous;
    uint32_t generation;
    if (!lock_state()) return false;
    if (!s_state.active) {
        unlock_state();
        return false;
    }
    options = s_state.options;
    previous = s_state.current;
    generation = s_state.generation;
    unlock_state();
    size_t target_count = collect_eligible(targets, 64, &options);
    size_t count = collect_set(pool, 64, options.set);
    if (target_count == 0U || count < 4U) return false;
    uint16_t chosen[4] = {0};
    do {
        chosen[0] = targets[random_below((uint32_t)target_count)];
    } while (target_count > 1U && chosen[0] == previous);
    for (size_t i = 1; i < 4U; i++) {
        size_t pick;
        bool duplicate;
        do {
            pick = random_below((uint32_t)count);
            duplicate = false;
            for (size_t j = 0; j < i; j++) duplicate |= chosen[j] == pool[pick];
        } while (duplicate);
        chosen[i] = pool[pick];
    }
    uint8_t correct = (uint8_t)random_below(4U);
    if (!lock_state()) return false;
    if (!s_state.active || s_state.generation != generation) {
        unlock_state();
        return false;
    }
    s_state.current = chosen[0];
    s_state.round++;
    s_state.correct_index = correct;
    for (size_t i = 0; i < 4U; i++) s_state.choices[i] = chosen[(i + 4U - correct) % 4U];
    s_state.awaiting_answer = false;
    unlock_state();
    post_status(UI_FLASHCARD_PHASE_READY, UI_GAME_RESULT_NONE, -1);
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

static void flashcard_task(void *arg)
{
    (void)arg;
    if (!prepare_round()) {
        ESP_LOGE(TAG, "selected set has fewer than four cards");
        if (lock_state()) {
            s_state.active = false;
            unlock_state();
        }
        return;
    }
    (void)play_current();
    while (flashcard_game_active()) {
        fc_cmd_t cmd;
        if (xQueueReceive(s_queue, &cmd, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        if (cmd.type == FC_CMD_STOP) break;
        if (cmd.type == FC_CMD_PLAY || cmd.type == FC_CMD_REPLAY) {
            (void)morse_audio_abort();
            (void)play_current();
            continue;
        }
        if (cmd.type == FC_CMD_ANSWER) {
            bool accepted = false;
            bool correct = false;
            uint32_t generation = 0U;
            if (lock_state()) {
                accepted = s_state.active && s_state.awaiting_answer && cmd.answer < 4U &&
                           cmd.generation == s_state.generation && cmd.round == s_state.round;
                if (accepted) {
                    generation = s_state.generation;
                    s_state.awaiting_answer = false;
                    correct = cmd.answer == s_state.correct_index;
                    s_state.score = correct && s_state.score < UINT16_MAX ? s_state.score + 1U :
                                    (correct ? s_state.score : 0U);
                }
                unlock_state();
            }
            if (!accepted) continue;
            post_status(UI_FLASHCARD_PHASE_RESULT,
                        correct ? UI_GAME_RESULT_CORRECT : UI_GAME_RESULT_WRONG,
                        (int8_t)cmd.answer);
            play_feedback(correct, generation);
            vTaskDelay(pdMS_TO_TICKS(FC_RESULT_MS));
            if (!active_for_generation(generation)) break;
            if (!prepare_round()) break;
            (void)play_current();
        }
    }
}

esp_err_t flashcard_game_start(const flashcard_game_options_t *options)
{
    ESP_RETURN_ON_FALSE(options != NULL, ESP_ERR_INVALID_ARG, TAG, "options required");
    if (s_lock == NULL) s_lock = xSemaphoreCreateMutex();
    if (s_queue == NULL) s_queue = xQueueCreate(FC_QUEUE_LEN, sizeof(fc_cmd_t));
    ESP_RETURN_ON_FALSE(s_lock && s_queue, ESP_ERR_NO_MEM, TAG, "allocation failed");
    uint16_t pool[64];
    ESP_RETURN_ON_FALSE(collect_eligible(pool, 64, options) >= 1U,
                        ESP_ERR_INVALID_ARG, TAG, "at least one selected card required");
    if (!lock_state()) return ESP_ERR_TIMEOUT;
    uint32_t generation = s_state.generation + 1U;
    memset(&s_state, 0, sizeof(s_state));
    s_state.active = true;
    s_state.generation = generation;
    s_state.options = *options;
    s_state.current = UINT16_MAX;
    unlock_state();
    xQueueReset(s_queue);
    esp_err_t err = activity_worker_start(flashcard_task, NULL, pdMS_TO_TICKS(2000));
    if (err != ESP_OK && lock_state()) {
        s_state.active = false;
        s_state.generation++;
        unlock_state();
    }
    return err;
}

void flashcard_game_stop(void)
{
    if (lock_state()) { s_state.active = false; s_state.generation++; unlock_state(); }
    (void)morse_audio_abort();
    if (s_queue) { fc_cmd_t cmd = { .type = FC_CMD_STOP }; (void)xQueueSend(s_queue, &cmd, 0); }
}

static void send_command(fc_cmd_type_t type, uint8_t answer)
{
    if (!flashcard_game_active() || !s_queue) return;
    fc_cmd_t cmd = { .type = type, .answer = answer };
    (void)xQueueSend(s_queue, &cmd, 0);
}

void flashcard_game_play_pause(void)
{
    bool playing = false;
    if (lock_state()) { playing = s_state.playing; unlock_state(); }
    if (playing) {
        (void)morse_audio_abort();
    } else {
        send_command(FC_CMD_PLAY, 0);
    }
}
void flashcard_game_replay(void)
{
    (void)morse_audio_abort();
    send_command(FC_CMD_REPLAY, 0);
}
void flashcard_game_answer(uint8_t answer_index)
{
    if (answer_index >= 4U || !s_queue || !lock_state()) return;
    if (s_state.active && s_state.awaiting_answer) {
        fc_cmd_t cmd = {
            .type = FC_CMD_ANSWER,
            .answer = answer_index,
            .generation = s_state.generation,
            .round = s_state.round,
        };
        (void)xQueueSend(s_queue, &cmd, 0);
    }
    unlock_state();
}
bool flashcard_game_active(void)
{
    bool active = false;
    if (lock_state()) { active = s_state.active; unlock_state(); }
    return active;
}
