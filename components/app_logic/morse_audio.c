#include "morse_audio.h"
#include "app_task_config.h"
#include "board_support.h"
#include "board_audio_timing.h"
#include "diagnostic_service.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "morse_mixer.h"
#include "morse_qrm.h"
#include "morse_qrn.h"
#include "morse_qsb.h"
#include "startup_melody.h"
#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "morse_audio";

#define MORSE_AUDIO_SAMPLE_RATE_HZ BOARD_AUDIO_SAMPLE_RATE_HZ
#define MORSE_AUDIO_CHUNK_FRAMES   BOARD_AUDIO_DMA_FRAMES
#define MORSE_AUDIO_TABLE_SIZE     64U
#define MORSE_AUDIO_DEFAULT_HZ     700U
#define MORSE_AUDIO_TASK_STACK     4096U
#define MORSE_AUDIO_TASK_PRIORITY  8
#define MORSE_AUDIO_COMMAND_QUEUE_LEN 8U
#define MORSE_AUDIO_READY_TIMEOUT_MS 1000U
#define MORSE_AUDIO_ABORT_TIMEOUT_MS 500U
#define MORSE_AUDIO_MAX_HARMONICS  APP_SIDETONE_MAX_HARMONICS
#define MORSE_AUDIO_MAX_SEQUENCE_SEGMENTS 15U
#define MORSE_AUDIO_PCM_FADE_MS 8U
#define MORSE_AUDIO_PCM_TARGET_RMS 10000.0f
#define MORSE_AUDIO_PCM_MAX_GAIN 3.0f
#define MORSE_AUDIO_PCM_PEAK_TARGET 28000.0f
#define MORSE_AUDIO_PCM_GATE_DIVISOR 20U
#define MORSE_AUDIO_PCM_GATE_MIN 256U
#define MORSE_AUDIO_PCM_LOOKAHEAD_SAMPLES 80U
#define MORSE_AUDIO_PCM_LIMITER_RELEASE_SAMPLES 800.0f
#define MORSE_AUDIO_FEEDBACK_RATE_HZ 24000U
#define MORSE_AUDIO_FEEDBACK_AMPLITUDE 12000.0f
#define MORSE_AUDIO_NEXT_CUE_DURATION_MS 600U
#define MORSE_AUDIO_NEXT_CUE_AMPLITUDE 6000.0f
#define MORSE_AUDIO_NEXT_CUE_LOW_HZ 1568.0f
#define MORSE_AUDIO_NEXT_CUE_HIGH_HZ 1572.0f
#define MORSE_AUDIO_NEXT_CUE_DECAY_S 0.15f
#define MORSE_AUDIO_TWO_PI 6.28318530717958647692f
#define MORSE_AUDIO_INV_PI_X2 0.63661977236758134308f
#define MORSE_AUDIO_PCM_TEST_TARGET_RMS 7500.0f
#define MORSE_AUDIO_PCM_TEST_MAX_GAIN 3.981072f
#define MORSE_AUDIO_PCM_TEST_SOFT_KNEE 27000.0f
#define MORSE_AUDIO_SPEECH_MODE_RAW_DC 1
#define MORSE_AUDIO_SPEECH_MODE_RAW_DC_PEAK 2
#define MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PEAK 3
#define MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PRESENCE_PEAK 4
#define MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_WHOLE_RMS_SOFT 5
#define MORSE_AUDIO_SPEECH_MODE_FULL 6
#define MORSE_AUDIO_SPEECH_MODE \
    MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_WHOLE_RMS_SOFT
#define MORSE_AUDIO_SPEECH_RATE_HZ 16000U
#define MORSE_AUDIO_MIXER_QUEUE_LEN 16U
#define MORSE_AUDIO_BLOCK_US \
    ((MORSE_AUDIO_CHUNK_FRAMES * 1000000U) / MORSE_AUDIO_SAMPLE_RATE_HZ)
#define MORSE_AUDIO_STATS_BIN_US 10U
#define MORSE_AUDIO_STATS_BINS (MORSE_AUDIO_BLOCK_US / MORSE_AUDIO_STATS_BIN_US)
#define MORSE_AUDIO_BREAK_IN_DITS 7U

typedef struct {
    uint8_t multiple;
    int16_t gain_permille;
    uint32_t phase_offset;
} morse_audio_harmonic_t;

typedef struct {
    uint16_t volume_permille;
    uint32_t attack_samples;
    uint32_t decay_samples;
    bool keepalive_enabled;
    int16_t keepalive_amplitude;
    uint8_t lowpass_shift;
    uint8_t filter_stages;
    bool soft_limit;
    int16_t asymmetry_permille;
    bool modulation_enabled;
    uint32_t modulation_phase_inc;
    uint16_t modulation_depth_permille;
    uint16_t second_modulation_depth_permille;
    uint32_t glide_samples;
    uint16_t glide_permille;
    uint32_t transient_samples;
    uint16_t transient_gain_permille;
    uint8_t harmonic_count;
    morse_audio_harmonic_t harmonics[MORSE_AUDIO_MAX_HARMONICS];
} morse_audio_profile_t;

typedef enum {
    MORSE_AUDIO_COMMAND_PLAY = 0,
    MORSE_AUDIO_COMMAND_SEQUENCE,
    MORSE_AUDIO_COMMAND_ABORT,
    MORSE_AUDIO_COMMAND_STARTUP,
    MORSE_AUDIO_COMMAND_PCM_16K,
    MORSE_AUDIO_COMMAND_PCM_24K,
} morse_audio_command_type_t;

/* A timed-out caller can leave before the renderer acknowledges its command.
 * Separate caller/renderer references keep the semaphore and result alive
 * until both sides finish; a caller's stack is not safe completion storage. */
typedef struct {
    atomic_uint references;
    SemaphoreHandle_t semaphore;
    esp_err_t result;
} morse_audio_completion_t;

typedef struct {
    morse_audio_command_type_t type;
    bool tone;
    uint32_t frames;
    const uint8_t *pcm; // Embedded flash data remains valid after caller timeout.
    const int16_t *pcm_16k;
    uint32_t pcm_16k_samples;
    uint8_t pcm_gain_percent;
    TaskHandle_t done_task;
    morse_audio_completion_t *completion;
    uint8_t sequence_count;
    uint8_t sequence_index;
    bool sequence_tone[MORSE_AUDIO_MAX_SEQUENCE_SEGMENTS];
    uint32_t sequence_frames[MORSE_AUDIO_MAX_SEQUENCE_SEGMENTS];
} morse_audio_command_t;

typedef enum {
    MORSE_AUDIO_MIXER_CONFIGURE = 0,
    MORSE_AUDIO_MIXER_KEY,
    MORSE_AUDIO_MIXER_SILENCE,
    MORSE_AUDIO_MIXER_BREAK_IN,
    MORSE_AUDIO_MIXER_GATE,
} morse_audio_mixer_command_type_t;

/* Voice and break-in changes for the audio task, applied at block start. */
typedef struct {
    morse_audio_mixer_command_type_t type;
    uint8_t voice;
    uint8_t segment_count;
    bool enabled;
    uint32_t hang_frames;
    morse_mixer_voice_config_t config;
    uint32_t segment_frames[MORSE_AUDIO_VOICE_MAX_SEGMENTS];
    uint16_t tone_mask;
} morse_audio_mixer_command_t;

/* Render-time statistics; the audio task writes them under s_stats_lock. */
typedef struct {
    uint32_t blocks;
    uint32_t worst_us;
    uint64_t total_us;
    uint32_t over_budget;
    uint32_t dropped_segments;
    uint32_t underrun_base;
    uint32_t histogram[MORSE_AUDIO_STATS_BINS + 1U];
} morse_audio_stats_t;

static const int16_t s_sine_table[MORSE_AUDIO_TABLE_SIZE] = {
    0, 3212, 6393, 9512, 12539, 15446, 18204, 20787,
    23170, 25329, 27245, 28898, 30273, 31357, 32137, 32610,
    32767, 32610, 32137, 31357, 30273, 28898, 27245, 25329,
    23170, 20787, 18204, 15446, 12539, 9512, 6393, 3212,
    0, -3212, -6393, -9512, -12539, -15446, -18204, -20787,
    -23170, -25329, -27245, -28898, -30273, -31357, -32137, -32610,
    -32767, -32610, -32137, -31357, -30273, -28898, -27245, -25329,
    -23170, -20787, -18204, -15446, -12539, -9512, -6393, -3212,
};

typedef struct {
    float b0;
    float b1;
    float b2;
    float a1;
    float a2;
    float z1;
    float z2;
} speech_biquad_t;

/* 16 kHz speech contour: remove sub-voice rumble and add mild consonant
 * presence. Coefficients use RBJ cookbook biquads. */
static const speech_biquad_t s_speech_eq_template[] = {
    {0.978027270f, -1.956054539f, 0.978027270f,
     -1.955571823f, 0.956537256f, 0.0f, 0.0f},
    {1.081268847f, -0.525141379f, 0.290991706f,
     -0.525141379f, 0.372260553f, 0.0f, 0.0f},
};

static _Atomic(uintptr_t) s_audio_task = 0;
static QueueHandle_t s_command_queue = NULL;
static SemaphoreHandle_t s_ready_sem = NULL;
static portMUX_TYPE s_profile_lock = portMUX_INITIALIZER_UNLOCKED;
static morse_audio_profile_t s_profile = {
    .volume_permille = 1000,
    .attack_samples = (MORSE_AUDIO_SAMPLE_RATE_HZ * 8U) / 1000U,
    .decay_samples = (MORSE_AUDIO_SAMPLE_RATE_HZ * 10U) / 1000U,
    .keepalive_enabled = true,
    .keepalive_amplitude = 64,
    .harmonic_count = 1,
    .harmonics = {{1, 1000, 0}},
};

// Atomic cross-core shared state (RISC-V weak memory model requires atomics, not volatile).
static atomic_bool              s_gate         = false;
static atomic_uint_least16_t   s_frequency_hz = MORSE_AUDIO_DEFAULT_HZ;
/* Computer Link session overlays (#100): 0 = none / not muted. */
static atomic_uint_least16_t   s_frequency_overlay_hz = 0U;
static atomic_bool              s_sidetone_muted = false;
static atomic_uint_least8_t    s_sidetone_volume = 100U;
static atomic_uint_least8_t    s_speech_volume = 100U;
static atomic_bool              s_qrn_enabled   = false;
static atomic_uint_least8_t    s_qrn_intensity = 50U;
static atomic_bool              s_qsb_enabled   = false;
static atomic_uint_least8_t    s_qsb_intensity = 50U;
/*
 * Session double-buffer lives in PSRAM (8.8 KB). Sessions are built from
 * worker context; the 48 kHz renderer caches the active operator profile
 * internally and only touches the session for turn text at char boundaries.
 */
EXT_RAM_BSS_ATTR static morse_qrm_session_t s_qrm_sessions[2];
static atomic_uint_least8_t     s_qrm_session_slot = 0U;
static atomic_uint_least32_t    s_qrm_session_generation = 0U;
static atomic_bool              s_qrm_session_active = false;
static atomic_bool              s_qrm_enabled   = false;
static atomic_uint_least8_t     s_qrm_intensity = 50U;
static atomic_bool              s_ready        = false;
static QueueHandle_t s_mixer_queue = NULL;

/* The sidetone pitch: a Computer Link overlay when one is set. */
static uint16_t sidetone_frequency(void)
{
    uint16_t overlay = (uint16_t)atomic_load_explicit(&s_frequency_overlay_hz,
                                                      memory_order_relaxed);
    return overlay != 0U ? overlay :
           (uint16_t)atomic_load_explicit(&s_frequency_hz, memory_order_relaxed);
}
/* Owned by the audio task; other tasks reach it through s_mixer_queue. */
static morse_mixer_t s_mixer;
static atomic_uint_least8_t     s_voices_busy = 0U;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static morse_audio_stats_t s_stats;
static morse_audio_stats_t s_stats_snapshot;
static portMUX_TYPE s_stats_snapshot_lock = portMUX_INITIALIZER_UNLOCKED;

static TaskHandle_t audio_task_handle(void)
{
    return (TaskHandle_t)atomic_load_explicit(&s_audio_task, memory_order_acquire);
}

static uint32_t phase_increment(uint16_t frequency_hz)
{
    if (frequency_hz < 100) {
        frequency_hz = 100;
    } else if (frequency_hz > 2000) {
        frequency_hz = 2000;
    }

    return (uint32_t)(((uint64_t)frequency_hz << 32) / MORSE_AUDIO_SAMPLE_RATE_HZ);
}

static uint32_t ms_to_samples(uint16_t ms)
{
    uint32_t samples = ((uint32_t)ms * MORSE_AUDIO_SAMPLE_RATE_HZ) / 1000U;
    return samples == 0U ? 1U : samples;
}

static uint32_t phase_offset_from_degrees(int16_t degrees)
{
    int32_t normalized = degrees % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    return (uint32_t)(((uint64_t)(uint32_t)normalized << 32) / 360ULL);
}

static int32_t clamp_i32(int32_t value, int32_t min_value, int32_t max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static int32_t soft_limit_sample(int32_t sample)
{
    const int32_t limit = 30000;
    if (sample > limit) {
        sample = limit + ((sample - limit) / 4);
    } else if (sample < -limit) {
        sample = -limit + ((sample + limit) / 4);
    }
    return clamp_i32(sample, -32767, 32767);
}

static int32_t fade_pcm_sample(int32_t sample,
                               uint32_t output_index,
                               uint32_t output_frames,
                               uint32_t sample_rate_hz)
{
    const uint32_t fade_frames =
        (sample_rate_hz * MORSE_AUDIO_PCM_FADE_MS) / 1000U;
    if (fade_frames > 0U && output_frames > 1U) {
        uint32_t frames_from_end = output_frames - 1U - output_index;
        uint32_t edge_frames = output_index < frames_from_end ?
                               output_index : frames_from_end;
        if (edge_frames < fade_frames) {
            sample = (int32_t)(((int64_t)sample * edge_frames) /
                               fade_frames);
        }
    }

    return clamp_i32(sample, -32767, 32767);
}

static esp_err_t prime_audio_with_silence(int16_t *chunk)
{
    memset(chunk, 0, MORSE_AUDIO_CHUNK_FRAMES * 2U * sizeof(*chunk));
    return board_audio_write(
        chunk, MORSE_AUDIO_CHUNK_FRAMES * 2U * sizeof(*chunk), 1000U);
}

static float speech_biquad_process(speech_biquad_t *filter, float sample)
{
    float output = filter->b0 * sample + filter->z1;
    filter->z1 = filter->b1 * sample - filter->a1 * output + filter->z2;
    filter->z2 = filter->b2 * sample - filter->a2 * output;
    return output;
}

static void prepare_speech_pcm(int16_t *samples, size_t sample_count)
{
    int64_t sum = 0;
    uint32_t raw_peak = 0;
    double raw_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = samples[i];
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude > raw_peak) raw_peak = magnitude;
        sum += value;
        raw_energy += (double)value * (double)value;
    }

    float dc = (float)((double)sum / (double)sample_count);
#if MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC || \
    MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC_PEAK || \
    MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PEAK || \
    MORSE_AUDIO_SPEECH_MODE == \
        MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_WHOLE_RMS_SOFT || \
    MORSE_AUDIO_SPEECH_MODE == \
        MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PRESENCE_PEAK
    uint32_t raw_dc_peak = 0U;
    double raw_dc_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = clamp_i32((int32_t)lroundf((float)samples[i] - dc),
                                  -32767, 32767);
        samples[i] = (int16_t)value;
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude > raw_dc_peak) raw_dc_peak = magnitude;
        raw_dc_energy += (double)value * (double)value;
    }
#if MORSE_AUDIO_SPEECH_MODE == \
    MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_WHOLE_RMS_SOFT
    {
    speech_biquad_t hp_filter = s_speech_eq_template[0];
    uint32_t conditioned_peak = 0U;
    double conditioned_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = clamp_i32(
            (int32_t)lroundf(speech_biquad_process(
                &hp_filter, (float)samples[i])), -32767, 32767);
        samples[i] = (int16_t)value;
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude > conditioned_peak) conditioned_peak = magnitude;
        conditioned_energy += (double)value * (double)value;
    }

    uint32_t active_threshold = conditioned_peak / MORSE_AUDIO_PCM_GATE_DIVISOR;
    if (active_threshold < MORSE_AUDIO_PCM_GATE_MIN) {
        active_threshold = MORSE_AUDIO_PCM_GATE_MIN;
    }
    double active_energy = 0.0;
    size_t active_samples = 0U;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = samples[i];
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude >= active_threshold) {
            active_energy += (double)value * (double)value;
            active_samples++;
        }
    }

    float active_rms = active_samples > 0U ?
        (float)sqrt(active_energy / (double)active_samples) :
        (float)sqrt(conditioned_energy / (double)sample_count);
    float whole_rms =
        (float)sqrt(conditioned_energy / (double)sample_count);
    float gain = whole_rms > 1.0f ?
        MORSE_AUDIO_PCM_TEST_TARGET_RMS / whole_rms : 1.0f;
    if (gain > MORSE_AUDIO_PCM_TEST_MAX_GAIN) {
        gain = MORSE_AUDIO_PCM_TEST_MAX_GAIN;
    }

    uint32_t soft_knee_samples = 0U;
    uint32_t safety_clamps = 0U;
    uint32_t output_peak = 0U;
    double output_energy = 0.0;
    double output_active_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t input = samples[i];
        bool active = (input < 0 ? (uint32_t)-input : (uint32_t)input) >=
                      active_threshold;
        float value = (float)input * gain;
        float magnitude = fabsf(value);
        if (magnitude > MORSE_AUDIO_PCM_TEST_SOFT_KNEE) {
            float excess = magnitude - MORSE_AUDIO_PCM_TEST_SOFT_KNEE;
            float headroom = 32767.0f - MORSE_AUDIO_PCM_TEST_SOFT_KNEE;
            magnitude = MORSE_AUDIO_PCM_TEST_SOFT_KNEE +
                        excess / (1.0f + excess / headroom);
            value = value < 0.0f ? -magnitude : magnitude;
            soft_knee_samples++;
        }

        int32_t quantized = (int32_t)lroundf(value);
        if (quantized > 32767) {
            quantized = 32767;
            safety_clamps++;
        } else if (quantized < -32767) {
            quantized = -32767;
            safety_clamps++;
        }
        samples[i] = (int16_t)quantized;
        uint32_t output_magnitude = quantized < 0 ? (uint32_t)-quantized :
                                                    (uint32_t)quantized;
        if (output_magnitude > output_peak) output_peak = output_magnitude;
        output_energy += (double)quantized * (double)quantized;
        if (active) {
            output_active_energy += (double)quantized * (double)quantized;
        }
    }

    double output_active_rms = active_samples > 0U ?
        sqrt(output_active_energy / (double)active_samples) : 0.0;
    ESP_LOGI(TAG, "Speech DSP WHOLE_RMS_LINEAR_48K: "
             "whole_rms=%.0f active_rms=%.0f active=%u/%u gain=%.2f",
             (double)whole_rms, (double)active_rms,
             (unsigned)active_samples, (unsigned)sample_count, (double)gain);
    ESP_LOGI(TAG, "Speech DSP output: peak=%" PRIu32
             " rms=%.0f active_rms=%.0f soft_knee=%" PRIu32
             " clamps=%" PRIu32, output_peak,
             sqrt(output_energy / (double)sample_count), output_active_rms,
             soft_knee_samples, safety_clamps);
    return;
    }
#endif
#if MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC_PEAK || \
    MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PEAK || \
    MORSE_AUDIO_SPEECH_MODE == \
        MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PRESENCE_PEAK
    uint32_t conditioned_peak = raw_dc_peak;
    double conditioned_energy = raw_dc_energy;
    const char *test_name = "RAW_DC_PEAK_LINEAR";
#if MORSE_AUDIO_SPEECH_MODE == MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PEAK || \
    MORSE_AUDIO_SPEECH_MODE == \
        MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PRESENCE_PEAK
    speech_biquad_t diagnostic_filters[2] = {
        s_speech_eq_template[0],
        s_speech_eq_template[1],
    };
    size_t diagnostic_filter_count = 1U;
    conditioned_peak = 0U;
    conditioned_energy = 0.0;
    test_name = "RAW_DC_HP_PEAK_LINEAR";
#if MORSE_AUDIO_SPEECH_MODE == \
    MORSE_AUDIO_SPEECH_MODE_RAW_DC_HP_PRESENCE_PEAK
    diagnostic_filter_count = 2U;
    test_name = "RAW_DC_HP_PRESENCE_PEAK_LINEAR";
#endif
    for (size_t i = 0; i < sample_count; i++) {
        float filtered = (float)samples[i];
        for (size_t stage = 0; stage < diagnostic_filter_count; stage++) {
            filtered = speech_biquad_process(
                &diagnostic_filters[stage], filtered);
        }
        int32_t value = clamp_i32(
            (int32_t)lroundf(filtered), -32767, 32767);
        samples[i] = (int16_t)value;
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude > conditioned_peak) conditioned_peak = magnitude;
        conditioned_energy += (double)value * (double)value;
    }
#endif
    float peak_gain = conditioned_peak > 0U ?
        MORSE_AUDIO_PCM_PEAK_TARGET / (float)conditioned_peak : 1.0f;
    uint32_t peak_output_peak = 0U;
    double peak_output_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = clamp_i32(
            (int32_t)lroundf((float)samples[i] * peak_gain), -32767, 32767);
        samples[i] = (int16_t)value;
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude > peak_output_peak) peak_output_peak = magnitude;
        peak_output_energy += (double)value * (double)value;
    }
    ESP_LOGI(TAG, "Speech test %s: raw peak=%" PRIu32
             " rms=%.0f dc=%.1f, dc peak=%" PRIu32 " rms=%.0f, "
             "conditioned peak=%" PRIu32 " rms=%.0f, "
             "gain=%.2f, output peak=%" PRIu32 " rms=%.0f",
             test_name, raw_peak,
             sqrt(raw_energy / (double)sample_count), (double)dc,
             raw_dc_peak, sqrt(raw_dc_energy / (double)sample_count),
             conditioned_peak,
             sqrt(conditioned_energy / (double)sample_count),
             (double)peak_gain, peak_output_peak,
             sqrt(peak_output_energy / (double)sample_count));
#else
    ESP_LOGI(TAG, "Speech test RAW_DC: raw peak=%" PRIu32
             " rms=%.0f dc=%.1f, output peak=%" PRIu32 " rms=%.0f",
             raw_peak, sqrt(raw_energy / (double)sample_count), (double)dc,
             raw_dc_peak, sqrt(raw_dc_energy / (double)sample_count));
#endif
    return;
#endif

    speech_biquad_t filters[sizeof(s_speech_eq_template) /
                            sizeof(s_speech_eq_template[0])];
    memcpy(filters, s_speech_eq_template, sizeof(filters));
    uint32_t eq_peak = 0;
    double eq_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        float value = (float)samples[i] - dc;
        for (size_t stage = 0;
             stage < sizeof(filters) / sizeof(filters[0]); stage++) {
            value = speech_biquad_process(&filters[stage], value);
        }
        int32_t quantized = clamp_i32((int32_t)lroundf(value), -32767, 32767);
        samples[i] = (int16_t)quantized;
        uint32_t magnitude = quantized < 0 ? (uint32_t)-quantized :
                                             (uint32_t)quantized;
        if (magnitude > eq_peak) eq_peak = magnitude;
        eq_energy += (double)quantized * (double)quantized;
    }

    uint32_t active_threshold = eq_peak / MORSE_AUDIO_PCM_GATE_DIVISOR;
    if (active_threshold < MORSE_AUDIO_PCM_GATE_MIN) {
        active_threshold = MORSE_AUDIO_PCM_GATE_MIN;
    }
    double active_energy = 0.0;
    size_t active_samples = 0U;
    for (size_t i = 0; i < sample_count; i++) {
        int32_t value = samples[i];
        uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
        if (magnitude >= active_threshold) {
            active_energy += (double)value * (double)value;
            active_samples++;
        }
    }

    float raw_rms = (float)sqrt(raw_energy / (double)sample_count);
    float eq_rms = (float)sqrt(eq_energy / (double)sample_count);
    float active_rms = active_samples > 0U ?
        (float)sqrt(active_energy / (double)active_samples) : eq_rms;
    float gain = active_rms > 1.0f ?
        MORSE_AUDIO_PCM_TARGET_RMS / active_rms : 1.0f;
    if (gain > MORSE_AUDIO_PCM_MAX_GAIN) gain = MORSE_AUDIO_PCM_MAX_GAIN;

    float limiter_gain = 1.0f;
    float minimum_limiter_gain = 1.0f;
    uint32_t output_peak = 0;
    uint32_t safety_clamps = 0;
    double output_energy = 0.0;
    for (size_t i = 0; i < sample_count; i++) {
        float required_gain = 1.0f;
        size_t remaining = sample_count - i;
        size_t lookahead = remaining > MORSE_AUDIO_PCM_LOOKAHEAD_SAMPLES ?
            MORSE_AUDIO_PCM_LOOKAHEAD_SAMPLES : remaining - 1U;
        for (size_t ahead = 0; ahead <= lookahead; ahead++) {
            float future = fabsf((float)samples[i + ahead] * gain);
            if (future > MORSE_AUDIO_PCM_PEAK_TARGET) {
                float peak_gain = MORSE_AUDIO_PCM_PEAK_TARGET / future;
                float ramp = peak_gain + (1.0f - peak_gain) *
                    ((float)ahead / (float)MORSE_AUDIO_PCM_LOOKAHEAD_SAMPLES);
                if (ramp < required_gain) required_gain = ramp;
            }
        }
        if (required_gain < limiter_gain) {
            limiter_gain = required_gain;
        } else {
            limiter_gain += (required_gain - limiter_gain) /
                            MORSE_AUDIO_PCM_LIMITER_RELEASE_SAMPLES;
        }
        if (limiter_gain < minimum_limiter_gain) {
            minimum_limiter_gain = limiter_gain;
        }

        float value = (float)samples[i] * gain * limiter_gain;
        int32_t quantized = (int32_t)lroundf(value);
        if (quantized > 32767) {
            quantized = 32767;
            safety_clamps++;
        } else if (quantized < -32767) {
            quantized = -32767;
            safety_clamps++;
        }
        samples[i] = (int16_t)quantized;
        uint32_t magnitude_out = quantized < 0 ? (uint32_t)-quantized :
                                                (uint32_t)quantized;
        if (magnitude_out > output_peak) output_peak = magnitude_out;
        output_energy += (double)quantized * (double)quantized;
    }

    ESP_LOGI(TAG, "Speech DSP: raw peak=%" PRIu32 " rms=%.0f, EQ peak=%" PRIu32
             " rms=%.0f, active_rms=%.0f, active=%u/%u, gain=%.2f, "
             "limiter_min=%.2f, output peak=%" PRIu32
             " rms=%.0f clamps=%" PRIu32,
             raw_peak, (double)raw_rms, eq_peak, (double)eq_rms,
             (double)active_rms, (unsigned)active_samples,
             (unsigned)sample_count, (double)gain,
             (double)minimum_limiter_gain, output_peak,
             sqrt(output_energy / (double)sample_count), safety_clamps);
}

static void profile_snapshot(morse_audio_profile_t *out_profile)
{
    taskENTER_CRITICAL(&s_profile_lock);
    *out_profile = s_profile;
    taskEXIT_CRITICAL(&s_profile_lock);
}

static void apply_filter_state(int32_t *sample,
                               const morse_audio_profile_t *profile,
                               int32_t *filter_1,
                               int32_t *filter_2)
{
    if (profile->lowpass_shift == 0U || profile->filter_stages == 0U) {
        return;
    }

    *filter_1 += (*sample - *filter_1) >> profile->lowpass_shift;
    *sample = *filter_1;
    if (profile->filter_stages > 1U) {
        *filter_2 += (*sample - *filter_2) >> profile->lowpass_shift;
        *sample = *filter_2;
    }
}

static int32_t synth_sample(uint32_t phase,
                            uint32_t modulation_phase,
                            uint32_t tone_sample_pos,
                            const morse_audio_profile_t *profile)
{
    int32_t sample = 0;
    uint8_t harmonic_count = profile->harmonic_count;
    if (harmonic_count == 0U || harmonic_count > MORSE_AUDIO_MAX_HARMONICS) {
        harmonic_count = 1U;
    }

    for (uint8_t i = 0; i < harmonic_count; i++) {
        morse_audio_harmonic_t harmonic = profile->harmonics[i];
        if (harmonic.multiple == 0U) {
            harmonic.multiple = 1U;
        }

        uint32_t harmonic_phase =
            (uint32_t)((uint64_t)phase * harmonic.multiple) + harmonic.phase_offset;
        uint32_t index = harmonic_phase >> (32U - 6U);
        sample += ((int32_t)s_sine_table[index & (MORSE_AUDIO_TABLE_SIZE - 1U)] *
                   (int32_t)harmonic.gain_permille) / 1000;
    }

    if (profile->modulation_enabled && profile->modulation_phase_inc != 0U) {
        uint32_t mod_index = modulation_phase >> (32U - 6U);
        int32_t mod = s_sine_table[mod_index & (MORSE_AUDIO_TABLE_SIZE - 1U)];
        int32_t depth = profile->modulation_depth_permille;
        int32_t scale =
            1000 + (int32_t)(((int64_t)mod * depth) / (32767 * 2));

        if (profile->second_modulation_depth_permille > 0U) {
            uint32_t mod2_index = (modulation_phase * 2U) >> (32U - 6U);
            int32_t mod2 = s_sine_table[mod2_index & (MORSE_AUDIO_TABLE_SIZE - 1U)];
            scale += (int32_t)(((int64_t)mod2 *
                                profile->second_modulation_depth_permille) /
                               (32767 * 2));
        }

        sample = (sample * clamp_i32(scale, 0, 2000)) / 1000;
    }

    if (profile->transient_samples > 0U && tone_sample_pos < profile->transient_samples) {
        uint32_t remaining = profile->transient_samples - tone_sample_pos;
        int32_t boost = ((int32_t)profile->transient_gain_permille * (int32_t)remaining) /
                        (int32_t)profile->transient_samples;
        sample = (sample * (1000 + boost)) / 1000;
    }

    if (profile->asymmetry_permille != 0) {
        if (sample > 0) {
            sample = (sample * (1000 + profile->asymmetry_permille)) / 1000;
        } else {
            sample = (sample * (1000 - profile->asymmetry_permille)) / 1000;
        }
    }

    return sample;
}

static void completion_release(morse_audio_completion_t *completion)
{
    if (atomic_fetch_sub_explicit(&completion->references, 1U,
                                   memory_order_acq_rel) == 1U) {
        vSemaphoreDelete(completion->semaphore);
        free(completion);
    }
}

static void notify_command(const morse_audio_command_t *command, esp_err_t result)
{
    if (command == NULL) {
        return;
    }

    if (command->completion != NULL) {
        morse_audio_completion_t *completion = command->completion;
        completion->result = result;
        xSemaphoreGive(completion->semaphore);
        completion_release(completion);
    } else if (command->done_task != NULL) {
        (void)xTaskNotify(command->done_task, (uint32_t)result, eSetValueWithOverwrite);
    }
}

static void drain_commands(esp_err_t play_result, esp_err_t abort_result)
{
    if (s_command_queue == NULL) {
        return;
    }

    morse_audio_command_t queued;
    while (xQueueReceive(s_command_queue, &queued, 0) == pdTRUE) {
        notify_command(&queued,
                       queued.type == MORSE_AUDIO_COMMAND_ABORT ? abort_result : play_result);
    }
}

static bool receive_abort_command(morse_audio_command_t *abort_command)
{
    if (s_command_queue == NULL || abort_command == NULL) {
        return false;
    }

    morse_audio_command_t pending;
    if (xQueuePeek(s_command_queue, &pending, 0) != pdTRUE ||
        pending.type != MORSE_AUDIO_COMMAND_ABORT) {
        return false;
    }

    return xQueueReceive(s_command_queue, abort_command, 0) == pdTRUE;
}

static void apply_mixer_command(const morse_audio_mixer_command_t *command)
{
    switch (command->type) {
    case MORSE_AUDIO_MIXER_CONFIGURE:
        morse_mixer_configure_voice(&s_mixer, command->voice, &command->config);
        break;
    case MORSE_AUDIO_MIXER_KEY: {
        uint32_t dropped = 0U;
        for (uint8_t i = 0; i < command->segment_count; i++) {
            bool tone = (command->tone_mask & (1U << i)) != 0U;
            if (!morse_mixer_key_voice(&s_mixer, command->voice, tone,
                                       command->segment_frames[i])) {
                dropped++;
            }
        }
        if (dropped > 0U) {
            taskENTER_CRITICAL(&s_stats_lock);
            s_stats.dropped_segments += dropped;
            taskEXIT_CRITICAL(&s_stats_lock);
        }
        break;
    }
    case MORSE_AUDIO_MIXER_SILENCE:
        morse_mixer_silence_all(&s_mixer);
        break;
    case MORSE_AUDIO_MIXER_BREAK_IN:
        morse_mixer_set_break_in(&s_mixer, command->enabled, command->hang_frames);
        break;
    case MORSE_AUDIO_MIXER_GATE:
        morse_mixer_gate_voice(&s_mixer, command->voice, command->enabled);
        break;
    }
}

static void drain_mixer_commands(void)
{
    morse_audio_mixer_command_t command;
    while (s_mixer_queue != NULL &&
           xQueueReceive(s_mixer_queue, &command, 0) == pdTRUE) {
        apply_mixer_command(&command);
    }
}

static void record_render_time(uint32_t render_us)
{
    uint32_t bin = render_us / MORSE_AUDIO_STATS_BIN_US;
    if (bin > MORSE_AUDIO_STATS_BINS) {
        bin = MORSE_AUDIO_STATS_BINS;
    }
    taskENTER_CRITICAL(&s_stats_lock);
    s_stats.blocks++;
    s_stats.total_us += render_us;
    if (render_us > s_stats.worst_us) {
        s_stats.worst_us = render_us;
    }
    if (render_us > MORSE_AUDIO_BLOCK_US) {
        s_stats.over_budget++;
    }
    s_stats.histogram[bin]++;
    taskEXIT_CRITICAL(&s_stats_lock);
}

static void morse_audio_task(void *arg)
{
    int16_t chunk[MORSE_AUDIO_CHUNK_FRAMES * 2U];
    uint32_t phase = 0;
    uint32_t modulation_phase = 0;
    uint32_t phase_inc = phase_increment(MORSE_AUDIO_DEFAULT_HZ);
    uint16_t last_frequency_hz = 0;
    uint32_t envelope = 0;
    bool last_gate = false;
    int16_t idle_keepalive_polarity = 1;
    uint32_t tone_sample_pos = 0;
    int32_t filter_1 = 0;
    int32_t filter_2 = 0;
    morse_audio_command_t command = {0};
    morse_audio_command_t completed_command = {0};
    bool command_active = false;
    bool command_completed = false;
    morse_qrn_state_t qrn_state;
    morse_qsb_state_t qsb_state;
    bool qrn_was_enabled = false;
    morse_qrm_state_t qrm_state = {0};
    uint32_t qrm_seen_generation = UINT32_MAX;

    /* Hardware entropy is sampled once; the 48 kHz loop uses a software PRNG. */
    morse_qrn_init(&qrn_state, esp_random());
    morse_qsb_init(&qsb_state, esp_random());
    morse_mixer_init(&s_mixer, esp_random());

    // Signal ready after the task is actually running, not before.
    atomic_store_explicit(&s_ready, true, memory_order_release);
    if (s_ready_sem != NULL) {
        xSemaphoreGive(s_ready_sem);
    }

    for (;;) {
        morse_audio_command_t abort_command;
        if (receive_abort_command(&abort_command)) {
            if (command_active) {
                notify_command(&command, ESP_ERR_INVALID_STATE);
            }
            if (command_completed) {
                notify_command(&completed_command, ESP_ERR_INVALID_STATE);
            }
            command_active = false;
            command_completed = false;
            drain_commands(ESP_ERR_INVALID_STATE, ESP_OK);
            /* Keep voice settings and break-in; drop all pending keying. */
            drain_mixer_commands();
            morse_mixer_silence_all(&s_mixer);
            envelope = 0;
            memset(chunk, 0, sizeof(chunk));
            esp_err_t ret = ESP_OK;
            if (ret == ESP_OK) {
                ret = prime_audio_with_silence(chunk);
            }
            if (ret != ESP_OK) {
                diagnostic_audio_write_error(ret, (uint32_t)esp_timer_get_time());
            }
            notify_command(&abort_command, ret == ESP_OK ? ESP_OK : ret);
            continue;
        }

        const int64_t render_start_us = esp_timer_get_time();
        drain_mixer_commands();
        const uint16_t frequency_hz = sidetone_frequency();
        const bool sidetone_muted =
            atomic_load_explicit(&s_sidetone_muted, memory_order_relaxed);
        const uint8_t sidetone_volume =
            (uint8_t)atomic_load_explicit(&s_sidetone_volume,
                                          memory_order_relaxed);
        const bool qrn_enabled =
            atomic_load_explicit(&s_qrn_enabled, memory_order_acquire);
        const uint8_t qrn_intensity =
            (uint8_t)atomic_load_explicit(&s_qrn_intensity, memory_order_relaxed);
        const bool qsb_enabled =
            atomic_load_explicit(&s_qsb_enabled, memory_order_acquire);
        const uint8_t qsb_intensity =
            (uint8_t)atomic_load_explicit(&s_qsb_intensity, memory_order_relaxed);
        const bool qrm_session_active =
            atomic_load_explicit(&s_qrm_session_active, memory_order_acquire);
        const bool qrm_enabled =
            atomic_load_explicit(&s_qrm_enabled, memory_order_acquire);
        const uint8_t qrm_intensity =
            (uint8_t)atomic_load_explicit(&s_qrm_intensity, memory_order_relaxed);
        if (qrm_session_active) {
            uint32_t generation = (uint32_t)atomic_load_explicit(
                &s_qrm_session_generation, memory_order_acquire);
            if (generation != qrm_seen_generation) {
                uint8_t slot = (uint8_t)atomic_load_explicit(
                    &s_qrm_session_slot, memory_order_acquire);
                morse_qrm_begin(&qrm_state, &s_qrm_sessions[slot & 1U],
                                esp_random());
                qrm_seen_generation = generation;
            }
        }
        if (qrn_enabled && !qrn_was_enabled) {
            morse_qrn_reset(&qrn_state);
        }
        qrn_was_enabled = qrn_enabled;
        morse_audio_profile_t profile;
        profile_snapshot(&profile);
        if (profile.attack_samples == 0U) {
            profile.attack_samples = 1U;
        }
        if (profile.decay_samples == 0U) {
            profile.decay_samples = 1U;
        }

        if (!command_active && s_command_queue != NULL &&
            xQueueReceive(s_command_queue, &command, 0) == pdTRUE) {
            if (command.type == MORSE_AUDIO_COMMAND_ABORT) {
                notify_command(&command, ESP_OK);
                continue;
            }
            if (command.type == MORSE_AUDIO_COMMAND_SEQUENCE &&
                command.sequence_count > 0U) {
                command.sequence_index = 0U;
                command.tone = command.sequence_tone[0];
                command.frames = command.sequence_frames[0];
            }
            command_active = command.frames > 0U;
            command_completed = false;
        }

        if (frequency_hz != last_frequency_hz) {
            phase_inc = phase_increment(frequency_hz);
            last_frequency_hz = frequency_hz;
        }

        /* Simulated stations peak at the sidetone level under Morse volume. */
        morse_mixer_set_reference(
            &s_mixer, (int32_t)((32767ULL * profile.volume_permille *
                                 sidetone_volume) / 100000ULL));
        const bool mixer_engaged = morse_mixer_engaged(&s_mixer);

        for (uint32_t i = 0; i < MORSE_AUDIO_CHUNK_FRAMES; i++) {
            bool pcm_command = command_active &&
                               (command.type == MORSE_AUDIO_COMMAND_PCM_16K ||
                                command.type == MORSE_AUDIO_COMMAND_PCM_24K);
            bool gate = command_active ?
                            (!pcm_command && command.tone) :
                        atomic_load_explicit(&s_gate, memory_order_relaxed);

            if (gate != last_gate) {
                ESP_LOGD(TAG, "sidetone gate %s", gate ? "on" : "off");
                diagnostic_audio_gate(gate, (uint32_t)esp_timer_get_time());
                last_gate = gate;
                if (gate) {
                    tone_sample_pos = 0;
                    filter_1 = 0;
                    filter_2 = 0;
                }
            }

            if (gate) {
                uint32_t step = 65535U / profile.attack_samples;
                if (step == 0U) {
                    step = 1U;
                }
                envelope = (envelope > (65535U - step)) ? 65535U : envelope + step;
            } else {
                uint32_t step = 65535U / profile.decay_samples;
                if (step == 0U) {
                    step = 1U;
                }
                envelope = (envelope < step) ? 0U : envelope - step;
            }

            int32_t sample = synth_sample(phase, modulation_phase, tone_sample_pos, &profile);
            apply_filter_state(&sample, &profile, &filter_1, &filter_2);
            if (profile.soft_limit) {
                sample = soft_limit_sample(sample);
            } else {
                sample = clamp_i32(sample, -32767, 32767);
            }

            uint32_t shaped_envelope = ((uint64_t)envelope * envelope) / 65535U;
            sample = (sample * (int32_t)shaped_envelope) / 65535;
            if (sidetone_muted && !command_active) {
                /* Computer Link, Local sidetone off: live keying is silent,
                 * but its key state still drives break-in below. */
                sample = 0;
            }
            if (!gate && envelope == 0U && profile.keepalive_enabled) {
                int16_t keepalive = profile.keepalive_amplitude;
                if (keepalive == 0) {
                    keepalive = 1;
                }
                sample = idle_keepalive_polarity < 0 ? -keepalive : keepalive;
                idle_keepalive_polarity = -idle_keepalive_polarity;
            }
            sample = (sample * (int32_t)profile.volume_permille) / 1000;

            /* QSB fades only the wanted signal, before QRN/QRM are mixed in. */
            int32_t qsb_gain_q15 =
                morse_qsb_render_gain(&qsb_state, qsb_intensity);
            if (qsb_enabled) {
                sample = (int32_t)(((int64_t)sample * qsb_gain_q15) >> 15);
            }

            /*
             * Morse volume owns only the wanted signal. Simulated channel
             * interference is mixed afterwards and keeps the level selected
             * by its own Advanced Features control.
             */
            sample = (sample * (int32_t)sidetone_volume) / 100;

            /*
             * QRN and QRM join the sidetone after its dedicated Morse volume
             * gain and before common Device Volume at the board boundary. The
             * generator and board stream remain owned by this task, so no
             * buffer arbitration or audio-loop lock is needed.
             */
            bool interference_added = false;
            int32_t interference = 0;
            if (qrn_enabled) {
                interference += morse_qrn_render_sample(&qrn_state, qrn_intensity);
                interference_added = true;
            }
            if (qrm_session_active) {
                interference += morse_qrm_render_sample(
                    &qrm_state, qrm_intensity, qrm_enabled);
                interference_added = interference_added || qrm_enabled;
            }
            if (mixer_engaged) {
                /* Received voices and interference, muted by semi break-in
                 * while the learner keys; sidetone always passes. */
                sample = morse_mixer_mix_sample(&s_mixer, sample, interference,
                                                gate);
            } else {
                sample += interference;
                if (interference_added) {
                    sample = soft_limit_sample(sample);
                }
            }
            if (command_active && command.type == MORSE_AUDIO_COMMAND_STARTUP) {
                // Read little-endian PCM without relying on linker alignment.
                uint16_t raw = (uint16_t)command.pcm[0] |
                               ((uint16_t)command.pcm[1] << 8);
                sample = raw >= 32768U ? (int32_t)raw - 65536 : (int32_t)raw;
                command.pcm += 2;
            } else if (pcm_command) {
                if (command.type == MORSE_AUDIO_COMMAND_PCM_24K) {
                    const uint32_t ratio = 2U;
                    uint32_t output_frames = command.pcm_16k_samples * ratio;
                    uint32_t output_index = output_frames - command.frames;
                    uint32_t input_index = output_index / ratio;
                    uint32_t fraction = output_index % ratio;
                    int32_t current = command.pcm_16k[input_index];
                    int32_t next = input_index + 1U < command.pcm_16k_samples ?
                                   command.pcm_16k[input_index + 1U] : current;
                    sample = current + ((next - current) * (int32_t)fraction) /
                                       (int32_t)ratio;
                    sample = fade_pcm_sample(sample, output_index, output_frames,
                                             MORSE_AUDIO_SAMPLE_RATE_HZ);
                } else {
                    const uint32_t ratio = 3U;
                    uint32_t output_frames = command.pcm_16k_samples * ratio;
                    uint32_t output_index = output_frames - command.frames;
                    uint32_t input_index = output_index / ratio;
                    uint32_t fraction = output_index % ratio;
                    int32_t current = command.pcm_16k[input_index];
                    int32_t next = input_index + 1U < command.pcm_16k_samples ?
                                   command.pcm_16k[input_index + 1U] : current;
                    sample = current + ((next - current) * (int32_t)fraction) /
                             (int32_t)ratio;
                    sample = fade_pcm_sample(sample, output_index, output_frames,
                                             MORSE_AUDIO_SAMPLE_RATE_HZ);
                }
                sample = (sample * (int32_t)command.pcm_gain_percent) / 100;
            }
            sample = clamp_i32(sample, -32767, 32767);

            chunk[i * 2U] = (int16_t)sample;
            chunk[i * 2U + 1U] = (int16_t)sample;
            uint32_t effective_phase_inc = phase_inc;
            if (gate && profile.glide_samples > 0U && tone_sample_pos < profile.glide_samples) {
                uint32_t remaining = profile.glide_samples - tone_sample_pos;
                uint32_t glide = ((uint32_t)profile.glide_permille * remaining) /
                                 profile.glide_samples;
                effective_phase_inc += (uint32_t)(((uint64_t)phase_inc * glide) / 1000ULL);
            }
            phase += effective_phase_inc;
            modulation_phase += profile.modulation_phase_inc;
            if (gate) {
                tone_sample_pos++;
            }

            if (command_active && command.frames > 0U) {
                command.frames--;
                if (command.frames == 0U) {
                    if (command.type == MORSE_AUDIO_COMMAND_SEQUENCE &&
                        command.sequence_index + 1U < command.sequence_count) {
                        command.sequence_index++;
                        command.tone = command.sequence_tone[command.sequence_index];
                        command.frames = command.sequence_frames[command.sequence_index];
                    } else {
                        completed_command = command;
                        command_active = false;
                        command_completed = true;
                    }
                }
            }
        }

        atomic_store_explicit(&s_voices_busy, morse_mixer_busy_mask(&s_mixer),
                              memory_order_relaxed);
        record_render_time((uint32_t)(esp_timer_get_time() - render_start_us));

        esp_err_t ret = board_audio_write(chunk, sizeof(chunk), 1000);
        if (ret != ESP_OK) {
            diagnostic_audio_write_error(ret, (uint32_t)esp_timer_get_time());
            ESP_LOGW(TAG, "audio stream write failed (%s); suspending sidetone task",
                     esp_err_to_name(ret));
            if (command_completed) {
                notify_command(&completed_command, ret);
            }
            if (command_active) {
                notify_command(&command, ret);
            }
            drain_commands(ret, ret);
            atomic_store_explicit(&s_ready, false, memory_order_relaxed);
            atomic_store_explicit(&s_gate, false, memory_order_relaxed);
            // A producer may have observed ready immediately before failure.
            // Acknowledge late submissions too, without retrying broken I/O.
            for (;;) {
                morse_audio_command_t pending;
                if (xQueueReceive(s_command_queue, &pending, portMAX_DELAY) == pdTRUE) {
                    notify_command(&pending, ret);
                }
            }
        }

        if (command_completed) {
            notify_command(&completed_command, ESP_OK);
            command_completed = false;
        }
    }
}

static bool wait_until_ready(TickType_t timeout_ticks)
{
    if (atomic_load_explicit(&s_ready, memory_order_acquire)) {
        return true;
    }

    if (s_ready_sem == NULL) {
        return false;
    }

    return xSemaphoreTake(s_ready_sem, timeout_ticks) == pdTRUE &&
           atomic_load_explicit(&s_ready, memory_order_acquire);
}

esp_err_t morse_audio_start(void)
{
    if (s_ready_sem == NULL) {
        s_ready_sem = xSemaphoreCreateBinary();
        if (s_ready_sem == NULL) {
            ESP_LOGE(TAG, "failed to create morse_audio ready semaphore");
            return ESP_ERR_NO_MEM;
        }
    }

    if (audio_task_handle() != NULL) {
        return wait_until_ready(pdMS_TO_TICKS(MORSE_AUDIO_READY_TIMEOUT_MS)) ?
               ESP_OK : ESP_ERR_TIMEOUT;
    }

    if (s_command_queue == NULL) {
        s_command_queue = xQueueCreate(MORSE_AUDIO_COMMAND_QUEUE_LEN,
                                       sizeof(morse_audio_command_t));
        if (s_command_queue == NULL) {
            ESP_LOGE(TAG, "failed to create morse_audio command queue");
            return ESP_ERR_NO_MEM;
        }
    }

    if (s_mixer_queue == NULL) {
        s_mixer_queue = xQueueCreate(MORSE_AUDIO_MIXER_QUEUE_LEN,
                                     sizeof(morse_audio_mixer_command_t));
        if (s_mixer_queue == NULL) {
            ESP_LOGE(TAG, "failed to create morse_audio mixer queue");
            return ESP_ERR_NO_MEM;
        }
    }

    while (xSemaphoreTake(s_ready_sem, 0) == pdTRUE) {
    }

    TaskHandle_t task_handle = NULL;
    BaseType_t ok = xTaskCreatePinnedToCore(morse_audio_task,
                                            "morse_audio",
                                            MORSE_AUDIO_TASK_STACK,
                                            NULL,
                                            MORSE_AUDIO_TASK_PRIORITY,
                                            &task_handle,
                                            APP_TASK_CORE_APP);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create morse_audio task");
        return ESP_ERR_NO_MEM;
    }
    atomic_store_explicit(&s_audio_task, (uintptr_t)task_handle, memory_order_release);

    if (!wait_until_ready(pdMS_TO_TICKS(MORSE_AUDIO_READY_TIMEOUT_MS))) {
        ESP_LOGE(TAG, "Morse sidetone task did not become ready");
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGI(TAG, "Morse sidetone stream started (%u Hz, 16-bit stereo, core %d)",
             MORSE_AUDIO_SAMPLE_RATE_HZ, APP_TASK_CORE_APP);
    return ESP_OK;
}

void morse_audio_set_gate(bool on)
{
    atomic_store_explicit(&s_gate, on, memory_order_relaxed);
}

void morse_audio_set_qrn(bool enabled, uint8_t intensity)
{
    if (intensity > 100U) {
        intensity = 100U;
    }

    /* Publish intensity first so an enabling acquire observes the new value. */
    atomic_store_explicit(&s_qrn_intensity, intensity, memory_order_relaxed);
    atomic_store_explicit(&s_qrn_enabled, enabled, memory_order_release);
}

void morse_audio_set_qsb(bool enabled, uint8_t intensity)
{
    if (intensity > 100U) {
        intensity = 100U;
    }

    atomic_store_explicit(&s_qsb_intensity, intensity, memory_order_relaxed);
    atomic_store_explicit(&s_qsb_enabled, enabled, memory_order_release);
}

esp_err_t morse_audio_prepare_qrm_session(void)
{
    uint8_t published = (uint8_t)atomic_load_explicit(
        &s_qrm_session_slot, memory_order_acquire);
    uint8_t next = (uint8_t)((published ^ 1U) & 1U);
    uint16_t avoid_frequency = sidetone_frequency();

    /*
     * Session text, callsigns, and operator profiles are prepared outside the
     * 48 kHz task. Callers must stop the previous session before preparing a
     * replacement, which keeps the inactive double-buffer slot writable.
     */
    esp_err_t ret = morse_qrm_build_session(
        &s_qrm_sessions[next], esp_random(), avoid_frequency);
    if (ret != ESP_OK) {
        return ret;
    }

    atomic_store_explicit(&s_qrm_session_slot, next, memory_order_release);
    atomic_fetch_add_explicit(
        &s_qrm_session_generation, 1U, memory_order_release);
    atomic_store_explicit(&s_qrm_session_active, true, memory_order_release);
    return ESP_OK;
}

void morse_audio_set_qrm(bool enabled, uint8_t intensity)
{
    if (intensity > 100U) {
        intensity = 100U;
    }

    atomic_store_explicit(&s_qrm_intensity, intensity, memory_order_relaxed);
    atomic_store_explicit(&s_qrm_enabled, enabled, memory_order_release);
}

void morse_audio_stop_qrm_session(void)
{
    atomic_store_explicit(&s_qrm_enabled, false, memory_order_release);
    atomic_store_explicit(&s_qrm_session_active, false, memory_order_release);
}

esp_err_t morse_audio_abort(void)
{
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) ||
        audio_task_handle() == NULL || s_command_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    morse_audio_set_gate(false);
    morse_audio_set_qsb(false,
        (uint8_t)atomic_load_explicit(&s_qsb_intensity, memory_order_relaxed));
    morse_audio_set_qrn(false,
        (uint8_t)atomic_load_explicit(&s_qrn_intensity, memory_order_relaxed));
    morse_audio_stop_qrm_session();

    morse_audio_completion_t *completion = calloc(1, sizeof(*completion));
    if (completion == NULL) {
        return ESP_ERR_NO_MEM;
    }
    completion->semaphore = xSemaphoreCreateBinary();
    if (completion->semaphore == NULL) {
        free(completion);
        return ESP_ERR_NO_MEM;
    }
    // Caller and worker each retain ownership, including after a timeout.
    /* Reserve both owners before enqueueing: the renderer may run immediately.
     * Enqueue failure releases both; timeout releases only the caller's share. */
    atomic_init(&completion->references, 2U);

    esp_err_t result = ESP_ERR_TIMEOUT;
    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_ABORT,
        .completion = completion,
    };

    if (xQueueSendToFront(s_command_queue, &command,
                          pdMS_TO_TICKS(MORSE_AUDIO_ABORT_TIMEOUT_MS)) != pdTRUE) {
        completion_release(completion);
        completion_release(completion);
        return ESP_ERR_TIMEOUT;
    }

    if (xSemaphoreTake(completion->semaphore,
                       pdMS_TO_TICKS(MORSE_AUDIO_ABORT_TIMEOUT_MS)) == pdTRUE) {
        result = completion->result;
    }
    completion_release(completion);
    return result;
}

void morse_audio_set_frequency(uint16_t frequency_hz)
{
    if (frequency_hz < 100) {
        frequency_hz = 100;
    } else if (frequency_hz > 2000) {
        frequency_hz = 2000;
    }
    atomic_store_explicit(&s_frequency_hz, frequency_hz, memory_order_relaxed);
}

void morse_audio_set_frequency_overlay(uint16_t frequency_hz)
{
    if (frequency_hz != 0U && frequency_hz < 100U) {
        frequency_hz = 100U;
    } else if (frequency_hz > 2000U) {
        frequency_hz = 2000U;
    }
    atomic_store_explicit(&s_frequency_overlay_hz, frequency_hz, memory_order_relaxed);
}

void morse_audio_set_sidetone_muted(bool muted)
{
    atomic_store_explicit(&s_sidetone_muted, muted, memory_order_relaxed);
}

void morse_audio_apply_sidetone_preset(const app_sidetone_preset_t *preset)
{
    if (preset == NULL) {
        return;
    }

    morse_audio_profile_t next = {
        .volume_permille = preset->volume_permille > 1000U ? 1000U : preset->volume_permille,
        .attack_samples = ms_to_samples(preset->envelope.dit_attack_ms),
        .decay_samples = ms_to_samples(preset->envelope.dah_decay_ms),
        .keepalive_enabled = preset->keepalive.enabled,
        .keepalive_amplitude = preset->keepalive.amplitude,
        .lowpass_shift = preset->filter.lowpass_shift,
        .filter_stages = preset->filter.stages,
        .soft_limit = preset->filter.soft_limit,
        .asymmetry_permille = preset->filter.asymmetry_permille,
        .modulation_enabled = preset->modulation.enabled,
        .modulation_phase_inc = preset->modulation.frequency_hz > 0U ?
                                phase_increment(preset->modulation.frequency_hz) : 0U,
        .modulation_depth_permille = preset->modulation.depth_permille,
        .second_modulation_depth_permille = preset->modulation.second_depth_permille,
        .glide_samples = ms_to_samples(preset->modulation.glide_ms),
        .glide_permille = preset->modulation.glide_permille,
        .transient_samples = ms_to_samples(preset->modulation.transient_ms),
        .transient_gain_permille = preset->modulation.transient_gain_permille,
        .harmonic_count = preset->harmonic_count,
    };

    if (preset->modulation.glide_ms == 0U) {
        next.glide_samples = 0U;
    }
    if (preset->modulation.transient_ms == 0U) {
        next.transient_samples = 0U;
    }
    if (next.attack_samples == 0U) {
        next.attack_samples = 1U;
    }
    if (next.decay_samples == 0U) {
        next.decay_samples = 1U;
    }
    if (next.harmonic_count == 0U || next.harmonic_count > MORSE_AUDIO_MAX_HARMONICS) {
        next.harmonic_count = 1U;
    }

    for (uint8_t i = 0; i < next.harmonic_count; i++) {
        const app_sidetone_harmonic_t *harmonic = &preset->harmonics[i];
        next.harmonics[i].multiple = harmonic->multiple == 0U ? 1U : harmonic->multiple;
        next.harmonics[i].gain_permille = harmonic->gain_permille;
        next.harmonics[i].phase_offset = phase_offset_from_degrees(harmonic->phase_degrees);
    }
    if (next.harmonic_count == 1U && next.harmonics[0].gain_permille == 0) {
        next.harmonics[0].multiple = 1U;
        next.harmonics[0].gain_permille = 1000;
        next.harmonics[0].phase_offset = 0U;
    }

    taskENTER_CRITICAL(&s_profile_lock);
    s_profile = next;
    taskEXIT_CRITICAL(&s_profile_lock);
}

void morse_audio_set_sidetone_volume(uint8_t percent)
{
    if (percent > 100U) {
        percent = 100U;
    }
    atomic_store_explicit(&s_sidetone_volume, percent, memory_order_relaxed);
}

void morse_audio_set_speech_volume(uint8_t percent)
{
    if (percent > 100U) {
        percent = 100U;
    }
    atomic_store_explicit(&s_speech_volume, percent, memory_order_relaxed);
}

esp_err_t morse_audio_set_output_volume(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    return board_audio_set_volume(percent);
}

static esp_err_t morse_audio_play_ms(bool tone, uint32_t duration_ms)
{
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) ||
        audio_task_handle() == NULL || s_command_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (duration_ms == 0U) {
        return ESP_OK;
    }
    // Guard against overflow in the wait_ticks calculation below.
    if (duration_ms > (UINT32_MAX - 1000U)) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint64_t frames = ((uint64_t)duration_ms * MORSE_AUDIO_SAMPLE_RATE_HZ) / 1000ULL;
    if (frames == 0ULL) {
        frames = 1ULL;
    }
    if (frames > UINT32_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_PLAY,
        .tone = tone,
        .frames = (uint32_t)frames,
        .done_task = xTaskGetCurrentTaskHandle(),
    };

    uint32_t notify_value = 0;
    (void)xTaskNotifyWait(0, UINT32_MAX, &notify_value, 0);
    if (xQueueSend(s_command_queue, &command, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    TickType_t wait_ticks = pdMS_TO_TICKS(duration_ms + 1000U);
    if (xTaskNotifyWait(0, UINT32_MAX, &notify_value, wait_ticks) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if ((esp_err_t)notify_value != ESP_OK) {
        return (esp_err_t)notify_value;
    }

    return atomic_load_explicit(&s_ready, memory_order_relaxed) ? ESP_OK : ESP_FAIL;
}

esp_err_t morse_audio_play_startup_note(uint8_t note_index)
{
    extern const uint8_t pcm_start[] asm("_binary_startup_melody_pcm_start");
    extern const uint8_t pcm_end[] asm("_binary_startup_melody_pcm_end");
    _Static_assert(MORSE_AUDIO_SAMPLE_RATE_HZ == STARTUP_MELODY_SAMPLE_RATE,
                   "Startup PCM sample rate must match the renderer");
    if (note_index >= STARTUP_MELODY_NOTE_COUNT) return ESP_ERR_INVALID_ARG;
    if (!morse_audio_ready() || s_command_queue == NULL ||
        audio_task_handle() == NULL) return ESP_ERR_INVALID_STATE;
    if ((size_t)(pcm_end - pcm_start) != STARTUP_MELODY_SAMPLE_COUNT * 2U) {
        return ESP_ERR_INVALID_SIZE;
    }

    morse_audio_completion_t *completion = calloc(1, sizeof(*completion));
    if (completion == NULL) return ESP_ERR_NO_MEM;
    completion->semaphore = xSemaphoreCreateBinary();
    if (completion->semaphore == NULL) {
        free(completion);
        return ESP_ERR_NO_MEM;
    }
    atomic_init(&completion->references, 2U);
    uint32_t duration_ms = s_startup_melody[note_index].duration_ms;
    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_STARTUP,
        .frames = duration_ms * (STARTUP_MELODY_SAMPLE_RATE / 1000U),
        .pcm = pcm_start + s_startup_melody[note_index].sample_offset * 2U,
        .completion = completion,
    };
    if (xQueueSend(s_command_queue, &command, pdMS_TO_TICKS(100)) != pdTRUE) {
        completion_release(completion);
        completion_release(completion);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t result = ESP_ERR_TIMEOUT;
    if (xSemaphoreTake(completion->semaphore,
                       pdMS_TO_TICKS(duration_ms + 1000U)) == pdTRUE) {
        result = completion->result;
    }
    completion_release(completion);
    return result;
}

esp_err_t morse_audio_play_tone_ms(uint32_t duration_ms)
{
    return morse_audio_play_ms(true, duration_ms);
}

esp_err_t morse_audio_play_silence_ms(uint32_t duration_ms)
{
    return morse_audio_play_ms(false, duration_ms);
}

esp_err_t morse_audio_play_pcm_16k(int16_t *samples, size_t sample_count)
{
    if (samples == NULL || sample_count == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) ||
        audio_task_handle() == NULL || s_command_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (sample_count > UINT32_MAX / 3U) {
        return ESP_ERR_INVALID_SIZE;
    }
    uint64_t duration_ms = ((uint64_t)sample_count * 1000ULL) / 16000ULL;
    if (duration_ms > UINT32_MAX - 1000U) {
        return ESP_ERR_INVALID_SIZE;
    }

    prepare_speech_pcm(samples, sample_count);

    uint32_t output_frames = (uint32_t)sample_count * 3U;
    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_PCM_16K,
        .frames = output_frames,
        .pcm_16k = samples,
        .pcm_16k_samples = (uint32_t)sample_count,
        .pcm_gain_percent = 100U,
        .done_task = xTaskGetCurrentTaskHandle(),
    };

    uint32_t notify_value = 0;
    (void)xTaskNotifyWait(0, UINT32_MAX, &notify_value, 0);
    if (xQueueSend(s_command_queue, &command, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (xTaskNotifyWait(0, UINT32_MAX, &notify_value,
                        pdMS_TO_TICKS((uint32_t)duration_ms + 1000U)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return (esp_err_t)notify_value;
}

static esp_err_t play_pcm_24k(const int16_t *samples, size_t sample_count,
                              uint8_t gain_percent)
{
    if (samples == NULL || sample_count == 0U) return ESP_ERR_INVALID_ARG;
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) ||
        audio_task_handle() == NULL || s_command_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (sample_count > UINT32_MAX / 2U) return ESP_ERR_INVALID_SIZE;
    uint64_t duration_ms = ((uint64_t)sample_count * 1000ULL) / 24000ULL;
    if (duration_ms > UINT32_MAX - 1000U) return ESP_ERR_INVALID_SIZE;

    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_PCM_24K,
        .frames = (uint32_t)sample_count * 2U,
        .pcm_16k = samples,
        .pcm_16k_samples = (uint32_t)sample_count,
        .pcm_gain_percent = gain_percent,
        .done_task = xTaskGetCurrentTaskHandle(),
    };
    uint32_t notify_value = 0;
    (void)xTaskNotifyWait(0, UINT32_MAX, &notify_value, 0);
    if (xQueueSend(s_command_queue, &command, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (xTaskNotifyWait(0, UINT32_MAX, &notify_value,
                        pdMS_TO_TICKS((uint32_t)duration_ms + 1000U)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return (esp_err_t)notify_value;
}

esp_err_t morse_audio_play_pcm_24k(const int16_t *samples, size_t sample_count)
{
    return play_pcm_24k(samples, sample_count, 100U);
}

esp_err_t morse_audio_play_speech_pcm_24k(const int16_t *samples,
                                          size_t sample_count)
{
    uint8_t gain = (uint8_t)atomic_load_explicit(&s_speech_volume,
                                                  memory_order_relaxed);
    return play_pcm_24k(samples, sample_count, gain);
}

static int16_t game_feedback_sample(float sample)
{
    if (sample > 1.0f) sample = 1.0f;
    if (sample < -1.0f) sample = -1.0f;
    return (int16_t)lrintf(sample * MORSE_AUDIO_FEEDBACK_AMPLITUDE);
}

esp_err_t morse_audio_play_game_feedback(bool correct)
{
    const size_t first_samples = MORSE_AUDIO_FEEDBACK_RATE_HZ * 80U / 1000U;
    const size_t second_samples = MORSE_AUDIO_FEEDBACK_RATE_HZ * 220U / 1000U;
    const size_t error_samples = MORSE_AUDIO_FEEDBACK_RATE_HZ * 350U / 1000U;
    const size_t sample_count = correct ? first_samples + second_samples :
                                          error_samples;
    int16_t *pcm = malloc(sample_count * sizeof(*pcm));
    if (pcm == NULL) return ESP_ERR_NO_MEM;

    if (correct) {
        for (size_t i = 0; i < first_samples; i++) {
            float t = (float)i / (float)MORSE_AUDIO_FEEDBACK_RATE_HZ;
            pcm[i] = game_feedback_sample(
                sinf(MORSE_AUDIO_TWO_PI * 880.0f * t) * expf(-t / 0.04f));
        }
        for (size_t i = 0; i < second_samples; i++) {
            float t = (float)i / (float)MORSE_AUDIO_FEEDBACK_RATE_HZ;
            pcm[first_samples + i] = game_feedback_sample(
                sinf(MORSE_AUDIO_TWO_PI * 1320.0f * t) * expf(-t / 0.08f));
        }
    } else {
        const float duration_s = 0.350f;
        const float log_ratio = logf(0.4f);
        for (size_t i = 0; i < error_samples; i++) {
            float t = (float)i / (float)MORSE_AUDIO_FEEDBACK_RATE_HZ;
            float phase = MORSE_AUDIO_TWO_PI * 500.0f * duration_s *
                          (powf(0.4f, t / duration_s) - 1.0f) / log_ratio;
            float triangle = MORSE_AUDIO_INV_PI_X2 * asinf(sinf(phase));
            pcm[i] = game_feedback_sample(triangle);
        }
    }

    esp_err_t err = morse_audio_play_pcm_24k(pcm, sample_count);
    free(pcm);
    return err;
}

esp_err_t morse_audio_play_next_cue(void)
{
    const size_t sample_count =
        MORSE_AUDIO_FEEDBACK_RATE_HZ * MORSE_AUDIO_NEXT_CUE_DURATION_MS / 1000U;
    int16_t *pcm = malloc(sample_count * sizeof(*pcm));
    if (pcm == NULL) return ESP_ERR_NO_MEM;

    for (size_t i = 0; i < sample_count; i++) {
        float t = (float)i / (float)MORSE_AUDIO_FEEDBACK_RATE_HZ;
        float envelope = expf(-t / MORSE_AUDIO_NEXT_CUE_DECAY_S);
        float shimmer =
            sinf(MORSE_AUDIO_TWO_PI * MORSE_AUDIO_NEXT_CUE_LOW_HZ * t) +
            sinf(MORSE_AUDIO_TWO_PI * MORSE_AUDIO_NEXT_CUE_HIGH_HZ * t);
        float sample = 0.5f * envelope * shimmer;
        pcm[i] = game_feedback_sample(
            sample * (MORSE_AUDIO_NEXT_CUE_AMPLITUDE /
                      MORSE_AUDIO_FEEDBACK_AMPLITUDE));
    }

    esp_err_t err = morse_audio_play_pcm_24k(pcm, sample_count);
    free(pcm);
    return err;
}

esp_err_t morse_audio_play_sequence(const morse_audio_sequence_segment_t *segments,
                                    size_t segment_count)
{
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) ||
        audio_task_handle() == NULL || s_command_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (segments == NULL || segment_count == 0U ||
        segment_count > MORSE_AUDIO_MAX_SEQUENCE_SEGMENTS) {
        return ESP_ERR_INVALID_ARG;
    }

    morse_audio_command_t command = {
        .type = MORSE_AUDIO_COMMAND_SEQUENCE,
        .done_task = xTaskGetCurrentTaskHandle(),
        .sequence_count = (uint8_t)segment_count,
    };
    uint64_t total_ms = 0;
    for (size_t i = 0; i < segment_count; i++) {
        if (segments[i].duration_ms == 0U) {
            return ESP_ERR_INVALID_ARG;
        }
        uint64_t frames =
            ((uint64_t)segments[i].duration_ms * MORSE_AUDIO_SAMPLE_RATE_HZ) / 1000ULL;
        if (frames == 0ULL) frames = 1ULL;
        if (frames > UINT32_MAX) return ESP_ERR_INVALID_SIZE;
        command.sequence_tone[i] = segments[i].tone;
        command.sequence_frames[i] = (uint32_t)frames;
        total_ms += segments[i].duration_ms;
    }
    if (total_ms > UINT32_MAX - 1000U) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint32_t notify_value = 0;
    (void)xTaskNotifyWait(0, UINT32_MAX, &notify_value, 0);
    if (xQueueSend(s_command_queue, &command, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (xTaskNotifyWait(0, UINT32_MAX, &notify_value,
                        pdMS_TO_TICKS((uint32_t)total_ms + 1000U)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return (esp_err_t)notify_value;
}

bool morse_audio_ready(void)
{
    return atomic_load_explicit(&s_ready, memory_order_acquire);
}

static esp_err_t send_mixer_command(const morse_audio_mixer_command_t *command)
{
    if (s_mixer_queue == NULL ||
        !atomic_load_explicit(&s_ready, memory_order_acquire)) {
        return ESP_ERR_INVALID_STATE;
    }
    return xQueueSend(s_mixer_queue, command, 0) == pdTRUE ?
           ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t morse_audio_voice_configure(uint8_t voice,
                                      const morse_audio_voice_config_t *config)
{
    if (voice >= MORSE_AUDIO_MAX_VOICES || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    morse_audio_mixer_command_t command = {
        .type = MORSE_AUDIO_MIXER_CONFIGURE,
        .voice = voice,
        .config = {
            .pitch_hz = config->pitch_hz,
            .level_permille = config->level_permille,
            .qsb_depth = config->qsb_depth,
            .qsb_rate = config->qsb_rate,
            .tone_style = config->tone_style,
        },
    };
    return send_mixer_command(&command);
}

esp_err_t morse_audio_voice_key(uint8_t voice,
                                const morse_audio_sequence_segment_t *segments,
                                size_t segment_count)
{
    if (voice >= MORSE_AUDIO_MAX_VOICES || segments == NULL ||
        segment_count == 0U ||
        segment_count > MORSE_AUDIO_VOICE_MAX_SEGMENTS) {
        return ESP_ERR_INVALID_ARG;
    }
    morse_audio_mixer_command_t command = {
        .type = MORSE_AUDIO_MIXER_KEY,
        .voice = voice,
        .segment_count = (uint8_t)segment_count,
    };
    for (size_t i = 0; i < segment_count; i++) {
        command.segment_frames[i] = ms_to_samples(
            segments[i].duration_ms > UINT16_MAX ?
            UINT16_MAX : (uint16_t)segments[i].duration_ms);
        if (segments[i].tone) {
            command.tone_mask |= (uint16_t)(1U << i);
        }
    }
    return send_mixer_command(&command);
}

esp_err_t morse_audio_voice_gate(uint8_t voice, bool on)
{
    if (voice >= MORSE_AUDIO_MAX_VOICES) {
        return ESP_ERR_INVALID_ARG;
    }
    morse_audio_mixer_command_t command = {
        .type = MORSE_AUDIO_MIXER_GATE,
        .voice = voice,
        .enabled = on,
    };
    return send_mixer_command(&command);
}

esp_err_t morse_audio_voices_silence(void)
{
    morse_audio_mixer_command_t command = {.type = MORSE_AUDIO_MIXER_SILENCE};
    return send_mixer_command(&command);
}

esp_err_t morse_audio_set_break_in(bool enabled, uint8_t learner_wpm)
{
    if (enabled && learner_wpm == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    /* PARIS timing: one dit lasts 1200 / WPM milliseconds. */
    uint32_t hang_ms = enabled ?
        (MORSE_AUDIO_BREAK_IN_DITS * 1200U) / learner_wpm : 0U;
    morse_audio_mixer_command_t command = {
        .type = MORSE_AUDIO_MIXER_BREAK_IN,
        .enabled = enabled,
        .hang_frames = (hang_ms * MORSE_AUDIO_SAMPLE_RATE_HZ) / 1000U,
    };
    return send_mixer_command(&command);
}

uint8_t morse_audio_voices_busy_mask(void)
{
    return (uint8_t)atomic_load_explicit(&s_voices_busy, memory_order_relaxed);
}

void morse_audio_get_render_stats(morse_audio_render_stats_t *out, bool reset)
{
    if (out == NULL) {
        return;
    }
    uint32_t underruns = 0U;
    bool underruns_supported =
        board_audio_get_underrun_count(&underruns) == ESP_OK;

    /* The snapshot is static (too large for a caller's stack); its own lock
     * keeps two readers apart without holding the renderer's lock long. */
    taskENTER_CRITICAL(&s_stats_snapshot_lock);
    taskENTER_CRITICAL(&s_stats_lock);
    s_stats_snapshot = s_stats;
    if (reset) {
        memset(&s_stats, 0, sizeof(s_stats));
        s_stats.underrun_base = underruns;
    }
    taskEXIT_CRITICAL(&s_stats_lock);

    const morse_audio_stats_t *snapshot = &s_stats_snapshot;
    memset(out, 0, sizeof(*out));
    out->blocks = snapshot->blocks;
    out->worst_us = snapshot->worst_us;
    out->mean_us = snapshot->blocks > 0U ?
        (uint32_t)(snapshot->total_us / snapshot->blocks) : 0U;
    out->over_budget = snapshot->over_budget;
    out->dropped_segments = snapshot->dropped_segments;
    out->underruns_supported = underruns_supported;
    out->underruns = underruns_supported ?
        underruns - snapshot->underrun_base : 0U;
    uint32_t median_rank = (snapshot->blocks + 1U) / 2U;
    uint32_t p99_rank = snapshot->blocks - snapshot->blocks / 100U;
    uint32_t seen = 0U;
    bool median_found = false;
    for (uint32_t bin = 0; bin <= MORSE_AUDIO_STATS_BINS && snapshot->blocks > 0U;
         bin++) {
        seen += snapshot->histogram[bin];
        /* The upper edge of the bin, so the figure is never optimistic. */
        uint32_t edge_us = (bin + 1U) * MORSE_AUDIO_STATS_BIN_US;
        if (!median_found && seen >= median_rank) {
            out->typical_us = edge_us;
            median_found = true;
        }
        if (seen >= p99_rank) {
            out->p99_us = edge_us;
            break;
        }
    }
    taskEXIT_CRITICAL(&s_stats_snapshot_lock);
}
