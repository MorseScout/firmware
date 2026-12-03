#pragma once

#include "sender_profile.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Phrasing personalities of simulated QSO Practice stations (D37).
 *
 * A station conveys the meaning of a message (its intent) in its own words:
 * each caller, competing hunter and bot activator draws a style when it is
 * created and keeps it for its lifetime, so stations differ while each one
 * stays consistent. Rendering is a pure function of the style and the
 * message; the rates of the engine (extras, mis-copies) stay in the engine.
 * Pure C, host-compilable.
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    QSO_INTENT_CALL = 0,       /* a caller's call (P2P for a P2P caller) */
    QSO_INTENT_EXCHANGE,       /* report and state; to_call names the hunter */
    QSO_INTENT_P2P_EXCHANGE,   /* call, report, state and park */
    QSO_INTENT_ACKNOWLEDGE,    /* a P2P caller has the learner's report */
    QSO_INTENT_FINAL,          /* a caller's last words after the learner's TU */
    QSO_INTENT_QUERY_REPORT,   /* asks for the report again */
    QSO_INTENT_QUERY_STATE,    /* asks for the state again (D35) */
    QSO_INTENT_QUERY_CALL,     /* asks the activator for its call again */
    QSO_INTENT_QUERY_PILEUP,   /* a waiting caller's QRZ? or AGN? */
    QSO_INTENT_REPEAT_REPORT,  /* answers RST? with only the report, twice */
    QSO_INTENT_REPEAT_STATE,   /* answers a state query (D35) */
    QSO_INTENT_CORRECTION,     /* its busted call, twice, maybe with the exchange */
    QSO_INTENT_CQ,
    QSO_INTENT_QRZ,
    QSO_INTENT_QUERY_FRAGMENT, /* returns a fragment of a hunter's call */
    QSO_INTENT_REPAIR,         /* acknowledges a corrected call */
    QSO_INTENT_CLOSING,        /* the bot activator thanks and closes (D29, D36) */
    QSO_INTENT_CONFIRM_CALL,   /* RR to a call check such as "W7XYZ?" (D45) */
    QSO_INTENT_REPEAT_PARK,    /* answers PARK? or REF? with only its park, twice (D57) */
    QSO_INTENT_THANKS,         /* RR TU ES 73 to a repeated call or to QSL? (D57) */
    QSO_INTENT_DUPE_ACK,       /* a Duplicate accepts "QSO B4" and leaves (D57) */
} qso_intent_t;

/* One station's wording, drawn once (qso_phrasing_draw()). */
typedef struct {
    uint8_t thanks;          /* TU or TNX */
    uint8_t ack;             /* R, RR or QSL before a repaired call */
    bool call_twice;         /* its call (or P2P) twice */
    uint8_t exchange_lead;   /* R before its exchange when 2 (D43: BK opens a reply) */
    bool exchange_thanks;    /* TU before its exchange */
    bool ur;                 /* UR before its report */
    bool report_twice;
    bool state_twice;
    bool de_lead;            /* DE before its corrected or P2P call */
    uint8_t final_form;
    uint8_t ack_form;
    uint8_t report_query;
    uint8_t state_query;
    uint8_t pileup_query;
    uint8_t state_repeat;
    uint8_t cq_form;
    uint8_t qrz_form;
    uint8_t fragment_form;
    bool self_identifies;    /* D29: about 80 % of bot activators */
    uint8_t closing_form;    /* the shorter closing of the others */
    bool spells_country;     /* D36: TU JAPAN rather than TU DX */
    bool bk_letters;         /* D43: BK as two letters (about 70 %), else <BK> */
    bool rr_as_en_en;        /* D47: semantic RR keyed as character-separated EN EN */
    uint8_t correction_position; /* DE CALL: before, after RST, or after exchange */
} qso_style_t;

typedef struct {
    qso_intent_t intent;
    const char *own_call;     /* the station's callsign */
    const char *to_call;      /* the addressee: the hunter of an exchange, repair or closing;
                               * in a CALL, the activator called "<to_call> DE <own_call>" */
    const char *to_name;      /* optional personalized first name of the addressee */
    const char *to_state;     /* the addressee's state as it sent it, or "" (closing echo) */
    const char *report;       /* cut report, "5NN" */
    const char *state;        /* the station's own state */
    const char *park;         /* CW form, no hyphen: own park in CQ, the P2P park */
    const char *fragment;     /* QUERY_FRAGMENT */
    bool p2p;                 /* CALL of a P2P caller */
    bool with_exchange;       /* CORRECTION carries the exchange */
    bool after_bk;            /* D43: a reply to a hand-back, so it opens with BK */
    bool omit_hand_back;      /* empirical: a caller may omit the final BK */
    bool omit_state;          /* empirical: a bot activator may omit its state */
    bool fb_strong;           /* empirical: FB immediately before a 5NN report */
} qso_message_t;

/* Draws a style for a new station. */
void qso_phrasing_draw(sender_rng_t *rng, qso_style_t *out);

/* The station's BK (D43): "BK" as two letters or the prosign "<BK>". */
const char *qso_phrasing_bk(const qso_style_t *style);

/*
 * Renders a message in the style; returns the length written. D43: a reply
 * to a hand-back (after_bk) opens with the station's BK, except a call, CQ,
 * QRZ? or a waiting caller's query; every message that hands the turn back
 * ends with it; a closing ends with E E (and the self-identifying closing
 * always opens with BK, D29).
 */
size_t qso_phrasing_render(const qso_style_t *style, const qso_message_t *message,
                           char *out, size_t size);

#ifdef __cplusplus
}
#endif
