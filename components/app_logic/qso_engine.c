#include "qso_engine.h"
#include "app_morse.h"
#include "qso_callsign.h"
#include "qso_phrasing.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/*
 * Structure, so later tickets extend rather than rewrite:
 *   - over assembly: learner text, key edges and memory text become overs
 *     (QG-30, QG-31, QG-23);
 *   - parser: an over becomes a semantic summary (QG-34), independent of role;
 *   - stations: each simulated station has a profile, a pending action and a
 *     rendered transmission fed to the audio sink ahead of time;
 *   - role handlers: the Activator and the Hunter each react to parsed overs
 *     and station events; in Hunter mode stations[HUNT_ACTIVATOR] is the bot
 *     activator and hunt_t holds its cycle;
 *   - coaching: a pure function of the protocol state, from the catalog.
 * Pileups: refill() and newcomers() size the pileup, callers call in rounds
 * (caller_may_call()), fragments and busts select callers (select_callers(),
 * identify()); competing hunters call in hunter_round_start() and the bot
 * activator chooses in hunter_pick(). P2P callers and Duplicates are planned
 * per caller in plan_special() from their own random stream, so they leave
 * every other seeded draw unchanged; p2p_stage_t drives the P2P sequence.
 */

enum {
    TICK_FEED_AHEAD_MS = 400,
    OVER_SILENCE_MS = 2000,       /* QG-30 */
    LISTEN_MS = 3000,             /* QG-50 */
    COMPLETE_MESSAGE_MS = 3000,   /* QG-14 */
    CALLER_GIVE_UP_MS = 30000,    /* QG-41 */
    /* Pileups (QG-51..QG-53). */
    /* D40: callers are patient. About 80 percent stay 2-5 minutes from
     * joining, the rest 40 s to 2 minutes, calling all the while. */
    CALLER_PATIENT_PERMILLE = 800,
    CALLER_PATIENT_MIN_MS = 120000,
    CALLER_PATIENT_MAX_MS = 300000,
    CALLER_IMPATIENT_MIN_MS = 40000,
    CALLER_IMPATIENT_MAX_MS = 120000,
    CALLER_LISTEN_MS = 2000,      /* it listens for an answer after a call */
    CALLER_BACKOFF_STEP_MS = 800, /* each unanswered call waits longer ... */
    CALLER_BACKOFF_STEPS = 4,     /* ... up to 4 steps, so it keeps calling */
    CALLER_UNRULY_PERCENT = 12,   /* "a few call out of turn" */
    CALLER_QUERY_PERCENT = 10,    /* quiet hunter checks activator-call? */
    NEWCOMER_TWO_PERCENT = 30,    /* QG-51: after the 1st Contact of a run ... */
    NEWCOMER_ONE_PERCENT = 60,
    NEWCOMER_TWO_DECAY = 5,       /* ... and less likely with each Contact */
    NEWCOMER_ONE_DECAY = 8,
    VOICE_TAIL_MS = 300,          /* a voice's queued audio may outlast its end */
    FRAGMENT_MIN = 2,
    FRAGMENT_MAX = 4,             /* <frag> in A5+ (coaching catalog) */
    MAX_SEGMENTS = 384,
    MAX_WORD_STARTS = 64,         /* words of one transmission a pause can rewind to */
    MAX_TOKENS = 24,
    MAX_SESSION_CALLS = 256,
    MIN_STATION_WPM = 12,
    QRS_STEP_WPM = 4,             /* QG-71; QRQ speeds up by the same step (D57) */
    QRQ_MAX_WPM = 40,
    /* D57: about 1 hunter in 10 calls in the full form (VA7DVO DE W7XYZ);
     * half of the Duplicates told QSO B4 accept it and leave, the rest
     * keep calling; about 1 caller in 7 asks for the activator's call
     * after a closing that did not carry it, and waits this long. */
    FULL_CALL_PERCENT = 10,
    DUPE_INSIST_PERCENT = 50,
    CALL_ASK_PERCENT = 15,
    CALL_ASK_WAIT_MS = 5000,
    KEYED_TEXT_LEN = QSO_ENGINE_TX_TEXT_LEN + QSO_CALLSIGN_LEN + 4,
    ERROR_SIGNAL_MIN_DITS = 6,     /* QG-32 */
    /* QG-72: one human error in about 1 Attempt in 3, weighted toward Novice
     * and Challenge: 0.70 x 26 % + 0.30 x 50 % = 33 %. */
    ERROR_PERCENT_AVERAGE = 26,
    ERROR_PERCENT_WEAK = 50,
    /* D44: about 1 station in 10 miskeys its own call: 3 errors in 10 are in
     * its own call (0.33 x 30 % = 10 %), the rest in its other words. */
    ERROR_OWN_CALL_SHARE_PERCENT = 30,
    ERROR_COURTESY_PASS_PERCENT = 50,
    CORRECTION_WITH_REPORT_PERCENT = 40,
    NOVICE_POOR_REPAIR_PERCENT = 60,
    HUNT_ACTIVATOR = 0,           /* the bot activator's station slot */
    HUNT_LISTEN_MS = 3500,        /* activator listens after an invitation */
    HUNT_REPORT_WAIT_MS = 6000,   /* silence before the activator asks AGN? */
    HUNT_MAX_QUERIES = 2,         /* unanswered AGN? before it moves on */
    HUNT_MAX_STATE_QUERIES = 2,   /* D35: then it closes on what it has */
    HUNT_COUNTDOWN_MS = 3000,     /* QG-24 */
    HUNT_GET_READY_MS = 1500,     /* H11: the chime, then a pause (D33) */
    HUNT_MISCOPY_PERCENT = 10,    /* H5: the bot activator mis-copies the call (D30) */
    HUNT_HEARD_RIVALS = 3,        /* QG-58: competing hunters heard at once */
    /* QG-58: the activator picks the learner out of an overlap with this
     * chance, on the first call to this activator and on later ones; strong
     * for 1-3 competing hunters, weak for 4-7. */
    HUNT_PICK_STRONG_FIRST = 55,
    HUNT_PICK_STRONG_LATER = 80,
    HUNT_PICK_WEAK_FIRST = 25,
    HUNT_PICK_WEAK_LATER = 35,
    HUNT_STRONG_MAX_RIVALS = 3,
    /* Signals (QG-73, QG-74): the report mix, and QSB mostly gentle. */
    SIGNAL_STRONG = 0,            /* 5NN */
    SIGNAL_MEDIUM = 1,            /* 55N */
    SIGNAL_FAINT = 2,             /* 33N */
    SIGNAL_STRONG_PERCENT = 70,
    SIGNAL_MEDIUM_PERCENT = 22,
    REPORT_RECIPROCAL_PERCENT = 50,
    QSB_GENTLE_PERCENT = 72,
    QSB_MODERATE_PERCENT = 18,
    /* QG-73: after 33N or a repeat request, slower, spaced out, the report
     * and state twice (D44: never three times). */
    WEAK_SENDING_PERCENT = 80,
    WEAK_SLOWER_MIN_WPM = 2,
    WEAK_SLOWER_MAX_WPM = 4,
    WEAK_SPACING_PERCENT = 175,   /* gap unit, in percent of the dit */
    EXTRA_PERMILLE = 125,         /* QG-73: about 1 Attempt in 8 */
    HUNT_WEAK_AGN_PERCENT = 50,   /* H8: a 33N activator asks for the report again */
    ACTIVATOR_PITCH_STEP_HZ = 150, /* D32 */
    /* QG-54: about 1 caller in 15 is P2P, and about 1 in 20 a Duplicate
     * once a few Contacts are in the log. */
    P2P_PERMILLE = 67,
    DUPE_PERMILLE = 50,
    DUPE_AFTER_CONTACTS = 3,
};

typedef enum {
    ACT_START = 0,   /* A1: frequency not yet checked */
    ACT_LISTEN,      /* A2: listening after QRL? */
    ACT_RUN,         /* A3..A12: calling CQ and working callers */
} activator_state_t;

typedef enum {
    TX_NONE = 0,
    TX_CALL,
    TX_EXCHANGE,
    TX_FINAL,
    TX_RST_QUERY,
    TX_STATE_QUERY,
    TX_CALL_QUERY,
    TX_REPEAT,
    /* Hunter mode: the bot activator's transmissions. */
    TX_HUNT_CQ,
    TX_HUNT_QRZ,
    TX_HUNT_OTHER_EXCHANGE,  /* to a hunter the learner cannot hear */
    TX_HUNT_OTHER_CLOSING,
    TX_HUNT_FRAGMENT,
    TX_HUNT_EXCHANGE,
    TX_HUNT_AGN,
    TX_HUNT_CLOSING,
    TX_CORRECTION,   /* a caller repeats its busted call (A8) */
    TX_HUNT_REPAIR,  /* the bot activator returns the corrected call (H5) */
    TX_QUERY,        /* a waiting hunter's activator-call? check */
    TX_REPORT_REPEAT,/* answers RST? with only its report twice */
    TX_STATE_REPEAT, /* the worked caller answers a state query (D35, A18) */
    TX_HUNT_STATE_QUERY, /* the bot activator asks for an unclear state (D35, H12) */
    TX_ACK,          /* D45: the worked caller acknowledges a report sent after its exchange */
    TX_CALL_CONFIRM, /* D45: RR to the learner's call check ("W7XYZ?") */
    TX_CALL_REPEAT,  /* D45: the worked caller resends its call (CALL?, AGN?) */
    TX_PARK_REPEAT,  /* D57: the bot activator answers PARK? or REF? */
    TX_CALL_ASK,     /* D57: a worked caller asks for the activator's call after TU */
    TX_THANKS,       /* D57: RR TU ES 73 to a repeated call or to QSL? */
} tx_kind_t;

/* A restrained extra of an Attempt (QG-73). */
typedef enum {
    EXTRA_NONE = 0,
    EXTRA_RR,
    EXTRA_GD,
    EXTRA_GL,
    EXTRA_FULL_CUT,   /* "599 5NN" */
    EXTRA_QUESTION,   /* a short optional question */
    EXTRA_KINDS,
} extra_t;

/* A busted call in the open Attempt (QG-40). */
typedef enum {
    BUST_NONE = 0,
    BUST_CORRECTING,  /* the correction is due or on the air (A8) */
    BUST_AWAIT_ACK,   /* the corrected complete call must come back (A9) */
} bust_state_t;

/* A P2P caller's sequence (QG-54): it calls P2P, the learner answers P2P, it
 * sends its call, report, location and park, the learner sends the normal
 * exchange, and the caller acknowledges before the closing. */
typedef enum {
    P2P_NONE = 0,     /* not a P2P caller */
    P2P_CALLING,      /* calling "P2P" (A13) */
    P2P_EXCHANGE,     /* its park exchange is due or on the air (A14) */
    P2P_AWAIT_REPORT, /* the learner's call and report are due (A7) */
    P2P_ACK,          /* its acknowledgement is due or on the air (A14) */
} p2p_stage_t;

/* The bot activator's cycle as the learner experiences it (coaching H1-H10). */
typedef enum {
    HUNT_BUSY = 0,     /* H1: before or during a CQ */
    HUNT_OTHER,        /* H4: working someone else */
    HUNT_LISTEN,       /* H2: invited (CQ, QRZ?, E E), listening */
    HUNT_FRAGMENT,     /* H3: returned a fragment of the learner's call */
    HUNT_EXCHANGE,     /* H6: returning the call with its report */
    HUNT_REPORT_DUE,   /* H7 */
    HUNT_AGN,          /* H8: asked for the report again */
    HUNT_CLOSING,      /* H9 */
    HUNT_COUNTDOWN,    /* H10: Contact counted */
    HUNT_BUST,         /* H5: returned a busted call */
    HUNT_GET_READY,    /* H11: moving to the next activator (D33) */
    HUNT_STATE_QUERY,  /* H12: asked for an unclear state again (D35) */
} hunt_state_t;

typedef enum {
    PHASE_FREE = 0,
    PHASE_CALLING,
    PHASE_WORKED,    /* identified by the learner: the Attempt is open */
    PHASE_LEAVING,   /* sending its final characters, then gone */
} station_phase_t;

typedef struct {
    station_phase_t phase;
    char call[QSO_CALLSIGN_LEN];
    char state[QSO_STATE_LEN];
    char report[QSO_ENGINE_RST_LEN];
    uint8_t signal;               /* SIGNAL_STRONG, _MEDIUM or _FAINT */
    bool repeat_asked;            /* AGN?: the next exchange or repeat is for a weak copy */
    uint8_t extra;                /* extra_t still to send this Attempt */
    bool hard_copy;               /* A11: its exchange was faint or garbled */
    bool agn_asked;               /* H8: a weak bot activator asked AGN? once */
    uint8_t clarification;        /* 0 none, 1 RST, 2 state, 3 activator call */
    bool clarification_asked;
    uint8_t wpm;
    uint8_t own_wpm;              /* its speed before any QRS (D44: a Duplicate keeps it) */
    uint8_t voice_index;
    sender_profile_t fist;
    qso_voice_t voice;
    uint8_t calls_made;
    tx_kind_t pending;
    uint32_t next_action_ms;
    bool transmitting;
    bool partial;                 /* joined mid-transmission at tune-in (QG-56) */
    tx_kind_t sending_kind;
    uint32_t tx_start_ms;
    uint32_t tx_end_ms;
    uint32_t fed_until_ms;
    uint16_t seg_count;
    uint16_t seg_fed;
    qso_segment_t segments[MAX_SEGMENTS];
    /* Index of each word's first segment, in order (QG-90: a pause rewinds
     * the word in progress to its start). */
    uint16_t word_starts[MAX_WORD_STARTS];
    uint8_t word_start_count;
    char tx_text[QSO_ENGINE_TX_TEXT_LEN];
    char last_text[QSO_ENGINE_TX_TEXT_LEN];
    bool exchange_done;
    bool report_sent;
    bool state_sent;
    bool call_confirmed;          /* D45: it confirmed a call check; the learner's report is due */
    uint32_t waiting_since_ms;
    bust_state_t bust;
    uint8_t corrections;          /* corrections sent this Attempt */
    bool error_planned;           /* QG-72: one human error this Attempt, still due */
    bool own_call_error;          /* D44: the error is in its own call ... */
    uint8_t error_at;             /* ... else on this eligible transmission (0-based)
                                   * or the next one with other words */
    uint8_t eligible_sent;        /* calls, exchanges and corrections sent */
    bool garble_call;             /* a poor repair: the call goes out botched */
    char keyed[KEYED_TEXT_LEN];
    /* Pileup behavior (QG-52, QG-53, QG-58). */
    uint32_t joined_ms;           /* D40: when it joined the pileup ... */
    uint32_t patience_ms;         /* ... and how long it stays */
    uint16_t backoff_ms;          /* its own pause before calling again */
    bool unruly;                  /* ignores back-off, calls out of turn once */
    bool out_of_turn_done;        /* its out-of-turn call in this Attempt */
    bool held;                    /* backed off: waits for the pileup to reopen */
    bool selected;                /* matched the learner's fragment; in Hunter
                                   * mode, a competing hunter in this round */
    bool called_round;            /* Hunter: called in the current round */
    uint16_t round_called;        /* Activator: the pileup round of its last call */
    bool prompt;                  /* invited (first call, reopen, fragment):
                                   * calls without waiting for its backoff */
    /* P2P (QG-54): its park, logged once it has been sent. */
    p2p_stage_t p2p;
    bool park_sent;
    char park[QSO_PARK_LEN];
    qso_style_t style;            /* its wording for its lifetime (D37) */
    bool uses_learner_name;
    bool omits_hand_back;
    bool omits_state;
    bool fb_strong;
    bool dupe_acked;              /* D57: its final accepts "QSO B4" */
} station_t;

/* The state words of one learner over (D35). */
typedef enum {
    STATE_NONE = 0,   /* no state sent */
    STATE_CLEAR,      /* one valid code, perhaps repeated */
    STATE_UNCLEAR,    /* conflicting or invalid codes, or a run-together repeat */
} state_copy_t;

/* Semantic summary of one learner over (QG-34). */
typedef struct {
    bool qrl;
    bool cq;
    bool qrz;
    bool closing;
    bool qrt;
    bool agn;
    bool qrs;
    bool qrq;                     /* D57: the station in the contact speeds up */
    bool p2p;
    bool has_rst;
    char rst[QSO_ENGINE_RST_LEN];
    bool state_query;             /* STATE?, ST?, QTH?, STATE AGN? (D35) */
    bool report_query;            /* RST?, UR RST?, PSE RST? */
    bool agn_word;                /* AGN? or AGN, not "?" alone (D45) */
    bool call_query;              /* CALL?, UR CALL?, CALL AGN?, UR CALL AGN? (D45) */
    bool park_query;              /* PARK?, REF?, PARK AGN?, UR PARK? (D57) */
    bool qsl_query;               /* QSL? (D57) */
    bool other_query;             /* another question word, such as NAME? (D57) */
    bool dupe;                    /* DUPE, QSO B4, WKD B4 (D57) */
    state_copy_t state_copy;
    char state[QSO_STATE_LEN];    /* the code when state_copy is STATE_CLEAR */
    char tokens[MAX_TOKENS][QSO_CALLSIGN_LEN];
    size_t token_count;
    bool hand_back;               /* ends with BK, <BK> or B K (D43) */
    bool standby;                 /* only a wait signal: AS, QRX or BT (D56) */
} parsed_over_t;

/* A station worked this session. D44: a Duplicate is the same operator
 * calling again, so it keeps its call, state, speed, fist, phrasing and
 * pitch; only its signal is drawn anew (propagation, antenna, amplifier). */
typedef struct {
    char call[QSO_CALLSIGN_LEN];
    char state[QSO_STATE_LEN];
    uint8_t wpm;
    sender_profile_t fist;
    qso_style_t style;
    uint16_t pitch_hz;
    bool uses_learner_name;
    bool omits_hand_back;
} contact_t;

/* Hunter mode: one bot activator at a time (QG-56, QG-57). */
typedef struct {
    hunt_state_t state;
    char call[QSO_CALLSIGN_LEN];        /* the call the activator returned */
    char sent[QSO_CALLSIGN_LEN];        /* the call the learner sent */
    char fragment[QSO_CALLSIGN_LEN];
    char other_call[QSO_CALLSIGN_LEN];  /* worked when the learner tuned in */
    char other_state[QSO_STATE_LEN];
    bool attempt_open;                  /* QG-41: from the returned call */
    bool invited;                       /* a complete CQ, QRZ? or E E was heard (H2) */
    uint8_t queries;                    /* unanswered repeats or AGN? */
    uint32_t listen_since_ms;
    uint32_t countdown_until_ms;
    uint32_t get_ready_until_ms;        /* H11: the new activator is heard after it */
    /* Competing hunters (QG-58). */
    int8_t rival;                       /* the hunter worked instead, or -1 */
    bool round_learner;                 /* the learner called in this round */
    uint8_t round_rivals;               /* competing hunters heard this round */
    uint8_t learner_calls;              /* the learner's calls to this activator */
    /* D35: the hunter's state as sent, echoed in the closing (D36). */
    char hunter_state[QSO_STATE_LEN];
    bool state_unclear;                 /* the last state copied was unclear */
    uint8_t state_queries;              /* state queries sent in this Attempt */
    bool report_held;                   /* D57: a report came with a question */
} hunt_t;

struct qso_engine {
    qso_engine_config_t cfg;
    qso_audio_sink_t sink;
    qso_utc_fn utc;
    void *utc_ctx;
    uint32_t rng_state;
    sender_rng_t rng;
    uint32_t now_ms;
    char park[QSO_PARK_LEN];

    activator_state_t state;
    uint32_t state_until_ms;
    hunt_t hunt;
    station_t stations[QSO_ENGINE_MAX_STATIONS];
    int8_t worked;                     /* station of the open Attempt, or -1 */
    int8_t last_caller;                /* D45: the caller heard calling last, or -1 */
    char learner_rst[QSO_ENGINE_RST_LEN];
    char session_calls[MAX_SESSION_CALLS][QSO_CALLSIGN_LEN];
    size_t session_call_count;
    /* Contacts of this session, for Duplicates (QG-42, QG-54). */
    contact_t contacted[MAX_SESSION_CALLS];
    size_t contacted_count;
    /* P2P and Duplicate planning draws from its own stream. */
    uint32_t special_rng_state;
    sender_rng_t special_rng;
    /* Phrasing styles draw from their own stream (D37). */
    uint32_t phrasing_rng_state;
    sender_rng_t phrasing_rng;

    /* Mixer voices are lent to stations per transmission (QG-74). */
    uint32_t voice_free_at_ms[QSO_ENGINE_MAX_VOICES];
    int8_t voice_owner[QSO_ENGINE_MAX_VOICES];

    /* Activator pileup (QG-51..QG-55). */
    uint8_t run_contacts;              /* Contacts since the last refill */
    uint8_t missed;                    /* failed opportunities to pick a caller */
    bool missed_marked;                /* this round's opportunity is counted */
    uint32_t last_call_end_ms;         /* the pileup's last call ended */
    /* A round: callers calling together until the pileup is quiet again;
     * each caller calls at most once per round (QG-52). */
    uint16_t round;
    bool round_active;

    bool over_open;
    bool key_down;
    uint32_t last_key_ms;
    uint32_t last_over_end_ms;
    bool learner_bk;              /* D43: the learner's last over ended with BK */
    char over[QSO_ENGINE_SENDING_LEN];
    size_t over_len;
    char sending[QSO_ENGINE_SENDING_LEN]; /* bounded session display history */
    size_t sending_len;

    bool memory_sending;
    size_t memory_mark;
    size_t memory_sending_mark;

    uint16_t score;
    bool complete;
    uint32_t complete_message_until_ms;
    bool qrt_pending;
    bool ended;
    /* D56: the learner asked the stations to wait (AS, QRX or BT). Callers
     * stand by until CQ, QRZ? or "?"; the caller in the Attempt until the
     * learner's next over. */
    bool pileup_standby;
    bool worked_standby;
    /* D57: the caller just worked that asked for the activator's call, or
     * -1; the pileup waits while it does. */
    int8_t asking;

    qso_log_row_t log[QSO_ENGINE_LOG_CAPACITY];
    uint16_t log_head;                 /* next slot to write */
    uint16_t log_count;
    uint32_t log_total;
    uint16_t last_activator_pitch;     /* D32; 0 before the first activator */
};

/* ---------------------------------------------------------------- random */

static uint32_t engine_random(void *ctx)
{
    qso_engine_t *e = ctx;
    uint32_t x = e->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    e->rng_state = x;
    return x;
}

/* The P2P and Duplicate stream (plan_special()). */
static uint32_t special_random(void *ctx)
{
    qso_engine_t *e = ctx;
    uint32_t x = e->special_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    e->special_rng_state = x;
    return x;
}

/* The phrasing-style stream (spawn_caller()). */
static uint32_t phrasing_random(void *ctx)
{
    qso_engine_t *e = ctx;
    uint32_t x = e->phrasing_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    e->phrasing_rng_state = x;
    return x;
}

static uint32_t draw_special(qso_engine_t *e, uint32_t bound)
{
    return bound == 0U ? 0U : special_random(e) % bound;
}

static uint32_t draw(qso_engine_t *e, uint32_t bound)
{
    return bound == 0U ? 0U : engine_random(e) % bound;
}

/* Stable profile choices must not perturb the established scenario stream. */
static uint32_t profile_choice(const qso_engine_t *e, const char *call, uint32_t salt,
                               uint32_t bound)
{
    uint32_t h = 2166136261U ^ e->cfg.seed ^ salt;
    for (const unsigned char *p = (const unsigned char *)call; *p != 0U; ++p) {
        h = (h ^ *p) * 16777619U;
    }
    h ^= h >> 16;
    return bound == 0U ? 0U : h % bound;
}

static uint32_t draw_range(qso_engine_t *e, uint32_t low, uint32_t high)
{
    return high <= low ? low : low + draw(e, high - low + 1U);
}

/* ------------------------------------------------------------------ text */

static void copy_text(char *dst, size_t size, const char *src)
{
    if (dst == NULL || size == 0U) return;
    /* A loop, not strnlen(): the source may be shorter than the destination,
     * which GCC's -Wstringop-overread rejects for a bounded strnlen(). */
    size_t len = 0U;
    while (src != NULL && len + 1U < size && src[len] != '\0') ++len;
    if (len > 0U) memcpy(dst, src, len);
    dst[len] = '\0';
}

bool qso_engine_expand_rst(const char *text, char out[QSO_ENGINE_RST_LEN])
{
    if (text == NULL || out == NULL) return false;
    size_t len = strlen(text);
    if (len != 3U) return false;
    char expanded[QSO_ENGINE_RST_LEN];
    for (size_t i = 0; i < len; ++i) {
        char c = (char)toupper((unsigned char)text[i]);
        /* Cut numbers: N = 9, T = 0, A = 1, E = 5. The first character must
         * already be a readability digit, so words such as "TNX" never pass. */
        if (i > 0U) {
            if (c == 'N') c = '9';
            else if (c == 'T' || c == 'O') c = '0';
            else if (c == 'A') c = '1';
            else if (c == 'E') c = '5';
        }
        if (!isdigit((unsigned char)c)) return false;
        expanded[i] = c;
    }
    if (expanded[0] < '1' || expanded[0] > '5' || expanded[1] < '1' || expanded[2] < '1') {
        return false;
    }
    expanded[3] = '\0';
    memcpy(out, expanded, sizeof(expanded));
    return true;
}

static bool token_is(const char *token, const char *a, const char *b)
{
    return strcmp(token, a) == 0 || (b != NULL && strcmp(token, b) == 0);
}

static bool is_callsign(const char *token);

static bool token_in(const char *token, const char *const *list, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(token, list[i]) == 0) return true;
    }
    return false;
}

static bool two_letters(const char *t)
{
    return strlen(t) == 2U && isalpha((unsigned char)t[0]) && isalpha((unsigned char)t[1]);
}

/* ------------------------------------------------- callsigns in words (D39) */

static bool is_protocol_word(const char *token);

/*
 * D39: a callsign is matched by its characters, not its spacing, so W9CH,
 * W9 CH and W 9 C H all name W9CH. A word may carry characters of a call
 * when it holds only letters and digits and is neither protocol text (TU,
 * DE, 73 and the like) nor a report; prosigns, "?" and reports end a run of
 * such words, so W9 CH 5NN still carries the report. Only consecutive words
 * join, and only into a call or fragment that is looked for.
 */
static bool call_part(const char *token)
{
    size_t len = strlen(token);
    if (len == 0U) return false;
    for (size_t k = 0; k < len; ++k) {
        if (!isalnum((unsigned char)token[k])) return false;
    }
    char rst[QSO_ENGINE_RST_LEN];
    return !is_protocol_word(token) && !qso_engine_expand_rst(token, rst);
}

/* Words from..to (inclusive) of tokens joined without spaces; false when
 * that is longer than a callsign. */
static bool join_words(const char (*tokens)[QSO_CALLSIGN_LEN], size_t from, size_t to,
                       char out[QSO_CALLSIGN_LEN])
{
    size_t n = 0U;
    for (size_t i = from; i <= to; ++i) {
        size_t len = strlen(tokens[i]);
        if (n + len > QSO_CALLSIGN_LEN - 1U) return false;
        memcpy(&out[n], tokens[i], len);
        n += len;
    }
    out[n] = '\0';
    return true;
}

/* Where call is sent whole or spread over consecutive words of tokens
 * (D39): its first and last word, or false. */
static bool find_call(const char (*tokens)[QSO_CALLSIGN_LEN], size_t count, const char *call,
                      size_t *first, size_t *last)
{
    if (call == NULL || call[0] == '\0') return false;
    for (size_t from = 0; from < count; ++from) {
        if (strcmp(tokens[from], call) == 0) {
            *first = *last = from;
            return true;
        }
        if (!call_part(tokens[from])) continue;
        for (size_t to = from + 1U; to < count && call_part(tokens[to]); ++to) {
            char joined[QSO_CALLSIGN_LEN];
            if (!join_words(tokens, from, to, joined) ||
                strncmp(call, joined, strlen(joined)) != 0) {
                break;
            }
            if (strcmp(joined, call) == 0) {
                *first = from;
                *last = to;
                return true;
            }
        }
    }
    return false;
}

/* Marks the words of each run of two or more that is a callsign spread
 * over them: a letter and a digit in all, and none of its words a complete
 * call itself, so "VA 7DV" is one call and not the state VA (D35, D39). */
static void mark_spread_calls(const char (*tokens)[QSO_CALLSIGN_LEN], size_t count,
                              bool spread[])
{
    size_t from = 0U;
    while (from < count) {
        size_t to = from;
        while (to < count && call_part(tokens[to])) ++to;
        if (to - from >= 2U) {
            bool digit = false;
            bool letter = false;
            bool whole = false;
            for (size_t i = from; i < to; ++i) {
                for (const char *c = tokens[i]; *c != '\0'; ++c) {
                    if (isdigit((unsigned char)*c)) digit = true;
                    else letter = true;
                }
                if (is_callsign(tokens[i])) whole = true;
            }
            if (digit && letter && !whole) {
                for (size_t i = from; i < to; ++i) spread[i] = true;
            }
        }
        from = to > from ? to : from + 1U;
    }
}

/*
 * D35: the state words of an over. A state query is STATE?, ST? or QTH?,
 * or STATE, ST or QTH followed by AGN? or ?. A two-letter word is a state
 * unless it is courtesy text; DE, GA, HI, OK, OR, IN and ME are both, so
 * they count only after the report (and DE not before a callsign). One
 * valid code, perhaps repeated with or without a word gap, is clear; two
 * different codes or a word that is no valid code is unclear.
 */
static void read_state(parsed_over_t *o)
{
    static const char *const QUERIES[] = { "STATE?", "ST?", "QTH?" };
    static const char *const QUERY_WORDS[] = { "STATE", "ST", "QTH" };
    static const char *const AGAIN[] = { "AGN?", "AGN", "?" };
    static const char *const COURTESY[] = {
        "TU", "UR", "ES", "GD", "GM", "GE", "FB", "GL", "OM", "RR", "BK", "KN", "SK", "AR",
        "ST", "MY", "OP", "WX", "NR", "HR", "FM", "EE",
    };
    static const char *const BOTH[] = { "DE", "GA", "HI", "OK", "OR", "IN", "ME" };
    bool after_report = false;
    bool unclear = false;
    size_t codes = 0U;
    bool spread[MAX_TOKENS] = { false };
    mark_spread_calls(o->tokens, o->token_count, spread);
    for (size_t i = 0; i < o->token_count; ++i) {
        const char *t = o->tokens[i];
        const char *next = i + 1U < o->token_count ? o->tokens[i + 1U] : "";
        if (token_in(t, QUERIES, 3U) || (token_in(t, QUERY_WORDS, 3U) && token_in(next, AGAIN, 3U))) {
            o->state_query = true;
            continue;
        }
        if (spread[i]) continue;
        char rst[QSO_ENGINE_RST_LEN];
        if (qso_engine_expand_rst(t, rst)) {
            after_report = true;
            continue;
        }
        if (strlen(t) == 4U && strncmp(t, t + 2, 2U) == 0) {
            char pair[QSO_STATE_LEN] = { t[0], t[1], '\0' };
            if (qso_call_areas_is_state_code(pair)) {
                if (codes == 0U) {
                    copy_text(o->state, sizeof(o->state), pair);
                    codes = 1U;
                } else if (strcmp(o->state, pair) != 0) {
                    unclear = true;
                }
            }
            continue;
        }
        if (!two_letters(t) || token_in(t, COURTESY, sizeof(COURTESY) / sizeof(COURTESY[0]))) {
            continue;
        }
        if (token_in(t, BOTH, sizeof(BOTH) / sizeof(BOTH[0])) &&
            (!after_report || (strcmp(t, "DE") == 0 && is_callsign(next)))) {
            continue;
        }
        if (!qso_call_areas_is_state_code(t)) {
            unclear = true;
        } else if (codes == 0U) {
            copy_text(o->state, sizeof(o->state), t);
            codes = 1U;
        } else if (strcmp(o->state, t) != 0) {
            unclear = true;
        }
    }
    o->state_copy = unclear ? STATE_UNCLEAR : (codes > 0U ? STATE_CLEAR : STATE_NONE);
    if (unclear) o->state[0] = '\0';
}

/* D47: a common compact exchange has one or two equivalent reports, one or
 * two identical state/province codes, and a final BK, without word gaps.
 * Accept only this bounded grammar. Its possible lengths identify one field
 * layout, and every field must validate, so arbitrary text is never scanned
 * for report-shaped substrings. */
static bool parse_compact_exchange(parsed_over_t *o, const char *text)
{
    size_t len = strlen(text);
    if (len < 7U || strcmp(text + len - 2U, "BK") != 0) return false;
    for (size_t reports = 1U; reports <= 2U; ++reports) {
        for (size_t states = 1U; states <= 2U; ++states) {
            if (len != reports * 3U + states * 2U + 2U) continue;
            char report[2][QSO_ENGINE_RST_LEN] = {{0}};
            bool valid = true;
            for (size_t i = 0; i < reports; ++i) {
                char raw[QSO_ENGINE_RST_LEN];
                memcpy(raw, text + i * 3U, 3U);
                raw[3] = '\0';
                if (!qso_engine_expand_rst(raw, report[i]) ||
                    (i > 0U && strcmp(report[0], report[i]) != 0)) {
                    valid = false;
                    break;
                }
            }
            size_t state_at = reports * 3U;
            char state[QSO_STATE_LEN] = { text[state_at], text[state_at + 1U], '\0' };
            if (!valid || !qso_call_areas_is_state_code(state)) continue;
            for (size_t i = 1U; i < states; ++i) {
                if (text[state_at + i * 2U] != state[0] ||
                    text[state_at + i * 2U + 1U] != state[1]) {
                    valid = false;
                }
            }
            if (!valid || o->token_count + reports + states + 1U > MAX_TOKENS) continue;
            for (size_t i = 0; i < reports; ++i) {
                char raw[QSO_ENGINE_RST_LEN];
                memcpy(raw, text + i * 3U, 3U);
                raw[3] = '\0';
                copy_text(o->tokens[o->token_count++], QSO_CALLSIGN_LEN, raw);
            }
            for (size_t i = 0; i < states; ++i) {
                copy_text(o->tokens[o->token_count++], QSO_CALLSIGN_LEN, state);
            }
            copy_text(o->tokens[o->token_count++], QSO_CALLSIGN_LEN, "<BK>");
            copy_text(o->rst, sizeof(o->rst), report[0]);
            o->has_rst = true;
            return true;
        }
    }
    return false;
}

/* D56: a wait signal: AS (as letters, the prosign or its "&"), QRX, or BT
 * (as letters, the prosign or its "="). */
static bool wait_word(const char *t)
{
    static const char *const WORDS[] = { "AS", "<AS>", "&", "QRX", "BT", "<BT>", "=" };
    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); ++i) {
        if (strcmp(t, WORDS[i]) == 0) return true;
    }
    return false;
}

/* Words that may go with a wait signal: PSE, <AR> (QRX <AR>) or minutes. */
static bool wait_filler(const char *t)
{
    if (strcmp(t, "PSE") == 0 || strcmp(t, "<AR>") == 0 || strcmp(t, "AR") == 0 ||
        strcmp(t, "+") == 0) {
        return true;
    }
    if (t[0] == '\0') return false;
    for (const char *c = t; *c != '\0'; ++c) {
        if (!isdigit((unsigned char)*c)) return false;
    }
    return true;
}

/* D56: an over that is only a wait signal, perhaps repeated, asks the
 * stations to stand by. A wait word among other words is not one: & in
 * "TU & 73" is "and", BT in an exchange a separator. */
static bool wait_over(const parsed_over_t *o)
{
    bool wait = false;
    for (size_t i = 0; i < o->token_count; ++i) {
        if (wait_word(o->tokens[i])) wait = true;
        else if (!wait_filler(o->tokens[i])) return false;
    }
    return wait;
}

/* D57: a question word the stations have no field answer for (NAME?, HW?):
 * letters and a question mark, other than a state query (D35). A word with
 * a digit is a fragment or a call check. */
static bool question_word(const char *t)
{
    static const char *const STATE_QUERIES[] = { "STATE?", "ST?", "QTH?" };
    size_t len = strlen(t);
    if (len < 3U || t[len - 1U] != '?') return false;
    for (size_t i = 0; i + 1U < len; ++i) {
        if (!isalpha((unsigned char)t[i])) return false;
    }
    return !token_in(t, STATE_QUERIES, 3U);
}

static void parse_over(const char *text, parsed_over_t *out)
{
    memset(out, 0, sizeof(*out));
    char raw[MAX_TOKENS][QSO_CALLSIGN_LEN];
    size_t raw_count = 0U;
    const char *p = text;
    while (*p != '\0' && raw_count < MAX_TOKENS) {
        while (*p == ' ') ++p;
        if (*p == '\0') break;
        size_t len = 0U;
        while (p[len] != '\0' && p[len] != ' ') ++len;
        size_t keep = len < QSO_CALLSIGN_LEN - 1U ? len : QSO_CALLSIGN_LEN - 1U;
        for (size_t i = 0; i < keep; ++i) raw[raw_count][i] = (char)toupper((unsigned char)p[i]);
        raw[raw_count][keep] = '\0';
        raw_count++;
        p += len;
    }
    /* A closing "K" after a word is the turn marker (QG-30), no callsign
     * character, unless that word is a single letter or digit: "B K" is
     * <BK>, and "C K" ends a call spelled out word by word (D39). */
    if (raw_count >= 2U && strcmp(raw[raw_count - 1U], "K") == 0 &&
        strlen(raw[raw_count - 2U]) > 1U) {
        raw_count--;
    }
    /* "B K" sent as two letters, or "BK" as one word, is <BK> (QG-31, D43);
     * "E E" is the closing dits. */
    for (size_t i = 0; i < raw_count; ++i) {
        const char *t = raw[i];
        bool next_is_k = i + 1U < raw_count && strcmp(raw[i + 1U], "K") == 0;
        bool next_is_e = i + 1U < raw_count && strcmp(raw[i + 1U], "E") == 0;
        if (parse_compact_exchange(out, t)) continue;
        if (strcmp(t, "BK") == 0) {
            copy_text(out->tokens[out->token_count++], QSO_CALLSIGN_LEN, "<BK>");
            continue;
        }
        if (strcmp(t, "B") == 0 && next_is_k) {
            copy_text(out->tokens[out->token_count++], QSO_CALLSIGN_LEN, "<BK>");
            ++i;
            continue;
        }
        if (strcmp(t, "E") == 0 && next_is_e) {
            out->closing = true;
            copy_text(out->tokens[out->token_count++], QSO_CALLSIGN_LEN, "EE");
            ++i;
            continue;
        }
        copy_text(out->tokens[out->token_count++], QSO_CALLSIGN_LEN, t);
        if (token_is(t, "QRL?", "QRL")) out->qrl = true;
        else if (strcmp(t, "CQ") == 0) out->cq = true;
        else if (token_is(t, "QRZ?", "QRZ")) out->qrz = true;
        else if (strcmp(t, "QRT") == 0) out->qrt = true;
        else if (strcmp(t, "QRS") == 0) out->qrs = true;
        else if (strcmp(t, "QRQ") == 0) out->qrq = true;
        else if (token_is(t, "P2P", "P2P?")) out->p2p = true;
        else if (strcmp(t, "RST?") == 0) out->report_query = true;
        else if (strcmp(t, "CALL?") == 0) out->call_query = true;
        else if (token_is(t, "PARK?", "REF?") || strcmp(t, "PK?") == 0) out->park_query = true;
        else if (strcmp(t, "QSL?") == 0) out->qsl_query = true;
        else if (token_is(t, "DUPE", "DUP") || strcmp(t, "B4") == 0) out->dupe = true;
        else if (token_is(t, "AGN?", "AGN") || strcmp(t, "?") == 0) {
            out->agn = true;
            out->agn_word = strcmp(t, "?") != 0;
            /* D45: CALL AGN?, CALL ?, UR CALL AGN? ask for the call;
             * D57: PARK AGN? and REF AGN? for the park. */
            const char *before = out->token_count >= 2U ?
                                 out->tokens[out->token_count - 2U] : "";
            if (strcmp(before, "CALL") == 0) out->call_query = true;
            if (token_is(before, "PARK", "REF")) out->park_query = true;
        }
        else if (question_word(t)) out->other_query = true;
        else if (token_is(t, "TU", "73") || token_is(t, "72", "EE") ||
                 token_is(t, "<SK>", "TNX")) {
            out->closing = true;
        } else if (!out->has_rst && qso_engine_expand_rst(t, out->rst)) {
            out->has_rst = true;
        }
    }
    read_state(out);
    out->standby = wait_over(out);
    out->hand_back = out->token_count > 0U &&
                     strcmp(out->tokens[out->token_count - 1U], "<BK>") == 0;
}

/* True when the over names call, whole or spread over words (D39). */
static bool over_names(const parsed_over_t *over, const char *call)
{
    size_t first;
    size_t last;
    return find_call(over->tokens, over->token_count, call, &first, &last);
}

/*
 * True when the last word of the over is a turn marker (QG-30). A trailing
 * "K" also covers "B K" sent as two letters. A "K" that opens the over, or
 * follows another single letter or digit, is a character of a callsign
 * spelled out word by word (K 7 A B C, V A 4 K C; D39): that over ends after
 * the silence instead.
 */
static bool over_has_turn_marker(const char *text)
{
    size_t len = strlen(text);
    while (len > 0U && text[len - 1U] == ' ') --len;
    size_t start = len;
    while (start > 0U && text[start - 1U] != ' ') --start;
    char last[8] = {0};
    size_t n = len - start < sizeof(last) - 1U ? len - start : sizeof(last) - 1U;
    memcpy(last, &text[start], n);
    if (strcmp(last, "K") == 0) {
        size_t end = start;
        while (end > 0U && text[end - 1U] == ' ') --end;
        size_t before = end;
        while (before > 0U && text[before - 1U] != ' ') --before;
        if (end == 0U) return false;
        bool spelled = end - before == 1U && isalnum((unsigned char)text[before]) &&
                       text[before] != 'B';
        return !spelled;
    }
    /* BK at the start of a reply means "back to me" (D43).  Do not submit
     * the over at its following word space; a closing BK has earlier text. */
    bool bk = strcmp(last, "<BK>") == 0 || strcmp(last, "BK") == 0;
    return (bk && start > 0U) || strcmp(last, "<KN>") == 0;
}

/* ----------------------------------------------------------- transmission */

static const char *prosign_pattern(const char *text, size_t *consumed)
{
    static const struct { const char *text; const char *pattern; } PROSIGNS[] = {
        { "<BK>", "-...-.-" }, { "<KN>", "-.--." }, { "<SK>", "...-.-" },
        { "<AR>", ".-.-." },
    };
    for (size_t i = 0; i < sizeof(PROSIGNS) / sizeof(PROSIGNS[0]); ++i) {
        size_t len = strlen(PROSIGNS[i].text);
        if (strncmp(text, PROSIGNS[i].text, len) == 0) {
            *consumed = len;
            return PROSIGNS[i].pattern;
        }
    }
    *consumed = 1U;
    return app_morse_encode_char(text[0]);
}

static void add_segment(station_t *s, bool tone, uint32_t ms)
{
    if (ms == 0U) return;
    if (s->seg_count > 0U && s->segments[s->seg_count - 1U].tone == tone &&
        s->segments[s->seg_count - 1U].duration_ms + ms <= UINT16_MAX) {
        s->segments[s->seg_count - 1U].duration_ms += (uint16_t)ms;
        return;
    }
    if (s->seg_count >= MAX_SEGMENTS) return;
    s->segments[s->seg_count].tone = tone;
    s->segments[s->seg_count].duration_ms = (uint16_t)(ms > UINT16_MAX ? UINT16_MAX : ms);
    s->seg_count++;
}

/* The next segment begins a word: the transmission's first, one after a
 * word gap, the closing E E, or a word sent again after a correction. */
static void mark_word_start(station_t *s)
{
    if (s->word_start_count > 0U &&
        s->word_starts[s->word_start_count - 1U] == s->seg_count) {
        return;
    }
    if (s->word_start_count >= MAX_WORD_STARTS) return;
    s->word_starts[s->word_start_count++] = s->seg_count;
}

static uint32_t render_text(qso_engine_t *e, station_t *s, const char *text)
{
    s->seg_count = 0U;
    s->seg_fed = 0U;
    s->word_start_count = 0U;
    mark_word_start(s);
    uint32_t total = 0U;
    bool first = true;
    for (size_t i = 0; text[i] != '\0';) {
        if (text[i] == ' ') {
            /* D34: the closing "E E" is 3-4 dits apart at the character
             * speed, not a (Farnsworth) word gap. */
            bool closing = app_morse_is_closing_gap(text, i);
            while (text[i] == ' ') ++i;
            if (!first) {
                uint32_t gap = closing ?
                    s->fist.dit_ms * 3U + draw(e, s->fist.dit_ms + 1U) :
                    sender_profile_word_gap_ms(&s->fist);
                add_segment(s, false, gap);
                total += gap;
                mark_word_start(s);
                first = true;
            }
            continue;
        }
        sender_event_t events[SENDER_PROFILE_MAX_EVENTS];
        size_t count;
        if (text[i] == '^') {
            /* Receive Words style: char gap, the uneven correction signal,
             * a thinking pause, then the word again from its start. */
            ++i;
            uint32_t gap = sender_profile_char_gap_ms(&s->fist);
            add_segment(s, false, gap);
            total += gap;
            count = sender_profile_render_correction(&s->fist, &e->rng, events,
                                                     SENDER_PROFILE_MAX_EVENTS);
            for (size_t k = 0; k < count; ++k) {
                add_segment(s, events[k].key_down, events[k].duration_ms);
                total += events[k].duration_ms;
            }
            gap = sender_profile_thinking_gap_ms(&s->fist);
            add_segment(s, false, gap);
            total += gap;
            mark_word_start(s);
            first = true;
            continue;
        }
        bool botched = text[i] == '~';
        if (botched) ++i;
        size_t consumed = 1U;
        const char *pattern = prosign_pattern(&text[i], &consumed);
        i += consumed;
        if (pattern == NULL) continue;
        if (!first) {
            uint32_t gap = sender_profile_char_gap_ms(&s->fist);
            add_segment(s, false, gap);
            total += gap;
        }
        count = botched ?
            sender_profile_render_bad_character(&s->fist, pattern, &e->rng, events,
                                                SENDER_PROFILE_MAX_EVENTS) :
            sender_profile_render_pattern(&s->fist, pattern, &e->rng, events,
                                          SENDER_PROFILE_MAX_EVENTS);
        for (size_t k = 0; k < count; ++k) {
            add_segment(s, events[k].key_down, events[k].duration_ms);
            total += events[k].duration_ms;
        }
        /* After a word gap the next character starts a new word. */
        first = false;
    }
    return total;
}

static void feed_audio(qso_engine_t *e, station_t *s, uint32_t now)
{
    while (s->seg_fed < s->seg_count && s->fed_until_ms < now + TICK_FEED_AHEAD_MS) {
        uint16_t first = s->seg_fed;
        while (s->seg_fed < s->seg_count && s->seg_fed - first < 16U &&
               s->fed_until_ms < now + TICK_FEED_AHEAD_MS) {
            s->fed_until_ms += s->segments[s->seg_fed].duration_ms;
            s->seg_fed++;
        }
        if (e->sink.key != NULL) {
            e->sink.key(e->sink.ctx, s->voice_index, &s->segments[first],
                        (size_t)(s->seg_fed - first));
        }
    }
}

/*
 * One human sending error in Receive Words style (QG-72): a word is keyed up
 * to a botched character; a callsign is then corrected with the correction
 * signal and sent again, while other words are corrected or, for harmless
 * courtesy text, may pass as sent. A callsign goes wrong as a realistic bust
 * (D41) rather than a botched character. force_call sends the call as such a
 * bust and lets it pass (a novice's poor repair).
 */
/* A callsign-shaped word (loose: a fragment counts), not a report. */
static bool callsign_word(const char *p, size_t len)
{
    char word[QSO_CALLSIGN_LEN];
    char rst[QSO_ENGINE_RST_LEN];
    if (!qso_callsign_shaped(p, len, QSO_CALLSIGN_SHAPE_LOOSE)) return false;
    memcpy(word, p, len);
    word[len] = '\0';
    return !qso_engine_expand_rst(word, rst);
}

/* The transmissions of an Attempt that may carry its human error (QG-72):
 * every Attempt has at least two of them. */
static bool error_eligible(tx_kind_t kind)
{
    return kind == TX_CALL || kind == TX_EXCHANGE || kind == TX_CORRECTION ||
           kind == TX_HUNT_EXCHANGE || kind == TX_HUNT_CLOSING || kind == TX_HUNT_REPAIR;
}

typedef enum {
    KEY_CLEAN = 0,       /* keyed as written */
    KEY_ERROR,           /* one error in a word other than its own call */
    KEY_ERROR_OWN_CALL,  /* D44: one error in its own call */
    KEY_POOR_REPAIR,     /* its call as a bust that passes (force_call) */
} key_error_t;

static void make_keyed(qso_engine_t *e, const station_t *s, const char *text, key_error_t mode,
                       char *out, size_t size)
{
    copy_text(out, size, text);
    if (mode == KEY_CLEAN) return;
    bool force_call = mode == KEY_POOR_REPAIR;
    bool own_only = force_call || mode == KEY_ERROR_OWN_CALL;
    const char *words[MAX_TOKENS];
    size_t lens[MAX_TOKENS];
    size_t count = 0U;
    for (const char *p = text; *p != '\0' && count < MAX_TOKENS;) {
        while (*p == ' ') ++p;
        size_t len = 0U;
        while (p[len] != '\0' && p[len] != ' ') ++len;
        if (len == 0U) break;
        bool call = len == strlen(s->call) && strncmp(p, s->call, len) == 0;
        if (p[0] != '<' && (own_only ? call : !call)) {
            words[count] = p;
            lens[count] = len;
            count++;
        }
        p += len;
    }
    if (count == 0U) return;
    size_t pick = draw(e, (uint32_t)count);
    const char *word = words[pick];
    size_t len = lens[pick];
    size_t head = (size_t)(word - text);
    char keyed[KEYED_TEXT_LEN];
    int n;
    if (qso_callsign_shaped(word, len, QSO_CALLSIGN_SHAPE_COMPLETE) && callsign_word(word, len)) {
        /* D41: a callsign goes wrong as a realistic bust, keyed cleanly: a
         * poor repair lets it pass, otherwise it is keyed up to the wrong
         * character, then the correction signal and the call again. */
        char call[QSO_CALLSIGN_LEN];
        char bust[QSO_CALLSIGN_LEN];
        memcpy(call, word, len);
        call[len] = '\0';
        qso_callsign_bust(&e->rng, call, bust);
        size_t fail = 0U;
        while (fail + 1U < len && bust[fail] == call[fail]) ++fail;
        n = force_call ?
            snprintf(keyed, sizeof(keyed), "%.*s%s%s", (int)head, text, bust, word + len) :
            snprintf(keyed, sizeof(keyed), "%.*s%.*s^%s%s", (int)head, text, (int)(fail + 1U),
                     bust, call, word + len);
        if (n > 0 && (size_t)n < sizeof(keyed)) copy_text(out, size, keyed);
        return;
    }
    size_t fail = draw(e, (uint32_t)len);
    bool is_call = callsign_word(word, len);
    bool corrected = !force_call &&
                     (is_call || draw(e, 100U) >= ERROR_COURTESY_PASS_PERCENT);
    n = snprintf(keyed, sizeof(keyed), "%.*s%.*s~%c", (int)head, text, (int)fail, word,
                 word[fail]);
    if (n > 0 && (size_t)n < sizeof(keyed)) {
        if (corrected) {
            n += snprintf(keyed + n, sizeof(keyed) - (size_t)n, "^%.*s", (int)len, word);
        } else {
            n += snprintf(keyed + n, sizeof(keyed) - (size_t)n, "%.*s", (int)(len - fail - 1U),
                          word + fail + 1U);
        }
    }
    if (n > 0 && (size_t)n < sizeof(keyed)) {
        snprintf(keyed + n, sizeof(keyed) - (size_t)n, "%s", word + len);
    }
    copy_text(out, size, keyed);
}

/*
 * A mixer voice for a station about to transmit: at most 4 sound at once
 * (QG-52, QG-74), so the rest wait. A voice is free once nobody transmits on
 * it and its queued tail has played; a station takes back its own voice at
 * once.
 */
static int8_t free_voice(const qso_engine_t *e, const station_t *s, uint32_t now)
{
    int8_t own = (int8_t)(s - e->stations);
    int8_t found = -1;
    for (uint8_t v = 0; v < QSO_ENGINE_MAX_VOICES; ++v) {
        bool used = false;
        for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
            const station_t *o = &e->stations[i];
            if (o != s && o->transmitting && o->voice_index == v) used = true;
        }
        if (used) continue;
        if (e->voice_owner[v] == own) return (int8_t)v;
        if (found < 0 && (e->voice_owner[v] < 0 || now >= e->voice_free_at_ms[v])) {
            found = (int8_t)v;
        }
    }
    return found;
}

/* A report the learner sent that says the station is hard to copy: 33N or
 * weaker in readability or strength. */
static bool report_is_weak(const char *rst)
{
    return rst[0] != '\0' && (rst[0] <= '3' || rst[1] <= '3');
}

/*
 * QG-73: after 33N, either way, or when asked to repeat, a station may slow
 * down, space out and send its report and state twice (D44: never three
 * times). Only its exchanges and repeats change; calls, CQs and closings do
 * not.
 */
static bool weak_path(const qso_engine_t *e, const station_t *s, tx_kind_t kind)
{
    if (kind != TX_EXCHANGE && kind != TX_REPEAT && kind != TX_HUNT_EXCHANGE &&
        kind != TX_HUNT_OTHER_EXCHANGE) {
        return false;
    }
    if (s->repeat_asked || strcmp(s->report, "33N") == 0) return true;
    bool addressed = e->cfg.role == QSO_GAME_ROLE_HUNTER ?
                     s == &e->stations[HUNT_ACTIVATOR] :
                     e->worked >= 0 && &e->stations[e->worked] == s;
    return addressed && report_is_weak(e->learner_rst);
}

/* What a word of a station's exchange is: 1 its report (cut, or in full as
 * the QG-73 extra "599 5NN"), 2 its state, 0 anything else. */
static int exchange_item(const station_t *s, const char *p, size_t len)
{
    char word[QSO_ENGINE_RST_LEN + 1];
    char full[QSO_ENGINE_RST_LEN];
    if (len == strlen(s->report) && strncmp(p, s->report, len) == 0) return 1;
    if (len < sizeof(word) && qso_engine_expand_rst(s->report, full)) {
        memcpy(word, p, len);
        word[len] = '\0';
        if (strcmp(word, full) == 0) return 1;
    }
    if (len == strlen(s->state) && strncmp(p, s->state, len) == 0) return 2;
    return 0;
}

/* The station's report and state, each sent twice: a single one is
 * doubled, a run of them is kept at two words (D44). */
static void twofold(const station_t *s, const char *text, char *out, size_t size)
{
    char result[QSO_ENGINE_TX_TEXT_LEN];
    size_t n = 0U;
    result[0] = '\0';
    for (const char *p = text; *p != '\0';) {
        while (*p == ' ') ++p;
        size_t len = 0U;
        while (p[len] != '\0' && p[len] != ' ') ++len;
        if (len == 0U) break;
        int item = exchange_item(s, p, len);
        const char *words[2] = { p, p };
        size_t lens[2] = { len, len };
        size_t run = 1U;
        p += len;
        if (item != 0) {
            /* The run of this item: its first two words, the rest dropped. */
            for (;;) {
                const char *q = p;
                while (*q == ' ') ++q;
                size_t qlen = 0U;
                while (q[qlen] != '\0' && q[qlen] != ' ') ++qlen;
                if (qlen == 0U || exchange_item(s, q, qlen) != item) break;
                if (run < 2U) {
                    words[run] = q;
                    lens[run] = qlen;
                }
                run++;
                p = q + qlen;
            }
        }
        size_t times = item != 0 ? 2U : 1U;
        for (size_t k = 0; k < times; ++k) {
            const char *word = words[run >= 2U ? k : 0U];
            size_t wlen = lens[run >= 2U ? k : 0U];
            int w = snprintf(result + n, sizeof(result) - n, "%s%.*s", n > 0U ? " " : "",
                             (int)wlen, word);
            if (w < 0 || (size_t)w >= sizeof(result) - n) {
                copy_text(out, size, text);   /* too long: send it as it was */
                return;
            }
            n += (size_t)w;
        }
    }
    copy_text(out, size, result);
}

/* True when text has the word, and *other when it has any other word that
 * is no prosign. */
static bool text_has_word(const char *text, const char *word, bool *other)
{
    size_t want = strlen(word);
    bool found = false;
    *other = false;
    for (const char *p = text; *p != '\0';) {
        while (*p == ' ') ++p;
        size_t len = 0U;
        while (p[len] != '\0' && p[len] != ' ') ++len;
        if (len == 0U) break;
        if (len == want && strncmp(p, word, len) == 0) found = true;
        else if (p[0] != '<') *other = true;
        p += len;
    }
    return found;
}

/* Starts a transmission; skip_permille > 0 joins it that far in, as when
 * the learner tunes in mid-transmission (QG-56). The caller has checked
 * free_voice(). */
static void start_transmission_from(qso_engine_t *e, station_t *s, tx_kind_t kind,
                                    const char *text, uint32_t now, uint32_t skip_permille)
{
    int8_t voice = free_voice(e, s, now);
    s->voice_index = voice >= 0 ? (uint8_t)voice : 0U;
    e->voice_owner[s->voice_index] = (int8_t)(s - e->stations);
    bool weak = weak_path(e, s, kind) && draw(e, 100U) < WEAK_SENDING_PERCENT;
    s->repeat_asked = false;
    sender_profile_t fist = s->fist;
    uint8_t wpm = s->wpm;
    if (weak) {
        twofold(s, text, s->tx_text, sizeof(s->tx_text));
        /* Slower for this transmission only, with Farnsworth-style gaps. */
        uint32_t step = draw_range(e, WEAK_SLOWER_MIN_WPM, WEAK_SLOWER_MAX_WPM);
        wpm = (uint8_t)(wpm >= MIN_STATION_WPM + step ? wpm - step : MIN_STATION_WPM);
        s->fist.dit_ms = 1200U / wpm;
        s->fist.spacing_ms = s->fist.dit_ms * WEAK_SPACING_PERCENT / 100U;
    } else {
        copy_text(s->tx_text, sizeof(s->tx_text), text);
    }
    text = s->tx_text;
    /* D45: a repeat is of its call or exchange, never of a query or an
     * acknowledgement. */
    if (kind != TX_REPEAT && kind != TX_RST_QUERY && kind != TX_STATE_QUERY &&
        kind != TX_CALL_QUERY && kind != TX_QUERY && kind != TX_ACK &&
        kind != TX_CALL_CONFIRM) {
        copy_text(s->last_text, sizeof(s->last_text), text);
    }
    key_error_t mode = KEY_CLEAN;
    if (error_eligible(kind)) {
        if (s->error_planned && !s->garble_call) {
            /* D44: an error in its own call goes into the first transmission
             * that carries the call; any other error into the planned one,
             * or the next with other words (a bare call has none). */
            bool other = false;
            bool own = text_has_word(s->tx_text, s->call, &other);
            if (s->own_call_error ? own : other && s->eligible_sent >= s->error_at) {
                mode = s->own_call_error ? KEY_ERROR_OWN_CALL : KEY_ERROR;
                s->error_planned = false;
            }
        }
        if (s->eligible_sent < UINT8_MAX) s->eligible_sent++;
    }
    if (s->garble_call) mode = KEY_POOR_REPAIR;
    make_keyed(e, s, s->tx_text, mode, s->keyed, sizeof(s->keyed));
    s->garble_call = false;
    uint32_t duration = render_text(e, s, s->keyed);
    s->fist = fist;
    if (skip_permille > 0U) {
        uint32_t skip = duration * skip_permille / 1000U;
        uint32_t skipped = 0U;
        while (s->seg_fed < s->seg_count &&
               skipped + s->segments[s->seg_fed].duration_ms <= skip) {
            skipped += s->segments[s->seg_fed].duration_ms;
            s->seg_fed++;
        }
        duration -= skipped;
    }
    s->transmitting = true;
    s->partial = skip_permille > 0U;
    s->sending_kind = kind;
    s->tx_start_ms = now;
    s->tx_end_ms = now + duration;
    s->fed_until_ms = now;
    s->pending = TX_NONE;
    if (e->sink.begin != NULL) {
        qso_transmission_t tx = {
            .voice = s->voice_index,
            .callsign = s->call,
            .text = s->tx_text,
            .wpm = wpm,
            .start_ms = s->tx_start_ms,
            .end_ms = s->tx_end_ms,
            .keyed = s->keyed,
        };
        e->sink.begin(e->sink.ctx, &tx, &s->voice);
    }
    feed_audio(e, s, now);
}

static void start_transmission(qso_engine_t *e, station_t *s, tx_kind_t kind,
                               const char *text, uint32_t now)
{
    start_transmission_from(e, s, kind, text, now, 0U);
}

/* --------------------------------------------------------------- stations */

static void set_fist_speed(station_t *s)
{
    uint32_t dit = 1200U / (s->wpm > 0U ? s->wpm : 20U);
    s->fist.dit_ms = dit;
    s->fist.spacing_ms = dit;
}

/* QRS (QG-71): the addressed station slows by about 4 WPM, never below 12. */
static void slow_down(station_t *s)
{
    s->wpm = (uint8_t)(s->wpm >= MIN_STATION_WPM + QRS_STEP_WPM ? s->wpm - QRS_STEP_WPM :
                                                                  MIN_STATION_WPM);
    set_fist_speed(s);
}

/* QRQ (D57): the station in the contact speeds up by the QRS step. */
static void speed_up(station_t *s)
{
    s->wpm = (uint8_t)(s->wpm + QRS_STEP_WPM <= QRQ_MAX_WPM ? s->wpm + QRS_STEP_WPM :
                                                              QRQ_MAX_WPM);
    set_fist_speed(s);
}

static uint8_t draw_speed(qso_engine_t *e)
{
    uint32_t r = draw(e, 100U);
    if (r < 4U) return (uint8_t)draw_range(e, MIN_STATION_WPM, 14U);   /* beginner */
    if (r < 8U) return (uint8_t)draw_range(e, 24U, 28U);                /* impolite */
    uint32_t low = e->cfg.min_wpm;
    uint32_t high = e->cfg.max_wpm >= low ? e->cfg.max_wpm : low;
    uint32_t target = e->cfg.learner_wpm;
    if (target < low) target = low;
    if (target > high) target = high;
    /* Two draws, keep the one nearer the learner: weighted toward them. */
    uint32_t a = draw_range(e, low, high);
    uint32_t b = draw_range(e, low, high);
    uint32_t da = a > target ? a - target : target - a;
    uint32_t db = b > target ? b - target : target - b;
    uint32_t wpm = da <= db ? a : b;
    return (uint8_t)(wpm < MIN_STATION_WPM ? MIN_STATION_WPM : wpm);
}

static bool call_used(const qso_engine_t *e, const char *call)
{
    if (strcmp(call, e->cfg.learner_call) == 0) return true;
    for (size_t i = 0; i < e->session_call_count; ++i) {
        if (strcmp(e->session_calls[i], call) == 0) return true;
    }
    return false;
}

static uint16_t draw_pitch(qso_engine_t *e)
{
    uint16_t center = e->cfg.sidetone_hz >= 400U ? e->cfg.sidetone_hz : 600U;
    for (int attempt = 0; attempt < 16; ++attempt) {
        uint16_t pitch = (uint16_t)(center - 250U + draw(e, 501U));
        bool clear = true;
        for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
            const station_t *o = &e->stations[i];
            if (o->phase == PHASE_FREE) continue;
            int diff = (int)o->voice.pitch_hz - (int)pitch;
            if (diff < 40 && diff > -40) clear = false;
        }
        if (clear) return pitch;
    }
    /* Crowded: the pitch in the band farthest from every other station, so
     * eight stations stay at least 40 Hz apart (QG-74). */
    uint16_t best = center;
    int best_gap = -1;
    for (uint16_t pitch = (uint16_t)(center - 250U); pitch <= center + 250U; pitch += 5U) {
        int gap = 1000;
        for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
            const station_t *o = &e->stations[i];
            if (o->phase == PHASE_FREE) continue;
            int diff = (int)o->voice.pitch_hz - (int)pitch;
            if (diff < 0) diff = -diff;
            if (diff < gap) gap = diff;
        }
        if (gap > best_gap) {
            best_gap = gap;
            best = pitch;
        }
    }
    return best;
}

/*
 * A station's signal (QG-73, QG-74): strong, medium or faint, heard like the
 * report 5NN, 55N or 33N it deserves, the strongest at about the sidetone
 * level. The report it sends follows its own signal about half the time, so
 * reports are not necessarily reciprocal. QSB is gentle for most stations and
 * deep for a few, each with its own depth and rate.
 */
static const char *const REPORTS[] = { "5NN", "55N", "33N" };

static uint8_t draw_signal_class(qso_engine_t *e)
{
    uint32_t r = draw(e, 100U);
    return (uint8_t)(r < SIGNAL_STRONG_PERCENT ? SIGNAL_STRONG :
                     (r < SIGNAL_STRONG_PERCENT + SIGNAL_MEDIUM_PERCENT ? SIGNAL_MEDIUM :
                                                                          SIGNAL_FAINT));
}

static void draw_signal(qso_engine_t *e, station_t *s)
{
    static const uint16_t LEVELS[][2] = { { 850U, 1000U }, { 500U, 700U }, { 220U, 380U } };
    s->signal = draw_signal_class(e);
    s->voice.level_permille = (uint16_t)draw_range(e, LEVELS[s->signal][0], LEVELS[s->signal][1]);
    uint8_t sent = draw(e, 100U) < REPORT_RECIPROCAL_PERCENT ? s->signal : draw_signal_class(e);
    copy_text(s->report, sizeof(s->report), REPORTS[sent]);
    if (!e->cfg.qsb) return;
    uint32_t r = draw(e, 100U);
    if (r < QSB_GENTLE_PERCENT) {
        s->voice.qsb_depth = (uint8_t)draw_range(e, 8U, 28U);
        s->voice.qsb_rate = (uint8_t)draw_range(e, 5U, 40U);
    } else if (r < QSB_GENTLE_PERCENT + QSB_MODERATE_PERCENT) {
        s->voice.qsb_depth = (uint8_t)draw_range(e, 30U, 48U);
        s->voice.qsb_rate = (uint8_t)draw_range(e, 15U, 55U);
    } else {
        s->voice.qsb_depth = (uint8_t)draw_range(e, 55U, 80U);
        s->voice.qsb_rate = (uint8_t)draw_range(e, 20U, 70U);
    }
}

static bool call_in_pileup(const qso_engine_t *e, const station_t *self, const char *call)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *o = &e->stations[i];
        if (o != self && o->phase != PHASE_FREE && strcmp(o->call, call) == 0) return true;
    }
    return false;
}

static bool p2p_in_pileup(const qso_engine_t *e, const station_t *self)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *o = &e->stations[i];
        if (o != self && (o->phase == PHASE_CALLING || o->phase == PHASE_WORKED) &&
            o->p2p != P2P_NONE) {
            return true;
        }
    }
    return false;
}

static bool contacted(const qso_engine_t *e, const char *call)
{
    for (size_t i = 0; i < e->contacted_count; ++i) {
        if (strcmp(e->contacted[i].call, call) == 0) return true;
    }
    return false;
}

/* True when pitch is at least 40 Hz from every other station (QG-74). */
static bool pitch_clear(const qso_engine_t *e, const station_t *self, uint16_t pitch)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *o = &e->stations[i];
        if (o == self || o->phase == PHASE_FREE) continue;
        int diff = (int)o->voice.pitch_hz - (int)pitch;
        if (diff < 40 && diff > -40) return false;
    }
    return true;
}

/* D44: a Duplicate is the operator worked before: its call, state, speed,
 * fist, phrasing and, when it is clear of the others, its pitch. Its signal
 * stays the new draw. */
static void become_duplicate(qso_engine_t *e, station_t *s, const contact_t *c)
{
    copy_text(s->call, sizeof(s->call), c->call);
    copy_text(s->state, sizeof(s->state), c->state);
    s->fist = c->fist;
    s->wpm = c->wpm;
    s->own_wpm = c->wpm;
    set_fist_speed(s);
    s->style = c->style;
    s->uses_learner_name = c->uses_learner_name;
    s->omits_hand_back = c->omits_hand_back;
    if (pitch_clear(e, s, c->pitch_hz)) s->voice.pitch_hz = c->pitch_hz;
}

/*
 * QG-54: an Activator-mode caller is now and then a Duplicate (a station
 * already worked, after the first few Contacts) or P2P (never two in the
 * pileup at once, so never two in one refill). Its own random stream keeps
 * every other seeded draw of the session unchanged.
 */
static void plan_special(qso_engine_t *e, station_t *s)
{
    uint32_t dupe = draw_special(e, 1000U);
    uint32_t p2p = draw_special(e, 1000U);
    if (e->contacted_count >= DUPE_AFTER_CONTACTS && dupe < DUPE_PERMILLE) {
        size_t pick = draw_special(e, (uint32_t)e->contacted_count);
        if (!call_in_pileup(e, s, e->contacted[pick].call)) {
            become_duplicate(e, s, &e->contacted[pick]);
            return;
        }
    }
    if (p2p < P2P_PERMILLE && !p2p_in_pileup(e, s)) {
        s->p2p = P2P_CALLING;
        qso_call_areas_park(&e->special_rng, s->call, s->park);
    }
}

/* D40: how long a new caller stays in the pileup, from one draw. */
static uint32_t draw_patience(qso_engine_t *e)
{
    uint32_t r = draw(e, 1000U);
    if (r < CALLER_PATIENT_PERMILLE) {
        return CALLER_PATIENT_MIN_MS +
               r * (CALLER_PATIENT_MAX_MS - CALLER_PATIENT_MIN_MS) / CALLER_PATIENT_PERMILLE;
    }
    r -= CALLER_PATIENT_PERMILLE;
    return CALLER_IMPATIENT_MIN_MS + r * (CALLER_IMPATIENT_MAX_MS - CALLER_IMPATIENT_MIN_MS) /
                                     (1000U - CALLER_PATIENT_PERMILLE);
}

static station_t *spawn_caller(qso_engine_t *e, uint32_t now)
{
    station_t *s = NULL;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS && s == NULL; ++i) {
        if (e->stations[i].phase == PHASE_FREE) s = &e->stations[i];
    }
    if (s == NULL) return NULL;
    memset(s, 0, sizeof(*s));
    for (int attempt = 0; attempt < 32; ++attempt) {
        qso_call_areas_generate(&e->rng, s->call, s->state);
        if (!call_used(e, s->call)) break;
    }
    if (e->session_call_count < MAX_SESSION_CALLS) {
        copy_text(e->session_calls[e->session_call_count++], QSO_CALLSIGN_LEN, s->call);
    }
    s->wpm = draw_speed(e);
    s->own_wpm = s->wpm;
    uint32_t key = draw(e, 100U);
    s->fist.key = key < 60U ? SENDER_KEY_PADDLE : (key < 80U ? SENDER_KEY_BUG : SENDER_KEY_STRAIGHT);
    uint32_t skill = draw(e, 100U);
    s->fist.skill = skill < 70U ? SENDER_SKILL_AVERAGE :
                    (skill < 85U ? SENDER_SKILL_NOVICE : SENDER_SKILL_CHALLENGE);
    set_fist_speed(s);
    s->voice.key_type = (uint8_t)s->fist.key;
    uint32_t error_percent = s->fist.skill == SENDER_SKILL_AVERAGE ? ERROR_PERCENT_AVERAGE :
                                                                    ERROR_PERCENT_WEAK;
    uint32_t error = draw(e, 100U);
    s->error_planned = error < error_percent;
    /* D44: about 3 errors in 10 are in its own call, from the same draw. */
    s->own_call_error = error < error_percent * ERROR_OWN_CALL_SHARE_PERCENT / 100U;
    /* The first or second of its calls, exchanges and corrections: every
     * Attempt has at least two. */
    s->error_at = (uint8_t)draw(e, 2U);
    s->voice.pitch_hz = draw_pitch(e);
    /* Half of bug hunters get a lower, harmonic-rich old-radio tone. */
    if (s->fist.key == SENDER_KEY_BUG && profile_choice(e, s->call, 0x54454eU, 2U) == 0U) {
        s->voice.tone_style = QSO_TONE_TEN_TEC;
        if (s->voice.pitch_hz > 550U && pitch_clear(e, s, 550U)) s->voice.pitch_hz = 550U;
    }
    uint32_t call_copy = profile_choice(e, s->call, 0x43414c4cU, 100U);
    uint32_t field_copy = profile_choice(e, s->call, 0x434f5059U, 100U);
    if (call_copy < 5U) s->clarification = 3U;
    else if (field_copy < 5U) s->clarification = (uint8_t)(1U + (field_copy & 1U));
    draw_signal(e, s);
    qso_phrasing_draw(&e->phrasing_rng, &s->style);
    s->uses_learner_name = profile_choice(e, s->call, 0x4e414d45U, 100U) < 10U;
    s->omits_hand_back = profile_choice(e, s->call, 0x4e4f424bU, 100U) < 10U;
    if (draw(e, 1000U) < EXTRA_PERMILLE) {
        static const uint8_t EXTRAS[] = {
            EXTRA_RR, EXTRA_GD, EXTRA_GL, EXTRA_FULL_CUT, EXTRA_QUESTION,
        };
        s->extra = EXTRAS[draw(e, sizeof(EXTRAS) / sizeof(EXTRAS[0]))];
    }
    s->phase = PHASE_CALLING;
    s->pending = TX_CALL;
    s->next_action_ms = now + draw_range(e, 300U, 1500U);
    /* QG-52: its own backoff and patience, and a few call out of turn. */
    s->backoff_ms = (uint16_t)draw_range(e, 2500U, 4500U);
    s->joined_ms = now;
    s->patience_ms = draw_patience(e);
    s->unruly = draw(e, 100U) < CALLER_UNRULY_PERCENT;
    s->round_called = (uint16_t)(e->round - 1U);
    s->prompt = true;
    if (e->cfg.role == QSO_GAME_ROLE_ACTIVATOR) plan_special(e, s);
    return s;
}

static void free_station(qso_engine_t *e, station_t *s)
{
    if (e->worked >= 0 && &e->stations[e->worked] == s) e->worked = -1;
    if (e->asking >= 0 && &e->stations[e->asking] == s) e->asking = -1;
    s->phase = PHASE_FREE;
    s->pending = TX_NONE;
    s->transmitting = false;
}

static bool pileup_empty(const qso_engine_t *e)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        if (e->stations[i].phase == PHASE_CALLING || e->stations[i].phase == PHASE_WORKED) {
            return false;
        }
    }
    return true;
}

static size_t calling_count(const qso_engine_t *e)
{
    size_t n = 0U;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        if (e->stations[i].phase == PHASE_CALLING) n++;
    }
    return n;
}

static uint32_t active_callers(const qso_engine_t *e)
{
    uint32_t n = e->cfg.active_callers;
    if (n < 1U) n = 1U;
    if (n > QSO_ENGINE_MAX_STATIONS) n = QSO_ENGINE_MAX_STATIONS;
    return n;
}

/* A CQ or QRZ? into an empty pileup (QG-51): 1 to Active Callers callers,
 * weighted toward Active Callers or one less. */
static void refill(qso_engine_t *e, uint32_t now)
{
    uint32_t most = active_callers(e);
    uint32_t n = 1U;
    if (most > 1U) {
        uint32_t r = draw(e, 100U);
        n = r < 45U ? most : (r < 80U ? most - 1U : draw_range(e, 1U, most));
    }
    e->run_contacts = 0U;
    e->missed = 0U;
    e->missed_marked = false;
    for (uint32_t i = 0; i < n; ++i) (void)spawn_caller(e, now);
}

/* QG-51: after a Contact, 0-2 newcomers join the waiting callers, more
 * likely early in the run; an emptied pileup stays empty until CQ/QRZ?. */
static void newcomers(qso_engine_t *e, uint32_t now)
{
    size_t waiting = calling_count(e);
    if (waiting == 0U || e->pileup_standby) return;
    uint32_t k = e->run_contacts;
    uint32_t two = NEWCOMER_TWO_PERCENT > NEWCOMER_TWO_DECAY * k ?
                   NEWCOMER_TWO_PERCENT - NEWCOMER_TWO_DECAY * k : 0U;
    uint32_t one = NEWCOMER_ONE_PERCENT > NEWCOMER_ONE_DECAY * k ?
                   NEWCOMER_ONE_PERCENT - NEWCOMER_ONE_DECAY * k : 0U;
    uint32_t r = draw(e, 100U);
    uint32_t n = r < two ? 2U : (r < two + one ? 1U : 0U);
    uint32_t room = active_callers(e) > waiting ? active_callers(e) - (uint32_t)waiting : 0U;
    if (n > room) n = room;
    for (uint32_t i = 0; i < n; ++i) (void)spawn_caller(e, now);
}

static void schedule(qso_engine_t *e, station_t *s, tx_kind_t kind, uint32_t now)
{
    s->pending = kind;
    s->next_action_ms = now + draw_range(e, 250U, 900U);
}

/* A caller backs off and waits for the pileup to reopen (QG-53). */
static void hold_caller(station_t *s, uint32_t now)
{
    if (s->pending != TX_NONE) s->waiting_since_ms = now;
    s->pending = TX_NONE;
}

/* The pileup reopens (CQ, QRZ?, "?", a closed or abandoned Attempt): every
 * waiting caller calls again after its own delay. */
static void callers_call_again(qso_engine_t *e, uint32_t now)
{
    if (e->pileup_standby) return;   /* D56: they wait for CQ, QRZ? or "?" */
    e->round++;
    e->round_active = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING) continue;
        s->held = false;
        s->selected = false;
        if (s->transmitting) continue;
        s->pending = TX_CALL;
        s->prompt = true;
        s->next_action_ms = now + draw_range(e, 300U, 1500U);
    }
}

/* --------------------------------------------------------------- log */

static qso_log_row_t *add_log_row(qso_engine_t *e, const station_t *s, bool incomplete)
{
    qso_log_row_t *row = &e->log[e->log_head];
    memset(row, 0, sizeof(*row));
    uint16_t minutes = 0U;
    row->utc_minutes = (e->utc != NULL && e->utc(e->utc_ctx, &minutes)) ? (int16_t)minutes : -1;
    copy_text(row->callsign, sizeof(row->callsign), s->call);
    if (!incomplete) copy_text(row->rst_sent, sizeof(row->rst_sent), e->learner_rst);
    if (s->report_sent) {
        (void)qso_engine_expand_rst(s->report, row->rst_received);
        /* D38: the state as the station sent it, with its report. */
        if (s->state_sent) copy_text(row->state, sizeof(row->state), s->state);
    }
    row->wpm = s->wpm;
    row->incomplete = incomplete;
    row->p2p = s->p2p != P2P_NONE;
    if (s->park_sent) copy_text(row->park, sizeof(row->park), s->park);
    e->log_head = (uint16_t)((e->log_head + 1U) % QSO_ENGINE_LOG_CAPACITY);
    if (e->log_count < QSO_ENGINE_LOG_CAPACITY) e->log_count++;
    e->log_total++;
    return row;
}

static void end_attempt_incomplete(qso_engine_t *e)
{
    if (e->worked < 0) return;
    station_t *s = &e->stations[e->worked];
    (void)add_log_row(e, s, true);
    free_station(e, s);
    e->learner_rst[0] = '\0';
}

static void count_contact(qso_engine_t *e, station_t *s, uint32_t now)
{
    /* QG-42: a Duplicate is logged DUPE and does not score. */
    bool duplicate = contacted(e, s->call);
    qso_log_row_t *row = add_log_row(e, s, false);
    row->duplicate = duplicate;
    if (!duplicate && e->contacted_count < MAX_SESSION_CALLS) {
        contact_t *c = &e->contacted[e->contacted_count++];
        copy_text(c->call, sizeof(c->call), s->call);
        copy_text(c->state, sizeof(c->state), s->state);
        c->wpm = s->own_wpm;
        c->fist = s->fist;
        c->style = s->style;
        c->pitch_hz = s->voice.pitch_hz;
        c->uses_learner_name = s->uses_learner_name;
        c->omits_hand_back = s->omits_hand_back;
    }
    if (!duplicate) e->score++;
    if (!duplicate && e->score == QSO_ENGINE_ACTIVATION_GOAL) {
        e->complete = true;
        e->complete_message_until_ms = now + COMPLETE_MESSAGE_MS;
    }
    e->worked = -1;
    e->learner_rst[0] = '\0';
    s->phase = PHASE_LEAVING;
    schedule(e, s, TX_FINAL, now);
    /* The run goes on with the waiting callers and any newcomers (QG-51). */
    if (e->run_contacts < UINT8_MAX) e->run_contacts++;
    newcomers(e, now);
    e->missed = 0U;
    callers_call_again(e, now + 600U);
}

/* ------------------------------------------------------------ activator */

/* A message from station s with its own call, report and state. D43: it
 * answers a hand-back when the learner's last over ended with BK; a
 * competing hunter answers the bot activator, whose exchange always does. */
static qso_message_t message_for(const qso_engine_t *e, const station_t *s,
                                 qso_intent_t intent)
{
    bool rival = e->cfg.role == QSO_GAME_ROLE_HUNTER && s != &e->stations[HUNT_ACTIVATOR];
    qso_message_t m = { .intent = intent, .own_call = s->call, .to_call = NULL,
                        .to_name = !rival && s->uses_learner_name ? e->cfg.learner_name : "",
                        .to_state = "", .report = s->report, .state = s->state,
                        .after_bk = rival || e->learner_bk,
                        .omit_hand_back = e->cfg.role == QSO_GAME_ROLE_ACTIVATOR &&
                                            s->omits_hand_back,
                        .omit_state = e->cfg.role == QSO_GAME_ROLE_HUNTER && s->omits_state,
                        .fb_strong = s->fb_strong };
    return m;
}

/*
 * A caller corrects its busted call (A8): normally the full call twice,
 * sometimes with its exchange. A novice's first repair may be poor (QG-40,
 * "a novice repairing poorly"): only the suffix, or the call once and botched,
 * so the learner has to ask again.
 */
static void correction_text(qso_engine_t *e, station_t *s, char *out, size_t size)
{
    bool first = s->corrections == 0U;
    if (s->corrections < UINT8_MAX) s->corrections++;
    if (first && s->fist.skill == SENDER_SKILL_NOVICE &&
        draw(e, 100U) < NOVICE_POOR_REPAIR_PERCENT) {
        const char *suffix = s->call;
        for (const char *p = s->call; *p != '\0'; ++p) {
            if (isdigit((unsigned char)*p)) suffix = p + 1;
        }
        /* D43: a reply to the learner's BK opens with BK; it hands back. */
        const char *bk = qso_phrasing_bk(&s->style);
        const char *open = e->learner_bk ? bk : "";
        const char *gap = e->learner_bk ? " " : "";
        if (draw(e, 2U) == 0U && *suffix != '\0') {
            snprintf(out, size, "%s%s%s %s %s", open, gap, suffix, suffix, bk);
        } else {
            snprintf(out, size, "%s%s%s %s", open, gap, s->call, bk);
            s->garble_call = true;
        }
        return;
    }
    qso_message_t m = message_for(e, s, QSO_INTENT_CORRECTION);
    m.with_exchange = !s->exchange_done && draw(e, 100U) < CORRECTION_WITH_REPORT_PERCENT;
    if (m.with_exchange) {
        s->report_sent = true;
        s->state_sent = !m.omit_state;
    }
    (void)qso_phrasing_render(&s->style, &m, out, size);
}

static void park_in_cw(const char *park, char out[QSO_PARK_LEN]);

/* A caller's or competing hunter's message, in its own words (D37). */
static void activator_reply_text(qso_engine_t *e, station_t *s, tx_kind_t kind,
                                 char *out, size_t size)
{
    qso_message_t m = message_for(e, s, QSO_INTENT_CALL);
    char park[QSO_PARK_LEN];
    switch (kind) {
    case TX_CALL:
        /* QG-54: a P2P caller calls P2P, not its call. */
        m.p2p = s->p2p == P2P_CALLING;
        if (!m.p2p && profile_choice(e, s->call, 0x46554c4cU, 100U) < FULL_CALL_PERCENT) {
            /* D57: the full form, the activator's call DE its own. */
            m.to_call = e->cfg.role == QSO_GAME_ROLE_HUNTER ?
                        e->stations[HUNT_ACTIVATOR].call : e->cfg.learner_call;
        }
        break;
    case TX_EXCHANGE:
        if (s->p2p == P2P_EXCHANGE) {
            /* QG-54: call, report, location and park, the park without its
             * hyphen in CW (QG-70). */
            park_in_cw(s->park, park);
            m.intent = QSO_INTENT_P2P_EXCHANGE;
            m.park = park;
            s->report_sent = true;
            s->state_sent = !m.omit_state;
        } else if (s->p2p == P2P_ACK) {
            /* It has the learner's report: it acknowledges, the learner closes. */
            m.intent = QSO_INTENT_ACKNOWLEDGE;
        } else {
            m.intent = QSO_INTENT_EXCHANGE;
            s->report_sent = true;
            s->state_sent = !m.omit_state;
        }
        break;
    case TX_FINAL:
        m.intent = s->dupe_acked ? QSO_INTENT_DUPE_ACK : QSO_INTENT_FINAL;
        break;
    case TX_CALL_ASK:
        m.intent = QSO_INTENT_QUERY_CALL;
        break;
    case TX_THANKS:
        m.intent = QSO_INTENT_THANKS;
        break;
    case TX_RST_QUERY:
        m.intent = QSO_INTENT_QUERY_REPORT;
        break;
    case TX_STATE_QUERY:
        m.intent = QSO_INTENT_QUERY_STATE;
        break;
    case TX_CALL_QUERY:
        m.intent = QSO_INTENT_QUERY_CALL;
        break;
    case TX_QUERY:
        snprintf(out, size, "%s?", e->cfg.learner_call);
        return;
    case TX_REPORT_REPEAT:
        m.intent = QSO_INTENT_REPEAT_REPORT;
        break;
    case TX_STATE_REPEAT:
        m.intent = QSO_INTENT_REPEAT_STATE;
        break;
    case TX_ACK:
        /* D45: it has the learner's report: R TU (73) in its own words. */
        m.intent = QSO_INTENT_ACKNOWLEDGE;
        break;
    case TX_CALL_CONFIRM:
        m.intent = QSO_INTENT_CONFIRM_CALL;
        break;
    case TX_CALL_REPEAT:
        /* D45: its call again, as when it corrects a bust, without the exchange. */
        m.intent = QSO_INTENT_CORRECTION;
        break;
    case TX_CORRECTION:
        correction_text(e, s, out, size);
        return;
    case TX_REPEAT:
    default:
        snprintf(out, size, "%s", s->last_text);
        return;
    }
    (void)qso_phrasing_render(&s->style, &m, out, size);
}

static station_t *calling_station_named(qso_engine_t *e, const parsed_over_t *over)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase == PHASE_CALLING && over_names(over, s->call)) return s;
    }
    return NULL;
}

/*
 * The words of a learner over that may name a caller, whole or spread over
 * consecutive words (D39), with a trailing "?" dropped; a word that ended in
 * "?" ends its run. The learner identifying itself is no caller: its own
 * call, whole or spread, and the run of words after DE.
 */
typedef struct {
    char word[MAX_TOKENS][QSO_CALLSIGN_LEN];
    bool part[MAX_TOKENS];
    bool asked[MAX_TOKENS];
    size_t count;
} caller_words_t;

static void caller_words(const qso_engine_t *e, const parsed_over_t *over, caller_words_t *w)
{
    w->count = over->token_count;
    for (size_t i = 0; i < w->count; ++i) {
        copy_text(w->word[i], QSO_CALLSIGN_LEN, over->tokens[i]);
        size_t len = strlen(w->word[i]);
        w->asked[i] = len > 0U && w->word[i][len - 1U] == '?';
        while (len > 0U && w->word[i][len - 1U] == '?') w->word[i][--len] = '\0';
        w->part[i] = call_part(w->word[i]);
    }
    for (size_t i = 1; i < w->count; ++i) {
        if (!w->part[i] || strcmp(over->tokens[i - 1U], "DE") != 0) continue;
        for (size_t k = i; k < w->count && w->part[k]; ++k) {
            w->part[k] = false;
            if (w->asked[k]) break;
        }
    }
    size_t first;
    size_t last;
    if (find_call(over->tokens, over->token_count, e->cfg.learner_call, &first, &last)) {
        for (size_t k = first; k <= last; ++k) w->part[k] = false;
    }
}

/* True when the over carries a busted copy of call, whole or spread over
 * words, and not the call itself (QG-33, D39). */
static bool over_busts(const qso_engine_t *e, const parsed_over_t *over, const char *call)
{
    if (over_names(over, call)) return false;
    caller_words_t w;
    caller_words(e, over, &w);
    for (size_t from = 0; from < w.count; ++from) {
        for (size_t to = from; to < w.count && w.part[to] && !w.asked[to]; ++to) {
            char joined[QSO_CALLSIGN_LEN];
            if (!join_words(w.word, from, to, joined)) break;
            if (qso_callsign_is_bust(joined, call)) return true;
        }
    }
    return false;
}

/* D45: a call check: s's complete call sent with "?", whole or spread
 * (W7XYZ?, W7 XYZ?). Anything short of an exact match stays a fragment or
 * a bust. */
static bool call_check_of(const qso_engine_t *e, const parsed_over_t *over, const station_t *s)
{
    caller_words_t w;
    caller_words(e, over, &w);
    for (size_t from = 0; from < w.count; ++from) {
        for (size_t to = from; to < w.count && w.part[to]; ++to) {
            char joined[QSO_CALLSIGN_LEN];
            if (!join_words(w.word, from, to, joined)) break;
            if (w.asked[to]) {
                if (strcmp(joined, s->call) == 0) return true;
                break;
            }
        }
    }
    return false;
}

/* The callers whose call the over busts: each hears it as its own (QG-33). */
static size_t calling_stations_busted(qso_engine_t *e, const parsed_over_t *over,
                                      station_t *out[QSO_ENGINE_MAX_STATIONS])
{
    size_t n = 0U;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        /* A P2P caller has not sent its call yet, so it cannot be busted. */
        if (s->phase == PHASE_CALLING && s->p2p == P2P_NONE && over_busts(e, over, s->call)) {
            out[n++] = s;
        }
    }
    return n;
}

/* Adds the callers whose call contains fragment (QG-53); false when it is
 * too short or too long to be a fragment. */
static bool match_fragment(qso_engine_t *e, const char *fragment,
                           station_t *out[QSO_ENGINE_MAX_STATIONS], size_t *n)
{
    size_t len = strlen(fragment);
    if (len < FRAGMENT_MIN || len > 8U) return false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING || s->p2p != P2P_NONE || strstr(s->call, fragment) == NULL) {
            continue;
        }
        bool listed = false;
        for (size_t k = 0; k < *n; ++k) listed = listed || out[k] == s;
        if (!listed) out[(*n)++] = s;
    }
    return true;
}

/* D44: a learner with a DX callsign (neither US nor Canadian) sends DX where
 * a state goes, whatever Station details hold. */
static bool learner_is_dx(const qso_engine_t *e)
{
    return e->cfg.learner_call[0] != '\0' &&
           !qso_call_areas_is_us_or_canadian(e->cfg.learner_call);
}

/* The learner's own location word, its state or DX, is no fragment. */
static bool learner_location(const qso_engine_t *e, const char *word)
{
    return strcmp(word, e->cfg.learner_state) == 0 ||
           (learner_is_dx(e) && strcmp(word, "DX") == 0);
}

/*
 * The callers a fragment of the over selects: prefix, suffix or middle of
 * their call (QG-53), sent whole or spread over consecutive words (D39), a
 * trailing "?" dropped. A run of words is taken as one fragment first; when
 * that matches nobody and each_word is set, each of its words is (two
 * fragments sent together). The learner's state alone is no fragment. *seen
 * tells whether the over held a fragment at all.
 */
static size_t calling_stations_matching(qso_engine_t *e, const parsed_over_t *over,
                                        bool each_word,
                                        station_t *out[QSO_ENGINE_MAX_STATIONS], bool *seen)
{
    caller_words_t w;
    caller_words(e, over, &w);
    size_t n = 0U;
    *seen = false;
    size_t from = 0U;
    while (from < w.count) {
        if (!w.part[from]) {
            ++from;
            continue;
        }
        size_t to = from;
        while (to + 1U < w.count && w.part[to + 1U] && !w.asked[to]) ++to;
        bool single = from == to;
        size_t before = n;
        char joined[QSO_CALLSIGN_LEN];
        if (join_words(w.word, from, to, joined) &&
            !(single && learner_location(e, joined)) &&
            match_fragment(e, joined, out, &n)) {
            *seen = true;
        }
        bool each = each_word && !single && n == before;
        for (size_t i = from; each && i <= to; ++i) {
            if (!learner_location(e, w.word[i]) &&
                match_fragment(e, w.word[i], out, &n)) {
                *seen = true;
            }
        }
        from = to + 1U;
    }
    return n;
}

/* The selected callers answer with their full call; the others usually back
 * off, while an unruly caller keeps calling (QG-53, A6). */
static void select_callers(qso_engine_t *e, station_t *const *chosen, size_t count, uint32_t now)
{
    e->round++;
    e->round_active = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING) continue;
        bool match = false;
        for (size_t k = 0; k < count; ++k) match = match || chosen[k] == s;
        s->selected = match;
        if (match) {
            s->held = false;
            s->prompt = true;
            schedule(e, s, TX_CALL, s->transmitting ? s->tx_end_ms : now);
        } else if (!s->unruly) {
            s->held = true;
            hold_caller(s, now);
        }
    }
}

/* Nobody was picked although the pileup had called (QG-55). */
static void note_missed(qso_engine_t *e)
{
    if (e->missed < UINT8_MAX) e->missed++;
    e->missed_marked = true;
}

static void start_correction(qso_engine_t *e, station_t *s, uint32_t now)
{
    s->bust = BUST_CORRECTING;
    schedule(e, s, TX_CORRECTION, now);
    s->waiting_since_ms = now;
}

/* The Attempt starts with the caller's identified answer (QG-41). The other
 * callers wait for it to end; an unruly one may call once out of turn. */
static void identify(qso_engine_t *e, station_t *s, const parsed_over_t *over, bool busted,
                     uint32_t now)
{
    e->worked = (int8_t)(s - e->stations);
    s->phase = PHASE_WORKED;
    s->waiting_since_ms = now;
    s->held = false;
    s->selected = false;
    e->missed = 0U;
    e->learner_rst[0] = '\0';
    if (over->has_rst) copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
    if (over->qrs) slow_down(s);
    else if (over->qrq) speed_up(s);
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *o = &e->stations[i];
        if (o->phase != PHASE_CALLING) continue;
        o->selected = false;
        o->out_of_turn_done = false;
    }
    /* QG-54: the P2P caller's answer is its park exchange. */
    if (s->p2p == P2P_CALLING) s->p2p = P2P_EXCHANGE;
    if (busted) start_correction(e, s, now);
    else schedule(e, s, TX_EXCHANGE, now);
}

/* The P2P caller that has called P2P at least once (A13), or -1. */
static int p2p_caller_index(const qso_engine_t *e)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *s = &e->stations[i];
        if (s->phase == PHASE_CALLING && s->p2p == P2P_CALLING && s->calls_made > 0U) {
            return (int)i;
        }
    }
    return -1;
}

/*
 * QG-54: after its park exchange the P2P caller needs the learner's normal
 * exchange with its complete call; it acknowledges, or the learner closes in
 * the same over. False when the over is not for this stage.
 */
static bool p2p_report_over(qso_engine_t *e, station_t *s, const parsed_over_t *over,
                            bool acked, uint32_t now)
{
    if (s->p2p != P2P_AWAIT_REPORT || over->qrs || over->token_count == 0U) return false;
    s->waiting_since_ms = now;
    if (s->clarification_asked && s->clarification != 0U) {
        bool answered = (s->clarification == 1U && over->has_rst) ||
                        (s->clarification == 2U && over->state_copy != STATE_NONE) ||
                        (s->clarification == 3U &&
                         over_names(over, e->cfg.learner_call));
        if (!answered) {
            tx_kind_t query = s->clarification == 1U ? TX_RST_QUERY :
                              (s->clarification == 2U ? TX_STATE_QUERY : TX_CALL_QUERY);
            schedule(e, s, query, now);
            return true;
        }
        s->clarification = 0U;
        s->p2p = P2P_ACK;
        schedule(e, s, TX_EXCHANGE, now);
        return true;
    }
    if (over->call_query) {
        s->call_confirmed = true;
        schedule(e, s, TX_CALL_REPEAT, now);
        return true;
    }
    if (over->report_query) {
        schedule(e, s, TX_REPORT_REPEAT, now);
        return true;
    }
    if (over->state_query) {
        schedule(e, s, TX_STATE_REPEAT, now);
        return true;
    }
    if (!acked && !s->call_confirmed && !over_names(over, s->call)) {
        /* No call: it sends its exchange again. */
        schedule(e, s, TX_REPEAT, now);
        return true;
    }
    if (e->learner_rst[0] == '\0') {
        schedule(e, s, TX_RST_QUERY, now);
        return true;
    }
    if (s->clarification != 0U && !s->clarification_asked) {
        s->clarification_asked = true;
        tx_kind_t query = s->clarification == 1U ? TX_RST_QUERY :
                          (s->clarification == 2U ? TX_STATE_QUERY : TX_CALL_QUERY);
        schedule(e, s, query, now);
        return true;
    }
    if (over->closing) {
        count_contact(e, s, now);
        return true;
    }
    s->p2p = P2P_ACK;
    schedule(e, s, TX_EXCHANGE, now);
    return true;
}

/* D56: the learner asked the stations to wait. Callers stop calling (one on
 * the air finishes its call); their patience keeps running, so an impatient
 * one may leave. The caller in the Attempt holds its reply. */
static void stand_by(qso_engine_t *e, uint32_t now)
{
    e->pileup_standby = true;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING) continue;
        s->selected = false;
        if (!s->transmitting) hold_caller(s, now);
    }
    if (e->worked >= 0) e->worked_standby = true;
}

/*
 * D57: the learner tells the caller in the Attempt it is in the log already
 * (DUPE, QSO B4, WKD B4). Half of the Duplicates accept it and leave (R SRI
 * 73), logged DUPE like any Duplicate; the others, and a caller that was
 * never worked, call again, so the learner may as well work them.
 */
static void dupe_notice(qso_engine_t *e, station_t *s, uint32_t now)
{
    bool accepts = s->p2p == P2P_NONE && contacted(e, s->call) &&
                   profile_choice(e, s->call, 0x44555045U, 100U) >= DUPE_INSIST_PERCENT;
    if (accepts) {
        s->dupe_acked = true;
        count_contact(e, s, now);
        return;
    }
    schedule(e, s, TX_REPEAT, now);
    s->waiting_since_ms = now;
}

/* D57: a caller may ask for the activator's call after a closing that did
 * not carry it, unless it worked the learner before or is P2P. */
static bool asks_activator_call(const qso_engine_t *e, const station_t *s,
                                const parsed_over_t *over)
{
    const char *call = e->cfg.learner_call;
    return call[0] != '\0' && s->p2p == P2P_NONE && !contacted(e, s->call) &&
           !over_names(over, call) &&
           profile_choice(e, s->call, 0x41534b43U, 100U) < CALL_ASK_PERCENT;
}

static void activator_over(qso_engine_t *e, const parsed_over_t *over, uint32_t now)
{
    if (over->qrt) {
        station_t *open = e->worked >= 0 ? &e->stations[e->worked] : NULL;
        if (open != NULL && open->exchange_done && open->bust == BUST_NONE &&
            open->p2p != P2P_AWAIT_REPORT && e->learner_rst[0] != '\0') {
            /* D31: a QRT after both reports still counts the Contact. */
            count_contact(e, open, now);
        }
        if (e->qrt_pending) {
            e->ended = true;
            if (e->sink.silence != NULL) e->sink.silence(e->sink.ctx);
        } else {
            e->qrt_pending = true;
        }
        return;
    }
    if (over->token_count > 0U) e->qrt_pending = false;

    if (e->state == ACT_START || e->state == ACT_LISTEN) {
        if (e->state == ACT_START && over->qrl && !over->cq) {
            e->state = ACT_LISTEN;
            e->state_until_ms = now + LISTEN_MS;
            return;
        }
        if (!over->cq && !over->qrz) return;
        e->state = ACT_RUN;
    }

    if (e->asking >= 0 && over->token_count > 0U) {
        /* D57: the caller that asked for the activator's call thanks for it;
         * any other over (CQ, QRZ?, another call) and it leaves quietly. */
        station_t *asker = &e->stations[e->asking];
        if (!over->cq && !over->qrz && over_names(over, e->cfg.learner_call)) {
            schedule(e, asker, TX_THANKS, now);
            return;
        }
        /* One still asking leaves when its question ends. */
        if (asker->transmitting) e->asking = -1;
        else free_station(e, asker);
    }

    if (over->standby) {
        stand_by(e, now);
        return;
    }
    /* D56: the caller in the Attempt resumes with the learner's next over.
     * The pileup resumes with CQ or QRZ?, or with any over addressed to it
     * while nobody is in an Attempt ("?", AGN?, a fragment or a call), which
     * then decides who calls; after TU it still waits for CQ or QRZ?. */
    e->worked_standby = false;
    if (over->cq || over->qrz || e->worked < 0) e->pileup_standby = false;

    station_t *worked = e->worked >= 0 ? &e->stations[e->worked] : NULL;
    if (worked != NULL) {
        if (over->has_rst) copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
        bool abandons = over->cq || over->qrz;
        station_t *other = calling_station_named(e, over);
        if (!abandons && other != NULL && !over_names(over, worked->call)) {
            /* QG-41: working another caller leaves this Attempt Incomplete. */
            end_attempt_incomplete(e);
            identify(e, other, over, false, now);
            return;
        }
        if (!abandons && over->dupe) {
            dupe_notice(e, worked, now);
            return;
        }
        if (!abandons && over_busts(e, over, worked->call)) {
            /* QG-33: a call busted again is corrected again. */
            start_correction(e, worked, now);
            return;
        }
        bool acked = false;
        if (worked->bust != BUST_NONE && !abandons) {
            if (worked->bust == BUST_AWAIT_ACK && over_names(over, worked->call)) {
                /* QG-40: the corrected complete call came back. */
                worked->bust = BUST_NONE;
                acked = true;
            } else {
                /* R, RR, QSL, TU or AGN alone do not repair the call. */
                if (worked->bust == BUST_AWAIT_ACK && over->token_count > 0U) {
                    start_correction(e, worked, now);
                }
                return;
            }
        }
        if (!abandons && p2p_report_over(e, worked, over, acked, now)) return;
        if (!abandons && call_check_of(e, over, worked)) {
            /* D45: the learner checks the call: RR. */
            schedule(e, worked, TX_CALL_CONFIRM, now);
            worked->waiting_since_ms = now;
            return;
        }
        if (!abandons && worked->clarification_asked && worked->exchange_done &&
            ((worked->clarification == 1U && over->has_rst) ||
             (worked->clarification == 2U && over->state_copy != STATE_NONE) ||
             (worked->clarification == 3U &&
              over_names(over, e->cfg.learner_call)))) {
            worked->clarification = 0U;
            schedule(e, worked, TX_ACK, now);
            worked->waiting_since_ms = now;
            return;
        }
        bool before_exchange = worked->call_confirmed && !worked->exchange_done &&
                               !worked->transmitting && worked->pending == TX_NONE;
        if (!abandons && (over->call_query || (over->agn_word && before_exchange))) {
            /* D45: CALL?, UR CALL AGN? (or AGN? before its exchange): its call again. */
            schedule(e, worked, TX_CALL_REPEAT, now);
            worked->waiting_since_ms = now;
            return;
        }
        if (!abandons && before_exchange && (over->has_rst || over_names(over, worked->call))) {
            /* D45: after RR the learner's exchange (RR UR 599 BC BK) continues
             * the Attempt: the caller sends its own. */
            schedule(e, worked, TX_EXCHANGE, now);
            worked->waiting_since_ms = now;
            return;
        }
        if (!abandons && over->state_query && worked->exchange_done) {
            /* D35: the caller repeats its state (A18). */
            schedule(e, worked, TX_STATE_REPEAT, now);
            worked->waiting_since_ms = now;
            return;
        }
        if (!abandons && over->report_query && worked->exchange_done) {
            schedule(e, worked, TX_REPORT_REPEAT, now);
            worked->waiting_since_ms = now;
            return;
        }
        bool closes = over->closing || (over->qrz && worked->exchange_done);
        if (closes && worked->exchange_done && e->learner_rst[0] != '\0') {
            bool asks = asks_activator_call(e, worked, over);
            count_contact(e, worked, now);
            if (asks) {
                worked->pending = TX_CALL_ASK;
                e->asking = (int8_t)(worked - e->stations);
            }
            if (over->qrz && pileup_empty(e)) refill(e, now);
            return;
        }
        if (over->cq && worked->exchange_done && worked->bust == BUST_NONE &&
            worked->p2p != P2P_AWAIT_REPORT && e->learner_rst[0] != '\0') {
            /* D31: after both reports and the state, a CQ closes the Contact
             * and is then a CQ as usual (the waiting callers call again). */
            count_contact(e, worked, now);
            if (pileup_empty(e)) refill(e, now);
            return;
        }
        if (over->cq || over->qrz) {
            /* QG-23, QG-41: a CQ or QRZ? sent in full abandons the Attempt. */
            end_attempt_incomplete(e);
            if (pileup_empty(e)) refill(e, now);
            else callers_call_again(e, now);
            return;
        }
        if (acked) {
            /* The exchange follows the repair, unless it came with it. */
            if (!worked->exchange_done) schedule(e, worked, TX_EXCHANGE, now);
            worked->waiting_since_ms = now;
            return;
        }
        if (closes && worked->exchange_done) {
            schedule(e, worked, TX_RST_QUERY, now);
        } else if (over->qrs || over->qrq) {
            if (over->qrs) slow_down(worked);
            else speed_up(worked);
            schedule(e, worked, TX_REPEAT, now);
        } else if (over->has_rst && worked->exchange_done && !over->agn) {
            /* D45: the learner's report after the caller's exchange (an
             * answer to its RST?, or after a call alone): it acknowledges. */
            schedule(e, worked, TX_ACK, now);
        } else if (over->agn || over_names(over, worked->call)) {
            worked->repeat_asked = over->agn;
            schedule(e, worked, worked->exchange_done || worked->transmitting ?
                                TX_REPEAT : TX_EXCHANGE, now);
        }
        worked->waiting_since_ms = now;
        return;
    }

    if (over->cq || over->qrz) {
        if (pileup_empty(e)) refill(e, now);
        else callers_call_again(e, now);
        return;
    }
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase == PHASE_CALLING && s->p2p == P2P_NONE && call_check_of(e, over, s)) {
            /* D45: a call check (W7XYZ?) of exactly this caller opens the
             * Attempt; it answers RR, and the learner's exchange follows. */
            identify(e, s, over, false, now);
            s->pending = TX_CALL_CONFIRM;
            s->call_confirmed = true;
            return;
        }
    }
    station_t *named = calling_station_named(e, over);
    if (over->dupe && named == NULL && e->last_caller >= 0 &&
        e->stations[e->last_caller].phase == PHASE_CALLING) {
        /* D57: QSO B4 alone is for the caller heard last. */
        named = &e->stations[e->last_caller];
    }
    if (named != NULL) {
        identify(e, named, over, false, now);
        if (over->dupe) dupe_notice(e, named, now);
        return;
    }
    if (over->dupe) return;   /* B4 is no fragment */
    int p2p = over->p2p ? p2p_caller_index(e) : -1;
    if (p2p >= 0) {
        /* QG-54: the learner answers the P2P caller with P2P (A13). */
        identify(e, &e->stations[p2p], over, false, now);
        return;
    }
    station_t *found[QSO_ENGINE_MAX_STATIONS];
    /* D42: a fragment comes before a bust. The callers whose call contains
     * what the learner sent, whole or spaced (D39), answer with their full
     * call (QG-53, A6). */
    bool fragment = false;
    size_t count = calling_stations_matching(e, over, false, found, &fragment);
    if (count > 0U) {
        select_callers(e, found, count, now);
        return;
    }
    /* QG-33: only when no caller's call contains it, a caller hears its
     * busted call as its own and corrects it; when the bust fits several
     * callers, each answers with its full call. */
    count = calling_stations_busted(e, over, found);
    if (count == 1U) {
        identify(e, found[0], over, true, now);
        return;
    }
    if (count > 1U) {
        select_callers(e, found, count, now);
        return;
    }
    /* Then each word of a run on its own (two fragments sent together). */
    count = calling_stations_matching(e, over, true, found, &fragment);
    if (count > 0U) {
        select_callers(e, found, count, now);
        return;
    }
    if (fragment) {
        /* QG-53: a fragment matching nobody gets no answer. */
        select_callers(e, found, 0U, now);
        note_missed(e);
        return;
    }
    if (over->agn || over->call_query) {
        station_t *last = e->last_caller >= 0 ? &e->stations[e->last_caller] : NULL;
        if ((over->agn_word || over->call_query) && last != NULL &&
            last->phase == PHASE_CALLING) {
            /* D45: AGN? or CALL? asks the caller heard last to call again. */
            select_callers(e, &last, 1U, now);
            return;
        }
        /* "?" reopens the pileup to all. */
        callers_call_again(e, now);
        return;
    }
    if (over->token_count > 0U && calling_count(e) > 0U) note_missed(e);
}

/* ---------------------------------------------------------------- hunter */

static station_t *hunt_activator(qso_engine_t *e)
{
    station_t *s = &e->stations[HUNT_ACTIVATOR];
    return s->phase == PHASE_FREE ? NULL : s;
}

/* A park reference as it is sent in CW: no hyphen (QG-70). */
static void park_in_cw(const char *park, char out[QSO_PARK_LEN])
{
    size_t n = 0U;
    for (size_t i = 0; park[i] != '\0' && n < QSO_PARK_LEN - 1U; ++i) {
        if (park[i] != '-') out[n++] = park[i];
    }
    out[n] = '\0';
}

/* The bot activator's messages in its own words (D37); a competing hunter
 * speaks like an Activator-mode caller. */
static void hunter_reply_text(qso_engine_t *e, station_t *s, tx_kind_t kind,
                              char *out, size_t size)
{
    hunt_t *h = &e->hunt;
    qso_message_t m = message_for(e, s, QSO_INTENT_CQ);
    char park[QSO_PARK_LEN];
    park_in_cw(e->park, park);
    m.park = park;
    switch (kind) {
    case TX_HUNT_CQ:
        break;
    case TX_HUNT_QRZ:
        m.intent = QSO_INTENT_QRZ;
        break;
    case TX_HUNT_OTHER_EXCHANGE:
        m.intent = QSO_INTENT_EXCHANGE;
        m.to_call = h->other_call;
        break;
    case TX_HUNT_OTHER_CLOSING:
        m.intent = QSO_INTENT_CLOSING;
        m.to_call = h->other_call;
        m.to_state = h->other_state;
        break;
    case TX_HUNT_FRAGMENT:
        m.intent = QSO_INTENT_QUERY_FRAGMENT;
        m.fragment = h->fragment;
        break;
    case TX_HUNT_EXCHANGE:
        /* QG-57: exactly the call the learner sent. */
        m.intent = QSO_INTENT_EXCHANGE;
        m.to_call = h->call;
        s->report_sent = true;
        s->state_sent = !m.omit_state;
        break;
    case TX_HUNT_REPAIR:
        /* QG-40: the corrected complete call, normally with R, RR or QSL. */
        m.intent = QSO_INTENT_REPAIR;
        m.to_call = h->call;
        break;
    case TX_HUNT_AGN:
        m.intent = QSO_INTENT_QUERY_REPORT;
        break;
    case TX_HUNT_STATE_QUERY:
        m.intent = QSO_INTENT_QUERY_STATE;
        break;
    case TX_HUNT_CLOSING:
        /* D29, D36: most bot activators identify themselves and thank the
         * hunter by its state, or DX or its country. */
        m.intent = QSO_INTENT_CLOSING;
        m.to_call = h->call;
        m.to_state = h->hunter_state;
        break;
    case TX_REPORT_REPEAT:
        /* D57: a question gets only the field asked for, as in D49. */
        m.intent = QSO_INTENT_REPEAT_REPORT;
        break;
    case TX_STATE_REPEAT:
        m.intent = QSO_INTENT_REPEAT_STATE;
        break;
    case TX_CALL_REPEAT:
        m.intent = QSO_INTENT_CORRECTION;
        break;
    case TX_PARK_REPEAT:
        m.intent = QSO_INTENT_REPEAT_PARK;
        break;
    case TX_THANKS:
        m.intent = QSO_INTENT_THANKS;
        break;
    case TX_CALL:
    case TX_EXCHANGE:
        activator_reply_text(e, s, kind, out, size);
        return;
    case TX_REPEAT:
    default:
        snprintf(out, size, "%s", s->last_text);
        return;
    }
    (void)qso_phrasing_render(&s->style, &m, out, size);
}

/* D57: the bot activator's answer to a question of the learner hunter: only
 * the field asked for; TX_NONE when the over asks for none. */
static tx_kind_t hunt_field_answer(const parsed_over_t *over)
{
    if (over->call_query) return TX_CALL_REPEAT;
    if (over->park_query) return TX_PARK_REPEAT;
    if (over->report_query) return TX_REPORT_REPEAT;
    if (over->state_query) return TX_STATE_REPEAT;
    return TX_NONE;
}

static void hunter_schedule(qso_engine_t *e, station_t *s, tx_kind_t kind, uint32_t now,
                            uint32_t low_ms, uint32_t high_ms)
{
    s->pending = kind;
    s->next_action_ms = now + draw_range(e, low_ms, high_ms);
}

/* ------------------------------------------------------- competing hunters */

/* QG-4: Active Callers counts every hunter, the learner included. */
static uint32_t hunter_competitors(const qso_engine_t *e)
{
    return active_callers(e) - 1U;
}

static bool is_rival(const qso_engine_t *e, const station_t *s)
{
    return s != &e->stations[HUNT_ACTIVATOR] && s->phase == PHASE_CALLING;
}

/* A round: after each invitation up to 3 competing hunters call, each after
 * its own delay, so they overlap with each other and the learner (QG-58). */
static void hunter_round_start(qso_engine_t *e, uint32_t now)
{
    hunt_t *h = &e->hunt;
    h->round_learner = false;
    h->round_rivals = 0U;
    station_t *pool[QSO_ENGINE_MAX_STATIONS];
    size_t n = 0U;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (!is_rival(e, s)) continue;
        s->selected = false;
        s->called_round = false;
        if (!s->transmitting) s->pending = TX_NONE;
        pool[n++] = s;
    }
    for (size_t k = 0; k < n && k < HUNT_HEARD_RIVALS; ++k) {
        size_t pick = k + draw(e, (uint32_t)(n - k));
        station_t *s = pool[pick];
        pool[pick] = pool[k];
        pool[k] = s;
        s->selected = true;
        hunter_schedule(e, s, TX_CALL, now, 200U, 1500U);
    }
}

/* True while a competing hunter of this round still calls or is about to. */
static bool rivals_busy(const qso_engine_t *e)
{
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *s = &e->stations[i];
        if (!is_rival(e, s)) continue;
        if (s->transmitting || (s->selected && s->pending == TX_CALL)) return true;
    }
    return false;
}

/* D32: each new bot activator sounds clearly different from the previous
 * one: a pitch within about 250 Hz of the sidetone and at least 150 Hz from
 * the previous activator's. */
static uint16_t activator_pitch(qso_engine_t *e)
{
    uint16_t center = e->cfg.sidetone_hz >= 400U ? e->cfg.sidetone_hz : 600U;
    uint16_t last = e->last_activator_pitch;
    for (int attempt = 0; attempt < 32; ++attempt) {
        uint16_t pitch = (uint16_t)(center - 250U + draw(e, 501U));
        int diff = (int)pitch - (int)last;
        if (last == 0U || diff >= ACTIVATOR_PITCH_STEP_HZ || diff <= -ACTIVATOR_PITCH_STEP_HZ) {
            return pitch;
        }
    }
    return (uint16_t)(last >= center ? center - 250U : center + 250U);
}

/* A new activator and park (QG-56): the previous stations are gone. */
static void hunter_new_activator(qso_engine_t *e, uint32_t now)
{
    bool silence = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        if (e->stations[i].phase != PHASE_FREE) {
            free_station(e, &e->stations[i]);
            silence = true;
        }
    }
    if (silence && e->sink.silence != NULL) e->sink.silence(e->sink.ctx);
    for (size_t v = 0; v < QSO_ENGINE_MAX_VOICES; ++v) {
        e->voice_owner[v] = -1;
        e->voice_free_at_ms[v] = 0U;
    }
    memset(&e->hunt, 0, sizeof(e->hunt));
    e->hunt.rival = -1;
    e->learner_rst[0] = '\0';
    station_t *s = spawn_caller(e, now);
    if (s == NULL) return;
    s->phase = PHASE_WORKED;
    s->pending = TX_NONE;
    uint32_t key = profile_choice(e, s->call, 0x414354U, 100U);
    s->fist.key = key < 95U ? SENDER_KEY_PADDLE :
                  (key < 99U ? SENDER_KEY_STRAIGHT : SENDER_KEY_BUG);
    set_fist_speed(s);
    s->voice.key_type = (uint8_t)s->fist.key;
    s->voice.tone_style = QSO_TONE_CLEAN;
    s->voice.pitch_hz = activator_pitch(e);
    s->uses_learner_name = profile_choice(e, s->call, 0x414e414dU, 100U) < 15U;
    s->omits_state = profile_choice(e, s->call, 0x4e4f5354U, 100U) < 10U;
    s->fb_strong = profile_choice(e, s->call, 0x4642354eU, 100U) < 10U;
    e->last_activator_pitch = s->voice.pitch_hz;
    qso_call_areas_park(&e->rng, s->call, e->park);
}

/* The new activator's point in its cycle (QG-56), with its own competing
 * hunters (QG-58). */
static void hunter_start_cycle(qso_engine_t *e, uint32_t now)
{
    station_t *s = hunt_activator(e);
    if (s == NULL) return;
    hunt_t *h = &e->hunt;
    char text[QSO_ENGINE_TX_TEXT_LEN];
    uint32_t point = draw(e, 100U);
    if (point < 30U) {
        h->state = HUNT_BUSY;
        hunter_schedule(e, s, TX_HUNT_CQ, now, 500U, 3000U);
    } else if (point < 55U) {
        h->state = HUNT_BUSY;
        hunter_reply_text(e, s, TX_HUNT_CQ, text, sizeof(text));
        start_transmission_from(e, s, TX_HUNT_CQ, text, now, draw_range(e, 100U, 800U));
    } else if (point < 80U) {
        h->state = HUNT_OTHER;
        do {
            qso_call_areas_generate(&e->rng, h->other_call, h->other_state);
        } while (strcmp(h->other_call, s->call) == 0);
        /* This hunter is the counterpart of the contact already in progress,
         * not a competitor for the learner's next invitation.  It must be
         * audible even when Active Callers is 1. */
        station_t *partner = spawn_caller(e, now);
        if (partner != NULL) {
            copy_text(partner->call, sizeof(partner->call), h->other_call);
            copy_text(partner->state, sizeof(partner->state), h->other_state);
            partner->pending = TX_NONE;
            h->rival = (int8_t)(partner - e->stations);
        }
        hunter_reply_text(e, s, TX_HUNT_OTHER_EXCHANGE, text, sizeof(text));
        start_transmission_from(e, s, TX_HUNT_OTHER_EXCHANGE, text, now,
                                draw_range(e, 0U, 700U));
    } else {
        h->state = HUNT_LISTEN;
        h->listen_since_ms = now;
    }
    /* The competing hunters are spread around the activator's pitch and
     * wait for its next invitation. */
    for (uint32_t i = 0; i < hunter_competitors(e); ++i) {
        station_t *rival = spawn_caller(e, now);
        if (rival == NULL) break;
        rival->pending = TX_NONE;
    }
    if (h->state == HUNT_LISTEN) hunter_round_start(e, now);
}

/* The first activator of a session is heard at once. */
static void hunter_tune_in(qso_engine_t *e, uint32_t now)
{
    hunter_new_activator(e, now);
    hunter_start_cycle(e, now);
}

/* D33, H11: every later move to a next activator plays the between-rounds
 * chime and shows GET READY! before the new activator is heard. The new
 * park shows at once; the random draws keep the order of a direct tune-in. */
static void hunter_move_on(qso_engine_t *e, uint32_t now)
{
    hunter_new_activator(e, now);
    e->hunt.state = HUNT_GET_READY;
    e->hunt.get_ready_until_ms = now + HUNT_GET_READY_MS;
    if (e->sink.cue != NULL) e->sink.cue(e->sink.ctx);
}

/* H5: the returned call is not the learner's: the Station details callsign
 * when set, otherwise the call the learner sent. */
static bool hunter_call_busted(const qso_engine_t *e)
{
    const char *expected = e->cfg.learner_call[0] != '\0' ? e->cfg.learner_call : e->hunt.sent;
    return e->hunt.call[0] != '\0' && strcmp(e->hunt.call, expected) != 0;
}

/* D35: the state of the learner's over. Any valid code is the hunter's,
 * whatever Station details say; only an unclear one is asked for again, and
 * a DX hunter is never asked (its closing thanks it as DX, D36). */
static void hunter_take_state(qso_engine_t *e, const parsed_over_t *over)
{
    hunt_t *h = &e->hunt;
    if (over->state_copy == STATE_CLEAR) {
        copy_text(h->hunter_state, sizeof(h->hunter_state), over->state);
        h->state_unclear = false;
    } else if (over->state_copy == STATE_UNCLEAR) {
        h->hunter_state[0] = '\0';
        h->state_unclear = qso_call_areas_is_us_or_canadian(h->sent);
    }
}

/* Both reports are in: the closing, unless the state was unclear and may
 * still be asked for (D35). The state never fails the Contact. */
static void hunter_close(qso_engine_t *e, station_t *s, uint32_t now)
{
    hunt_t *h = &e->hunt;
    if (h->state_unclear && h->state_queries < HUNT_MAX_STATE_QUERIES) {
        h->state_queries++;
        schedule(e, s, TX_HUNT_STATE_QUERY, now);
        return;
    }
    h->state_unclear = false;
    h->state = HUNT_CLOSING;
    schedule(e, s, TX_HUNT_CLOSING, now);
}

/* The activator returns the learner's call (QG-57): what it copied, usually
 * exactly the call sent and now and then a bust (H5, D30). */
static void hunter_answer_learner(qso_engine_t *e, station_t *s, uint32_t now)
{
    hunt_t *h = &e->hunt;
    if (h->attempt_open) {
        /* QG-41: the activator had returned the call and then moved on, so
         * this answer starts a new Attempt; the earlier one is Incomplete. */
        qso_log_row_t *row = add_log_row(e, s, true);
        copy_text(row->park, sizeof(row->park), e->park);
    }
    if (draw(e, 100U) < HUNT_MISCOPY_PERCENT) qso_callsign_bust(&e->rng, h->sent, h->call);
    else copy_text(h->call, sizeof(h->call), h->sent);
    h->attempt_open = true;
    h->queries = 0U;
    h->report_held = false;
    h->state = HUNT_EXCHANGE;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *o = &e->stations[i];
        if (!is_rival(e, o)) continue;
        o->selected = false;
        if (!o->transmitting) o->pending = TX_NONE;
    }
    schedule(e, s, TX_HUNT_EXCHANGE, now);
}

/* The activator's choice out of this round's overlap (QG-58): the learner
 * with a chance that is strong for 1-3 competing hunters and grows on later
 * calls, otherwise the strongest competing hunter heard. */
static void hunter_pick(qso_engine_t *e, station_t *s, uint32_t now)
{
    hunt_t *h = &e->hunt;
    if (h->round_learner) {
        bool strong = hunter_competitors(e) <= HUNT_STRONG_MAX_RIVALS;
        bool first = h->learner_calls <= 1U;
        uint32_t chance = strong ? (first ? HUNT_PICK_STRONG_FIRST : HUNT_PICK_STRONG_LATER) :
                                   (first ? HUNT_PICK_WEAK_FIRST : HUNT_PICK_WEAK_LATER);
        if (h->round_rivals == 0U || draw(e, 100U) < chance) {
            hunter_answer_learner(e, s, now);
            return;
        }
    }
    station_t *best = NULL;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *o = &e->stations[i];
        if (!is_rival(e, o) || !o->called_round) continue;
        if (best == NULL || o->voice.level_permille > best->voice.level_permille) best = o;
    }
    h->round_learner = false;
    h->round_rivals = 0U;
    if (best == NULL) return;
    e->learner_rst[0] = '\0';
    h->rival = (int8_t)(best - e->stations);
    copy_text(h->other_call, sizeof(h->other_call), best->call);
    copy_text(h->other_state, sizeof(h->other_state), best->state);
    h->state = HUNT_OTHER;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        if (is_rival(e, &e->stations[i])) e->stations[i].selected = false;
    }
    hunter_schedule(e, s, TX_HUNT_OTHER_EXCHANGE, now, 250U, 900U);
}

static void rival_transmission_ended(qso_engine_t *e, station_t *s, uint32_t now)
{
    hunt_t *h = &e->hunt;
    station_t *activator = hunt_activator(e);
    switch (s->sending_kind) {
    case TX_CALL:
        if (s->calls_made < UINT8_MAX) s->calls_made++;
        if (h->state == HUNT_LISTEN && s->selected) {
            s->called_round = true;
            if (h->round_rivals < UINT8_MAX) h->round_rivals++;
        }
        s->pending = TX_NONE;
        break;
    case TX_EXCHANGE:
        /* The worked hunter gave its report: the activator closes. */
        if (activator != NULL && h->rival == (int8_t)(s - e->stations)) {
            hunter_schedule(e, activator, TX_HUNT_OTHER_CLOSING, now, 300U, 900U);
        }
        break;
    default:
        break;
    }
}

static void hunter_transmission_ended(qso_engine_t *e, station_t *s, uint32_t now)
{
    hunt_t *h = &e->hunt;
    if (s != &e->stations[HUNT_ACTIVATOR]) {
        rival_transmission_ended(e, s, now);
        return;
    }
    h->listen_since_ms = now;
    switch (s->sending_kind) {
    case TX_HUNT_OTHER_CLOSING:
        if (h->rival >= 0) {
            /* The worked competing hunter leaves (QG-58). */
            free_station(e, &e->stations[h->rival]);
            h->rival = -1;
        }
        /* fall through */
    case TX_HUNT_CQ:
    case TX_HUNT_QRZ:
        /* H2 needs an invitation heard in full: one joined part-way through
         * at tune-in does not count. */
        if (!s->partial) h->invited = true;
        h->state = HUNT_LISTEN;
        hunter_round_start(e, now);
        break;
    case TX_HUNT_OTHER_EXCHANGE:
        if (h->rival >= 0) {
            /* A competing hunter answers on the air. */
            hunter_schedule(e, &e->stations[h->rival], TX_EXCHANGE, now, 300U, 900U);
        } else {
            /* The other hunter's reply, which the learner does not hear. */
            hunter_schedule(e, s, TX_HUNT_OTHER_CLOSING, now, 3000U, 5500U);
        }
        break;
    case TX_HUNT_EXCHANGE:
        s->exchange_done = true;
        h->state = hunter_call_busted(e) ? HUNT_BUST : HUNT_REPORT_DUE;
        break;
    case TX_HUNT_REPAIR:
        if (e->learner_rst[0] != '\0') {
            hunter_close(e, s, now);
        } else {
            h->state = HUNT_REPORT_DUE;
        }
        break;
    case TX_HUNT_FRAGMENT:
        h->state = HUNT_FRAGMENT;
        break;
    case TX_HUNT_AGN:
        h->state = HUNT_AGN;
        break;
    case TX_HUNT_STATE_QUERY:
        h->state = HUNT_STATE_QUERY;
        break;
    case TX_HUNT_CLOSING: {
        if (hunter_call_busted(e)) {
            /* QG-40: closed on a busted call, so no Contact; it moves on. */
            qso_log_row_t *row = add_log_row(e, s, true);
            copy_text(row->park, sizeof(row->park), e->park);
            e->learner_rst[0] = '\0';
            h->attempt_open = false;
            h->state = HUNT_BUSY;
            hunter_schedule(e, s, TX_HUNT_QRZ, now, 2000U, 4000U);
            break;
        }
        /* QG-41: the Attempt ends with the closing, a Contact (QG-40). */
        qso_log_row_t *row = add_log_row(e, s, false);
        copy_text(row->park, sizeof(row->park), e->park);
        e->score++;
        e->learner_rst[0] = '\0';
        h->attempt_open = false;
        h->state = HUNT_COUNTDOWN;
        h->countdown_until_ms = now + HUNT_COUNTDOWN_MS;
        break;
    }
    case TX_REPORT_REPEAT:
    case TX_STATE_REPEAT:
    case TX_CALL_REPEAT:
    case TX_PARK_REPEAT:
        /* D57: with the learner's report in hand it closes after answering. */
        if ((h->state == HUNT_REPORT_DUE || h->state == HUNT_AGN) && h->report_held) {
            hunter_close(e, s, now);
        }
        /* fall through */
    default:
        /* D57: an answer after the closing restarts the countdown. */
        if (h->state == HUNT_COUNTDOWN) h->countdown_until_ms = now + HUNT_COUNTDOWN_MS;
        break;
    }
}

/* NEXT (QG-24): Incomplete if an Attempt had started, then a new activator. */
static void hunter_next(qso_engine_t *e, uint32_t now)
{
    if (e->hunt.state == HUNT_GET_READY) return;
    station_t *s = hunt_activator(e);
    if (s != NULL && e->hunt.attempt_open) {
        qso_log_row_t *row = add_log_row(e, s, true);
        copy_text(row->park, sizeof(row->park), e->park);
    }
    e->over_open = false;
    e->over_len = 0U;
    e->over[0] = '\0';
    hunter_move_on(e, now);
}

/* A complete call as it is sent, a word of a parsed over (QG-57). */
static bool is_callsign(const char *token)
{
    return qso_callsign_shaped(token, strlen(token), QSO_CALLSIGN_SHAPE_COMPLETE);
}

static bool is_protocol_word(const char *token)
{
    static const char *const WORDS[] = {
        "DE", "CQ", "TU", "UR", "ES", "GD", "GM", "GA", "GE", "FB", "GL", "OM", "HI",
        "RR", "QSL", "73", "72", "EE", "AGN", "QRZ", "QRS", "QRL", "QRT", "RST", "POTA",
        "PSE", "TNX", "TKS", "BK", "KN", "SK", "AR", "P2P", "MY", "PARK", "ST", "QTH",
        "STATE", "CALL", "QSO", "WKD", "B4", "DUPE", "DUP", "QRQ", "REF", "NAME",
    };
    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); ++i) {
        if (strcmp(token, WORDS[i]) == 0) return true;
    }
    return false;
}

/* True when the digits of text form one group, as in a callsign sent in
 * one piece (VA7DV), unlike two calls run together (VA7DVVA7DV). */
static bool one_digit_group(const char *text)
{
    size_t groups = 0U;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        bool digit = isdigit((unsigned char)text[i]) != 0;
        if (digit && (i == 0U || !isdigit((unsigned char)text[i - 1U]))) groups++;
    }
    return groups <= 1U;
}

/* True when text is a proper part of the learner's Station details call
 * (D42): the activator takes it as a fragment, not as a busted call. */
static bool part_of_learner_call(const qso_engine_t *e, const char *text)
{
    const char *call = e->cfg.learner_call;
    return call[0] != '\0' && strcmp(text, call) != 0 && strstr(call, text) != NULL;
}

/*
 * The learner's complete call (QG-33, QG-57, D39): its Station details call,
 * whole or spread over consecutive words; otherwise any complete callsign
 * but the activator's, a word of its own or the longest run of consecutive
 * words that joins into one (one digit group, not followed into a state:
 * "K7ABC BC" is a call and a state). The decoder's output is the record.
 */
static bool hunter_call_in(const qso_engine_t *e, const station_t *s, const parsed_over_t *over,
                           char out[QSO_CALLSIGN_LEN])
{
    size_t first;
    size_t last;
    if (find_call(over->tokens, over->token_count, e->cfg.learner_call, &first, &last)) {
        copy_text(out, QSO_CALLSIGN_LEN, e->cfg.learner_call);
        return true;
    }
    for (size_t from = 0; from < over->token_count; ++from) {
        if (!call_part(over->tokens[from])) continue;
        bool found = false;
        for (size_t to = from; to < over->token_count && call_part(over->tokens[to]); ++to) {
            char joined[QSO_CALLSIGN_LEN];
            if (!join_words(over->tokens, from, to, joined) || strcmp(joined, s->call) == 0) break;
            /* D42: part of its Station details call is a fragment, no call. */
            if (part_of_learner_call(e, joined)) continue;
            if (is_callsign(joined) && (to == from || one_digit_group(joined))) {
                copy_text(out, QSO_CALLSIGN_LEN, joined);
                found = true;
                const char *next = to + 1U < over->token_count ? over->tokens[to + 1U] : "";
                if (qso_call_areas_is_state_code(next)) break;
            }
        }
        if (found) return true;
    }
    return false;
}

/* A plausible fragment of the learner's call (QG-57): a proper part of its
 * Station details call of 2 or more letters and digits (D42), sent whole or
 * spread over consecutive words (D39); any 2-4 characters when no Station
 * details callsign is set. */
static bool fragment_of(const char *call, const char *piece)
{
    size_t len = strlen(piece);
    if (call[0] == '\0') return len >= 2U && len <= 4U;
    return len >= 2U && len < strlen(call) && strstr(call, piece) != NULL;
}

static bool hunter_fragment_in(const qso_engine_t *e, const parsed_over_t *over,
                               char out[QSO_CALLSIGN_LEN])
{
    const char *call = e->cfg.learner_call;
    size_t from = 0U;
    while (from < over->token_count) {
        if (!call_part(over->tokens[from])) {
            ++from;
            continue;
        }
        size_t to = from;
        while (to + 1U < over->token_count && call_part(over->tokens[to + 1U])) ++to;
        /* The run as one fragment, else each of its words. */
        char joined[QSO_CALLSIGN_LEN];
        if (join_words(over->tokens, from, to, joined) && fragment_of(call, joined)) {
            copy_text(out, QSO_CALLSIGN_LEN, joined);
            return true;
        }
        for (size_t i = from; to > from && i <= to; ++i) {
            if (fragment_of(call, over->tokens[i])) {
                copy_text(out, QSO_CALLSIGN_LEN, over->tokens[i]);
                return true;
            }
        }
        from = to + 1U;
    }
    return false;
}

static void hunter_over(qso_engine_t *e, const parsed_over_t *over, uint32_t now)
{
    station_t *s = hunt_activator(e);
    hunt_t *h = &e->hunt;
    /* The activator hears only while it is not transmitting, and is not
     * on the air yet while GET READY! shows (H11). */
    if (s == NULL || s->transmitting || h->state == HUNT_GET_READY) return;
    if (over->qrs) slow_down(s);
    else if (over->qrq && h->attempt_open) speed_up(s);
    switch (h->state) {
    case HUNT_LISTEN:
    case HUNT_FRAGMENT: {
        char call[QSO_CALLSIGN_LEN];
        if (hunter_call_in(e, s, over, call)) {
            /* QG-57: the call the learner sent; a mis-decoded call is a bust
             * already (QG-33). Competing hunters of this round compete for
             * the answer (QG-58); a returned fragment addressed the learner. */
            copy_text(h->sent, sizeof(h->sent), call);
            if (over->has_rst) copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
            hunter_take_state(e, over);
            if (h->state == HUNT_FRAGMENT) {
                hunter_answer_learner(e, s, now);
                return;
            }
            h->round_learner = true;
            if (h->learner_calls < UINT8_MAX) h->learner_calls++;
            if (h->round_rivals == 0U && !rivals_busy(e)) hunter_answer_learner(e, s, now);
            return;
        }
        char fragment[QSO_CALLSIGN_LEN];
        if (hunter_fragment_in(e, over, fragment) && h->round_rivals == 0U && !rivals_busy(e)) {
            /* H3 starts once the fragment has been returned. */
            copy_text(h->fragment, sizeof(h->fragment), fragment);
            h->queries = 0U;
            schedule(e, s, TX_HUNT_FRAGMENT, now);
        }
        return;
    }
    case HUNT_BUST: {
        if (over->token_count == 0U) return;
        if (over->has_rst) copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
        hunter_take_state(e, over);
        const char *expected = e->cfg.learner_call[0] != '\0' ? e->cfg.learner_call : h->sent;
        h->queries = 0U;
        char sent[QSO_CALLSIGN_LEN];
        const char *call = hunter_call_in(e, s, over, sent) ? sent : NULL;
        if (over_names(over, expected)) call = expected;
        if (call != NULL && strcmp(call, h->call) != 0) {
            /* The learner repaired the call, or sent another one, which the
             * activator returns exactly (QG-57). */
            copy_text(h->call, sizeof(h->call), call);
            copy_text(h->sent, sizeof(h->sent), call);
            h->state = HUNT_EXCHANGE;
            schedule(e, s, TX_HUNT_REPAIR, now);
        } else if (over->has_rst) {
            /* R, RR, QSL or a report alone leave the bust in its log. */
            h->state = HUNT_CLOSING;
            schedule(e, s, TX_HUNT_CLOSING, now);
        } else {
            schedule(e, s, TX_REPEAT, now);
        }
        return;
    }
    case HUNT_REPORT_DUE:
    case HUNT_AGN: {
        if (over->token_count == 0U) return;
        h->queries = 0U;
        tx_kind_t answer = hunt_field_answer(over);
        if (answer != TX_NONE) {
            /* D57: it answers the question; a report sent with it is kept,
             * so the learner's next over closes the contact. */
            if (over->has_rst) {
                copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
                hunter_take_state(e, over);
                h->report_held = true;
            }
            schedule(e, s, answer, now);
            return;
        }
        if (over->has_rst && !s->agn_asked && strcmp(s->report, "33N") == 0 &&
            draw(e, 100U) < HUNT_WEAK_AGN_PERCENT) {
            /* QG-73, H8: it hears the learner weakly and asks again once. */
            s->agn_asked = true;
            schedule(e, s, TX_HUNT_AGN, now);
        } else if (over->has_rst) {
            copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
            hunter_take_state(e, over);
            hunter_close(e, s, now);
        } else if (over->qrs || over->qrq) {
            h->state = HUNT_EXCHANGE;
            schedule(e, s, TX_HUNT_EXCHANGE, now);
        } else if (over->agn || over->other_query || over->qsl_query ||
                   over_names(over, h->call)) {
            /* D57: a question it has no field for (NAME?, QSL?) gets the
             * exchange again, like AGN?. */
            s->repeat_asked = over->agn;
            h->state = HUNT_EXCHANGE;
            schedule(e, s, TX_HUNT_EXCHANGE, now);
        } else if (h->report_held) {
            hunter_close(e, s, now);
        } else {
            schedule(e, s, TX_HUNT_AGN, now);
        }
        return;
    }
    case HUNT_COUNTDOWN: {
        /* D57: after its closing it still answers a question: its call for
         * CALL? or AGN?, R TU 73 for QSL?, any other field as asked. */
        tx_kind_t answer = hunt_field_answer(over);
        if (answer == TX_NONE && over->agn) answer = TX_CALL_REPEAT;
        if (answer == TX_NONE && over->qsl_query) answer = TX_THANKS;
        if (answer == TX_NONE) return;
        schedule(e, s, answer, now);
        h->countdown_until_ms = now + HUNT_COUNTDOWN_MS;
        return;
    }
    case HUNT_STATE_QUERY:
        /* H12: its answer, perhaps with the report again (D35). */
        if (over->token_count == 0U) return;
        if (over->has_rst) copy_text(e->learner_rst, sizeof(e->learner_rst), over->rst);
        if (over->state_copy == STATE_NONE) h->state_unclear = true;
        hunter_take_state(e, over);
        hunter_close(e, s, now);
        return;
    default:
        return;
    }
}

/*
 * QG-57: widens the returned fragment by up to two characters of the
 * learner's call, toward the prefix first, keeping it short of the whole
 * call. False when there is nothing to widen: no Station details callsign,
 * or the fragment is not in it or already one character short of it.
 */
static bool hunter_broaden_fragment(qso_engine_t *e)
{
    hunt_t *h = &e->hunt;
    const char *call = e->cfg.learner_call;
    const char *at = call[0] != '\0' && h->fragment[0] != '\0' ? strstr(call, h->fragment) : NULL;
    if (at == NULL) return false;
    size_t len = strlen(call);
    size_t start = (size_t)(at - call);
    size_t end = start + strlen(h->fragment);
    for (unsigned grow = 0; grow < 2U && end - start + 1U < len; ++grow) {
        if (start > 0U) start--;
        else end++;
    }
    if (end - start == strlen(h->fragment)) return false;
    char wider[QSO_CALLSIGN_LEN];
    memcpy(wider, &call[start], end - start);
    wider[end - start] = '\0';
    copy_text(h->fragment, sizeof(h->fragment), wider);
    return true;
}

/* Listening timeouts and the countdown (QG-24, QG-57). */
static void hunter_tick(qso_engine_t *e, uint32_t now)
{
    hunt_t *h = &e->hunt;
    if (h->state == HUNT_COUNTDOWN) {
        const station_t *a = &e->stations[HUNT_ACTIVATOR];
        bool answering = a->phase != PHASE_FREE && (a->transmitting || a->pending != TX_NONE);
        /* D57: an over the learner is still sending may be a question. */
        if (now >= h->countdown_until_ms && !answering && !e->over_open) {
            hunter_move_on(e, now);
        }
        return;
    }
    if (h->state == HUNT_GET_READY) {
        if (now >= h->get_ready_until_ms) hunter_start_cycle(e, now);
        return;
    }
    station_t *s = hunt_activator(e);
    if (s == NULL || s->transmitting || s->pending != TX_NONE || e->over_open) return;
    if (h->state == HUNT_LISTEN && (h->round_learner || h->round_rivals > 0U) &&
        !rivals_busy(e)) {
        /* The calls of this round are over: the activator picks (QG-58). */
        hunter_pick(e, s, now);
        return;
    }
    uint32_t since = h->listen_since_ms > e->last_over_end_ms ?
                     h->listen_since_ms : e->last_over_end_ms;
    switch (h->state) {
    case HUNT_LISTEN:
        if (now - since >= HUNT_LISTEN_MS && !rivals_busy(e)) {
            h->state = HUNT_BUSY;
            hunter_schedule(e, s, TX_HUNT_CQ, now, 200U, 800U);
        }
        break;
    case HUNT_FRAGMENT:
        if (now - since < HUNT_LISTEN_MS) break;
        if (h->queries < 1U) {
            /* QG-57: one broader fragment before the activator moves on. */
            h->queries++;
            schedule(e, s, hunter_broaden_fragment(e) ? TX_HUNT_FRAGMENT : TX_REPEAT, now);
        } else {
            h->state = HUNT_BUSY;
            schedule(e, s, TX_HUNT_QRZ, now);
        }
        break;
    case HUNT_BUST:
        if (now - since < HUNT_REPORT_WAIT_MS) break;
        if (h->queries < 1U) {
            h->queries++;
            schedule(e, s, TX_REPEAT, now);
        } else {
            h->state = HUNT_BUSY;
            schedule(e, s, TX_HUNT_QRZ, now);
        }
        break;
    case HUNT_REPORT_DUE:
    case HUNT_AGN:
        if (now - since < HUNT_REPORT_WAIT_MS) break;
        if (h->queries < HUNT_MAX_QUERIES) {
            h->queries++;
            schedule(e, s, TX_HUNT_AGN, now);
        } else {
            /* It moves on; the Attempt stays open until NEXT (QG-41). */
            h->state = HUNT_BUSY;
            schedule(e, s, TX_HUNT_QRZ, now);
        }
        break;
    case HUNT_STATE_QUERY:
        /* No answer: it asks once more, then closes (D35). */
        if (now - since >= HUNT_REPORT_WAIT_MS) hunter_close(e, s, now);
        break;
    default:
        break;
    }
}


static void station_transmission_ended(qso_engine_t *e, station_t *s, uint32_t now)
{
    s->transmitting = false;
    e->voice_free_at_ms[s->voice_index] = now + VOICE_TAIL_MS;
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) {
        hunter_transmission_ended(e, s, now);
        return;
    }
    switch (s->sending_kind) {
    case TX_CALL:
        if (s->calls_made < UINT8_MAX) s->calls_made++;
        if (s->phase != PHASE_CALLING) break;
        e->last_call_end_ms = now;
        if (s->prompt) {
            /* Invited again while it was calling: it answers next. */
            schedule(e, s, TX_CALL, now);
        } else {
            /* QG-52, D40: its own backoff, longer after each unanswered
             * call up to a bound, so a patient caller keeps calling. */
            uint32_t steps = s->calls_made < CALLER_BACKOFF_STEPS ? s->calls_made :
                                                                    CALLER_BACKOFF_STEPS;
            s->pending = TX_CALL;
            s->next_action_ms = now + s->backoff_ms + steps * CALLER_BACKOFF_STEP_MS +
                                draw(e, 500U);
        }
        break;
    case TX_QUERY:
        if (s->phase != PHASE_CALLING) break;
        e->last_call_end_ms = now;
        s->pending = TX_CALL;
        s->next_action_ms = now + s->backoff_ms + draw(e, 500U);
        break;
    case TX_EXCHANGE:
        s->waiting_since_ms = now;
        if (s->p2p == P2P_EXCHANGE) {
            /* The park is on the air; the learner's normal exchange follows. */
            s->p2p = P2P_AWAIT_REPORT;
            s->park_sent = true;
            e->learner_rst[0] = '\0';
            break;
        }
        s->exchange_done = true;
        /* A11: faint, or keyed with an error that was not corrected. */
        s->hard_copy = s->signal == SIGNAL_FAINT ||
                       (strchr(s->keyed, '~') != NULL && strchr(s->keyed, '^') == NULL);
        if (s->p2p == P2P_NONE && s->clarification != 0U && !s->clarification_asked) {
            s->clarification_asked = true;
            tx_kind_t query = s->clarification == 1U ? TX_RST_QUERY :
                              (s->clarification == 2U ? TX_STATE_QUERY : TX_CALL_QUERY);
            schedule(e, s, query, now);
        }
        break;
    case TX_REPEAT:
    case TX_STATE_REPEAT:
        /* The learner asked and got it again: TU is due (A12). */
        if (s->exchange_done) s->hard_copy = false;
        s->waiting_since_ms = now;
        break;
    case TX_FINAL:
    case TX_THANKS:
        free_station(e, s);
        break;
    case TX_CALL_ASK:
        /* D57: it waits for the call unless the learner has moved on. */
        if (e->asking != (int8_t)(s - e->stations)) free_station(e, s);
        break;
    case TX_CORRECTION:
        if (s->bust == BUST_CORRECTING) s->bust = BUST_AWAIT_ACK;
        if (s->report_sent) s->exchange_done = true;
        s->waiting_since_ms = now;
        break;
    default:
        s->waiting_since_ms = now;
        break;
    }
}

/*
 * An Activator-mode caller about to call (QG-52): it waits while the learner
 * works someone else, except one out-of-turn call of an unruly caller, and
 * while it has backed off. A repeat call the learner let pass is a failed
 * opportunity (QG-55); now and then a waiting hunter checks the quiet
 * activator by sending the activator's callsign with a question mark.
 * False when the call does not go out now.
 */
static bool caller_may_call(qso_engine_t *e, station_t *s, uint32_t now)
{
    if (e->asking >= 0) {
        /* D57: the pileup lets the caller asking for the call finish. */
        s->next_action_ms = now + 300U;
        return false;
    }
    if (s->held) {
        hold_caller(s, now);
        return false;
    }
    if (e->worked >= 0) {
        if (!s->unruly || s->out_of_turn_done || s->pending != TX_CALL) {
            hold_caller(s, now);
            return false;
        }
        s->out_of_turn_done = true;
        return true;
    }
    if (s->prompt) return true;
    /* A repeat: once the round it called in is over and the pileup has been
     * quiet for its backoff, so the callers' repeats form the next round. */
    uint32_t quiet = e->last_call_end_ms > e->last_over_end_ms ? e->last_call_end_ms :
                                                                 e->last_over_end_ms;
    bool same_round = s->round_called == e->round && e->round_active;
    if (same_round || now < quiet + s->backoff_ms) {
        uint32_t at = quiet + s->backoff_ms;
        s->next_action_ms = (at > now ? at : now) + draw_range(e, 100U, 600U);
        return false;
    }
    if (s->pending != TX_CALL) return true;
    if (e->last_call_end_ms > e->last_over_end_ms && !e->missed_marked) note_missed(e);
    if (draw(e, 100U) < CALLER_QUERY_PERCENT) s->pending = TX_QUERY;
    return true;
}

/* ------------------------------------------------------------ extras */

typedef struct {
    char words[MAX_TOKENS + 2][QSO_CALLSIGN_LEN];
    size_t count;
} words_t;

static void words_split(const char *text, words_t *w)
{
    w->count = 0U;
    for (const char *p = text; *p != '\0' && w->count < MAX_TOKENS;) {
        while (*p == ' ') ++p;
        size_t len = 0U;
        while (p[len] != '\0' && p[len] != ' ') ++len;
        if (len == 0U) break;
        size_t keep = len < QSO_CALLSIGN_LEN - 1U ? len : QSO_CALLSIGN_LEN - 1U;
        memcpy(w->words[w->count], p, keep);
        w->words[w->count][keep] = '\0';
        w->count++;
        p += len;
    }
}

static size_t words_find(const words_t *w, const char *a, const char *b)
{
    for (size_t i = 0; i < w->count; ++i) {
        if (token_is(w->words[i], a, b)) return i;
    }
    return w->count;
}

static void words_insert(words_t *w, size_t at, const char *word)
{
    if (w->count >= MAX_TOKENS + 2U) return;
    if (at > w->count) at = w->count;
    memmove(w->words[at + 1U], w->words[at], (w->count - at) * sizeof(w->words[0]));
    copy_text(w->words[at], sizeof(w->words[at]), word);
    w->count++;
}

static void words_join(const words_t *w, char *out, size_t size)
{
    size_t n = 0U;
    out[0] = '\0';
    for (size_t i = 0; i < w->count; ++i) {
        int written = snprintf(out + n, size - n, "%s%s", i > 0U ? " " : "", w->words[i]);
        if (written < 0 || (size_t)written >= size - n) return;
        n += (size_t)written;
    }
}

/* The transmission an extra rides on: a station's exchange or its closing. */
static bool extra_fits(const qso_engine_t *e, extra_t extra, tx_kind_t kind)
{
    bool closing_extra = extra == EXTRA_GL ||
                         (e->cfg.role == QSO_GAME_ROLE_HUNTER && extra == EXTRA_RR);
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) {
        return closing_extra ? kind == TX_HUNT_CLOSING : kind == TX_HUNT_EXCHANGE;
    }
    return closing_extra ? kind == TX_FINAL : kind == TX_EXCHANGE;
}

/*
 * QG-73: about 1 Attempt in 8 adds one restrained extra to the station's
 * exchange or closing: RR, GD (the only greeting in V1), GL, the report
 * in full and then cut, or a short optional question.
 */
static bool is_bk(const char *word)
{
    return strcmp(word, "<BK>") == 0 || strcmp(word, "BK") == 0;   /* D43 */
}

static void add_extra(qso_engine_t *e, station_t *s, tx_kind_t kind, char *text, size_t size)
{
    if (s->extra == EXTRA_NONE || !extra_fits(e, (extra_t)s->extra, kind)) return;
    words_t w;
    words_split(text, &w);
    size_t start = w.count > 0U && is_bk(w.words[0]) ? 1U : 0U;
    size_t report = words_find(&w, s->report, NULL);
    size_t ur = words_find(&w, "UR", NULL);
    size_t before_report = ur < report ? ur : report;
    switch ((extra_t)s->extra) {
    case EXTRA_RR:
        if (start < w.count && strcmp(w.words[start], "R") == 0) {
            copy_text(w.words[start], sizeof(w.words[start]), "RR");
        } else {
            words_insert(&w, start, "RR");
        }
        break;
    case EXTRA_GD:
        words_insert(&w, before_report, "GD");
        break;
    case EXTRA_GL: {
        size_t at = words_find(&w, "73", NULL);
        if (at < w.count) at++;
        else if (w.count >= 2U && strcmp(w.words[w.count - 1U], "E") == 0) at = w.count - 2U;
        words_insert(&w, at, "GL");
        break;
    }
    case EXTRA_FULL_CUT: {
        char full[QSO_ENGINE_RST_LEN];
        if (report >= w.count || !qso_engine_expand_rst(s->report, full)) return;
        if (report + 1U < w.count && strcmp(w.words[report + 1U], s->report) == 0) {
            copy_text(w.words[report], sizeof(w.words[report]), full);
        } else {
            words_insert(&w, report, full);
        }
        break;
    }
    case EXTRA_QUESTION: {
        size_t at = w.count > 0U && is_bk(w.words[w.count - 1U]) ? w.count - 1U : w.count;
        words_insert(&w, at, "HW?");
        break;
    }
    case EXTRA_NONE:
    default:
        return;
    }
    s->extra = EXTRA_NONE;
    words_join(&w, text, size);
}

static void station_tick(qso_engine_t *e, station_t *s, uint32_t now)
{
    if (s->phase == PHASE_FREE) return;
    if (s->transmitting) {
        feed_audio(e, s, now);
        if (now >= s->tx_end_ms) station_transmission_ended(e, s, now);
        return;
    }
    bool activator = e->cfg.role == QSO_GAME_ROLE_ACTIVATOR;
    if (activator && e->asking == (int8_t)(s - e->stations) && s->pending == TX_NONE &&
        !e->over_open && now - s->tx_end_ms >= CALL_ASK_WAIT_MS) {
        /* D57: no call came back; it leaves and the pileup goes on. */
        free_station(e, s);
        return;
    }
    if (activator && s->phase == PHASE_CALLING && now - s->joined_ms >= s->patience_ms &&
        !e->over_open && now - s->tx_end_ms >= CALLER_LISTEN_MS) {
        /* D40: its patience is used up, calling or waiting (QG-52). It
         * listens for an answer after its call and never leaves while the
         * learner is sending: that over may be answering it. */
        free_station(e, s);
        return;
    }
    if (s->pending == TX_NONE || now < s->next_action_ms) return;
    /* D56: standing by, a caller does not call and the worked caller holds
     * its reply. */
    if (activator && ((e->pileup_standby && s->phase == PHASE_CALLING) ||
                      (e->worked_standby && e->worked >= 0 && s == &e->stations[e->worked]))) {
        return;
    }
    /* Stations wait for the learner's over to end; competing hunters call
     * over the learner (QG-58). */
    bool rival_call = !activator && s != &e->stations[HUNT_ACTIVATOR] && s->pending == TX_CALL;
    if (e->over_open && s->pending != TX_FINAL && !rival_call) {
        s->next_action_ms = now + 300U;
        return;
    }
    if (free_voice(e, s, now) < 0) {
        /* All four voices are on the air: wait for a later round (QG-52). */
        s->next_action_ms = now + 200U;
        return;
    }
    if (activator && s->phase == PHASE_CALLING) {
        if (!caller_may_call(e, s, now)) return;
        s->round_called = e->round;
        s->prompt = false;
        e->round_active = true;
        if (s->pending == TX_CALL) e->last_caller = (int8_t)(s - e->stations);
    }
    char text[QSO_ENGINE_TX_TEXT_LEN];
    tx_kind_t kind = s->pending;
    if (activator) activator_reply_text(e, s, kind, text, sizeof(text));
    else hunter_reply_text(e, s, kind, text, sizeof(text));
    add_extra(e, s, kind, text, sizeof(text));
    start_transmission(e, s, kind, text, now);
}

/* ------------------------------------------------------------ overs */

static void over_append(qso_engine_t *e, const char *text)
{
    size_t len = strlen(text);
    if (e->over_len + len >= sizeof(e->over)) {
        /* Keep the newest text: drop the oldest word. */
        const char *space = strchr(e->over, ' ');
        size_t drop = space != NULL ? (size_t)(space - e->over) + 1U : e->over_len;
        memmove(e->over, e->over + drop, e->over_len - drop + 1U);
        e->over_len -= drop;
        e->memory_mark = e->memory_mark > drop ? e->memory_mark - drop : 0U;
        if (e->over_len + len >= sizeof(e->over)) return;
    }
    memcpy(e->over + e->over_len, text, len + 1U);
    e->over_len += len;
}

/* QG-13: the sending field is a bounded session history. When the next
 * decoded unit cannot fit, clear the full field before appending it. */
static void sending_append(qso_engine_t *e, const char *text)
{
    size_t len = strlen(text);
    if (len >= sizeof(e->sending)) {
        text += len - (sizeof(e->sending) - 1U);
        len = sizeof(e->sending) - 1U;
    }
    if (e->sending_len + len >= sizeof(e->sending)) {
        e->sending_len = 0U;
        e->sending[0] = '\0';
    }
    memcpy(e->sending + e->sending_len, text, len + 1U);
    e->sending_len += len;
}

static void erase_previous_word(char *text, size_t *length)
{
    size_t len = *length;
    while (len > 0U && text[len - 1U] == ' ') --len;
    while (len > 0U && text[len - 1U] != ' ') --len;
    text[len] = '\0';
    *length = len;
}

static void open_over(qso_engine_t *e)
{
    if (e->over_open) return;
    e->over_open = true;
    e->over_len = 0U;
    e->over[0] = '\0';
    e->memory_mark = 0U;
}

static void end_over(qso_engine_t *e, uint32_t now)
{
    if (!e->over_open) return;
    e->over_open = false;
    e->last_over_end_ms = now;
    e->missed_marked = false;          /* a new round of the pileup */
    parsed_over_t over;
    parse_over(e->over, &over);
    e->learner_bk = over.hand_back;
    if (e->ended) return;
    if (e->cfg.role == QSO_GAME_ROLE_ACTIVATOR) activator_over(e, &over, now);
    else hunter_over(e, &over, now);
}

/* ------------------------------------------------------------ public API */

size_t qso_engine_size(void)
{
    return sizeof(qso_engine_t);
}

void qso_engine_init(qso_engine_t *e, const qso_engine_config_t *config,
                     const qso_audio_sink_t *sink, qso_utc_fn utc, void *utc_ctx,
                     uint32_t now_ms)
{
    if (e == NULL || config == NULL) return;
    memset(e, 0, sizeof(*e));
    e->cfg = *config;
    e->cfg.learner_call[QSO_CALLSIGN_LEN - 1U] = '\0';
    e->cfg.learner_name[QSO_ENGINE_NAME_LEN - 1U] = '\0';
    e->cfg.learner_state[QSO_STATE_LEN - 1U] = '\0';
    if (e->cfg.min_wpm < MIN_STATION_WPM) e->cfg.min_wpm = MIN_STATION_WPM;
    if (e->cfg.max_wpm < e->cfg.min_wpm) e->cfg.max_wpm = e->cfg.min_wpm;
    if (sink != NULL) e->sink = *sink;
    e->utc = utc;
    e->utc_ctx = utc_ctx;
    e->rng_state = config->seed != 0U ? config->seed : 0x9E3779B9U;
    e->rng.next = engine_random;
    e->rng.ctx = e;
    /* A nonlinear mix of the seed: xorshift is linear, so a plain XOR would
     * tie this stream to the main one. */
    uint32_t mixed = e->rng_state * 0x9E3779B1U;
    mixed ^= mixed >> 16;
    mixed *= 0x85EBCA6BU;
    mixed ^= mixed >> 13;
    e->special_rng_state = mixed != 0U ? mixed : 0x9E3779B9U;
    e->special_rng.next = special_random;
    e->special_rng.ctx = e;
    /* A second, different mix for the phrasing stream. */
    mixed = e->rng_state * 0xC2B2AE35U;
    mixed ^= mixed >> 15;
    mixed *= 0x27D4EB2FU;
    mixed ^= mixed >> 16;
    e->phrasing_rng_state = mixed != 0U ? mixed : 0x85EBCA6BU;
    e->phrasing_rng.next = phrasing_random;
    e->phrasing_rng.ctx = e;
    e->now_ms = now_ms;
    e->worked = -1;
    e->last_caller = -1;
    e->asking = -1;
    for (size_t v = 0; v < QSO_ENGINE_MAX_VOICES; ++v) e->voice_owner[v] = -1;
    e->state = ACT_START;
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) hunter_tune_in(e, now_ms);
    else qso_call_areas_park(&e->rng, e->cfg.learner_call, e->park);
}

void qso_engine_set_learner_wpm(qso_engine_t *e, uint8_t wpm)
{
    if (e != NULL && wpm > 0U) e->cfg.learner_wpm = wpm;
}

/* QG-92: the Wrench panel's Active Callers. A higher count applies from the
 * next refill or round. A lower one also clears the waiting pileup, so the
 * learner can ease off at once: in Activator mode every caller still calling
 * leaves (the one in an open Attempt stays); in Hunter mode every competing
 * hunter leaves, except one already in an exchange with the bot activator. */
void qso_engine_set_active_callers(qso_engine_t *e, uint8_t callers)
{
    if (e == NULL || callers < 1U) return;
    bool lower = callers < e->cfg.active_callers;
    e->cfg.active_callers = callers;
    if (!lower) return;
    bool hunter = e->cfg.role == QSO_GAME_ROLE_HUNTER;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING) continue;
        if (hunter && (i == HUNT_ACTIVATOR || (int)i == e->hunt.rival)) continue;
        free_station(e, s);
    }
}

/* QG-90: the word a transmitting station was keying at now, from its start;
 * a word whose keying is complete is not sent again. */
static uint16_t pause_resume_segment(const station_t *s, uint32_t now)
{
    /* The segment playing at now: segments end at fed_until_ms. */
    uint16_t heard = s->seg_fed;
    uint32_t end = s->fed_until_ms;
    while (heard > 0U) {
        uint32_t start = end - s->segments[heard - 1U].duration_ms;
        if (start <= now) {
            if (end > now) heard--;
            break;
        }
        end = start;
        heard--;
    }
    uint16_t resume = 0U;
    for (uint8_t w = 0; w < s->word_start_count; ++w) {
        uint16_t start = s->word_starts[w];
        /* The gap before a word belongs to the word that is complete. */
        if (start <= heard || (start == heard + 1U && !s->segments[heard].tone)) {
            resume = start;
        }
    }
    return resume;
}

void qso_engine_pause(qso_engine_t *e, uint32_t now_ms)
{
    if (e == NULL) return;
    bool rewound = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        station_t *s = &e->stations[i];
        if (s->phase == PHASE_FREE || !s->transmitting || now_ms >= s->tx_end_ms) continue;
        uint16_t resume = pause_resume_segment(s, now_ms);
        if (resume >= s->seg_count) continue;
        uint32_t remaining = 0U;
        for (uint16_t k = resume; k < s->seg_count; ++k) remaining += s->segments[k].duration_ms;
        s->seg_fed = resume;
        s->fed_until_ms = now_ms;
        s->tx_end_ms = now_ms + remaining;
        rewound = true;
    }
    /* The keying queued ahead stops now; the next tick feeds from the word. */
    if (rewound && e->sink.silence != NULL) e->sink.silence(e->sink.ctx);
}

void qso_engine_learner_key(qso_engine_t *e, bool down, bool from_memory, uint32_t now_ms)
{
    if (e == NULL) return;
    (void)from_memory;
    e->now_ms = now_ms;
    if (down) open_over(e);
    e->key_down = down;
    e->last_key_ms = now_ms;
}

void qso_engine_learner_text(qso_engine_t *e, const char *text, bool from_memory,
                             uint32_t now_ms)
{
    if (e == NULL || text == NULL || text[0] == '\0') return;
    (void)from_memory;
    e->now_ms = now_ms;
    if (strcmp(text, " ") == 0) {
        if (!e->over_open) return;
        if (e->over_len > 0U && e->over[e->over_len - 1U] != ' ') {
            over_append(e, " ");
            sending_append(e, " ");
        }
        if (over_has_turn_marker(e->over)) end_over(e, now_ms);
        return;
    }
    open_over(e);
    over_append(e, text);
    sending_append(e, text);
    /* Decoded CHARACTER delivery is authoritative input, not optional
     * telemetry. Refresh the silence clock here so a lost raw edge cannot
     * split one callsign into single-character overs. */
    e->last_key_ms = now_ms;
}

bool qso_engine_is_error_signal(const char *pattern)
{
    if (pattern == NULL) return false;
    size_t len = strlen(pattern);
    if (len < ERROR_SIGNAL_MIN_DITS) return false;
    for (size_t i = 0; i < len; ++i) {
        if (pattern[i] != '.') return false;
    }
    return true;
}

void qso_engine_learner_erase_word(qso_engine_t *e, uint32_t now_ms)
{
    if (e == NULL || !e->over_open) return;
    e->now_ms = now_ms;
    erase_previous_word(e->over, &e->over_len);
    erase_previous_word(e->sending, &e->sending_len);
    if (e->memory_mark > e->over_len) e->memory_mark = e->over_len;
    if (e->memory_sending_mark > e->sending_len) e->memory_sending_mark = e->sending_len;
    /* A decoded error signal is input like a character: it keeps the over
     * open even when the raw key edges were lost. */
    e->last_key_ms = now_ms;
}

static const char *keyer_label(const qso_engine_t *e);

qso_memory_action_t qso_engine_memory_press(qso_engine_t *e, uint32_t now_ms)
{
    qso_memory_action_t action = { QSO_MEMORY_NONE, "" };
    if (e == NULL || e->ended) return action;
    e->now_ms = now_ms;
    if (e->memory_sending) {
        action.kind = QSO_MEMORY_CANCEL;
        return action;
    }
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) {
        /* NEXT sends nothing, so only a key held down blocks it (QG-24). */
        if (!e->key_down) hunter_next(e, now_ms);
        return action;
    }
    if (e->over_open) return action;
    const char *call = e->cfg.learner_call;
    if (call[0] == '\0') return action;
    const char *label = keyer_label(e);
    if (strcmp(label, "QRL?") == 0) {
        snprintf(action.text, sizeof(action.text), "QRL? DE %s %s", call, call);
    } else if (strcmp(label, "TU") == 0) {
        snprintf(action.text, sizeof(action.text), "<BK> TU ES 73 DE %s E E", call);
    } else {
        snprintf(action.text, sizeof(action.text), "CQ POTA DE %s K", call);
    }
    action.kind = QSO_MEMORY_SEND;
    e->memory_sending = true;
    open_over(e);
    e->memory_mark = e->over_len;
    e->memory_sending_mark = e->sending_len;
    e->last_key_ms = now_ms;
    return action;
}

void qso_engine_memory_finished(qso_engine_t *e, bool completed, uint32_t now_ms)
{
    if (e == NULL || !e->memory_sending) return;
    e->now_ms = now_ms;
    e->memory_sending = false;
    e->last_key_ms = now_ms;
    if (completed || !e->over_open) return;
    /* A cancelled memory was never sent (QG-23): drop its text. */
    e->over_len = e->memory_mark;
    e->over[e->over_len] = '\0';
    e->sending_len = e->memory_sending_mark;
    e->sending[e->sending_len] = '\0';
    if (e->over_len == 0U && !e->key_down) e->over_open = false;
}

void qso_engine_tick(qso_engine_t *e, uint32_t now_ms)
{
    if (e == NULL) return;
    e->now_ms = now_ms;
    if (e->over_open && !e->key_down && !e->memory_sending &&
        now_ms - e->last_key_ms >= OVER_SILENCE_MS) {
        if (e->over_len == 0U) e->over_open = false;
        else end_over(e, now_ms);
    }
    if (e->ended) return;
    if (e->state == ACT_LISTEN && now_ms >= e->state_until_ms) e->state = ACT_RUN;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) station_tick(e, &e->stations[i], now_ms);
    if (e->round_active) {
        /* The round ends when no caller is on the air any more. */
        bool on_air = false;
        for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
            const station_t *s = &e->stations[i];
            if (s->phase == PHASE_CALLING && s->transmitting) on_air = true;
        }
        if (!on_air) {
            e->round++;
            e->round_active = false;
        }
    }
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) hunter_tick(e, now_ms);
    if (e->worked >= 0) {
        station_t *s = &e->stations[e->worked];
        uint32_t since = s->waiting_since_ms > e->last_over_end_ms ?
                         s->waiting_since_ms : e->last_over_end_ms;
        if (!s->transmitting && s->pending == TX_NONE && !e->over_open && !e->worked_standby &&
            now_ms - since >= CALLER_GIVE_UP_MS) {
            if (s->exchange_done && s->bust == BUST_NONE &&
                s->p2p != P2P_AWAIT_REPORT && e->learner_rst[0] != '\0') {
                /* D31: silence cannot undo an exchange that already met the
                 * Contact rule.  Close it normally so both reports are logged. */
                count_contact(e, s, now_ms);
            } else {
                /* QG-41: the caller gives up; the pileup gets its turn. */
                end_attempt_incomplete(e);
                callers_call_again(e, now_ms);
            }
        }
    }
}

/* ------------------------------------------------------------ coaching */

typedef struct {
    qso_stage_t stage;
    const char *message;
    const char *keyer;
    char fragment[FRAGMENT_MAX + 1];  /* A5+: SEND CALLSIGN PART (<frag>?) */
} coaching_t;

/* D44: a caller invited to call (the pileup reopened after a TU, CQ, QRZ? or
 * "?", or a fragment selected it) has not answered yet: coaching keeps
 * listening until it does. */
static bool invited_not_answered(const station_t *s)
{
    return s->phase == PHASE_CALLING && s->prompt && s->pending == TX_CALL && !s->transmitting;
}

/* The callers the learner has to choose from (A5, A7): those that answered
 * a fragment, otherwise every caller that has called, in either case once
 * it has answered its latest invitation. *easiest is the one easiest to
 * copy: the strongest, then the slowest (QG-55). */
static size_t pileup_choices(const qso_engine_t *e, const station_t **easiest)
{
    bool any_selected = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *s = &e->stations[i];
        if (s->phase == PHASE_CALLING && s->selected) any_selected = true;
    }
    size_t n = 0U;
    *easiest = NULL;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING || s->p2p != P2P_NONE || invited_not_answered(s)) continue;
        if (any_selected ? !s->selected : s->calls_made == 0U) continue;
        n++;
        const station_t *b = *easiest;
        if (b == NULL || s->voice.level_permille > b->voice.level_permille ||
            (s->voice.level_permille == b->voice.level_permille && s->wpm < b->wpm)) {
            *easiest = s;
        }
    }
    return n;
}

/* The shortest useful fragment of s (QG-55): 2-4 characters that no other
 * caller's call contains, suffix first, then prefix, then middle. */
static bool shortest_fragment(const qso_engine_t *e, const station_t *s,
                              char out[FRAGMENT_MAX + 1])
{
    size_t len = strlen(s->call);
    for (size_t n = FRAGMENT_MIN; n <= FRAGMENT_MAX && n < len; ++n) {
        /* Start positions: the suffix, the prefix, then the middle. */
        for (size_t k = 0; k + n <= len; ++k) {
            size_t at = k == 0U ? len - n : k - 1U;
            if (k > 0U && at == len - n) continue;
            char part[FRAGMENT_MAX + 1];
            memcpy(part, &s->call[at], n);
            part[n] = '\0';
            char rst[QSO_ENGINE_RST_LEN];
            /* The learner's own state or DX is no fragment (it would not
             * select the caller). */
            if (is_protocol_word(part) || qso_engine_expand_rst(part, rst) ||
                learner_location(e, part)) {
                continue;
            }
            bool unique = true;
            for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS && unique; ++i) {
                const station_t *o = &e->stations[i];
                if (o == s || o->phase == PHASE_FREE) continue;
                if (strstr(o->call, part) != NULL) unique = false;
            }
            if (unique) {
                memcpy(out, part, n + 1U);
                return true;
            }
        }
    }
    return false;
}

/* A7: the call, report and state, DX or the placeholder. */
static const char *call_report_state(const qso_engine_t *e)
{
    if (learner_is_dx(e)) return "SEND CALL, RST, DX";
    return e->cfg.learner_state[0] != '\0' ? "SEND CALL, RST, STATE" : "SEND CALL RST <YOUR STATE>";
}

/* A19, H7: the report and state, DX or the placeholder. */
static const char *report_state(const qso_engine_t *e)
{
    if (learner_is_dx(e)) return "SEND RST AND DX";
    return e->cfg.learner_state[0] != '\0' ? "SEND RST AND STATE" : "SEND RST AND <YOUR STATE>";
}

/* The Activator rows of the coaching catalog (research/pota-coaching-catalog.md). */
static coaching_t activator_coaching(const qso_engine_t *e)
{
    if (e->qrt_pending) return (coaching_t){ QSO_STAGE_SEND, "SEND QRT AGAIN TO END", "CQ", "" };
    if (e->state == ACT_START) return (coaching_t){ QSO_STAGE_SETUP, "SEND QRL?", "QRL?", "" };
    if (e->state == ACT_LISTEN) return (coaching_t){ QSO_STAGE_COPY, "LISTEN", "CQ", "" };
    if (e->worked >= 0) {
        const station_t *s = &e->stations[e->worked];
        if (e->worked_standby && !s->transmitting && s->pending != TX_NONE) {
            /* A20 (D56): the caller holds its reply until the learner's next over. */
            return (coaching_t){ QSO_STAGE_SEND, "SEND BK TO RESUME", "CQ", "" };
        }
        if (s->bust == BUST_CORRECTING) {
            return (coaching_t){ QSO_STAGE_COPY, "COPY CORRECTION", "CQ", "" };
        }
        if (s->bust == BUST_AWAIT_ACK) {
            return (coaching_t){ QSO_STAGE_SEND, "SEND R AND FULL CALL", "CQ", "" };
        }
        if (s->p2p == P2P_AWAIT_REPORT) {
            return (coaching_t){ QSO_STAGE_SEND, call_report_state(e), "CQ", "" };
        }
        if (s->p2p == P2P_ACK && (s->pending == TX_EXCHANGE ||
                                  (s->transmitting && s->sending_kind == TX_EXCHANGE))) {
            /* A14, D44: the P2P caller's acknowledgement is part of its
             * exchange, so TU waits until it has been sent. */
            return (coaching_t){ QSO_STAGE_COPY, "COPY P2P EXCHANGE", "CQ", "" };
        }
        if (s->pending == TX_CALL_REPEAT ||
            (s->transmitting && s->sending_kind == TX_CALL_REPEAT)) {
            /* A6, D45: it resends its call (CALL?, AGN?). */
            return (coaching_t){ QSO_STAGE_COPY, "COPY FULL CALLSIGN", "CQ", "" };
        }
        if (s->pending == TX_ACK || (s->transmitting && s->sending_kind == TX_ACK)) {
            /* A10, D45: it acknowledges the learner's report before TU. */
            return (coaching_t){ QSO_STAGE_COPY, "COPY REPORT", "CQ", "" };
        }
        if (s->call_confirmed && !s->exchange_done && !s->transmitting && s->pending == TX_NONE) {
            /* A19, D45: it confirmed the call check with RR; the learner's
             * report and state come next. */
            return (coaching_t){ QSO_STAGE_SEND, report_state(e), "CQ", "" };
        }
        if (s->exchange_done && (s->pending == TX_STATE_REPEAT ||
                                 (s->transmitting && s->sending_kind == TX_STATE_REPEAT))) {
            /* A18: the caller answers the learner's state query (D35). */
            return (coaching_t){ QSO_STAGE_COPY, "COPY STATE", "CQ", "" };
        }
        if (s->exchange_done && !s->transmitting && e->learner_rst[0] == '\0') {
            /* A19: picked by its call alone; the learner's report is still
             * due, so TU is not offered yet (QG-40). */
            return (coaching_t){ QSO_STAGE_SEND, report_state(e), "CQ", "" };
        }
        if (s->exchange_done && !s->transmitting && s->hard_copy) {
            return (coaching_t){ QSO_STAGE_SEND, "SEND TU OR ASK AGN", "TU", "" };
        }
        if (s->exchange_done && !s->transmitting) {
            return (coaching_t){ QSO_STAGE_SEND, "SEND TU 73 E E", "TU", "" };
        }
        if (s->p2p == P2P_EXCHANGE || s->p2p == P2P_ACK) {
            /* A14: whatever the P2P caller sends until its exchange is done. */
            return (coaching_t){ QSO_STAGE_COPY, "COPY P2P EXCHANGE", "CQ", "" };
        }
        return (coaching_t){ QSO_STAGE_COPY, "COPY REPORT", "CQ", "" };
    }
    if (e->asking >= 0) {
        const station_t *a = &e->stations[e->asking];
        if (!a->transmitting && a->pending == TX_NONE) {
            /* A22 (D57): a hunter asked for the activator's call. */
            return (coaching_t){ QSO_STAGE_SEND, "SEND <call>", "CQ", "" };
        }
    }
    if (e->pileup_standby) {
        /* A21 (D56): the callers stand by until CQ, QRZ? or "?". */
        return (coaching_t){ QSO_STAGE_SEND, "SEND QRZ? OR CQ", "CQ", "" };
    }
    /* A4/A6 while callers transmit; an activator-call? check from a waiting
     * caller keeps the current SEND message (A15, D48). */
    bool calling = false;
    bool answering = false;
    bool any = false;
    bool selecting = false;
    bool selected_due = false;
    for (size_t i = 0; i < QSO_ENGINE_MAX_STATIONS; ++i) {
        const station_t *s = &e->stations[i];
        if (s->phase != PHASE_CALLING) continue;
        any = true;
        if (s->selected) selecting = true;
        if (s->selected && invited_not_answered(s)) selected_due = true;
        if (!s->transmitting || s->sending_kind == TX_QUERY) continue;
        calling = true;
        if (s->selected) answering = true;
    }
    /* A6 also while a selected caller is about to answer the fragment
     * (D44): the choice is offered once it has answered. */
    if (answering || selected_due) {
        return (coaching_t){ QSO_STAGE_COPY, "COPY FULL CALLSIGN", "CQ", "" };
    }
    if (calling) return (coaching_t){ QSO_STAGE_COPY, "COPY A CALLSIGN", "CQ", "" };
    /* A13: a P2P caller has called, has answered the latest invitation, and
     * no fragment is being answered. */
    int p2p = p2p_caller_index(e);
    if (!selecting && p2p >= 0 && !invited_not_answered(&e->stations[p2p])) {
        return (coaching_t){ QSO_STAGE_SEND, "SEND P2P", "CQ", "" };
    }
    const station_t *easiest = NULL;
    size_t choices = pileup_choices(e, &easiest);
    if (choices == 1U) {
        /* A7: one caller to work. */
        return (coaching_t){ QSO_STAGE_SEND, call_report_state(e), "CQ", "" };
    }
    if (choices > 1U) {
        coaching_t c = { QSO_STAGE_SEND, "SEND CALLSIGN PART", "CQ", "" };
        /* A5+: help after one failed opportunity (QG-55). */
        if (e->missed > 0U && easiest != NULL) (void)shortest_fragment(e, easiest, c.fragment);
        return c;
    }
    if (any) return (coaching_t){ QSO_STAGE_COPY, "COPY A CALLSIGN", "CQ", "" };
    return (coaching_t){ QSO_STAGE_SEND, "SEND CQ", "CQ", "" };
}

/* The Hunter rows of the coaching catalog; the view expands "<call>". */
static coaching_t hunter_coaching(const qso_engine_t *e)
{
    bool state_set = e->cfg.learner_state[0] != '\0';
    bool dx = learner_is_dx(e);
    if (e->hunt.state == HUNT_GET_READY) {
        return (coaching_t){ QSO_STAGE_COPY, "GET READY!", "NEXT", "" };
    }
    /* H1 until the learner has heard a complete invitation from this
     * activator: a tune-in inside its listening window, part-way through its
     * CQ or during another contact gives no cue yet. */
    if (!e->hunt.invited && !e->hunt.attempt_open) {
        return (coaching_t){ QSO_STAGE_COPY, "LISTEN FOR CQ", "NEXT", "" };
    }
    switch (e->hunt.state) {
    case HUNT_OTHER:
        return (coaching_t){ QSO_STAGE_COPY, "WAIT - OTHER CONTACT", "NEXT", "" };
    case HUNT_LISTEN:
        return (coaching_t){ QSO_STAGE_SEND, "SEND <call>", "NEXT", "" };
    case HUNT_FRAGMENT:
        return (coaching_t){ QSO_STAGE_SEND, "SEND <call> AGAIN", "NEXT", "" };
    case HUNT_EXCHANGE:
        return (coaching_t){ QSO_STAGE_COPY, "COPY REPORT", "NEXT", "" };
    case HUNT_REPORT_DUE:
        return (coaching_t){ QSO_STAGE_SEND, report_state(e), "NEXT", "" };
    case HUNT_AGN:
        return (coaching_t){ QSO_STAGE_SEND,
                             dx ? "SEND RST AND DX AGAIN" : "SEND RST AND STATE AGAIN",
                             "NEXT", "" };
    case HUNT_CLOSING:
        return (coaching_t){ QSO_STAGE_COPY, "COPY CLOSING", "NEXT", "" };
    case HUNT_BUST:
        return (coaching_t){ QSO_STAGE_SEND, "SEND <call> TWICE", "NEXT", "" };
    case HUNT_STATE_QUERY:
        return (coaching_t){ QSO_STAGE_SEND,
                             state_set ? "SEND STATE AGAIN" : "SEND <YOUR STATE> AGAIN",
                             "NEXT", "" };
    case HUNT_COUNTDOWN: {
        /* D57: the countdown holds while the activator answers a question. */
        const station_t *a = &e->stations[HUNT_ACTIVATOR];
        uint32_t left = a->transmitting || a->pending != TX_NONE ? HUNT_COUNTDOWN_MS :
                        e->hunt.countdown_until_ms > e->now_ms ?
                        e->hunt.countdown_until_ms - e->now_ms : 0U;
        if (left > 2000U) return (coaching_t){ QSO_STAGE_COPY, "NEXT IN 3", "NEXT", "" };
        if (left > 1000U) return (coaching_t){ QSO_STAGE_COPY, "NEXT IN 2", "NEXT", "" };
        return (coaching_t){ QSO_STAGE_COPY, "NEXT IN 1", "NEXT", "" };
    }
    case HUNT_BUSY:
    default:
        return (coaching_t){ QSO_STAGE_COPY, "LISTEN FOR CQ", "NEXT", "" };
    }
}

static coaching_t current_coaching(const qso_engine_t *e)
{
    if (e->cfg.role == QSO_GAME_ROLE_HUNTER) return hunter_coaching(e);
    return activator_coaching(e);
}

/* Replaces "<call>" with the Station details callsign, or YOUR CALL (D23). */
static void expand_call(const qso_engine_t *e, const char *message, char *out, size_t size)
{
    const char *at = strstr(message, "<call>");
    if (at == NULL) {
        copy_text(out, size, message);
        return;
    }
    const char *call = e->cfg.learner_call[0] != '\0' ? e->cfg.learner_call : "YOUR CALL";
    snprintf(out, size, "%.*s%s%s", (int)(at - message), message, call, at + strlen("<call>"));
}

static const char *keyer_label(const qso_engine_t *e)
{
    return current_coaching(e).keyer;
}

void qso_engine_get_view(const qso_engine_t *e, qso_engine_view_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    if (e == NULL) return;
    snprintf(out->title, sizeof(out->title), "%s %s",
             e->cfg.role == QSO_GAME_ROLE_ACTIVATOR ? "ACTIVATING" : "HUNTING", e->park);
    coaching_t coaching = current_coaching(e);
    out->stage = coaching.stage;
    copy_text(out->keyer, sizeof(out->keyer), coaching.keyer);
    char help[QSO_ENGINE_MESSAGE_LEN];
    const char *message = coaching.message;
    if (coaching.fragment[0] != '\0') {
        snprintf(help, sizeof(help), "%s (%s?)", coaching.message, coaching.fragment);
        message = help;
    }
    expand_call(e, e->complete && e->now_ms < e->complete_message_until_ms ?
                   "ACTIVATION COMPLETE" : message,
                out->message, sizeof(out->message));
    copy_text(out->sending, sizeof(out->sending), e->sending);
    out->score = e->score;
    out->activation_complete = e->complete;
    out->ended = e->ended;
    out->log_count = e->log_count;
    out->log_total = e->log_total;
}

bool qso_engine_log_row(const qso_engine_t *e, size_t index, qso_log_row_t *out)
{
    if (e == NULL || out == NULL || index >= e->log_count) return false;
    size_t slot = (e->log_head + QSO_ENGINE_LOG_CAPACITY - 1U - index) % QSO_ENGINE_LOG_CAPACITY;
    *out = e->log[slot];
    return true;
}

void qso_engine_format_time(const qso_log_row_t *row, char out[6])
{
    if (row == NULL || row->utc_minutes < 0) {
        memcpy(out, "##:##", 6);
        return;
    }
    snprintf(out, 6, "%02u:%02u", (unsigned)(row->utc_minutes / 60) % 24U,
             (unsigned)(row->utc_minutes % 60));
}

void qso_engine_format_comment(const qso_log_row_t *row, char out[QSO_ENGINE_COMMENT_LEN])
{
    if (row == NULL) {
        out[0] = '\0';
        return;
    }
    /* QG-15, D38: the state has its own column and no park is shown (the
     * Hunter park is in the title). Line 1 is the speed, line 2 the flags. */
    int len = snprintf(out, QSO_ENGINE_COMMENT_LEN, "%u WPM", (unsigned)row->wpm);
    const char *flags[3];
    size_t count = 0U;
    if (row->p2p) flags[count++] = "P2P";
    if (row->duplicate) flags[count++] = "DUPE";
    if (row->incomplete) flags[count++] = "INCOMPLETE";
    for (size_t i = 0; i < count && len > 0 && len < (int)QSO_ENGINE_COMMENT_LEN; ++i) {
        len += snprintf(out + len, QSO_ENGINE_COMMENT_LEN - (size_t)len, "%s%s",
                        i == 0U ? "\n" : ", ", flags[i]);
    }
}
