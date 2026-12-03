#include "sanotts_engine.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "nano_lex_g2p.h"
#include "nano_q8_meta.h"
#include "snt_nano.h"
#include "system_config.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "sanotts";

enum {
    MAX_IDS = NANO_LEX_MAX_TOKENS,
    /* The decoder's working set grows with an utterance. Keeping each pass
     * below this limit leaves margin in the fixed 768 KiB arena. Longer input
     * is synthesized as consecutive word-boundary segments. */
    MAX_IDS_PER_PASS = 64,
    NANO_ARENA_BYTES = 768 * 1024,
    NORMALIZED_TEXT_MAX = 2048,
};

/* Keep decoder excitation at its trained distribution. */
#define HEART_NOISE_SCALE 1.00f
#define HEART_LENGTH_SCALE 1.08f
#define HEART_SIBILANT_BETA 0.90f
#define HEART_WORD_BOUNDARY_SCALE 1.15f
#define HEART_PUNCTUATION_SCALE 1.30f
#define HEART_PARTITION_LABEL "sanotts"
#define HEART_PARTITION_MAGIC "SNTHQ81"
#define HEART_PARTITION_VERSION 1U
#define HEART_PARTITION_ENTRIES 2U
#define HEART_FRONT_BYTES NANO_FRONT_BYTES
#define HEART_MODEL_BYTES NANO_DEC_BYTES
#define HEART_READ_CHUNK_BYTES (64U * 1024U)

#ifdef SNT_NANO_PROF
void snt_nano_prof_set(int on);
void snt_nano_prof_reset(void);
void snt_nano_prof_report(int frames, double audio_seconds);
void snt_par_stats_reset(void);
void snt_par_stats_report(void);
#endif

typedef struct {
    int16_t *pcm;
    size_t cap;
    size_t used;
    bool overflow;
} sink_t;

static void *s_nano_arena;
static void *s_front_blob;
static void *s_model_blob;
static sanotts_engine_cancel_cb_t s_cancel_cb;
static void *s_cancel_context;

static bool cancelled(void)
{
    return s_cancel_cb != NULL && s_cancel_cb(s_cancel_context);
}

static int pcm_cb(const float *samples, int count, void *context)
{
    sink_t *sink = context;
    if (cancelled()) return 1;
    if (count < 0 || (size_t)count > sink->cap - sink->used) {
        sink->overflow = true;
        return 1;
    }
    for (int i = 0; i < count; i++) {
        float value = samples[i] * 32767.0f;
        if (value > 32767.0f) value = 32767.0f;
        if (value < -32767.0f) value = -32767.0f;
        sink->pcm[sink->used++] = (int16_t)lrintf(value);
    }
    return 0;
}

static bool text_put(char *output, size_t capacity, size_t *used,
                     const char *text)
{
    size_t length = strlen(text);
    if (length > capacity - 1 - *used) return false;
    memcpy(output + *used, text, length);
    *used += length;
    output[*used] = '\0';
    return true;
}

static bool token_is_callsign(const char *token, size_t length)
{
    bool letter = false;
    bool digit = false;
    for (size_t i = 0; i < length; i++) {
        letter |= isalpha((unsigned char)token[i]) != 0;
        digit |= isdigit((unsigned char)token[i]) != 0;
    }
    return letter && digit;
}

typedef struct {
    const char *plain;
    const char *spoken;
} contraction_t;

static const char *radio_term_pronunciation(const char *token, size_t length)
{
    static const contraction_t terms[] = {
        {"ADDR", "address"},
        {"CALLBOOK", "call book"},
        {"COPIED", "copyed"},
        {"FILBY", "fill be"},
        {"RAGCHEW", "rag chew"},
        {"RADIOTELETYPE", "radio teletype"},
    };
    for (size_t entry = 0; entry < sizeof(terms) / sizeof(terms[0]); entry++) {
        if (strlen(terms[entry].plain) != length) continue;
        size_t i = 0;
        while (i < length &&
               toupper((unsigned char)token[i]) ==
                   (unsigned char)terms[entry].plain[i])
            i++;
        if (i == length) return terms[entry].spoken;
    }
    return NULL;
}

static const char *expand_missing_apostrophe(const char *token, size_t length)
{
    static const contraction_t contractions[] = {
        {"ARENT", "AREN'T"}, {"CANT", "CAN'T"},
        {"COULDNT", "COULDN'T"}, {"DIDNT", "DIDN'T"},
        {"DOESNT", "DOESN'T"}, {"DONT", "DON'T"},
        {"HADNT", "HADN'T"}, {"HASNT", "HASN'T"},
        {"HAVENT", "HAVEN'T"}, {"ISNT", "ISN'T"},
        {"IM", "I'M"}, {"IVE", "I'VE"},
        {"MIGHTNT", "MIGHTN'T"}, {"MUSTNT", "MUSTN'T"},
        {"NEEDNT", "NEEDN'T"}, {"SHOULDNT", "SHOULDN'T"},
        {"THATS", "THAT'S"}, {"THEYLL", "THEY'LL"},
        {"THEYRE", "THEY'RE"}, {"THEYVE", "THEY'VE"},
        {"WASNT", "WASN'T"}, {"WERENT", "WEREN'T"},
        {"WHATS", "WHAT'S"}, {"WHOS", "WHO'S"},
        {"WONT", "WON'T"}, {"WOULDNT", "WOULDN'T"},
        {"YOULL", "YOU'LL"}, {"YOURE", "YOU'RE"},
        {"YOUVE", "YOU'VE"},
    };
    for (size_t entry = 0;
         entry < sizeof(contractions) / sizeof(contractions[0]); entry++) {
        const char *plain = contractions[entry].plain;
        if (strlen(plain) != length) continue;
        size_t i = 0;
        while (i < length &&
               toupper((unsigned char)token[i]) == (unsigned char)plain[i])
            i++;
        if (i == length) return contractions[entry].spoken;
    }
    return NULL;
}

static esp_err_t normalize_radio_text(const char *input, char *output,
                                      size_t capacity)
{
    static const char *digit_words[] = {
        "zero", "one", "two", "three", "four",
        "five", "six", "seven", "eight", "nine",
    };
    size_t used = 0;
    for (size_t i = 0; input[i] != '\0';) {
        /* Keep Unicode dash punctuation from joining the words on either
         * side into one unpronounceable token ("way—marking"). A comma gives
         * the voice the intended light rhetorical pause. */
        if ((unsigned char)input[i] == 0xE2U &&
            (unsigned char)input[i + 1U] == 0x80U &&
            ((unsigned char)input[i + 2U] == 0x93U ||
             (unsigned char)input[i + 2U] == 0x94U)) {
            if (!text_put(output, capacity, &used, ", "))
                return ESP_ERR_INVALID_SIZE;
            i += 3U;
            while (input[i] == ' ') i++;
            continue;
        }
        if (!isalnum((unsigned char)input[i])) {
            char character[2] = {input[i++], '\0'};
            if (!text_put(output, capacity, &used, character))
                return ESP_ERR_INVALID_SIZE;
            continue;
        }
        size_t start = i;
        while (isalnum((unsigned char)input[i])) i++;
        size_t length = i - start;
        const char *radio_term = radio_term_pronunciation(input + start,
                                                           length);
        if (radio_term != NULL) {
            if (!text_put(output, capacity, &used, radio_term))
                return ESP_ERR_INVALID_SIZE;
            continue;
        }
        const char *contraction = expand_missing_apostrophe(input + start,
                                                             length);
        if (contraction != NULL) {
            if (!text_put(output, capacity, &used, contraction))
                return ESP_ERR_INVALID_SIZE;
            continue;
        }
        if (!token_is_callsign(input + start, length)) {
            if (length > capacity - 1 - used) return ESP_ERR_INVALID_SIZE;
            memcpy(output + used, input + start, length);
            used += length;
            output[used] = '\0';
            continue;
        }
        for (size_t j = 0; j < length; j++) {
            unsigned char character = (unsigned char)input[start + j];
            if (j != 0 && !text_put(output, capacity, &used, " "))
                return ESP_ERR_INVALID_SIZE;
            if (isdigit(character)) {
                if (!text_put(output, capacity, &used,
                              digit_words[character - '0']))
                    return ESP_ERR_INVALID_SIZE;
            } else {
                char letter[2] = {(char)toupper(character), '\0'};
                if (!text_put(output, capacity, &used, letter))
                    return ESP_ERR_INVALID_SIZE;
            }
        }
    }
    return ESP_OK;
}

static bool sample_is_quiet(int16_t sample)
{
    int32_t magnitude = sample < 0 ? -(int32_t)sample : sample;
    return magnitude < 192;
}

static void join_synthesized_segment(sink_t *sink, size_t segment_offset,
                                     bool first_segment,
                                     bool preserve_trailing_pause)
{
    const size_t edge_samples = SANOTTS_SAMPLE_RATE_HZ / 100U; /* 10 ms */
    size_t active_start = segment_offset;
    while (active_start < sink->used && sample_is_quiet(sink->pcm[active_start]))
        active_start++;
    if (!first_segment && active_start > segment_offset + edge_samples) {
        size_t remove = active_start - segment_offset - edge_samples;
        memmove(sink->pcm + segment_offset,
                sink->pcm + segment_offset + remove,
                (sink->used - segment_offset - remove) * sizeof(*sink->pcm));
        sink->used -= remove;
    }

    if (preserve_trailing_pause) return;
    size_t active_end = sink->used;
    while (active_end > segment_offset && sample_is_quiet(sink->pcm[active_end - 1U]))
        active_end--;
    if (sink->used > active_end + edge_samples)
        sink->used = active_end + edge_samples;
}

static bool segment_has_terminal_pause(const char *text, size_t length)
{
    while (length > 0U && (text[length - 1U] == ' ' ||
           text[length - 1U] == ')' || text[length - 1U] == ']' ||
           text[length - 1U] == '\'' || text[length - 1U] == '"'))
        length--;
    return length > 0U && strchr(".,!?;:", text[length - 1U]) != NULL;
}

void sanotts_engine_condition_pcm(int16_t *samples, size_t count)
{
    if (count == 0) return;

    int peak = 0;
    double energy = 0.0;
    size_t active = 0;
    for (size_t i = 0; i < count; i++) {
        int magnitude = abs(samples[i]);
        if (magnitude > peak) peak = magnitude;
    }
    int threshold = peak / 50;
    if (threshold < 192) threshold = 192;
    for (size_t i = 0; i < count; i++) {
        if (abs(samples[i]) >= threshold) {
            energy += (double)samples[i] * samples[i];
            active++;
        }
    }
    if (peak == 0 || active == 0) return;
    float active_rms = (float)sqrt(energy / active);
    float gain = 5200.0f / active_rms;
    float peak_gain = 28000.0f / peak;
    if (gain > 2.5f) gain = 2.5f;
    if (gain > peak_gain) gain = peak_gain;
    for (size_t i = 0; i < count; i++)
        samples[i] = (int16_t)lrintf(samples[i] * gain);
    ESP_LOGD(TAG,
             "heart conditioning: active_rms=%.0f peak=%d gain=%.2f active=%u/%u",
             active_rms, peak, gain,
             (unsigned)active, (unsigned)count);
}

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } tts_biquad_t;

static void biquad_peak(tts_biquad_t *x, float hz, float gain, float q)
{
    float w = 2.0f * (float)M_PI * hz / SANOTTS_SAMPLE_RATE_HZ;
    float c = cosf(w), a = powf(10.0f, gain / 40.0f);
    float alpha = sinf(w) / (2.0f * q), a0 = 1.0f + alpha / a;
    *x = (tts_biquad_t){(1.0f + alpha*a)/a0, -2.0f*c/a0,
        (1.0f - alpha*a)/a0, -2.0f*c/a0, (1.0f - alpha/a)/a0, 0, 0};
}

static void biquad_pass(tts_biquad_t *x, float hz, bool high)
{
    float w = 2.0f * (float)M_PI * hz / SANOTTS_SAMPLE_RATE_HZ;
    float c = cosf(w), alpha = sinf(w) / 1.41421356f, a0 = 1.0f + alpha;
    float b0 = (high ? 1.0f + c : 1.0f - c) / (2.0f * a0);
    *x = (tts_biquad_t){b0, (high ? -(1.0f+c) : 1.0f-c)/a0,
        b0, -2.0f*c/a0, (1.0f-alpha)/a0, 0, 0};
}

static inline float biquad_run(tts_biquad_t *x, float in)
{
    float out = x->b0 * in + x->z1;
    x->z1 = x->b1 * in - x->a1 * out + x->z2;
    x->z2 = x->b2 * in - x->a2 * out;
    return out;
}

static void process_eq(int16_t *samples, size_t count,
                       const system_config_tts_processing_t *p)
{
    tts_biquad_t f[SYSTEM_CONFIG_TTS_EQ_BAND_COUNT + 2U];
    biquad_pass(&f[0], p->highpass_hz, true);
    for (size_t i = 0; i < SYSTEM_CONFIG_TTS_EQ_BAND_COUNT; ++i)
        biquad_peak(&f[i+1U], p->bands[i].frequency_hz,
                    p->bands[i].gain_db, p->bands[i].q);
    biquad_pass(&f[SYSTEM_CONFIG_TTS_EQ_BAND_COUNT+1U], p->lowpass_hz, false);
    for (size_t n = 0; n < count; ++n) {
        float v = samples[n];
        for (size_t i = 0; i < SYSTEM_CONFIG_TTS_EQ_BAND_COUNT + 2U; ++i)
            v = biquad_run(&f[i], v);
        samples[n] = (int16_t)lrintf(fminf(32767.0f, fmaxf(-32768.0f, v)));
    }
}

static void process_deesser(int16_t *samples, size_t count,
                            const system_config_tts_deesser_t *d)
{
    if (!d->enabled) return;
    tts_biquad_t hp, lp; biquad_pass(&hp, d->low_frequency_hz, true);
    biquad_pass(&lp, d->high_frequency_hz, false);
    float threshold = 32768.0f * powf(10.0f, d->threshold_dbfs/20.0f);
    float minimum = powf(10.0f, -d->reduction_db/20.0f);
    float attack = expf(-1.0f/(0.001f*d->attack_ms*SANOTTS_SAMPLE_RATE_HZ));
    float release = expf(-1.0f/(0.001f*d->release_ms*SANOTTS_SAMPLE_RATE_HZ));
    float envelope = 0, gain = 1;
    for (size_t i = 0; i < count; ++i) {
        float dry = samples[i], band = biquad_run(&lp, biquad_run(&hp, dry));
        float mag = fabsf(band), ec = mag > envelope ? attack : release;
        envelope = ec*envelope + (1.0f-ec)*mag;
        float target = envelope > threshold ? threshold/envelope : 1.0f;
        if (target < minimum) target = minimum;
        float gc = target < gain ? attack : release;
        gain = gc*gain + (1.0f-gc)*target;
        float v = dry + (gain-1.0f)*band;
        samples[i] = (int16_t)lrintf(fminf(32767.0f, fmaxf(-32768.0f, v)));
    }
}

static esp_err_t process_room(int16_t *samples, size_t count,
                              const system_config_tts_room_t *r)
{
    if (!r->enabled || r->wet_mix <= 0.0f) return ESP_OK;
    static const float comb_ms[4] = {29.7f, 37.1f, 41.1f, 47.3f};
    size_t ring_len = 1, tap_delay[SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT];
    for (size_t i=0;i<SYSTEM_CONFIG_TTS_ROOM_TAP_COUNT;i++) {
        tap_delay[i]=(size_t)lrintf(r->taps[i].delay_ms*24.0f);
        if (tap_delay[i]+1U>ring_len) ring_len=tap_delay[i]+1U;
    }
    size_t predelay=(size_t)lrintf(r->pre_delay_ms*24.0f);
    if (predelay+1U>ring_len) ring_len=predelay+1U;
    size_t len[4], off[4], pos[4]={0}, total=ring_len;
    for(size_t i=0;i<4;i++){len[i]=(size_t)lrintf(comb_ms[i]*24.0f);off[i]=total;total+=len[i];}
    float *mem=heap_caps_calloc(total,sizeof(float),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!mem)return ESP_ERR_NO_MEM;
    float tg[5],energy=0,fb[4],damp[4]={0};
    for(size_t i=0;i<5;i++){tg[i]=r->taps[i].polarity*powf(10.0f,r->taps[i].gain_db/20.0f);energy+=tg[i]*tg[i];}
    float norm=energy>0?1.0f/sqrtf(energy):0;
    for(size_t i=0;i<4;i++)fb[i]=powf(10.0f,-3.0f*((float)len[i]/SANOTTS_SAMPLE_RATE_HZ)/r->rt60_seconds);
    tts_biquad_t hp,lp;biquad_pass(&hp,r->highpass_hz,true);biquad_pass(&lp,r->lowpass_hz,false);
    float alpha=1.0f-expf(-2.0f*(float)M_PI*r->lowpass_hz/SANOTTS_SAMPLE_RATE_HZ);
    size_t rp=0;
    for(size_t n=0;n<count;n++){
        float dry=samples[n],filtered=biquad_run(&lp,biquad_run(&hp,dry));mem[rp]=filtered;
        float early=0;for(size_t i=0;i<5;i++)early+=tg[i]*mem[(rp+ring_len-tap_delay[i])%ring_len];early*=norm;
        float input=mem[(rp+ring_len-predelay)%ring_len],tail=0;
        for(size_t i=0;i<4;i++){float *c=mem+off[i],delayed=c[pos[i]];damp[i]+=alpha*(input+delayed*fb[i]-damp[i]);c[pos[i]]=damp[i];if(++pos[i]==len[i])pos[i]=0;tail+=delayed;}
        float v=(1.0f-r->wet_mix)*dry+r->wet_mix*(0.70f*early+0.15f*tail);
        samples[n]=(int16_t)lrintf(fminf(32767.0f,fmaxf(-32768.0f,v)));if(++rp==ring_len)rp=0;
    }
    heap_caps_free(mem);return ESP_OK;
}

esp_err_t sanotts_engine_process_pcm(int16_t *samples, size_t capacity,
                                     size_t *count)
{
    if (samples == NULL || count == NULL || *count > capacity)
        return ESP_ERR_INVALID_ARG;
    const system_config_t *config = system_config_get();
    if (config == NULL) return ESP_ERR_INVALID_STATE;
    const system_config_tts_processing_t *p = &config->tts.processing;
    if (!p->enabled) { sanotts_engine_condition_pcm(samples, *count); return ESP_OK; }
    process_eq(samples, *count, p); process_deesser(samples, *count, &p->deesser);
    sanotts_engine_condition_pcm(samples, *count);
    if (p->room.enabled) {
        size_t tail=(size_t)ceilf(p->room.rt60_seconds*SANOTTS_SAMPLE_RATE_HZ);
        if (tail <= capacity-*count) { memset(samples+*count,0,tail*sizeof(*samples)); *count+=tail; }
        else ESP_LOGW(TAG,"room tail omitted: need %u free samples",(unsigned)tail);
        ESP_RETURN_ON_ERROR(process_room(samples,*count,&p->room),TAG,"room processing failed");
    }
    int32_t peak=0;for(size_t i=0;i<*count;i++){int32_t m=samples[i]<0?-(int32_t)samples[i]:samples[i];if(m>peak)peak=m;}
    float ceiling=32768.0f*powf(10.0f,p->limiter_ceiling_dbfs/20.0f);
    if(peak>(int32_t)ceiling){float g=ceiling/peak;for(size_t i=0;i<*count;i++)samples[i]=(int16_t)lrintf(samples[i]*g);}
    return ESP_OK;
}

typedef struct __attribute__((packed)) {
    uint32_t offset;
    uint32_t size;
    uint32_t crc32;
} voice_entry_t;

typedef struct __attribute__((packed)) {
    char magic[8];
    uint32_t version;
    uint32_t entry_count;
    voice_entry_t entries[HEART_PARTITION_ENTRIES];
    uint32_t header_crc32;
} voice_header_t;

static uint32_t voice_crc32(uint32_t crc, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    crc = ~crc;
    while (length-- != 0) {
        crc ^= *bytes++;
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320U & (uint32_t)-(int32_t)(crc & 1U));
    }
    return ~crc;
}

static esp_err_t read_voice_blob(const esp_partition_t *partition,
                                 const voice_entry_t *entry,
                                 size_t expected_bytes, const char *name,
                                 void **blob)
{
    if (entry->size != expected_bytes || entry->offset > partition->size ||
        entry->size > partition->size - entry->offset) {
        ESP_LOGE(TAG, "Invalid %s entry: offset=%u size=%u expected=%u",
                 name, (unsigned)entry->offset, (unsigned)entry->size,
                 (unsigned)expected_bytes);
        return ESP_ERR_INVALID_SIZE;
    }

    void *data = heap_caps_aligned_alloc(
        16, expected_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (data == NULL) return ESP_ERR_NO_MEM;

    int64_t started_us = esp_timer_get_time();
    uint32_t crc = 0;
    size_t copied = 0;
    while (copied < expected_bytes) {
        size_t chunk = expected_bytes - copied;
        if (chunk > HEART_READ_CHUNK_BYTES) chunk = HEART_READ_CHUNK_BYTES;
        esp_err_t err = esp_partition_read(partition, entry->offset + copied,
                                           (uint8_t *)data + copied, chunk);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot read %s voice data at %u: %s", name,
                     (unsigned)copied, esp_err_to_name(err));
            heap_caps_free(data);
            return err;
        }
        crc = voice_crc32(crc, (uint8_t *)data + copied, chunk);
        copied += chunk;
    }
    if (crc != entry->crc32) {
        ESP_LOGE(TAG, "%s voice CRC mismatch: got=%08x expected=%08x",
                 name, (unsigned)crc, (unsigned)entry->crc32);
        heap_caps_free(data);
        return ESP_ERR_INVALID_CRC;
    }

    *blob = data;
    ESP_LOGI(TAG, "Loaded %s from internal flash: %u bytes in %lld ms",
             name, (unsigned)expected_bytes,
             (long long)((esp_timer_get_time() - started_us) / 1000));
    return ESP_OK;
}

static esp_err_t load_voice_partition(void)
{
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, 0x40, HEART_PARTITION_LABEL);
    if (partition == NULL) {
        ESP_LOGE(TAG, "Voice partition '%s' not found", HEART_PARTITION_LABEL);
        return ESP_ERR_NOT_FOUND;
    }

    voice_header_t header = {0};
    ESP_RETURN_ON_ERROR(esp_partition_read(partition, 0, &header, sizeof(header)),
                        TAG, "cannot read voice header");
    uint32_t header_crc = voice_crc32(
        0, &header, offsetof(voice_header_t, header_crc32));
    if (memcmp(header.magic, HEART_PARTITION_MAGIC, sizeof(header.magic)) != 0 ||
        header.version != HEART_PARTITION_VERSION ||
        header.entry_count != HEART_PARTITION_ENTRIES ||
        header.header_crc32 != header_crc) {
        ESP_LOGE(TAG,
                 "Invalid voice image; run 'idf.py sanotts-flash' "
                 "(version=%u entries=%u header_crc=%08x/%08x)",
                 (unsigned)header.version, (unsigned)header.entry_count,
                 (unsigned)header.header_crc32, (unsigned)header_crc);
        return ESP_ERR_INVALID_VERSION;
    }

    ESP_RETURN_ON_ERROR(read_voice_blob(partition, &header.entries[0],
                                        HEART_FRONT_BYTES, "Heart front",
                                        &s_front_blob), TAG,
                        "cannot load Heart front");
    return read_voice_blob(partition, &header.entries[1], HEART_MODEL_BYTES,
                           "Heart model", &s_model_blob);
}
esp_err_t sanotts_engine_init(void)
{
    if (s_nano_arena != NULL) return ESP_OK;

    esp_err_t err = load_voice_partition();
    if (err != ESP_OK) goto fail;

    s_nano_arena = heap_caps_aligned_alloc(
        16, NANO_ARENA_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_nano_arena == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    sanotts_engine_voice_config_t voice_config;
    sanotts_engine_voice_config_defaults(&voice_config);
    ESP_LOGI(TAG,
             "Ready: heart W8/A32 internal-flash trunk-fm16 head-t16, 24 kHz, model=%u KB, arena=%u KB, "
             "noise=%.2f, sibilant_beta=%.2f, duration=%.2f, boundary=%.2f, punctuation=%.2f, "
             "nano_lex_g2p gold, PSRAM free=%u KB",
             (unsigned)((HEART_FRONT_BYTES + HEART_MODEL_BYTES) / 1024U),
             (unsigned)(NANO_ARENA_BYTES / 1024U), voice_config.noise_scale,
             voice_config.sibilant_beta, voice_config.duration_scale,
             voice_config.word_boundary_scale, voice_config.punctuation_scale,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024U));
    return ESP_OK;

fail:
    sanotts_engine_deinit();
    return err;
}

void sanotts_engine_deinit(void)
{
    heap_caps_free(s_nano_arena);
    heap_caps_free(s_model_blob);
    heap_caps_free(s_front_blob);
    s_nano_arena = NULL;
    s_model_blob = NULL;
    s_front_blob = NULL;
}

void sanotts_engine_voice_config_defaults(sanotts_engine_voice_config_t *config)
{
    if (config == NULL) return;
    *config = (sanotts_engine_voice_config_t) {
        .noise_scale = HEART_NOISE_SCALE,
        .duration_scale = HEART_LENGTH_SCALE,
        .sibilant_beta = HEART_SIBILANT_BETA,
        .word_boundary_scale = HEART_WORD_BOUNDARY_SCALE,
        .punctuation_scale = HEART_PUNCTUATION_SCALE,
    };
    const system_config_t *device_config = system_config_get();
    if (device_config != NULL) {
        config->noise_scale = device_config->tts.noise_scale;
        config->duration_scale = device_config->tts.duration_scale;
        config->sibilant_beta = device_config->tts.sibilant_beta;
        config->word_boundary_scale = device_config->tts.word_boundary_scale;
        config->punctuation_scale = device_config->tts.punctuation_scale;
    }
}

esp_err_t sanotts_engine_synthesize_configured(
    const char *text, int16_t *pcm, size_t capacity, size_t *count,
    sanotts_engine_stats_t *stats, sanotts_engine_cancel_cb_t cancel_cb,
    void *cancel_context, const sanotts_engine_voice_config_t *voice_config)
{
    if (s_nano_arena == NULL || text == NULL || pcm == NULL ||
        capacity == 0 || count == NULL || voice_config == NULL)
        return ESP_ERR_INVALID_STATE;
    if (!(voice_config->noise_scale > 0.0f) ||
        !(voice_config->duration_scale > 0.0f) ||
        voice_config->sibilant_beta < 0.0f ||
        !(voice_config->word_boundary_scale > 0.0f) ||
        !(voice_config->punctuation_scale > 0.0f))
        return ESP_ERR_INVALID_ARG;

    char normalized[NORMALIZED_TEXT_MAX] = {0};
    ESP_RETURN_ON_ERROR(
        normalize_radio_text(text, normalized, sizeof(normalized)),
        TAG, "normalized TTS text is too long");
    if (strcmp(text, normalized) != 0)
        ESP_LOGD(TAG, "TTS normalized: '%s' -> '%s'", text, normalized);

    s_cancel_cb = cancel_cb;
    s_cancel_context = cancel_context;
    sink_t sink = {.pcm = pcm, .cap = capacity};
    sanotts_engine_stats_t total_stats = {0};
    size_t text_length = strlen(normalized);
    size_t segment_start = 0;
    esp_err_t result_code = ESP_OK;

    while (segment_start < text_length) {
        while (segment_start < text_length &&
               isspace((unsigned char)normalized[segment_start]))
            segment_start++;
        if (segment_start >= text_length) break;

        size_t best_end = 0;
        int best_id_count = 0;
        int32_t best_ids[MAX_IDS];
        char segment[NORMALIZED_TEXT_MAX];
        for (size_t end = segment_start + 1U; end <= text_length; end++) {
            if (end < text_length &&
                !isspace((unsigned char)normalized[end])) continue;
            size_t segment_length = end - segment_start;
            if (segment_length >= sizeof(segment)) break;
            memcpy(segment, normalized + segment_start, segment_length);
            segment[segment_length] = '\0';
            int32_t ids[MAX_IDS];
            int id_count = nano_lex_g2p_text_to_ids(segment, ids, MAX_IDS);
            if (id_count < 0 || id_count > MAX_IDS_PER_PASS) {
                if (best_end != 0U) break;
                if (id_count < 0) {
                    ESP_LOGE(TAG, "G2P failed: %s (%d)",
                             nano_lex_g2p_strerror(id_count), id_count);
                    result_code = ESP_ERR_INVALID_ARG;
                    goto synthesis_done;
                }
            }
            best_end = end;
            best_id_count = id_count;
            memcpy(best_ids, ids, (size_t)id_count * sizeof(ids[0]));
            if (id_count > MAX_IDS_PER_PASS) break;
        }
        if (best_end == 0U || best_id_count <= 0) {
            result_code = ESP_ERR_INVALID_ARG;
            goto synthesis_done;
        }

        size_t segment_length = best_end - segment_start;
        memcpy(segment, normalized + segment_start, segment_length);
        segment[segment_length] = '\0';
        nano_lex_g2p_stats_t g2p_stats = {0};
        (void)nano_lex_g2p_text_to_ids(segment, best_ids, MAX_IDS);
        nano_lex_g2p_get_stats(&g2p_stats);
        if (g2p_stats.spelled_words != 0U) {
            ESP_LOGW(TAG, "G2P spelled %u unsupported word(s) in: \"%s\"",
                     (unsigned)g2p_stats.spelled_words, segment);
        }
        if (g2p_stats.oov_words != 0U) {
            ESP_LOGW(TAG, "G2P omitted %u unsupported word(s) from: \"%s\"",
                     (unsigned)g2p_stats.oov_words, segment);
        }

        uint64_t noise_seed = 0;
        if (snt_nano_sha256_seed(segment, &noise_seed) != 0) {
            result_code = ESP_FAIL;
            goto synthesis_done;
        }
        snt_nano_config config = {
            .front_blob = s_front_blob,
            .dec_blob = s_model_blob,
            .arena = s_nano_arena,
            .arena_size = NANO_ARENA_BYTES,
            .noise_seed = noise_seed,
            .noise_scale = voice_config->noise_scale,
            .sibilant_beta = voice_config->sibilant_beta,
            .length_scale = voice_config->duration_scale,
            .word_boundary_scale = voice_config->word_boundary_scale,
            .punctuation_scale = voice_config->punctuation_scale,
        };
        snt_nano_stats nano_stats = {0};
#ifdef SNT_NANO_PROF
        snt_nano_prof_reset();
        snt_par_stats_reset();
        snt_nano_prof_set(1);
#endif
        size_t segment_offset = sink.used;
        int result = snt_nano_synthesize(
            &config, best_ids, best_id_count, pcm_cb, &sink, &nano_stats);
#ifdef SNT_NANO_PROF
        snt_nano_prof_set(0);
        if (result == 0 && nano_stats.samples > 0)
            snt_nano_prof_report(nano_stats.frames,
                                 (double)nano_stats.samples / 24000.0);
        if (result == 0) snt_par_stats_report();
#endif
        if (result != 0 || sink.overflow) {
            result_code = sink.overflow ? ESP_ERR_INVALID_SIZE :
                          (cancelled() ? ESP_ERR_INVALID_STATE : ESP_FAIL);
            goto synthesis_done;
        }
        join_synthesized_segment(
            &sink, segment_offset, segment_offset == 0U,
            segment_has_terminal_pause(segment, segment_length));
        total_stats.phoneme_ids += best_id_count;
        total_stats.frames += nano_stats.frames;
        total_stats.samples = (int)sink.used;
        total_stats.elapsed_us += nano_stats.elapsed_us;
        if (nano_stats.arena_peak > total_stats.arena_peak)
            total_stats.arena_peak = nano_stats.arena_peak;
        segment_start = best_end;
    }

synthesis_done:
    s_cancel_cb = NULL;
    s_cancel_context = NULL;
    if (result_code != ESP_OK) return result_code;
    *count = sink.used;
    if (stats != NULL) *stats = total_stats;
    return ESP_OK;
}

esp_err_t sanotts_engine_synthesize(const char *text, int16_t *pcm,
                                    size_t capacity, size_t *count,
                                    sanotts_engine_stats_t *stats,
                                    sanotts_engine_cancel_cb_t cancel_cb,
                                    void *cancel_context)
{
    sanotts_engine_voice_config_t config;
    sanotts_engine_voice_config_defaults(&config);
    return sanotts_engine_synthesize_configured(
        text, pcm, capacity, count, stats, cancel_cb, cancel_context, &config);
}
