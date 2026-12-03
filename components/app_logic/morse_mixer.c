#include "morse_mixer.h"

#include "board_support.h"
#include <math.h>
#include <string.h>

#define MIXER_RATE_HZ BOARD_AUDIO_SAMPLE_RATE_HZ
#define MIXER_TONE_BIT 0x80000000U
#define MIXER_FRAMES_MASK 0x7fffffffU
#define MIXER_UNITY_Q15 32768
/* Keying edges of the simulated stations: 5 ms, like a clean transmitter. */
#define MIXER_EDGE_FRAMES ((MIXER_RATE_HZ * 5U) / 1000U)
/* Mute quickly on key-down (1 ms) and recover gently (5 ms), without clicks. */
#define MIXER_MUTE_FRAMES ((MIXER_RATE_HZ * 1U) / 1000U)
#define MIXER_UNMUTE_FRAMES ((MIXER_RATE_HZ * 5U) / 1000U)
#define MIXER_TWO_PI 6.28318530717958647692

static uint32_t pitch_increment(uint16_t pitch_hz)
{
    if (pitch_hz < 100U) {
        pitch_hz = 100U;
    } else if (pitch_hz > 2000U) {
        pitch_hz = 2000U;
    }
    return (uint32_t)(((uint64_t)pitch_hz << 32) / MIXER_RATE_HZ);
}

static int32_t voice_amplitude(int32_t reference_peak, uint16_t level_permille)
{
    if (level_permille > 1000U) {
        level_permille = 1000U;
    }
    return (int32_t)(((int64_t)reference_peak * level_permille) / 1000);
}

static int32_t soft_limit(int32_t sample)
{
    const int32_t limit = 30000;
    if (sample > limit) {
        sample = limit + ((sample - limit) / 4);
    } else if (sample < -limit) {
        sample = -limit + ((sample + limit) / 4);
    }
    if (sample > 32767) {
        return 32767;
    }
    if (sample < -32767) {
        return -32767;
    }
    return sample;
}

void morse_mixer_init(morse_mixer_t *mixer, uint32_t seed)
{
    if (mixer == NULL) {
        return;
    }
    memset(mixer, 0, sizeof(*mixer));
    for (uint32_t i = 0; i <= MORSE_MIXER_SINE_SIZE; i++) {
        double value = sin(MIXER_TWO_PI * (double)i / MORSE_MIXER_SINE_SIZE);
        mixer->sine[i] = (int16_t)lround(value * 32767.0);
    }
    for (uint32_t i = 0; i < MORSE_MIXER_MAX_VOICES; i++) {
        /* Distinct, non-zero seeds give every voice its own fading. */
        morse_qsb_init(&mixer->voices[i].qsb,
                       seed ^ (0x9e3779b9U * (i + 1U)));
    }
    mixer->receive_gain_q15 = MIXER_UNITY_Q15;
}

void morse_mixer_set_reference(morse_mixer_t *mixer, int32_t peak)
{
    if (mixer == NULL || peak == mixer->reference_peak) {
        return;
    }
    if (peak < 0) {
        peak = 0;
    } else if (peak > 32767) {
        peak = 32767;
    }
    mixer->reference_peak = peak;
    for (uint32_t i = 0; i < MORSE_MIXER_MAX_VOICES; i++) {
        morse_mixer_voice_t *voice = &mixer->voices[i];
        voice->amplitude = voice_amplitude(peak, voice->config.level_permille);
    }
}

void morse_mixer_configure_voice(morse_mixer_t *mixer, uint8_t index,
                                 const morse_mixer_voice_config_t *config)
{
    if (mixer == NULL || config == NULL || index >= MORSE_MIXER_MAX_VOICES) {
        return;
    }
    morse_mixer_voice_t *voice = &mixer->voices[index];
    voice->config = *config;
    if (voice->config.qsb_depth > 100U) {
        voice->config.qsb_depth = 100U;
    }
    if (voice->config.qsb_rate > 100U) {
        voice->config.qsb_rate = 100U;
    }
    voice->phase_inc = config->pitch_hz == 0U ? 0U :
                       pitch_increment(config->pitch_hz);
    voice->amplitude = voice_amplitude(mixer->reference_peak,
                                       config->level_permille);
}

bool morse_mixer_key_voice(morse_mixer_t *mixer, uint8_t index, bool tone,
                           uint32_t frames)
{
    if (mixer == NULL || index >= MORSE_MIXER_MAX_VOICES) {
        return false;
    }
    morse_mixer_voice_t *voice = &mixer->voices[index];
    if (voice->count >= MORSE_MIXER_MAX_SEGMENTS) {
        return false;
    }
    if (frames == 0U) {
        return true;
    }
    if (frames > MIXER_FRAMES_MASK) {
        frames = MIXER_FRAMES_MASK;
    }
    uint8_t tail = (uint8_t)((voice->head + voice->count) %
                             MORSE_MIXER_MAX_SEGMENTS);
    voice->segments[tail] = frames | (tone ? MIXER_TONE_BIT : 0U);
    voice->count++;
    return true;
}

void morse_mixer_silence_voice(morse_mixer_t *mixer, uint8_t index)
{
    if (mixer == NULL || index >= MORSE_MIXER_MAX_VOICES) {
        return;
    }
    morse_mixer_voice_t *voice = &mixer->voices[index];
    voice->count = 0U;
    voice->head = 0U;
    voice->remaining = 0U;
    voice->tone = false;
    voice->gated = false;
}

void morse_mixer_gate_voice(morse_mixer_t *mixer, uint8_t index, bool on)
{
    if (mixer == NULL || index >= MORSE_MIXER_MAX_VOICES) {
        return;
    }
    morse_mixer_silence_voice(mixer, index);
    mixer->voices[index].gated = on;
}

void morse_mixer_silence_all(morse_mixer_t *mixer)
{
    for (uint8_t i = 0; i < MORSE_MIXER_MAX_VOICES; i++) {
        morse_mixer_silence_voice(mixer, i);
    }
}

void morse_mixer_set_break_in(morse_mixer_t *mixer, bool enabled,
                              uint32_t hang_frames)
{
    if (mixer == NULL) {
        return;
    }
    mixer->break_in = enabled;
    mixer->hang_frames = hang_frames;
    if (!enabled) {
        mixer->hang_left = 0U;
    }
}

uint8_t morse_mixer_busy_mask(const morse_mixer_t *mixer)
{
    uint8_t mask = 0U;
    if (mixer == NULL) {
        return mask;
    }
    for (uint32_t i = 0; i < MORSE_MIXER_MAX_VOICES; i++) {
        const morse_mixer_voice_t *voice = &mixer->voices[i];
        if (voice->gated || voice->count > 0U || voice->remaining > 0U ||
            voice->envelope > 0U) {
            mask |= (uint8_t)(1U << i);
        }
    }
    return mask;
}

bool morse_mixer_engaged(const morse_mixer_t *mixer)
{
    return mixer != NULL &&
           (mixer->break_in || mixer->receive_gain_q15 != MIXER_UNITY_Q15 ||
            morse_mixer_busy_mask(mixer) != 0U);
}

static int32_t sine_at(const morse_mixer_t *mixer, uint32_t phase)
{
    uint32_t index = phase >> 24;
    int32_t fraction = (int32_t)((phase >> 16) & 0xffU);
    int32_t a = mixer->sine[index];
    int32_t b = mixer->sine[index + 1U];
    return a + (((b - a) * fraction) >> 8);
}

static int32_t render_voice(morse_mixer_t *mixer, morse_mixer_voice_t *voice)
{
    if (voice->gated) {
        voice->tone = true;
    } else if (voice->remaining == 0U) {
        if (voice->count > 0U) {
            uint32_t segment = voice->segments[voice->head];
            voice->head = (uint8_t)((voice->head + 1U) % MORSE_MIXER_MAX_SEGMENTS);
            voice->count--;
            voice->tone = (segment & MIXER_TONE_BIT) != 0U;
            voice->remaining = segment & MIXER_FRAMES_MASK;
        } else {
            voice->tone = false;
        }
    }
    bool keyed = voice->gated || (voice->tone && voice->remaining > 0U);
    if (voice->remaining > 0U) {
        voice->remaining--;
    }

    const uint32_t step = 65535U / MIXER_EDGE_FRAMES;
    if (keyed) {
        voice->envelope = voice->envelope > 65535U - step ?
                          65535U : voice->envelope + step;
    } else {
        voice->envelope = voice->envelope < step ? 0U : voice->envelope - step;
    }

    /* Fading runs on simulated time, whether or not the voice is keyed. */
    int32_t fade_q15 = morse_qsb_render_gain_shaped(
        &voice->qsb, voice->config.qsb_depth, voice->config.qsb_rate);
    uint32_t phase = voice->phase;
    voice->phase += voice->phase_inc;
    if (voice->envelope == 0U) {
        return 0;
    }

    uint32_t shaped = (voice->envelope * voice->envelope) >> 16;
    int32_t gain_q15 = (int32_t)((shaped * (uint32_t)fade_q15) >> 16);
    int32_t wave = sine_at(mixer, phase);
    if (voice->config.tone_style == 1U) {
        wave = (wave * 420 + sine_at(mixer, phase * 2U) * 600 +
                sine_at(mixer, phase * 3U) * 170 +
                sine_at(mixer, phase * 4U) * 110 +
                sine_at(mixer, phase * 6U) * 50) / 1024;
    }
    int32_t tone = (wave * voice->amplitude) >> 15;
    return (tone * gain_q15) >> 15;
}

int32_t morse_mixer_mix_sample(morse_mixer_t *mixer, int32_t sidetone,
                               int32_t interference, bool learner_key_down)
{
    int32_t receive = interference;
    for (uint32_t i = 0; i < MORSE_MIXER_MAX_VOICES; i++) {
        morse_mixer_voice_t *voice = &mixer->voices[i];
        if (voice->phase_inc != 0U) {
            receive += render_voice(mixer, voice);
        }
    }

    bool muted = false;
    if (mixer->break_in) {
        if (learner_key_down) {
            mixer->hang_left = mixer->hang_frames;
            muted = true;
        } else if (mixer->hang_left > 0U) {
            mixer->hang_left--;
            muted = true;
        }
    }
    if (muted) {
        int32_t step = MIXER_UNITY_Q15 / (int32_t)MIXER_MUTE_FRAMES;
        mixer->receive_gain_q15 = mixer->receive_gain_q15 > step ?
                                  mixer->receive_gain_q15 - step : 0;
    } else if (mixer->receive_gain_q15 < MIXER_UNITY_Q15) {
        int32_t step = MIXER_UNITY_Q15 / (int32_t)MIXER_UNMUTE_FRAMES;
        mixer->receive_gain_q15 =
            mixer->receive_gain_q15 > MIXER_UNITY_Q15 - step ?
            MIXER_UNITY_Q15 : mixer->receive_gain_q15 + step;
    }

    receive = (int32_t)(((int64_t)receive * mixer->receive_gain_q15) >> 15);
    return soft_limit(sidetone + receive);
}

void morse_mixer_render_block(morse_mixer_t *mixer, const int32_t *sidetone,
                              const int32_t *interference,
                              const uint8_t *learner_key_down,
                              int32_t *out, size_t frames)
{
    if (mixer == NULL || sidetone == NULL || out == NULL) {
        return;
    }
    for (size_t i = 0; i < frames; i++) {
        out[i] = morse_mixer_mix_sample(
            mixer, sidetone[i], interference != NULL ? interference[i] : 0,
            learner_key_down != NULL && learner_key_down[i] != 0U);
    }
}
