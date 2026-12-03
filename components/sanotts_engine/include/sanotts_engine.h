#pragma once
#include "esp_err.h"
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#define SANOTTS_SAMPLE_RATE_HZ 24000U
typedef bool (*sanotts_engine_cancel_cb_t)(void *context);
typedef struct {
    int phoneme_ids;
    int frames;
    int samples;
    int64_t elapsed_us;
    size_t arena_peak;
} sanotts_engine_stats_t;
typedef struct {
    float noise_scale;
    float duration_scale;
    float sibilant_beta;
    float word_boundary_scale;
    float punctuation_scale;
} sanotts_engine_voice_config_t;
esp_err_t sanotts_engine_init(void); void sanotts_engine_deinit(void);
void sanotts_engine_voice_config_defaults(sanotts_engine_voice_config_t *config);
esp_err_t sanotts_engine_synthesize(const char *, int16_t *, size_t, size_t *,
                                   sanotts_engine_stats_t *,
                                   sanotts_engine_cancel_cb_t, void *);
esp_err_t sanotts_engine_synthesize_configured(
    const char *, int16_t *, size_t, size_t *, sanotts_engine_stats_t *,
    sanotts_engine_cancel_cb_t, void *,
    const sanotts_engine_voice_config_t *);
void sanotts_engine_condition_pcm(int16_t *samples, size_t count);
esp_err_t sanotts_engine_process_pcm(int16_t *samples, size_t capacity,
                                     size_t *count);
