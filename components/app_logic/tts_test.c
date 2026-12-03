#include "tts_test.h"

#include "activity_worker.h"
#include "app_task_config.h"
#include "app_morse.h"
#include "app_settings.h"
#include "board_support.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "morse_audio.h"
#include "sanotts_engine.h"
#include "ui_events.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "tts_test";

enum {
    TTS_LINE_MAX = 255,
    TTS_PCM_MAX_SECONDS = 30,
    TTS_PCM_MAX_SAMPLES = SANOTTS_SAMPLE_RATE_HZ * TTS_PCM_MAX_SECONDS,
    TTS_START_TIMEOUT_MS = 500,
    TTS_MORSE_TO_SPEECH_GAP_MS = 500,
    TTS_BETWEEN_WORDS_GAP_MS = 700,
    TTS_DIAGNOSTIC_GAP_MS = 500,
    // SanoTTS synthesis uses a deep call chain and substantial local work
    // arrays. Keep this PSRAM-backed worker at the previously validated size
    // until stack high-water use is measured again on target hardware.
    TTS_SYNTH_TASK_STACK = 64 * 1024,
    TTS_SYNTH_TASK_PRIORITY = 5,
    TTS_CONFIG_MAX_BYTES = 4096,
};

#define TTS_TEXT_PATH "/sdcard/TTS-Test.txt"
#define TTS_CONFIG_PATH "/sdcard/tts_config.json"

EXT_RAM_BSS_ATTR static char s_text[TTS_TEST_TEXT_MAX + 1U];
EXT_RAM_BSS_ATTR static char s_config_text[TTS_CONFIG_MAX_BYTES + 1U];
static atomic_bool s_stop_requested;
static int16_t *s_pcm;
static bool s_send_morse;

#define TTS_RAW_CAPTURE_PATH "/sdcard/TTS-SANO-RAW-24K.wav"
#define TTS_PLAY_CAPTURE_PATH "/sdcard/TTS-SANO-PLAY-24K.wav"

typedef struct {
    FILE *raw;
    FILE *play;
    uint32_t raw_bytes;
    uint32_t play_bytes;
    bool failed;
} tts_capture_t;

static tts_capture_t s_capture;

static esp_err_t load_bounded_file(const char *path, char *buffer,
                                   size_t capacity, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Cannot open %s: errno=%d (%s)", path, errno,
                 strerror(errno));
        return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }
    size_t count = fread(buffer, 1, capacity - 1U, file);
    bool failed = ferror(file) != 0;
    int extra = failed ? EOF : fgetc(file);
    fclose(file);
    if (failed) {
        ESP_LOGE(TAG, "Cannot read %s", path);
        return ESP_FAIL;
    }
    if (extra != EOF) {
        ESP_LOGE(TAG, "%s exceeds %u bytes", path,
                 (unsigned)(capacity - 1U));
        return ESP_ERR_INVALID_SIZE;
    }
    if (count >= 3U && (uint8_t)buffer[0] == 0xefU &&
        (uint8_t)buffer[1] == 0xbbU && (uint8_t)buffer[2] == 0xbfU) {
        memmove(buffer, buffer + 3U, count - 3U);
        count -= 3U;
    }
    if (memchr(buffer, '\0', count) != NULL) {
        ESP_LOGE(TAG, "%s contains an embedded NUL", path);
        return ESP_ERR_INVALID_ARG;
    }
    buffer[count] = '\0';
    if (length != NULL) *length = count;
    return ESP_OK;
}

#if 0
static bool read_required_float(const cJSON *object, const char *name,
                                float minimum, float maximum, float *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item) || item->valuedouble < minimum ||
        item->valuedouble > maximum) {
        ESP_LOGE(TAG, "Invalid TTS config '%s' (expected %.2f..%.2f)",
                 name, minimum, maximum);
        return false;
    }
    *value = (float)item->valuedouble;
    return true;
}

static esp_err_t load_test_inputs(void)
{
    size_t text_length = 0;
    ESP_RETURN_ON_ERROR(load_bounded_file(TTS_TEXT_PATH, s_text,
                                          sizeof(s_text), &text_length),
                        TAG, "TTS test text unavailable");
    ESP_RETURN_ON_FALSE(text_length > 0U, ESP_ERR_INVALID_SIZE, TAG,
                        "%s is empty", TTS_TEXT_PATH);

    size_t config_length = 0;
    ESP_RETURN_ON_ERROR(load_bounded_file(TTS_CONFIG_PATH, s_config_text,
                                          sizeof(s_config_text),
                                          &config_length),
                        TAG, "TTS test config unavailable");
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(s_config_text, config_length + 1U,
                                            &end, true);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        ESP_LOGE(TAG, "Invalid JSON in %s", TTS_CONFIG_PATH);
        return ESP_ERR_INVALID_ARG;
    }

    sanotts_engine_voice_config_t config;
    sanotts_engine_voice_config_defaults(&config);
    bool valid =
        read_required_float(root, "noise_scale", 0.25f, 2.00f,
                            &config.noise_scale) &&
        read_required_float(root, "duration_scale", 0.75f, 1.75f,
                            &config.duration_scale) &&
        read_required_float(root, "sibilant_beta", 0.00f, 2.00f,
                            &config.sibilant_beta) &&
        read_required_float(root, "word_boundary_scale", 0.50f, 3.00f,
                            &config.word_boundary_scale) &&
        read_required_float(root, "punctuation_scale", 0.50f, 4.00f,
                            &config.punctuation_scale);
    const cJSON *send_morse = cJSON_GetObjectItemCaseSensitive(root,
                                                               "send_morse");
    valid = valid && cJSON_IsBool(send_morse);
    if (!cJSON_IsBool(send_morse)) {
        ESP_LOGE(TAG, "Invalid TTS config 'send_morse' (expected boolean)");
    }
    if (valid) {
        s_voice_config = config;
        s_send_morse = cJSON_IsTrue(send_morse);
    }
    s_eq = s_eq_defaults;
    const cJSON *eq = cJSON_GetObjectItemCaseSensitive(root, "eq");
    if (cJSON_IsObject(eq)) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(eq, "enabled");
        if (cJSON_IsBool(v)) s_eq.enabled = cJSON_IsTrue(v);
        v = cJSON_GetObjectItemCaseSensitive(eq, "highpass_hz");
        if (cJSON_IsNumber(v)) s_eq.highpass_hz = (float)v->valuedouble;
        v = cJSON_GetObjectItemCaseSensitive(eq, "lowpass_hz");
        if (cJSON_IsNumber(v)) s_eq.lowpass_hz = (float)v->valuedouble;
        v = cJSON_GetObjectItemCaseSensitive(eq, "limiter_ceiling_dbfs");
        if (cJSON_IsNumber(v)) s_eq.limiter_ceiling_dbfs = (float)v->valuedouble;
        const cJSON *bands = cJSON_GetObjectItemCaseSensitive(eq, "bands");
        if (cJSON_IsArray(bands) &&
            cJSON_GetArraySize(bands) == TTS_EQ_BAND_COUNT) {
            for (int i = 0; i < TTS_EQ_BAND_COUNT; ++i) {
                const cJSON *b = cJSON_GetArrayItem(bands, i);
                const cJSON *f = cJSON_GetObjectItemCaseSensitive(b, "frequency_hz");
                const cJSON *g = cJSON_GetObjectItemCaseSensitive(b, "gain_db");
                const cJSON *q = cJSON_GetObjectItemCaseSensitive(b, "q");
                if (!cJSON_IsObject(b) || !cJSON_IsNumber(f) ||
                    !cJSON_IsNumber(g) || !cJSON_IsNumber(q)) {
                    valid = false; break;
                }
                s_eq.frequency_hz[i] = (float)f->valuedouble;
                s_eq.gain_db[i] = (float)g->valuedouble;
                s_eq.q[i] = (float)q->valuedouble;
            }
        } else {
            ESP_LOGE(TAG, "Invalid TTS config 'eq.bands' (expected %d bands)",
                     TTS_EQ_BAND_COUNT);
            valid = false;
        }
        const cJSON *deesser = cJSON_GetObjectItemCaseSensitive(eq, "deesser");
        if (cJSON_IsObject(deesser)) {
            v = cJSON_GetObjectItemCaseSensitive(deesser, "enabled");
            if (cJSON_IsBool(v)) s_eq.deesser.enabled = cJSON_IsTrue(v);
#define READ_DEESSER_NUMBER(json_name, member) do { \
            v = cJSON_GetObjectItemCaseSensitive(deesser, (json_name)); \
            if (cJSON_IsNumber(v)) s_eq.deesser.member = (float)v->valuedouble; \
        } while (0)
            READ_DEESSER_NUMBER("low_frequency_hz", low_frequency_hz);
            READ_DEESSER_NUMBER("high_frequency_hz", high_frequency_hz);
            READ_DEESSER_NUMBER("threshold_dbfs", threshold_dbfs);
            READ_DEESSER_NUMBER("reduction_db", reduction_db);
            READ_DEESSER_NUMBER("attack_ms", attack_ms);
            READ_DEESSER_NUMBER("release_ms", release_ms);
#undef READ_DEESSER_NUMBER
        }
        const cJSON *room = cJSON_GetObjectItemCaseSensitive(eq,
                                                             "room_reverb");
        if (cJSON_IsObject(room)) {
            v = cJSON_GetObjectItemCaseSensitive(room, "enabled");
            if (cJSON_IsBool(v)) {
                s_eq.room.enabled = cJSON_IsTrue(v);
            } else {
                valid = false;
            }
#define READ_ROOM_NUMBER(json_name, member) do { \
            v = cJSON_GetObjectItemCaseSensitive(room, (json_name)); \
            if (cJSON_IsNumber(v)) { \
                s_eq.room.member = (float)v->valuedouble; \
            } else { \
                valid = false; \
            } \
        } while (0)
            READ_ROOM_NUMBER("pre_delay_ms", pre_delay_ms);
            READ_ROOM_NUMBER("rt60_seconds", rt60_seconds);
            READ_ROOM_NUMBER("highpass_hz", highpass_hz);
            READ_ROOM_NUMBER("lowpass_hz", lowpass_hz);
            READ_ROOM_NUMBER("wet_mix", wet_mix);
#undef READ_ROOM_NUMBER
            const cJSON *reflections = cJSON_GetObjectItemCaseSensitive(
                room, "early_reflections");
            if (cJSON_IsArray(reflections) &&
                cJSON_GetArraySize(reflections) == TTS_ROOM_TAP_COUNT) {
                for (int i = 0; i < TTS_ROOM_TAP_COUNT; ++i) {
                    const cJSON *tap = cJSON_GetArrayItem(reflections, i);
                    const cJSON *delay = cJSON_GetObjectItemCaseSensitive(
                        tap, "delay_ms");
                    const cJSON *gain = cJSON_GetObjectItemCaseSensitive(
                        tap, "gain_db");
                    const cJSON *polarity = cJSON_GetObjectItemCaseSensitive(
                        tap, "polarity");
                    if (!cJSON_IsObject(tap) || !cJSON_IsNumber(delay) ||
                        !cJSON_IsNumber(gain) || !cJSON_IsNumber(polarity)) {
                        valid = false;
                        break;
                    }
                    s_eq.room.taps[i].delay_ms = (float)delay->valuedouble;
                    s_eq.room.taps[i].gain_db = (float)gain->valuedouble;
                    s_eq.room.taps[i].polarity = polarity->valueint;
                }
            } else {
                ESP_LOGE(TAG,
                         "Invalid TTS config 'eq.room_reverb.early_reflections' "
                         "(expected %d taps)", TTS_ROOM_TAP_COUNT);
                valid = false;
            }
        } else {
            ESP_LOGE(TAG, "Invalid TTS config 'eq.room_reverb'");
            valid = false;
        }
    }
    if (!(s_eq.highpass_hz >= 10.0f && s_eq.highpass_hz < s_eq.lowpass_hz &&
          s_eq.lowpass_hz <= 11500.0f) ||
        !(s_eq.limiter_ceiling_dbfs >= -12.0f &&
          s_eq.limiter_ceiling_dbfs <= -0.1f)) valid = false;
    for (int i = 0; valid && i < TTS_EQ_BAND_COUNT; ++i)
        if (!(s_eq.frequency_hz[i] >= 20.0f && s_eq.frequency_hz[i] < 11500.0f &&
              s_eq.gain_db[i] >= -18.0f && s_eq.gain_db[i] <= 18.0f &&
              s_eq.q[i] >= 0.1f && s_eq.q[i] <= 20.0f)) valid = false;
    if (!(s_eq.deesser.low_frequency_hz >= 1000.0f &&
          s_eq.deesser.low_frequency_hz < s_eq.deesser.high_frequency_hz &&
          s_eq.deesser.high_frequency_hz <= 11500.0f &&
          s_eq.deesser.threshold_dbfs >= -80.0f &&
          s_eq.deesser.threshold_dbfs <= -6.0f &&
          s_eq.deesser.reduction_db >= 0.0f &&
          s_eq.deesser.reduction_db <= 18.0f &&
          s_eq.deesser.attack_ms >= 0.1f && s_eq.deesser.attack_ms <= 20.0f &&
          s_eq.deesser.release_ms >= 10.0f && s_eq.deesser.release_ms <= 500.0f))
        valid = false;
    if (!(s_eq.room.pre_delay_ms >= 0.0f &&
          s_eq.room.pre_delay_ms <= 30.0f &&
          s_eq.room.rt60_seconds >= 0.08f &&
          s_eq.room.rt60_seconds <= 0.50f &&
          s_eq.room.highpass_hz >= 20.0f &&
          s_eq.room.highpass_hz < s_eq.room.lowpass_hz &&
          s_eq.room.lowpass_hz <= 10000.0f &&
          s_eq.room.wet_mix >= 0.0f && s_eq.room.wet_mix <= 0.25f)) {
        valid = false;
    }
    for (int i = 0; valid && i < TTS_ROOM_TAP_COUNT; ++i) {
        if (!(s_eq.room.taps[i].delay_ms >= 1.0f &&
              s_eq.room.taps[i].delay_ms <= 80.0f &&
              s_eq.room.taps[i].gain_db >= -40.0f &&
              s_eq.room.taps[i].gain_db <= 0.0f &&
              (s_eq.room.taps[i].polarity == -1 ||
               s_eq.room.taps[i].polarity == 1))) {
            valid = false;
        }
    }
    cJSON_Delete(root);
    ESP_RETURN_ON_FALSE(valid, ESP_ERR_INVALID_ARG, TAG,
                        "Rejected %s", TTS_CONFIG_PATH);
    ESP_LOGI(TAG,
             "Loaded %s (%u bytes) and %s: send_morse=%d noise=%.3f duration=%.3f sibilant_beta=%.3f boundary=%.3f punctuation=%.3f",
             TTS_TEXT_PATH, (unsigned)text_length, TTS_CONFIG_PATH,
             s_send_morse, s_voice_config.noise_scale,
             s_voice_config.duration_scale, s_voice_config.sibilant_beta,
             s_voice_config.word_boundary_scale,
             s_voice_config.punctuation_scale);
    return ESP_OK;
}

typedef struct { float b0,b1,b2,a1,a2,z1,z2; } tts_bq_t;
static void tts_bq_peaking(tts_bq_t *x, float hz, float gain, float q)
{
    float w=2.0f*(float)M_PI*hz/(float)SANOTTS_SAMPLE_RATE_HZ, c=cosf(w);
    float a=powf(10.0f,gain/40.0f), al=sinf(w)/(2.0f*q), a0=1.0f+al/a;
    x->b0=(1+al*a)/a0; x->b1=-2*c/a0; x->b2=(1-al*a)/a0;
    x->a1=-2*c/a0; x->a2=(1-al/a)/a0; x->z1=x->z2=0;
}
static void tts_bq_lowpass(tts_bq_t *x, float hz)
{
    float w=2.0f*(float)M_PI*hz/(float)SANOTTS_SAMPLE_RATE_HZ, c=cosf(w), al=sinf(w)/1.41421356f, a0=1+al;
    x->b0=(1-c)/(2*a0); x->b1=(1-c)/a0; x->b2=x->b0; x->a1=-2*c/a0; x->a2=(1-al)/a0; x->z1=x->z2=0;
}
static void tts_bq_highpass(tts_bq_t *x, float hz)
{
    float w=2.0f*(float)M_PI*hz/(float)SANOTTS_SAMPLE_RATE_HZ, c=cosf(w), al=sinf(w)/1.41421356f, a0=1+al;
    x->b0=(1+c)/(2*a0); x->b1=-(1+c)/a0; x->b2=x->b0; x->a1=-2*c/a0; x->a2=(1-al)/a0; x->z1=x->z2=0;
}
static inline float tts_bq_run(tts_bq_t *x, float in)
{
    float out=x->b0*in+x->z1; x->z1=x->b1*in-x->a1*out+x->z2; x->z2=x->b2*in-x->a2*out; return out;
}
static void tts_apply_eq(int16_t *samples, size_t count)
{
    if (!s_eq.enabled) return;
    tts_bq_t bq[TTS_EQ_BAND_COUNT + 2];
    tts_bq_highpass(&bq[0], s_eq.highpass_hz);
    for (int i = 0; i < TTS_EQ_BAND_COUNT; ++i) {
        tts_bq_peaking(&bq[i + 1], s_eq.frequency_hz[i],
                       s_eq.gain_db[i], s_eq.q[i]);
    }
    tts_bq_lowpass(&bq[TTS_EQ_BAND_COUNT + 1], s_eq.lowpass_hz);
    for (size_t n = 0; n < count; ++n) {
        float v = samples[n];
        for (int i = 0; i < TTS_EQ_BAND_COUNT + 2; ++i) {
            v = tts_bq_run(&bq[i], v);
        }
        if (v > 32767.0f) v = 32767.0f;
        if (v < -32768.0f) v = -32768.0f;
        samples[n] = (int16_t)lrintf(v);
    }
}

static void tts_apply_deesser(int16_t *samples, size_t count)
{
    const tts_deesser_config_t *config = &s_eq.deesser;
    if (!s_eq.enabled || !config->enabled || count == 0U) return;

    tts_bq_t highpass;
    tts_bq_t lowpass;
    tts_bq_highpass(&highpass, config->low_frequency_hz);
    tts_bq_lowpass(&lowpass, config->high_frequency_hz);

    const float threshold = 32768.0f * powf(10.0f, config->threshold_dbfs / 20.0f);
    const float minimum_gain = powf(10.0f, -config->reduction_db / 20.0f);
    const float attack = expf(-1.0f / (0.001f * config->attack_ms * SANOTTS_SAMPLE_RATE_HZ));
    const float release = expf(-1.0f / (0.001f * config->release_ms * SANOTTS_SAMPLE_RATE_HZ));
    float envelope = 0.0f;
    float gain = 1.0f;

    for (size_t i = 0; i < count; ++i) {
        const float dry = samples[i];
        const float band = tts_bq_run(&lowpass, tts_bq_run(&highpass, dry));
        const float magnitude = fabsf(band);
        const float envelope_coefficient = magnitude > envelope ? attack : release;
        envelope = envelope_coefficient * envelope +
                   (1.0f - envelope_coefficient) * magnitude;
        float target_gain = envelope > threshold ? threshold / envelope : 1.0f;
        if (target_gain < minimum_gain) target_gain = minimum_gain;
        const float gain_coefficient = target_gain < gain ? attack : release;
        gain = gain_coefficient * gain + (1.0f - gain_coefficient) * target_gain;
        float output = dry + (gain - 1.0f) * band;
        if (output > 32767.0f) output = 32767.0f;
        if (output < -32768.0f) output = -32768.0f;
        samples[i] = (int16_t)lrintf(output);
    }
}

static esp_err_t tts_apply_room_reverb(int16_t *samples, size_t count)
{
    const tts_room_config_t *config = &s_eq.room;
    if (!config->enabled || config->wet_mix <= 0.0f || count == 0U) {
        return ESP_OK;
    }

    static const float comb_delay_ms[TTS_ROOM_COMB_COUNT] = {
        29.7f, 37.1f, 41.1f, 47.3f,
    };
    size_t early_length = 1U;
    for (int i = 0; i < TTS_ROOM_TAP_COUNT; ++i) {
        size_t delay = (size_t)lrintf(config->taps[i].delay_ms *
                                     SANOTTS_SAMPLE_RATE_HZ / 1000.0f);
        if (delay + 1U > early_length) early_length = delay + 1U;
    }
    size_t pre_delay = (size_t)lrintf(config->pre_delay_ms *
                                      SANOTTS_SAMPLE_RATE_HZ / 1000.0f);
    if (pre_delay + 1U > early_length) early_length = pre_delay + 1U;

    size_t comb_length[TTS_ROOM_COMB_COUNT];
    size_t comb_offset[TTS_ROOM_COMB_COUNT];
    size_t total_samples = early_length;
    for (int i = 0; i < TTS_ROOM_COMB_COUNT; ++i) {
        comb_length[i] = (size_t)lrintf(comb_delay_ms[i] *
                                        SANOTTS_SAMPLE_RATE_HZ / 1000.0f);
        if (comb_length[i] < 1U) comb_length[i] = 1U;
        comb_offset[i] = total_samples;
        total_samples += comb_length[i];
    }

    float *delay_memory = heap_caps_calloc(total_samples,
                                            sizeof(delay_memory[0]),
                                            MALLOC_CAP_SPIRAM |
                                            MALLOC_CAP_8BIT);
    if (delay_memory == NULL) {
        ESP_LOGE(TAG, "Unable to allocate %u-byte room reverb state",
                 (unsigned)(total_samples * sizeof(delay_memory[0])));
        return ESP_ERR_NO_MEM;
    }

    float tap_gain[TTS_ROOM_TAP_COUNT];
    size_t tap_delay[TTS_ROOM_TAP_COUNT];
    float tap_energy = 0.0f;
    for (int i = 0; i < TTS_ROOM_TAP_COUNT; ++i) {
        tap_delay[i] = (size_t)lrintf(config->taps[i].delay_ms *
                                      SANOTTS_SAMPLE_RATE_HZ / 1000.0f);
        tap_gain[i] = config->taps[i].polarity *
                      powf(10.0f, config->taps[i].gain_db / 20.0f);
        tap_energy += tap_gain[i] * tap_gain[i];
    }
    const float tap_normalization = tap_energy > 0.0f ?
                                    1.0f / sqrtf(tap_energy) : 0.0f;
    float comb_feedback[TTS_ROOM_COMB_COUNT];
    size_t comb_position[TTS_ROOM_COMB_COUNT] = {0};
    float comb_damping[TTS_ROOM_COMB_COUNT] = {0};
    for (int i = 0; i < TTS_ROOM_COMB_COUNT; ++i) {
        float delay_seconds = (float)comb_length[i] /
                              (float)SANOTTS_SAMPLE_RATE_HZ;
        comb_feedback[i] = powf(10.0f, -3.0f * delay_seconds /
                                config->rt60_seconds);
    }

    tts_bq_t wet_highpass;
    tts_bq_t wet_lowpass;
    tts_bq_highpass(&wet_highpass, config->highpass_hz);
    tts_bq_lowpass(&wet_lowpass, config->lowpass_hz);
    const float damping_alpha = 1.0f - expf(
        -2.0f * (float)M_PI * config->lowpass_hz /
        (float)SANOTTS_SAMPLE_RATE_HZ);
    const float dry_mix = 1.0f - config->wet_mix;
    size_t early_position = 0U;

    for (size_t n = 0; n < count; ++n) {
        const float dry = samples[n];
        const float filtered = tts_bq_run(
            &wet_lowpass, tts_bq_run(&wet_highpass, dry));
        delay_memory[early_position] = filtered;

        float early = 0.0f;
        for (int i = 0; i < TTS_ROOM_TAP_COUNT; ++i) {
            size_t read = (early_position + early_length - tap_delay[i]) %
                          early_length;
            early += tap_gain[i] * delay_memory[read];
        }
        early *= tap_normalization;

        size_t pre_read = (early_position + early_length - pre_delay) %
                          early_length;
        const float tail_input = delay_memory[pre_read];
        float tail = 0.0f;
        for (int i = 0; i < TTS_ROOM_COMB_COUNT; ++i) {
            float *comb = delay_memory + comb_offset[i];
            const float delayed = comb[comb_position[i]];
            const float feedback_input = tail_input +
                                         delayed * comb_feedback[i];
            comb_damping[i] += damping_alpha *
                               (feedback_input - comb_damping[i]);
            comb[comb_position[i]] = comb_damping[i];
            if (++comb_position[i] == comb_length[i]) comb_position[i] = 0U;
            tail += delayed;
        }
        tail *= 0.5f;

        float output = dry_mix * dry + config->wet_mix *
                       (0.70f * early + 0.30f * tail);
        if (output > 32767.0f) output = 32767.0f;
        if (output < -32768.0f) output = -32768.0f;
        samples[n] = (int16_t)lrintf(output);
        if (++early_position == early_length) early_position = 0U;
    }

    heap_caps_free(delay_memory);
    return ESP_OK;
}

static void tts_apply_peak_limiter(int16_t *samples, size_t count)
{
    int32_t peak = 0;
    for (size_t i = 0; i < count; ++i) {
        int32_t magnitude = samples[i] < 0 ? -(int32_t)samples[i] : samples[i];
        if (magnitude > peak) peak = magnitude;
    }
    const float ceiling = 32768.0f * powf(10.0f, s_eq.limiter_ceiling_dbfs / 20.0f);
    if (peak == 0 || (float)peak <= ceiling) return;
    const float gain = ceiling / (float)peak;
    for (size_t i = 0; i < count; ++i)
        samples[i] = (int16_t)lrintf((float)samples[i] * gain);
}
#endif

static esp_err_t load_test_inputs(void)
{
    size_t text_length = 0;
    ESP_RETURN_ON_ERROR(load_bounded_file(TTS_TEXT_PATH, s_text,
                                          sizeof(s_text), &text_length),
                        TAG, "TTS test text unavailable");
    ESP_RETURN_ON_FALSE(text_length > 0U, ESP_ERR_INVALID_SIZE, TAG,
                        "%s is empty", TTS_TEXT_PATH);

    size_t config_length = 0;
    ESP_RETURN_ON_ERROR(load_bounded_file(TTS_CONFIG_PATH, s_config_text,
                                          sizeof(s_config_text),
                                          &config_length),
                        TAG, "TTS test config unavailable");
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(s_config_text, config_length + 1U,
                                            &end, true);
    const cJSON *send_morse = root != NULL ?
        cJSON_GetObjectItemCaseSensitive(root, "send_morse") : NULL;
    bool valid = cJSON_IsObject(root) && cJSON_IsBool(send_morse);
    if (valid) s_send_morse = cJSON_IsTrue(send_morse);
    cJSON_Delete(root);
    ESP_RETURN_ON_FALSE(valid, ESP_ERR_INVALID_ARG, TAG,
                        "Rejected %s", TTS_CONFIG_PATH);
    ESP_LOGI(TAG, "Loaded %s (%u bytes) and %s: send_morse=%d",
             TTS_TEXT_PATH, (unsigned)text_length, TTS_CONFIG_PATH,
             s_send_morse);
    return ESP_OK;
}

static void put_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void put_le32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static bool write_capture_header(FILE *file, uint32_t data_bytes)
{
    uint8_t header[44] = {0};
    memcpy(header, "RIFF", 4);
    put_le32(header + 4, 36U + data_bytes);
    memcpy(header + 8, "WAVEfmt ", 8);
    put_le32(header + 16, 16U);
    put_le16(header + 20, 1U);
    put_le16(header + 22, 1U);
    put_le32(header + 24, SANOTTS_SAMPLE_RATE_HZ);
    put_le32(header + 28, SANOTTS_SAMPLE_RATE_HZ * sizeof(int16_t));
    put_le16(header + 32, sizeof(int16_t));
    put_le16(header + 34, 16U);
    memcpy(header + 36, "data", 4);
    put_le32(header + 40, data_bytes);
    return fwrite(header, 1, sizeof(header), file) == sizeof(header);
}

static FILE *open_capture(const char *path)
{
    errno = 0;
    FILE *file = fopen(path, "wb+");
    if (file == NULL || !write_capture_header(file, 0U)) {
        int error = errno;
        ESP_LOGW(TAG, "Cannot create %s: errno=%d (%s)",
                 path, error, strerror(error));
        if (file != NULL) fclose(file);
        return NULL;
    }
    return file;
}

static void capture_start(void)
{
    memset(&s_capture, 0, sizeof(s_capture));
    s_capture.raw = open_capture(TTS_RAW_CAPTURE_PATH);
    s_capture.play = open_capture(TTS_PLAY_CAPTURE_PATH);
    if (s_capture.raw == NULL || s_capture.play == NULL) {
        s_capture.failed = true;
        if (s_capture.raw != NULL) fclose(s_capture.raw);
        if (s_capture.play != NULL) fclose(s_capture.play);
        s_capture.raw = NULL;
        s_capture.play = NULL;
        ESP_LOGW(TAG, "TTS WAV capture disabled for this session");
        return;
    }
    ESP_LOGI(TAG, "TTS WAV capture started");
}

static bool capture_write(FILE *file, uint32_t *byte_count,
                          const int16_t *samples, size_t sample_count)
{
    if (s_capture.failed || file == NULL || samples == NULL ||
        sample_count > (UINT32_MAX - *byte_count) / sizeof(samples[0])) {
        return false;
    }
    size_t bytes = sample_count * sizeof(samples[0]);
    if (fwrite(samples, 1, bytes, file) != bytes) {
        s_capture.failed = true;
        return false;
    }
    *byte_count += (uint32_t)bytes;
    return true;
}

static void capture_gap(void)
{
    static const int16_t silence[160] = {0};
    size_t remaining =
        (SANOTTS_SAMPLE_RATE_HZ * TTS_DIAGNOSTIC_GAP_MS) / 1000U;
    while (!s_capture.failed && remaining > 0U) {
        size_t count = remaining < 160U ? remaining : 160U;
        if (!capture_write(s_capture.raw, &s_capture.raw_bytes,
                           silence, count) ||
            !capture_write(s_capture.play, &s_capture.play_bytes,
                           silence, count)) {
            break;
        }
        remaining -= count;
    }
}

static bool capture_finish_file(FILE *file, uint32_t data_bytes)
{
    if (file == NULL) return false;
    bool ok = fflush(file) == 0 && fseek(file, 0, SEEK_SET) == 0 &&
              write_capture_header(file, data_bytes);
    if (fclose(file) != 0) ok = false;
    return ok;
}

static void capture_finish(void)
{
    bool raw_ok = capture_finish_file(s_capture.raw, s_capture.raw_bytes);
    bool play_ok = capture_finish_file(s_capture.play, s_capture.play_bytes);
    if (!s_capture.failed && raw_ok && play_ok) {
        ESP_LOGI(TAG, "TTS WAV capture saved: %s and %s",
                 TTS_RAW_CAPTURE_PATH, TTS_PLAY_CAPTURE_PATH);
    } else if (s_capture.raw != NULL || s_capture.play != NULL) {
        ESP_LOGW(TAG, "TTS WAV capture incomplete");
    }
    memset(&s_capture, 0, sizeof(s_capture));
}

typedef struct {
    const char *word;
    int16_t *pcm;
    size_t sample_count;
    esp_err_t result;
    SemaphoreHandle_t done;
    int64_t started_us;
} tts_synthesis_job_t;

static void show_active_line(const char *line)
{
    ui_event_t event = { .type = UI_EVENT_TTS_TEST_LINE };
    snprintf(event.data.tts_test_line, sizeof(event.data.tts_test_line),
             "%s", line);
    if (ui_event_post(&event) != ESP_OK) {
        ESP_LOGW(TAG, "Unable to display current TTS test line");
    }
}

static void log_synthesis_timing(const tts_synthesis_job_t *job)
{
    uint32_t generation_ms =
        (uint32_t)((esp_timer_get_time() - job->started_us + 500LL) / 1000LL);
    uint32_t audio_ms = (uint32_t)((job->sample_count * 1000ULL +
                                    SANOTTS_SAMPLE_RATE_HZ / 2U) /
                                   SANOTTS_SAMPLE_RATE_HZ);
    float rtf = audio_ms > 0U ? (float)generation_ms / (float)audio_ms : 0.0f;
    ESP_LOGI(TAG,
             "TTS generated \"%s\" in %u ms; audio=%u ms, RTF=%.2f",
             job->word, (unsigned)generation_ms, (unsigned)audio_ms, rtf);
}

static bool stopped(void)
{
    return atomic_load_explicit(&s_stop_requested, memory_order_acquire);
}

static bool synthesis_cancelled(void *context)
{
    (void)context;
    return stopped();
}

static bool play_delay(bool tone, uint32_t duration_ms)
{
    if (stopped()) {
        return false;
    }
    esp_err_t ret = tone ? morse_audio_play_tone_ms(duration_ms) :
                           morse_audio_play_silence_ms(duration_ms);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Morse audio failed (%s)", esp_err_to_name(ret));
        return false;
    }
    return !stopped();
}

static void get_morse_timing(uint32_t *dit_ms, uint32_t *gap_dit_ms)
{
    app_settings_t settings;
    app_settings_get(&settings);
    uint32_t char_wpm = settings.speed.char_wpm == 0U ? 20U :
                        settings.speed.char_wpm;
    uint32_t gap_wpm = settings.speed.farnsworth_wpm == 0U ? char_wpm :
                       settings.speed.farnsworth_wpm;
    *dit_ms = 1200U / char_wpm;
    *gap_dit_ms = 1200U / gap_wpm;
    if (*dit_ms == 0U) *dit_ms = 1U;
    if (*gap_dit_ms == 0U) *gap_dit_ms = 1U;
}

static bool play_word_morse(const char *word)
{
    bool sent_character = false;
    bool word_gap_pending = false;
    for (size_t i = 0; word[i] != '\0'; i++) {
        if (isspace((unsigned char)word[i])) {
            if (sent_character) word_gap_pending = true;
            continue;
        }
        const char *pattern = app_morse_encode_char(
            (char)toupper((unsigned char)word[i]));
        if (pattern == NULL) {
            continue;
        }

        uint32_t dit_ms;
        uint32_t gap_dit_ms;
        get_morse_timing(&dit_ms, &gap_dit_ms);
        uint32_t gap_units = word_gap_pending ? 7U : 3U;
        if (sent_character && !play_delay(false, gap_units * gap_dit_ms)) {
            return false;
        }
        sent_character = true;
        word_gap_pending = false;
        for (size_t symbol = 0; pattern[symbol] != '\0'; symbol++) {
            uint32_t units = pattern[symbol] == '-' ? 3U : 1U;
            if (!play_delay(true, units * dit_ms)) {
                return false;
            }
            if (pattern[symbol + 1U] != '\0' &&
                !play_delay(false, dit_ms)) {
                return false;
            }
        }
    }
    return sent_character;
}

static void synthesize_word_task(void *arg)
{
    tts_synthesis_job_t *job = arg;
    job->result = sanotts_engine_synthesize(
        job->word, job->pcm, TTS_PCM_MAX_SAMPLES, &job->sample_count, NULL,
        synthesis_cancelled, NULL);
    xSemaphoreGive(job->done);
    vTaskDeleteWithCaps(NULL);
}

static bool start_word_synthesis(tts_synthesis_job_t *job, const char *word)
{
    memset(job, 0, sizeof(*job));
    job->word = word;
    job->pcm = s_pcm;
    job->result = ESP_ERR_INVALID_STATE;
    job->started_us = esp_timer_get_time();
    job->done = xSemaphoreCreateBinary();
    if (job->done == NULL) {
        ESP_LOGW(TAG, "Unable to create TTS completion semaphore");
        return false;
    }
    TaskHandle_t task = NULL;
    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(
        synthesize_word_task, "tts_synth", TTS_SYNTH_TASK_STACK, job,
        TTS_SYNTH_TASK_PRIORITY, &task, APP_TASK_CORE_APP,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        vSemaphoreDelete(job->done);
        job->done = NULL;
        ESP_LOGW(TAG, "Unable to start concurrent TTS synthesis");
        return false;
    }
    return true;
}

static bool finish_word_synthesis(tts_synthesis_job_t *job)
{
    if (xSemaphoreTake(job->done, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    vSemaphoreDelete(job->done);
    job->done = NULL;
    if (job->result != ESP_OK || job->sample_count == 0U) {
        ESP_LOGW(TAG, "SanoTTS synthesis failed (%s)",
                 esp_err_to_name(job->result));
        return false;
    }
    log_synthesis_timing(job);
    return true;
}

static bool play_synthesized_word(tts_synthesis_job_t *job)
{
    (void)capture_write(s_capture.raw, &s_capture.raw_bytes,
                        job->pcm, job->sample_count);
    if (sanotts_engine_process_pcm(job->pcm, TTS_PCM_MAX_SAMPLES,
                                   &job->sample_count) != ESP_OK) {
        return false;
    }
    (void)capture_write(s_capture.play, &s_capture.play_bytes,
                        job->pcm, job->sample_count);
    capture_gap();
    esp_err_t ret = morse_audio_play_speech_pcm_24k(job->pcm, job->sample_count);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "TTS audio playback failed (%s)", esp_err_to_name(ret));
        return false;
    }
    return !stopped();
}

static void tts_test_worker(void *arg)
{
    (void)arg;

    s_pcm = heap_caps_malloc(TTS_PCM_MAX_SAMPLES * sizeof(s_pcm[0]),
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_pcm == NULL) {
        ESP_LOGE(TAG, "Unable to allocate TTS PCM buffer");
        return;
    }

    if (sanotts_engine_init() != ESP_OK) {
        ESP_LOGE(TAG, "SanoTTS initialization failed; verify internal Heart voice partition");
        heap_caps_free(s_pcm);
        s_pcm = NULL;
        return;
    }
    capture_start();
    const char *cursor = s_text;
    while (!stopped()) {
        while (*cursor == '\r' || *cursor == '\n') cursor++;
        if (*cursor == '\0') break;

        char line[TTS_LINE_MAX + 1U];
        size_t length = 0U;
        bool truncated = false;
        while (*cursor != '\0' && *cursor != '\r' && *cursor != '\n') {
            if (length < TTS_LINE_MAX) {
                line[length++] = *cursor;
            } else {
                truncated = true;
            }
            cursor++;
        }
        while (length > 0U && isspace((unsigned char)line[length - 1U])) {
            length--;
        }
        size_t start = 0U;
        while (start < length && isspace((unsigned char)line[start])) {
            start++;
        }
        if (start > 0U && start < length) {
            memmove(line, line + start, length - start);
            length -= start;
        } else if (start == length) {
            length = 0U;
        }
        line[length] = '\0';
        if (truncated) {
            ESP_LOGW(TAG, "Skipping line longer than %u bytes",
                     (unsigned)TTS_LINE_MAX);
            continue;
        }
        if (length == 0U) {
            continue;
        }
        show_active_line(line);
        tts_synthesis_job_t synthesis;
        const bool synthesis_started = start_word_synthesis(&synthesis, line);
        const bool morse_ok = !s_send_morse || play_word_morse(line);
        if (!morse_ok) {
            if (synthesis_started) {
                (void)finish_word_synthesis(&synthesis);
            }
            if (!stopped()) {
                ESP_LOGW(TAG, "Skipping unsendable line");
            }
            continue;
        }
        if (s_send_morse &&
            !play_delay(false, TTS_MORSE_TO_SPEECH_GAP_MS)) {
            if (synthesis_started) {
                (void)finish_word_synthesis(&synthesis);
            }
            break;
        }
        if (!synthesis_started) {
            memset(&synthesis, 0, sizeof(synthesis));
            synthesis.word = line;
            synthesis.pcm = s_pcm;
            synthesis.started_us = esp_timer_get_time();
            synthesis.result = sanotts_engine_synthesize(
                line, s_pcm, TTS_PCM_MAX_SAMPLES,
                &synthesis.sample_count, NULL, synthesis_cancelled, NULL);
            if (synthesis.result != ESP_OK || synthesis.sample_count == 0U) {
                ESP_LOGW(TAG, "SanoTTS synthesis failed (%s)",
                         esp_err_to_name(synthesis.result));
                break;
            }
            log_synthesis_timing(&synthesis);
        } else if (!finish_word_synthesis(&synthesis)) {
            break;
        }
        if (!play_synthesized_word(&synthesis) ||
            !play_delay(false, TTS_BETWEEN_WORDS_GAP_MS)) {
            break;
        }
    }

    capture_finish();
    /* Keep the internal-flash Heart model and synthesis arena resident so
     * reopening the screen does not reload or reallocate immutable assets. */
    heap_caps_free(s_pcm);
    s_pcm = NULL;
}

esp_err_t tts_test_start(void)
{
    ESP_RETURN_ON_ERROR(load_test_inputs(), TAG,
                        "cannot load SD-card TTS test inputs");
    ESP_RETURN_ON_ERROR(
        activity_worker_wait_idle(pdMS_TO_TICKS(TTS_START_TIMEOUT_MS)), TAG,
        "another activity is still running");

    atomic_store_explicit(&s_stop_requested, false, memory_order_release);
    return activity_worker_start(tts_test_worker, NULL,
                                 pdMS_TO_TICKS(TTS_START_TIMEOUT_MS));
}

void tts_test_stop(void)
{
    atomic_store_explicit(&s_stop_requested, true, memory_order_release);
    (void)morse_audio_abort();
}
