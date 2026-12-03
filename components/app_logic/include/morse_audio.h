#pragma once

#include "app_sidetone_presets.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Starts the single PCM-renderer task. Setters publish state for that task;
// they must not be changed to write the I2S device directly.
esp_err_t morse_audio_start(void);
void morse_audio_set_gate(bool on);
void morse_audio_set_qsb(bool enabled, uint8_t intensity);
void morse_audio_set_qrn(bool enabled, uint8_t intensity);
esp_err_t morse_audio_prepare_qrm_session(void);
void morse_audio_set_qrm(bool enabled, uint8_t intensity);
void morse_audio_stop_qrm_session(void);
// Requests an immediate renderer stop. A timeout only releases the caller;
// the renderer may still be using its completion object after this returns.
esp_err_t morse_audio_abort(void);
void morse_audio_set_frequency(uint16_t frequency_hz);
// Computer Link session overlays (#100, D61/D62). The pitch overlay sounds
// instead of the configured pitch until cleared with 0; the configured pitch
// and the saved settings are unchanged. Muted silences live keying only (the
// key still drives semi break-in); played sequences and speech are unaffected.
void morse_audio_set_frequency_overlay(uint16_t frequency_hz);
void morse_audio_set_sidetone_muted(bool muted);
void morse_audio_apply_sidetone_preset(const app_sidetone_preset_t *preset);
// Applies only to generated wanted Morse. QRN/QRM use their Advanced Features
// levels; speech and startup audio use their own/device-wide volume paths.
void morse_audio_set_sidetone_volume(uint8_t percent);
void morse_audio_set_speech_volume(uint8_t percent);
esp_err_t morse_audio_set_output_volume(uint8_t percent);
// Blocking task-context APIs: return when the renderer finishes or the
// bounded wait expires. They must not be called from the audio task itself.
esp_err_t morse_audio_play_tone_ms(uint32_t duration_ms);
esp_err_t morse_audio_play_silence_ms(uint32_t duration_ms);
// Synchronously streams borrowed 16 kHz mono PCM through the sole 48 kHz
// stereo renderer. The sample buffer must remain valid until this returns.
// Conditions the mutable mono utterance in place, then plays it at 48 kHz.
esp_err_t morse_audio_play_pcm_16k(int16_t *samples, size_t sample_count);
// Plays borrowed 24 kHz mono PCM through the 48 kHz renderer using exact 2x
// linear interpolation and the common click-suppressing edge fade.
esp_err_t morse_audio_play_pcm_24k(const int16_t *samples, size_t sample_count);
esp_err_t morse_audio_play_speech_pcm_24k(const int16_t *samples, size_t sample_count);
// Plays the common game result cue at device volume: a rising two-note chime
// for success, or a gentle falling triangle-wave glide for an error.
esp_err_t morse_audio_play_game_feedback(bool correct);
// Plays the restrained glass-like cue used before Receive Words advances to
// the next entry. Uses device volume and is independent of speech/sidetone.
esp_err_t morse_audio_play_next_cue(void);
// Plays one embedded Soft Horizon Rising note (index 0..4) at device volume.
// Uses the renderer queue; independent of sidetone presets and interference.
esp_err_t morse_audio_play_startup_note(uint8_t note_index);

typedef struct {
    bool tone;
    uint32_t duration_ms;
} morse_audio_sequence_segment_t;

// Copies descriptors into the command queue; the caller may reuse the array
// after this function returns.
esp_err_t morse_audio_play_sequence(const morse_audio_sequence_segment_t *segments,
                                    size_t segment_count);
bool morse_audio_ready(void);

/*
 * Simulated received stations (QSO Practice, QG-74/QG-75). Up to four keyed
 * voices are mixed with QRN/QRM and the learner's sidetone by the same
 * renderer. These calls never block: they queue a command for the audio task
 * and return ESP_ERR_TIMEOUT when its mixer queue is full. While no voice
 * sounds and break-in is off, the renderer output is unchanged.
 */
#define MORSE_AUDIO_MAX_VOICES 4U
#define MORSE_AUDIO_VOICE_MAX_SEGMENTS 16U

typedef struct {
    uint16_t pitch_hz;        // 100..2000; 0 leaves the voice unused
    uint16_t level_permille;  // 1000 = sidetone level, under Morse volume
    uint8_t qsb_depth;        // 0..100; 0 = no fading
    uint8_t qsb_rate;         // 0..100
    uint8_t tone_style;       // 0 clean sine, 1 Ten-Tec-like harmonic tone
} morse_audio_voice_config_t;

esp_err_t morse_audio_voice_configure(uint8_t voice,
                                      const morse_audio_voice_config_t *config);
// Appends keying segments to the voice's timeline. Segments play back to back
// with sample accuracy; a voice holds at most 64 pending segments.
esp_err_t morse_audio_voice_key(uint8_t voice,
                                const morse_audio_sequence_segment_t *segments,
                                size_t segment_count);
// Live gate (Computer Link room audio, D63): on drops the voice's pending
// keying and sounds it until off, with the timeline's click-free edges.
esp_err_t morse_audio_voice_gate(uint8_t voice, bool on);
// Drops every voice's pending keying; sounding elements decay without clicks.
// morse_audio_abort() does the same.
esp_err_t morse_audio_voices_silence(void);
// Semi break-in: received voices, QRN and QRM are muted from the learner's
// key-down until 7 dits at learner_wpm after the last key-up. Sidetone stays.
// The owning mode must turn it off when it ends.
esp_err_t morse_audio_set_break_in(bool enabled, uint8_t learner_wpm);
// Bit n set while voice n has queued, keyed or decaying audio.
uint8_t morse_audio_voices_busy_mask(void);

/*
 * Renderer load, measured on every 2 ms block from the start of synthesis to
 * the hand-off to board audio (development measurement, #87). Times are in
 * microseconds; typical is the median.
 */
typedef struct {
    uint32_t blocks;
    uint32_t worst_us;
    uint32_t typical_us;
    uint32_t p99_us;
    uint32_t mean_us;
    uint32_t over_budget;       // blocks whose render took longer than 2 ms
    uint32_t underruns;         // board playback underruns in the window
    bool underruns_supported;
    uint32_t dropped_segments;  // voice segments lost to a full timeline
} morse_audio_render_stats_t;

// Copies the statistics since the last reset; reset starts a new window.
void morse_audio_get_render_stats(morse_audio_render_stats_t *out, bool reset);

#ifdef __cplusplus
}
#endif
