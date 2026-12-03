#pragma once

#include "qso_call_areas.h"
#include "qso_game_settings.h" /* qso_game_role_t, the Setup role (QG-2) */
#include "sender_profile.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * QSO Practice engine (work/ideas/online-qso/spec.md, section 4).
 *
 * Owns one game session: the protocol state of the learner's role, the
 * simulated stations and their transmissions, the semantic reading of the
 * learner's overs, the memory keyer, coaching, score and log. Pure C with no
 * RTOS, LVGL or audio dependency: time, the random seed, the UTC clock and the
 * audio sink are injected, so the engine compiles on the host and a seeded
 * session replays exactly.
 *
 * The caller feeds learner input in time order (decoded text, key edges,
 * memory-keyer presses and completions) and calls qso_engine_tick() often
 * (every 10-20 ms); every call takes the current monotonic time in ms. The
 * engine is not thread-safe: one owner serializes all calls.
 *
 * Profile and role logic is table- and hook-driven inside qso_engine.c; V1
 * runs the POTA profile. Activator mode runs a pileup of up to Active Callers
 * callers; Hunter mode has one bot activator at a time with Active Callers - 1
 * competing hunters and advances 3 s after each Contact (NEXT IN 3, 2, 1).
 * Each move to a next activator (countdown or NEXT) plays the sink's cue and
 * shows GET READY! for 1.5 s before the new activator is heard (D33).
 * At most QSO_ENGINE_MAX_VOICES stations transmit at once; a voice index is
 * lent to a station for one transmission, and begin() reconfigures it.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define QSO_ENGINE_MAX_STATIONS 8U
#define QSO_ENGINE_MAX_VOICES 4U
#define QSO_ENGINE_LOG_CAPACITY 100U
#define QSO_ENGINE_MESSAGE_LEN 32U
#define QSO_ENGINE_TITLE_LEN 24U
#define QSO_ENGINE_KEYER_LEN 8U
#define QSO_ENGINE_SENDING_LEN 160U
#define QSO_ENGINE_MEMORY_LEN 48U
#define QSO_ENGINE_TX_TEXT_LEN 96U
#define QSO_ENGINE_RST_LEN 4U
#define QSO_ENGINE_COMMENT_LEN 40U
#define QSO_ENGINE_ACTIVATION_GOAL 10U
#define QSO_ENGINE_NAME_LEN 11U

typedef enum {
    QSO_STAGE_SETUP = 0,  /* purple */
    QSO_STAGE_SEND,       /* purple */
    QSO_STAGE_COPY,       /* teal */
} qso_stage_t;

/* Setup values (QG-2), the learner's station details and the seed. */
typedef struct {
    qso_game_role_t role;
    char learner_call[QSO_CALLSIGN_LEN];  /* empty when not set */
    char learner_name[QSO_ENGINE_NAME_LEN]; /* personalized first name, or empty */
    char learner_state[QSO_STATE_LEN];    /* empty when not set */
    uint8_t learner_wpm;                  /* char_wpm */
    uint8_t min_wpm;
    uint8_t max_wpm;
    uint8_t active_callers;               /* 1-8 */
    bool qsb;
    uint16_t sidetone_hz;
    uint32_t seed;
} qso_engine_config_t;

/* One keying segment of a simulated station: tone on or off. */
typedef struct {
    bool tone;
    uint16_t duration_ms;
} qso_segment_t;

/* A simulated voice: what the mixer needs to play one station. */
typedef struct {
    uint16_t pitch_hz;
    uint16_t level_permille;
    uint8_t qsb_depth;
    uint8_t qsb_rate;
    uint8_t tone_style;
    uint8_t key_type;
} qso_voice_t;

typedef enum {
    QSO_TONE_CLEAN = 0,
    QSO_TONE_TEN_TEC,
} qso_tone_style_t;

/* Reported once when a station starts a transmission (tests and logs). */
typedef struct {
    uint8_t voice;
    const char *callsign;
    const char *text;
    uint8_t wpm;
    uint32_t start_ms;
    uint32_t end_ms;
    /* text as keyed: equal to text, or with one human error (QG-72): "~X" is
     * a botched X, "^" the correction signal before the word is sent again. */
    const char *keyed;
} qso_transmission_t;

typedef struct {
    /* A transmission begins on a voice: configure it, then keying follows. */
    void (*begin)(void *ctx, const qso_transmission_t *tx, const qso_voice_t *voice);
    /* Keying segments in playback order, fed shortly ahead of time. */
    void (*key)(void *ctx, uint8_t voice, const qso_segment_t *segments, size_t count);
    /* Drop all pending keying (session end). */
    void (*silence)(void *ctx);
    /* Play the between-rounds chime (D33): Hunter mode, on the move to the
     * next activator. May be NULL. */
    void (*cue)(void *ctx);
    void *ctx;
} qso_audio_sink_t;

/* UTC minutes of the day for the log; false while the clock is not set. */
typedef bool (*qso_utc_fn)(void *ctx, uint16_t *out_minutes);

typedef struct {
    int16_t utc_minutes;                  /* -1: clock not set (##:##) */
    char callsign[QSO_CALLSIGN_LEN];
    char rst_sent[QSO_ENGINE_RST_LEN];    /* expanded, "" on Incomplete */
    char rst_received[QSO_ENGINE_RST_LEN];
    uint8_t wpm;
    bool incomplete;
    bool duplicate;
    bool p2p;
    char park[QSO_PARK_LEN];              /* P2P park, or the activator's in Hunter mode */
    char state[QSO_STATE_LEN];            /* the other station's state as it sent it (D38), "" before its exchange */
} qso_log_row_t;

/* What the Game screen shows (QG-10..QG-15). */
typedef struct {
    char title[QSO_ENGINE_TITLE_LEN];
    qso_stage_t stage;
    char message[QSO_ENGINE_MESSAGE_LEN];
    char keyer[QSO_ENGINE_KEYER_LEN];
    char sending[QSO_ENGINE_SENDING_LEN]; /* bounded learner-sending history */
    uint16_t score;
    bool activation_complete;             /* success color from the 10th Contact */
    bool ended;                           /* double QRT: return to Setup */
    uint16_t log_count;                   /* rows held, at most the capacity */
    uint32_t log_total;                   /* rows ever added this session */
} qso_engine_view_t;

/* What the memory keyer must do after a press (QG-20..QG-22). */
typedef enum {
    QSO_MEMORY_NONE = 0,  /* ignored, no callsign, or Hunter NEXT: nothing is sent */
    QSO_MEMORY_SEND,      /* key text at the learner's speed */
    QSO_MEMORY_CANCEL,    /* stop the transmission in progress */
} qso_memory_action_kind_t;

typedef struct {
    qso_memory_action_kind_t kind;
    char text[QSO_ENGINE_MEMORY_LEN];
} qso_memory_action_t;

typedef struct qso_engine qso_engine_t;

/* Size of the opaque engine, for static or PSRAM allocation. */
size_t qso_engine_size(void);

/* Starts a session (QG-5). The sink and clock may have NULL members. */
void qso_engine_init(qso_engine_t *engine, const qso_engine_config_t *config,
                     const qso_audio_sink_t *sink, qso_utc_fn utc, void *utc_ctx,
                     uint32_t now_ms);

/* The learner's speed changed on the title bar (QG-11). */
void qso_engine_set_learner_wpm(qso_engine_t *engine, uint8_t wpm);

/* Active Callers changed in the Wrench panel (QG-92): a higher count applies
 * from the next refill or round; a lower one also clears the waiting callers
 * (Activator) or competing hunters (Hunter) at once. */
void qso_engine_set_active_callers(qso_engine_t *engine, uint8_t callers);

/* The session freezes at now_ms (QG-90, QG-91): each station's keying stops
 * at once (sink silence) and, when the engine is ticked again from the same
 * engine time, resends the word it was in from that word's start. The
 * caller stops ticking while frozen, so the engine clock does not advance. */
void qso_engine_pause(qso_engine_t *engine, uint32_t now_ms);

/* A decoded character ("A", "<BK>", "?") or a word space (" "). from_memory
 * marks text the memory keyer produced. */
void qso_engine_learner_text(qso_engine_t *engine, const char *text,
                             bool from_memory, uint32_t now_ms);

/* A filtered key edge of the learner's paddle/key or of the memory keyer. */
void qso_engine_learner_key(qso_engine_t *engine, bool down, bool from_memory,
                            uint32_t now_ms);

/* True for a decoded pattern of 6 or more dits: the error signal (QG-32). */
bool qso_engine_is_error_signal(const char *pattern);

/* The 6+ dit error signal: erase the learner's previous word (QG-32). */
void qso_engine_learner_erase_word(qso_engine_t *engine, uint32_t now_ms);

/* The memory button was pressed. In Hunter mode it is NEXT (QG-24): it logs
 * an open Attempt as Incomplete, tunes to a new activator and park, and
 * returns QSO_MEMORY_NONE; a key held down or GET READY! ignores it. */
qso_memory_action_t qso_engine_memory_press(qso_engine_t *engine, uint32_t now_ms);

/* The memory transmission ended: completed in full, or cancelled by a press
 * or a key-down (its text is then discarded from the over, QG-23). */
void qso_engine_memory_finished(qso_engine_t *engine, bool completed, uint32_t now_ms);

/* Advances simulated time: schedules, timeouts and audio feeding. */
void qso_engine_tick(qso_engine_t *engine, uint32_t now_ms);

void qso_engine_get_view(const qso_engine_t *engine, qso_engine_view_t *out);

/* Log rows newest first; index 0 is the newest. False past the end. */
bool qso_engine_log_row(const qso_engine_t *engine, size_t index, qso_log_row_t *out);

/* Display text of a log row (QG-15): "HH:MM" or "##:##", RST and comment. */
void qso_engine_format_time(const qso_log_row_t *row, char out[6]);
void qso_engine_format_comment(const qso_log_row_t *row, char out[QSO_ENGINE_COMMENT_LEN]);

/* Expands cut numbers of a report: "5NN" -> "599". False when text is not a
 * report. */
bool qso_engine_expand_rst(const char *text, char out[QSO_ENGINE_RST_LEN]);

#ifdef __cplusplus
}
#endif
