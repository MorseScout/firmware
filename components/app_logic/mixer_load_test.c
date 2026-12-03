#include "mixer_load_test.h"
#include "sdkconfig.h"

#if defined(CONFIG_APP_DEVELOPMENT_SELF_TESTS) && CONFIG_APP_DEVELOPMENT_SELF_TESTS

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "morse_audio.h"
#include <stdbool.h>
#include <stdint.h>

static const char *TAG = "mixer_load";

#define LOAD_TASK_STACK 4096U
#define LOAD_TASK_PRIORITY 3
#define LOAD_TICK_MS 20U
#define LOAD_BASELINE_MS 30000U
#define LOAD_RUN_MS 600000U
#define LOAD_REPORT_MS 10000U
#define LOAD_FEED_AHEAD_MS 300U
/* Once a minute every voice holds a 5 s carrier at the same time. */
#define LOAD_CARRIER_PERIOD_MS 60000U
#define LOAD_CARRIER_AT_MS 30000U
#define LOAD_CARRIER_MS 5000U
/* Learner sidetone: 2 s of 20 WPM dits every 10 s, which drives break-in. */
#define LOAD_LEARNER_PERIOD_MS 10000U
#define LOAD_LEARNER_BURST_MS 2000U
#define LOAD_LEARNER_DIT_MS 60U
#define LOAD_LEARNER_WPM 20U
#define LOAD_INTERFERENCE 50U
/* Go: the worst block renders in at most half its 2 ms budget, no underrun. */
#define LOAD_GO_WORST_US 1000U

typedef struct {
    morse_audio_voice_config_t config;
    uint8_t wpm;
    int64_t timeline_end_ms;
} load_voice_t;

/* Pitches about +-250 Hz around a 700 Hz sidetone, at least 40 Hz apart. */
static load_voice_t s_voices[MORSE_AUDIO_MAX_VOICES] = {
    {{520U, 1000U, 20U, 30U}, 16U, 0},
    {{640U, 700U, 40U, 50U}, 20U, 0},
    {{780U, 450U, 60U, 70U}, 24U, 0},
    {{900U, 250U, 80U, 90U}, 28U, 0},
};

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* One random 4-7 element "character group" followed by a word space. */
static esp_err_t feed_voice(uint8_t index, int64_t now)
{
    load_voice_t *voice = &s_voices[index];
    uint32_t dit = 1200U / voice->wpm;
    morse_audio_sequence_segment_t segments[MORSE_AUDIO_VOICE_MAX_SEGMENTS];
    uint32_t elements = 4U + (esp_random() % 4U);
    size_t count = 0U;
    uint32_t duration = 0U;
    for (uint32_t i = 0; i < elements; i++) {
        uint32_t on = (esp_random() & 1U) != 0U ? 3U * dit : dit;
        uint32_t off = i + 1U < elements ? dit : 7U * dit;
        segments[count++] = (morse_audio_sequence_segment_t){true, on};
        segments[count++] = (morse_audio_sequence_segment_t){false, off};
        duration += on + off;
    }
    esp_err_t ret = morse_audio_voice_key(index, segments, count);
    if (ret == ESP_OK) {
        int64_t start = voice->timeline_end_ms > now ? voice->timeline_end_ms : now;
        voice->timeline_end_ms = start + duration;
    }
    return ret;
}

static void start_carriers(int64_t now)
{
    (void)morse_audio_voices_silence();
    for (uint8_t i = 0; i < MORSE_AUDIO_MAX_VOICES; i++) {
        const morse_audio_sequence_segment_t carrier = {true, LOAD_CARRIER_MS};
        if (morse_audio_voice_key(i, &carrier, 1U) == ESP_OK) {
            s_voices[i].timeline_end_ms = now + LOAD_CARRIER_MS;
        }
    }
}

static void log_stats(const char *phase, uint32_t elapsed_s,
                      const morse_audio_render_stats_t *stats)
{
    ESP_LOGI(TAG, "%s t=%lus blocks=%lu worst_us=%lu typical_us=%lu p99_us=%lu "
             "mean_us=%lu over_budget=%lu underruns=%s%lu dropped=%lu busy=0x%x",
             phase, (unsigned long)elapsed_s, (unsigned long)stats->blocks,
             (unsigned long)stats->worst_us, (unsigned long)stats->typical_us,
             (unsigned long)stats->p99_us, (unsigned long)stats->mean_us,
             (unsigned long)stats->over_budget,
             stats->underruns_supported ? "" : "n/a:",
             (unsigned long)stats->underruns,
             (unsigned long)stats->dropped_segments,
             (unsigned)morse_audio_voices_busy_mask());
}

static void stop_load(void)
{
    morse_audio_set_gate(false);
    (void)morse_audio_voices_silence();
    (void)morse_audio_set_break_in(false, 0U);
    morse_audio_set_qrn(false, LOAD_INTERFERENCE);
    morse_audio_stop_qrm_session();
}

static void mixer_load_task(void *arg)
{
    (void)arg;
    while (!morse_audio_ready()) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    morse_audio_render_stats_t stats;
    ESP_LOGW(TAG, "Mixer load test: %lu s idle baseline, then %lu s of 4 voices "
             "+ QRN + QRM + sidetone. Leave the device on the main menu.",
             (unsigned long)(LOAD_BASELINE_MS / 1000U),
             (unsigned long)(LOAD_RUN_MS / 1000U));
    morse_audio_get_render_stats(&stats, true);
    vTaskDelay(pdMS_TO_TICKS(LOAD_BASELINE_MS));
    morse_audio_get_render_stats(&stats, true);
    log_stats("BASELINE", LOAD_BASELINE_MS / 1000U, &stats);

    for (uint8_t i = 0; i < MORSE_AUDIO_MAX_VOICES; i++) {
        if (morse_audio_voice_configure(i, &s_voices[i].config) != ESP_OK) {
            ESP_LOGE(TAG, "voice %u could not be configured", (unsigned)i);
        }
    }
    (void)morse_audio_set_break_in(true, LOAD_LEARNER_WPM);
    morse_audio_set_qrn(true, LOAD_INTERFERENCE);
    morse_audio_stop_qrm_session();
    if (morse_audio_prepare_qrm_session() != ESP_OK) {
        ESP_LOGE(TAG, "QRM session could not be prepared; QRM is missing");
    }
    morse_audio_set_qrm(true, LOAD_INTERFERENCE);
    morse_audio_get_render_stats(&stats, true);

    const int64_t start = now_ms();
    int64_t next_report = start + LOAD_REPORT_MS;
    int64_t last_carrier_cycle = -1;
    for (;;) {
        int64_t now = now_ms();
        int64_t elapsed = now - start;
        if (elapsed >= (int64_t)LOAD_RUN_MS) {
            break;
        }

        int64_t cycle = elapsed / LOAD_CARRIER_PERIOD_MS;
        if (cycle != last_carrier_cycle &&
            elapsed % LOAD_CARRIER_PERIOD_MS >= LOAD_CARRIER_AT_MS) {
            last_carrier_cycle = cycle;
            start_carriers(now);
        }
        for (uint8_t i = 0; i < MORSE_AUDIO_MAX_VOICES; i++) {
            if (s_voices[i].timeline_end_ms - now < (int64_t)LOAD_FEED_AHEAD_MS) {
                (void)feed_voice(i, now);
            }
        }

        uint32_t in_period = (uint32_t)(elapsed % LOAD_LEARNER_PERIOD_MS);
        bool learner = in_period < LOAD_LEARNER_BURST_MS &&
                       (in_period / LOAD_LEARNER_DIT_MS) % 2U == 0U;
        morse_audio_set_gate(learner);

        if (now >= next_report) {
            next_report += LOAD_REPORT_MS;
            morse_audio_get_render_stats(&stats, false);
            log_stats("LOAD", (uint32_t)(elapsed / 1000), &stats);
        }
        vTaskDelay(pdMS_TO_TICKS(LOAD_TICK_MS));
    }

    morse_audio_get_render_stats(&stats, false);
    stop_load();
    log_stats("FINAL", LOAD_RUN_MS / 1000U, &stats);
    bool go = stats.blocks > 0U && stats.worst_us <= LOAD_GO_WORST_US &&
              stats.over_budget == 0U && stats.dropped_segments == 0U &&
              stats.underruns_supported && stats.underruns == 0U;
    if (go) {
        ESP_LOGW(TAG, "Mixer load test GO: worst %lu us of a 2000 us block, "
                 "no underrun", (unsigned long)stats.worst_us);
    } else {
        ESP_LOGW(TAG, "Mixer load test NO-GO: worst %lu us (limit %u), "
                 "over budget %lu, underruns %lu, dropped %lu",
                 (unsigned long)stats.worst_us, LOAD_GO_WORST_US,
                 (unsigned long)stats.over_budget, (unsigned long)stats.underruns,
                 (unsigned long)stats.dropped_segments);
    }
    vTaskDelete(NULL);
}

esp_err_t mixer_load_test_start(void)
{
    return xTaskCreate(mixer_load_task, "mixer_load", LOAD_TASK_STACK, NULL,
                       LOAD_TASK_PRIORITY, NULL) == pdPASS ?
           ESP_OK : ESP_ERR_NO_MEM;
}

#else

esp_err_t mixer_load_test_start(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

#endif
