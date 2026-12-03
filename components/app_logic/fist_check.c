#include "fist_check.h"
#include "activity_worker.h"
#include "app_morse.h"
#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "ui_events.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "fist_check";

enum {
    FIST_CHECK_QUEUE_LEN = 24,
    FIST_CHECK_TICK_MS = 10,
    FIST_CHECK_LIVE_UPDATE_MS = 30,
    FIST_CHECK_MAX_SEGMENTS = UI_FIST_CHECK_MAX_SEGMENTS,
};

typedef enum {
    FIST_COMMAND_KEY_DOWN = 0,
    FIST_COMMAND_KEY_UP,
    FIST_COMMAND_SET_TARGET,
    FIST_COMMAND_SET_WPM,
    FIST_COMMAND_PLAY_TARGET,
    FIST_COMMAND_PLAY_RECEIVED,
    FIST_COMMAND_START,
    FIST_COMMAND_STOP,
} fist_command_type_t;

typedef struct {
    fist_command_type_t type;
    uint64_t timestamp_us;
    uint32_t value;
} fist_command_t;

typedef struct {
    bool mark;
    uint64_t start_us;
    uint64_t end_us;
} fist_segment_t;

typedef enum {
    FIST_STATE_WAITING = 0,
    FIST_STATE_MARK,
    FIST_STATE_SPACE,
    FIST_STATE_COMPLETE,
} fist_state_t;

typedef struct {
    char target;
    char pattern[UI_FIST_CHECK_PATTERN_LEN];
    uint8_t wpm;
    uint32_t unit_us;
    fist_segment_t target_segments[FIST_CHECK_MAX_SEGMENTS];
    uint8_t target_count;
    fist_segment_t user_segments[FIST_CHECK_MAX_SEGMENTS];
    uint8_t user_count;
    fist_state_t state;
    uint64_t active_start_us;
    uint64_t last_update_us;
    bool active;
    bool manual_key_unavailable;
    bool overflow;
    uint8_t score;
    uint16_t estimated_wpm_tenths;
    uint32_t target_playback_id;
    uint32_t user_playback_id;
    char decoded_char;
    char summary[UI_FIST_CHECK_SUMMARY_LEN];
} fist_runtime_t;

static QueueHandle_t s_queue;
static fist_runtime_t s_fist = {
    .target = 'R',
    .wpm = APP_SETTINGS_SPEED_DEFAULT_WPM,
    .state = FIST_STATE_WAITING,
};

static uint64_t now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

static uint16_t duration_ms(uint64_t start_us, uint64_t end_us)
{
    uint64_t ms = end_us > start_us ? (end_us - start_us + 500ULL) / 1000ULL : 0ULL;
    return (uint16_t)(ms > UINT16_MAX ? UINT16_MAX : ms);
}

static void generate_target(void)
{
    const char *pattern = app_morse_encode_char(s_fist.target);
    if (pattern == NULL) {
        s_fist.target = 'R';
        pattern = app_morse_encode_char(s_fist.target);
    }

    snprintf(s_fist.pattern, sizeof(s_fist.pattern), "%s", pattern);
    s_fist.unit_us = 1200000UL / (s_fist.wpm == 0U ? 1U : s_fist.wpm);
    s_fist.target_count = 0;

    uint64_t cursor = 0;
    for (size_t i = 0; pattern[i] != '\0' &&
                       s_fist.target_count < FIST_CHECK_MAX_SEGMENTS; i++) {
        uint32_t mark_us = pattern[i] == '-' ? 3U * s_fist.unit_us : s_fist.unit_us;
        fist_segment_t *mark = &s_fist.target_segments[s_fist.target_count++];
        *mark = (fist_segment_t) {
            .mark = true,
            .start_us = cursor,
            .end_us = cursor + mark_us,
        };
        cursor += mark_us;

        if (pattern[i + 1U] != '\0' &&
            s_fist.target_count < FIST_CHECK_MAX_SEGMENTS) {
            fist_segment_t *space = &s_fist.target_segments[s_fist.target_count++];
            *space = (fist_segment_t) {
                .mark = false,
                .start_us = cursor,
                .end_us = cursor + s_fist.unit_us,
            };
            cursor += s_fist.unit_us;
        }
    }
}

static void reset_attempt(void)
{
    memset(s_fist.user_segments, 0, sizeof(s_fist.user_segments));
    s_fist.user_count = 0;
    s_fist.state = FIST_STATE_WAITING;
    s_fist.active_start_us = 0;
    s_fist.overflow = false;
    s_fist.score = 0;
    s_fist.estimated_wpm_tenths = 0;
    s_fist.decoded_char = '\0';
    snprintf(s_fist.summary, sizeof(s_fist.summary),
             "Send %c back or pick other letter to practice", s_fist.target);
}

static bool append_segment(bool mark, uint64_t start_us, uint64_t end_us)
{
    if (s_fist.user_count >= FIST_CHECK_MAX_SEGMENTS) {
        s_fist.overflow = true;
        return false;
    }
    s_fist.user_segments[s_fist.user_count++] = (fist_segment_t) {
        .mark = mark,
        .start_us = start_us,
        .end_us = end_us,
    };
    return true;
}

static uint8_t collect_mark_durations(float *out_ms, uint8_t capacity)
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < s_fist.user_count && count < capacity; i++) {
        if (s_fist.user_segments[i].mark) {
            out_ms[count++] = (float)(s_fist.user_segments[i].end_us -
                                      s_fist.user_segments[i].start_us) / 1000.0f;
        }
    }
    return count;
}

static uint8_t target_mark_count(void)
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < s_fist.target_count; i++) {
        if (s_fist.target_segments[i].mark) {
            count++;
        }
    }
    return count;
}

static float median_value(float *values, uint8_t count)
{
    if (count == 0U) {
        return 0.0f;
    }

    for (uint8_t i = 1; i < count; i++) {
        float value = values[i];
        int j = (int)i - 1;
        while (j >= 0 && values[j] > value) {
            values[j + 1] = values[j];
            j--;
        }
        values[j + 1] = value;
    }

    if ((count & 1U) != 0U) {
        return values[count / 2U];
    }
    return (values[count / 2U - 1U] + values[count / 2U]) * 0.5f;
}

static float estimate_mark_unit_ms(const float *marks, uint8_t mark_count)
{
    float candidates[9];
    if (mark_count == target_mark_count()) {
        for (uint8_t i = 0; i < mark_count; i++) {
            float ideal = s_fist.pattern[i] == '-' ? 3.0f : 1.0f;
            candidates[i] = marks[i] / ideal;
        }
    } else {
        float shortest = marks[0];
        for (uint8_t i = 1; i < mark_count; i++) {
            if (marks[i] < shortest) {
                shortest = marks[i];
            }
        }
        for (uint8_t i = 0; i < mark_count; i++) {
            candidates[i] = marks[i] >= shortest * 1.8f ? marks[i] / 3.0f : marks[i];
        }
    }

    return median_value(candidates, mark_count);
}

static float estimate_user_unit_ms(const float *marks, uint8_t mark_count)
{
    if (mark_count == 0U) {
        return 0.0f;
    }

    if (mark_count > 1U && mark_count == target_mark_count()) {
        float candidates[8];
        uint8_t candidate_count = 0;
        uint8_t mark_index = 0;
        uint64_t previous_start_us = 0;

        for (uint8_t i = 0; i < s_fist.user_count; i++) {
            if (!s_fist.user_segments[i].mark) {
                continue;
            }
            if (mark_index > 0U) {
                float ideal_units = s_fist.pattern[mark_index - 1U] == '-' ? 4.0f : 2.0f;
                candidates[candidate_count++] =
                    (float)(s_fist.user_segments[i].start_us - previous_start_us) /
                    (1000.0f * ideal_units);
            }
            previous_start_us = s_fist.user_segments[i].start_us;
            mark_index++;
        }

        if (candidate_count > 0U) {
            // Start-to-start cadence includes each mark and its following gap,
            // so Bug weighting does not masquerade as a slower sending speed.
            return median_value(candidates, candidate_count);
        }
    }

    return estimate_mark_unit_ms(marks, mark_count);
}

static float coefficient_of_variation(const float *values, uint8_t count)
{
    if (count < 2U) {
        return 0.0f;
    }
    float mean = 0.0f;
    for (uint8_t i = 0; i < count; i++) {
        mean += values[i];
    }
    mean /= count;
    if (mean <= 0.0f) {
        return 0.0f;
    }
    float variance = 0.0f;
    for (uint8_t i = 0; i < count; i++) {
        float delta = values[i] - mean;
        variance += delta * delta;
    }
    return sqrtf(variance / count) / mean;
}

/*
 * Grades one attempt to send the target character back. Three independent
 * sub-scores feed the final percentage:
 *  - pattern_score: did the dit/dah sequence match at all (100 exact, 80 a
 *    "shape" match at the user's own speed, 50 neither, 40 wrong element
 *    count)? This dominates when there is only one element or none of the
 *    "shape" metrics below apply (mark_count == 1 or shape_parts == 0), since
 *    ratio/weight/consistency are meaningless with too little data.
 *  - shape_total: averaged over whichever of {dah:dit ratio, dit:space
 *    weight, dit/dah consistency (coefficient of variation)} could be
 *    computed from this attempt — a well-formed fist scores well here even
 *    when a stray timing glitch hurts pattern_score.
 *  - speed_score: how close the estimated sending speed came to the target
 *    WPM, tolerant up to +-30%.
 * The blend is 70/0/30 (pattern/speed only) with one element or no shape
 * data, else 40/45/15 (pattern/shape/speed) once shape metrics exist. A few
 * caps then clamp implausible high scores: a "shape" match without an exact
 * pattern match tops out at 85, and any element-count mismatch or non-shape
 * match against the right count tops out at 60/65 respectively — these exist
 * so a subtly wrong fist is never reported as excellent by the weighted
 * average alone.
 */
static void evaluate_attempt(void)
{
    float marks[9] = {0};
    uint8_t mark_count = collect_mark_durations(marks, 9);
    if (s_fist.overflow) {
        s_fist.score = 30;
        snprintf(s_fist.summary, sizeof(s_fist.summary),
                 "Score 30%% | Too many elements");
        return;
    }
    if (mark_count == 0U) {
        snprintf(s_fist.summary, sizeof(s_fist.summary), "No valid marks");
        return;
    }

    float target_unit_ms = (float)s_fist.unit_us / 1000.0f;
    char anchored[10] = {0};
    for (uint8_t i = 0; i < mark_count && i < sizeof(anchored) - 1U; i++) {
        anchored[i] = marks[i] < 2.0f * target_unit_ms ? '.' : '-';
    }

    float user_unit_ms = estimate_user_unit_ms(marks, mark_count);
    s_fist.estimated_wpm_tenths =
        user_unit_ms > 0.0f ? (uint16_t)lroundf(12000.0f / user_unit_ms) : 0U;

    char self_pattern[10] = {0};
    for (uint8_t i = 0; i < mark_count && i < sizeof(self_pattern) - 1U; i++) {
        self_pattern[i] = marks[i] < 2.0f * user_unit_ms ? '.' : '-';
    }

    bool anchored_match = strcmp(anchored, s_fist.pattern) == 0;
    bool shape_match = strcmp(self_pattern, s_fist.pattern) == 0;
    app_morse_decode_result_t decoded = {0};
    app_prosigns_settings_t punctuation = {
        .enabled_mask = 0,
        .display_mode = APP_SETTINGS_PROSIGNS_DISPLAY_ANGLE,
    };
    s_fist.decoded_char =
        app_morse_decode_pattern(anchored, &punctuation, &decoded) ?
        decoded.compare_char : '?';
    int pattern_score = anchored_match ? 100 : (shape_match ? 80 : 50);
    if (mark_count != target_mark_count()) {
        pattern_score = 40;
    }

    float speed_error = fabsf(user_unit_ms - target_unit_ms) / target_unit_ms;
    float speed_score = 100.0f * (1.0f - fminf(speed_error / 0.30f, 1.0f));

    float dits[9], dahs[9];
    uint8_t dit_count = 0, dah_count = 0;
    for (uint8_t i = 0; i < mark_count; i++) {
        if (marks[i] < 2.0f * user_unit_ms) {
            dits[dit_count++] = marks[i];
        } else {
            dahs[dah_count++] = marks[i];
        }
    }

    float shape_total = 0.0f;
    uint8_t shape_parts = 0;
    float ratio = 0.0f;
    float feedback_dah_units = 0.0f;
    float weight = 0.0f;
    if (dit_count > 0U && dah_count > 0U) {
        float dit_mean = 0.0f, dah_mean = 0.0f;
        for (uint8_t i = 0; i < dit_count; i++) dit_mean += dits[i];
        for (uint8_t i = 0; i < dah_count; i++) dah_mean += dahs[i];
        dit_mean /= dit_count;
        dah_mean /= dah_count;
        ratio = dah_mean / dit_mean;
        shape_total += 100.0f * (1.0f - fminf(fabsf(ratio - 3.0f) / 1.5f, 1.0f));
        shape_parts++;
    }
    if (mark_count == target_mark_count()) {
        float expected_dahs[9];
        uint8_t expected_dah_count = 0U;
        for (uint8_t i = 0U; i < mark_count; i++) {
            if (s_fist.pattern[i] == '-') {
                expected_dahs[expected_dah_count++] = marks[i];
            }
        }
        if (expected_dah_count > 0U) {
            /*
             * Feedback is anchored to the selected-speed target and expected
             * element positions. A long dit must not shrink the apparent
             * dah/dit ratio and invert "dahs too long" into "dahs too short".
             */
            feedback_dah_units =
                median_value(expected_dahs, expected_dah_count) /
                target_unit_ms;
        }
    }
    if (dit_count > 0U) {
        float dit_mean = 0.0f;
        float space_mean = 0.0f;
        uint8_t space_count = 0;
        for (uint8_t i = 0; i < dit_count; i++) dit_mean += dits[i];
        dit_mean /= dit_count;
        for (uint8_t i = 0; i < s_fist.user_count; i++) {
            if (!s_fist.user_segments[i].mark) {
                space_mean += (float)(s_fist.user_segments[i].end_us -
                                      s_fist.user_segments[i].start_us) / 1000.0f;
                space_count++;
            }
        }
        if (space_count > 0U) {
            space_mean /= space_count;
            weight = 100.0f * dit_mean / space_mean;
            shape_total += 100.0f *
                           (1.0f - fminf(fabsf(weight - 100.0f) / 50.0f, 1.0f));
            shape_parts++;
        }
    }
    if (dit_count > 1U || dah_count > 1U) {
        float cv = fmaxf(coefficient_of_variation(dits, dit_count),
                         coefficient_of_variation(dahs, dah_count));
        shape_total += 100.0f * (1.0f - fminf(cv / 0.40f, 1.0f));
        shape_parts++;
    }

    float final_score;
    if (mark_count == 1U || shape_parts == 0U) {
        final_score = pattern_score * 0.70f + speed_score * 0.30f;
    } else {
        final_score = pattern_score * 0.40f +
                      (shape_total / shape_parts) * 0.45f +
                      speed_score * 0.15f;
    }
    if (shape_match && !anchored_match && final_score > 85.0f) final_score = 85.0f;
    if (mark_count != target_mark_count() && final_score > 60.0f) final_score = 60.0f;
    if (mark_count == target_mark_count() && !shape_match && final_score > 65.0f) {
        final_score = 65.0f;
    }
    s_fist.score = (uint8_t)lroundf(fminf(fmaxf(final_score, 0.0f), 100.0f));

    const char *message = NULL;
    bool split_gap = false;
    for (uint8_t i = 0; i < s_fist.user_count; i++) {
        if (!s_fist.user_segments[i].mark &&
            s_fist.user_segments[i].end_us - s_fist.user_segments[i].start_us >=
                2ULL * s_fist.unit_us) {
            split_gap = true;
        }
    }
    if (mark_count > target_mark_count()) message = "Extra element";
    else if (mark_count < target_mark_count()) message = "Missing element";
    else if (!shape_match) message = "Wrong element";
    else if (feedback_dah_units > 0.0f &&
             feedback_dah_units < 2.5f) message = "Dahs are too short";
    else if (feedback_dah_units > 3.6f) message = "Dahs are too long";
    else if (weight > 0.0f && weight < 70.0f) message = "Key-downs are too light";
    else if (split_gap) message = "Spacing is too wide";
    else if (speed_error > 0.15f) message = user_unit_ms > target_unit_ms ?
                                             "Sending is slow" : "Sending is fast";
    else if (coefficient_of_variation(dits, dit_count) > 0.20f) message = "Dits are uneven";
    else if (coefficient_of_variation(dahs, dah_count) > 0.20f) message = "Dahs are uneven";

    if (message != NULL) {
        snprintf(s_fist.summary, sizeof(s_fist.summary),
                 "Score %u%% | %.1f WPM | %s",
                 (unsigned)s_fist.score,
                 (double)s_fist.estimated_wpm_tenths / 10.0,
                 message);
    } else {
        snprintf(s_fist.summary, sizeof(s_fist.summary),
                 "Score %u%% | %.1f WPM",
                 (unsigned)s_fist.score,
                 (double)s_fist.estimated_wpm_tenths / 10.0);
    }

    char timing_log[96];
    size_t used = (size_t)snprintf(timing_log, sizeof(timing_log),
                                   "target=%c %u WPM marks_ms=",
                                   s_fist.target, (unsigned)s_fist.wpm);
    for (uint8_t i = 0; i < mark_count && used < sizeof(timing_log); i++) {
        int written = snprintf(&timing_log[used], sizeof(timing_log) - used,
                               "%s%.1f", i == 0U ? "" : ",", (double)marks[i]);
        if (written < 0 || (size_t)written >= sizeof(timing_log) - used) {
            break;
        }
        used += (size_t)written;
    }
    ESP_LOGD(TAG, "%s estimated=%.1f WPM", timing_log,
             (double)s_fist.estimated_wpm_tenths / 10.0);
}

static void post_snapshot(uint64_t timestamp_us)
{
    ui_event_t event = {
        .type = UI_EVENT_FIST_CHECK_STATUS,
    };
    ui_fist_check_status_t *status = &event.data.fist_check;
    status->target_char = s_fist.target;
    status->decoded_char = s_fist.decoded_char;
    snprintf(status->target_pattern, sizeof(status->target_pattern), "%s", s_fist.pattern);
    snprintf(status->summary, sizeof(status->summary), "%s", s_fist.summary);
    status->target_wpm = s_fist.wpm;
    status->target_segment_count = s_fist.target_count;
    status->score = s_fist.score;
    status->estimated_wpm_tenths = s_fist.estimated_wpm_tenths;
    status->target_playback_id = s_fist.target_playback_id;
    status->user_playback_id = s_fist.user_playback_id;
    status->attempt_complete = s_fist.state == FIST_STATE_COMPLETE;
    status->replay_available =
        s_fist.state == FIST_STATE_COMPLETE && s_fist.user_count > 0U;
    status->manual_key_unavailable = s_fist.manual_key_unavailable;

    for (uint8_t i = 0; i < s_fist.target_count; i++) {
        status->target_segments[i].mark = s_fist.target_segments[i].mark;
        status->target_segments[i].duration_ms =
            duration_ms(s_fist.target_segments[i].start_us,
                        s_fist.target_segments[i].end_us);
    }

    status->user_segment_count = s_fist.user_count;
    for (uint8_t i = 0; i < s_fist.user_count; i++) {
        status->user_segments[i].mark = s_fist.user_segments[i].mark;
        status->user_segments[i].duration_ms =
            duration_ms(s_fist.user_segments[i].start_us,
                        s_fist.user_segments[i].end_us);
    }

    if ((s_fist.state == FIST_STATE_MARK || s_fist.state == FIST_STATE_SPACE) &&
        status->user_segment_count < UI_FIST_CHECK_MAX_SEGMENTS) {
        ui_fist_check_segment_t *active =
            &status->user_segments[status->user_segment_count++];
        active->mark = s_fist.state == FIST_STATE_MARK;
        active->duration_ms = duration_ms(s_fist.active_start_us, timestamp_us);
    }
    (void)ui_event_post(&event);
}

static void handle_key(bool down, uint64_t timestamp_us)
{
    if (!s_fist.active || s_fist.manual_key_unavailable) {
        return;
    }

    if (down) {
        if (s_fist.state == FIST_STATE_COMPLETE) {
            reset_attempt();
        }
        s_fist.summary[0] = '\0';
        if (s_fist.state == FIST_STATE_WAITING) {
            s_fist.state = FIST_STATE_MARK;
            s_fist.active_start_us = timestamp_us;
        } else if (s_fist.state == FIST_STATE_SPACE) {
            if (append_segment(false, s_fist.active_start_us, timestamp_us)) {
                s_fist.state = FIST_STATE_MARK;
                s_fist.active_start_us = timestamp_us;
            }
        }
    } else if (s_fist.state == FIST_STATE_MARK) {
        uint32_t minimum_us = s_fist.unit_us / 5U;
        if (minimum_us < 8000U) minimum_us = 8000U;
        if (minimum_us > 25000U) minimum_us = 25000U;
        if (timestamp_us - s_fist.active_start_us >= minimum_us &&
            append_segment(true, s_fist.active_start_us, timestamp_us)) {
            s_fist.state = FIST_STATE_SPACE;
            s_fist.active_start_us = timestamp_us;
        } else {
            if (s_fist.user_count > 0U &&
                !s_fist.user_segments[s_fist.user_count - 1U].mark) {
                s_fist.active_start_us =
                    s_fist.user_segments[s_fist.user_count - 1U].start_us;
                s_fist.user_count--;
                s_fist.state = FIST_STATE_SPACE;
            } else {
                s_fist.state = FIST_STATE_WAITING;
            }
        }
    }
    post_snapshot(timestamp_us);
}

static void play_target(void)
{
    morse_audio_sequence_segment_t sequence[FIST_CHECK_MAX_SEGMENTS];
    for (uint8_t i = 0; i < s_fist.target_count; i++) {
        sequence[i].tone = s_fist.target_segments[i].mark;
        sequence[i].duration_ms =
            duration_ms(s_fist.target_segments[i].start_us,
                        s_fist.target_segments[i].end_us);
    }
    s_fist.target_playback_id++;
    if (s_fist.target_playback_id == 0U) {
        s_fist.target_playback_id = 1U;
    }
    post_snapshot(now_us());
    esp_err_t ret = morse_audio_play_sequence(sequence, s_fist.target_count);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "target playback failed (%s)", esp_err_to_name(ret));
    }
}

static void play_received(void)
{
    if (s_fist.state != FIST_STATE_COMPLETE || s_fist.user_count == 0U) {
        return;
    }

    morse_audio_sequence_segment_t sequence[FIST_CHECK_MAX_SEGMENTS];
    for (uint8_t i = 0; i < s_fist.user_count; i++) {
        sequence[i].tone = s_fist.user_segments[i].mark;
        sequence[i].duration_ms =
            duration_ms(s_fist.user_segments[i].start_us,
                        s_fist.user_segments[i].end_us);
        if (sequence[i].duration_ms == 0U) {
            sequence[i].duration_ms = 1U;
        }
    }
    s_fist.user_playback_id++;
    if (s_fist.user_playback_id == 0U) {
        s_fist.user_playback_id = 1U;
    }
    post_snapshot(now_us());
    esp_err_t ret = morse_audio_play_sequence(sequence, s_fist.user_count);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "received playback failed (%s)", esp_err_to_name(ret));
    }
}

static void handle_command(const fist_command_t *command)
{
    switch (command->type) {
    case FIST_COMMAND_KEY_DOWN:
        handle_key(true, command->timestamp_us);
        break;
    case FIST_COMMAND_KEY_UP:
        handle_key(false, command->timestamp_us);
        break;
    case FIST_COMMAND_SET_TARGET:
        if (app_morse_encode_char((char)command->value) != NULL) {
            s_fist.target = (char)command->value;
            generate_target();
            reset_attempt();
            s_fist.summary[0] = '\0';
            play_target();
        }
        break;
    case FIST_COMMAND_SET_WPM:
        s_fist.wpm = (uint8_t)command->value;
        generate_target();
        reset_attempt();
        s_fist.summary[0] = '\0';
        post_snapshot(now_us());
        break;
    case FIST_COMMAND_PLAY_TARGET:
        play_target();
        break;
    case FIST_COMMAND_PLAY_RECEIVED:
        play_received();
        break;
    case FIST_COMMAND_START:
    {
        app_settings_t settings;
        app_settings_get(&settings);
        s_fist.active = true;
        s_fist.manual_key_unavailable = !app_settings_has_manual_key_input(&settings);
        s_fist.wpm = settings.speed.char_wpm;
        generate_target();
        reset_attempt();
        if (s_fist.manual_key_unavailable) {
            post_snapshot(now_us());
        } else {
            play_target();
        }
        break;
    }
    case FIST_COMMAND_STOP:
        s_fist.active = false;
        s_fist.state = FIST_STATE_WAITING;
        break;
    }
}

static void fist_check_task(void *arg)
{
    (void)arg;
    fist_command_t command;
    for (;;) {
        if (xQueueReceive(s_queue, &command, pdMS_TO_TICKS(FIST_CHECK_TICK_MS)) == pdTRUE) {
            handle_command(&command);
            if (command.type == FIST_COMMAND_STOP) {
                return;
            }
        }

        uint64_t timestamp_us = now_us();
        if (s_fist.active && s_fist.state == FIST_STATE_SPACE) {
            uint64_t timeout_us = 6ULL * s_fist.unit_us;
            if (timeout_us < 250000ULL) timeout_us = 250000ULL;
            if (timestamp_us - s_fist.active_start_us >= timeout_us) {
                s_fist.state = FIST_STATE_COMPLETE;
                evaluate_attempt();
                post_snapshot(timestamp_us);
            }
        } else if (s_fist.active && s_fist.state == FIST_STATE_MARK &&
                   timestamp_us - s_fist.active_start_us >= 3000000ULL) {
            s_fist.state = FIST_STATE_COMPLETE;
            snprintf(s_fist.summary, sizeof(s_fist.summary), "Key appears held down");
            post_snapshot(timestamp_us);
        } else if (s_fist.active &&
                   (s_fist.state == FIST_STATE_MARK || s_fist.state == FIST_STATE_SPACE) &&
                   timestamp_us - s_fist.last_update_us >=
                       FIST_CHECK_LIVE_UPDATE_MS * 1000ULL) {
            s_fist.last_update_us = timestamp_us;
            post_snapshot(timestamp_us);
        }
    }
}

static esp_err_t send_command(fist_command_type_t type, uint64_t timestamp_us, uint32_t value)
{
    if (s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    fist_command_t command = {
        .type = type,
        .timestamp_us = timestamp_us,
        .value = value,
    };
    return xQueueSend(s_queue, &command, pdMS_TO_TICKS(100)) == pdTRUE ?
           ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t fist_check_init(void)
{
    if (s_queue != NULL) {
        return ESP_OK;
    }
    s_queue = xQueueCreate(FIST_CHECK_QUEUE_LEN, sizeof(fist_command_t));
    ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_NO_MEM, TAG,
                        "failed to create command queue");

    generate_target();
    reset_attempt();
    return ESP_OK;
}

esp_err_t fist_check_start(void)
{
    ESP_RETURN_ON_ERROR(fist_check_init(), TAG, "init failed");
    esp_err_t ret = activity_worker_start(fist_check_task, NULL,
                                          pdMS_TO_TICKS(2000));
    if (ret != ESP_OK) {
        return ret;
    }
    ret = send_command(FIST_COMMAND_START, 0, 0);
    if (ret != ESP_OK) {
        (void)send_command(FIST_COMMAND_STOP, 0, 0);
    }
    return ret;
}

void fist_check_stop(void)
{
    if (s_queue == NULL) return;
    xQueueReset(s_queue);
    (void)send_command(FIST_COMMAND_STOP, 0, 0);
}

esp_err_t fist_check_set_target(char target)
{
    return send_command(FIST_COMMAND_SET_TARGET, 0, (uint8_t)target);
}

esp_err_t fist_check_set_wpm(uint8_t wpm)
{
    return send_command(FIST_COMMAND_SET_WPM, 0, wpm);
}

esp_err_t fist_check_play_target(void)
{
    return send_command(FIST_COMMAND_PLAY_TARGET, 0, 0);
}

esp_err_t fist_check_play_received(void)
{
    return send_command(FIST_COMMAND_PLAY_RECEIVED, 0, 0);
}

void fist_check_handle_morse_event(const morse_input_event_t *event)
{
    if (event == NULL) {
        return;
    }
    if (event->type == MORSE_INPUT_EVENT_KEY_DOWN) {
        (void)send_command(FIST_COMMAND_KEY_DOWN, event->timestamp_us, 0);
    } else if (event->type == MORSE_INPUT_EVENT_KEY_UP) {
        (void)send_command(FIST_COMMAND_KEY_UP, event->timestamp_us, 0);
    }
}
