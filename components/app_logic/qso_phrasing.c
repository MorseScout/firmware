#include "qso_phrasing.h"
#include "qso_call_areas.h"
#include <stdio.h>
#include <string.h>

/*
 * Each field of a style is one habit of an operator. The mix leans to the
 * common POTA wording (TU, ES, UR), and every alternative is heard on the air.
 * No style adds RR, GD or GL on its own: those are the engine's restrained
 * extras. The engine separately enables FB only for calibrated strong reports
 * (QG-73, D51).
 */

enum {
    SELF_IDENTIFY_PERCENT = 80,   /* D29 */
    TNX_PERCENT = 30,
    BK_LETTERS_PERCENT = 70,      /* D43: the rest send the prosign <BK> */
    EN_EN_PERCENT = 50,           /* D47: personality variety, not an empirical rate */
};

static uint32_t draw(sender_rng_t *rng, uint32_t bound)
{
    if (rng == NULL || rng->next == NULL || bound == 0U) return 0U;
    return rng->next(rng->ctx) % bound;
}

static bool chance(sender_rng_t *rng, uint32_t percent)
{
    return draw(rng, 100U) < percent;
}

void qso_phrasing_draw(sender_rng_t *rng, qso_style_t *out)
{
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    out->thanks = chance(rng, TNX_PERCENT) ? 1U : 0U;
    /* The retired & habit (D55) still takes its draw, so every seed keeps
     * the other habits it had before. */
    (void)draw(rng, 100U);
    out->ack = (uint8_t)draw(rng, 3U);
    out->call_twice = chance(rng, 40U);
    out->exchange_lead = (uint8_t)draw(rng, 3U);
    out->exchange_thanks = chance(rng, 70U);
    out->ur = chance(rng, 75U);
    out->report_twice = chance(rng, 60U);
    out->state_twice = chance(rng, 60U);
    out->de_lead = chance(rng, 25U);
    out->final_form = (uint8_t)draw(rng, 4U);
    out->ack_form = (uint8_t)draw(rng, 3U);
    out->report_query = (uint8_t)draw(rng, 4U);
    out->state_query = (uint8_t)draw(rng, 5U);
    out->pileup_query = (uint8_t)draw(rng, 2U);
    out->state_repeat = (uint8_t)draw(rng, 3U);
    out->cq_form = (uint8_t)draw(rng, 3U);
    out->qrz_form = (uint8_t)draw(rng, 3U);
    out->fragment_form = (uint8_t)draw(rng, 2U);
    out->self_identifies = chance(rng, SELF_IDENTIFY_PERCENT);
    out->closing_form = (uint8_t)draw(rng, 3U);
    out->spells_country = chance(rng, 50U);
    out->bk_letters = chance(rng, BK_LETTERS_PERCENT);
    out->rr_as_en_en = chance(rng, EN_EN_PERCENT);
    out->correction_position = (uint8_t)draw(rng, 3U);
}

const char *qso_phrasing_bk(const qso_style_t *s)
{
    return s != NULL && s->bk_letters ? "BK" : "<BK>";
}

/* ------------------------------------------------------------- words */

typedef struct {
    char *out;
    size_t size;
    size_t len;
} text_t;

static void put(text_t *t, const char *word)
{
    if (word == NULL || word[0] == '\0' || t->size == 0U) return;
    int n = snprintf(t->out + t->len, t->size - t->len, "%s%s", t->len > 0U ? " " : "", word);
    if (n < 0 || (size_t)n >= t->size - t->len) {
        t->out[t->len] = '\0';   /* too long: keep the words that fit */
        return;
    }
    t->len += (size_t)n;
}

static void put_twice(text_t *t, const char *word, bool twice)
{
    put(t, word);
    if (twice) put(t, word);
}

static const char *thanks(const qso_style_t *s)
{
    return s->thanks == 1U ? "TNX" : "TU";
}

/* "And" is always ES (D55): & is keyed .-..., the AS prosign "wait", and
 * neither the IARU guide nor the POTA recordings use it for "and". */
static const char *conjunction(void)
{
    return "ES";
}

/* Report and state, as this station sends them. */
static void put_report(text_t *t, const qso_style_t *s, const qso_message_t *m)
{
    if (m->to_name != NULL && m->to_name[0] != '\0') put(t, m->to_name);
    if (s->ur) put(t, "UR");
    if (m->fb_strong && strcmp(m->report, "5NN") == 0) put(t, "FB");
    put_twice(t, m->report, s->report_twice);
    if (!m->omit_state) put_twice(t, m->state, s->state_twice);
}

/* An exchange to the learner (a caller) or to a hunter (to_call set). */
static void put_exchange(text_t *t, const qso_style_t *s, const qso_message_t *m, bool lead)
{
    if (m->to_call != NULL && m->to_call[0] != '\0') {
        put(t, m->to_call);
    } else {
        /* D43: BK opens only a reply to a hand-back (rendered before). */
        if (lead && s->exchange_lead % 3U == 2U) put(t, "R");
        if (s->exchange_thanks) put(t, thanks(s));
    }
    put_report(t, s, m);
    if (!m->omit_hand_back) put(t, qso_phrasing_bk(s));
}

/* DE makes a corrected call unambiguous before the report, after its RST,
 * or at the end of the exchange. */
static void put_correction_exchange(text_t *t, const qso_style_t *s,
                                    const qso_message_t *m)
{
    uint8_t position = s->correction_position % 3U;
    if (position == 0U) { put(t, "DE"); put(t, m->own_call); }
    if (m->to_name != NULL && m->to_name[0] != '\0') put(t, m->to_name);
    if (s->ur) put(t, "UR");
    if (m->fb_strong && strcmp(m->report, "5NN") == 0) put(t, "FB");
    put_twice(t, m->report, s->report_twice);
    if (position == 1U) { put(t, "DE"); put(t, m->own_call); }
    if (!m->omit_state) put_twice(t, m->state, s->state_twice);
    if (position == 2U) { put(t, "DE"); put(t, m->own_call); }
    if (!m->omit_hand_back) put(t, qso_phrasing_bk(s));
}

/* D36: the hunter's state as it sent it, or for a DX hunter DX or its
 * country; nothing when no state was sent. */
static const char *closing_echo(const qso_style_t *s, const qso_message_t *m)
{
    if (m->to_call != NULL && m->to_call[0] != '\0' &&
        !qso_call_areas_is_us_or_canadian(m->to_call)) {
        const char *country = qso_call_areas_dx_country(m->to_call);
        return s->spells_country && country != NULL ? country : "DX";
    }
    return m->to_state;
}

static void put_closing(text_t *t, const qso_style_t *s, const qso_message_t *m)
{
    if (s->self_identifies || m->after_bk) put(t, qso_phrasing_bk(s));
    if (s->self_identifies) {
        put(t, thanks(s));
        put(t, closing_echo(s, m));
        put(t, conjunction());
        put(t, "73 DE");
        put(t, m->own_call);
    } else if (s->closing_form == 0U) {
        /* D58: the hunter's state, never its call (none of the recorded
         * POTA closings thanks the hunter by call). */
        put(t, thanks(s));
        put(t, closing_echo(s, m));
        put(t, "73");
    } else {
        if (s->closing_form == 1U) put(t, "R");
        put(t, thanks(s));
        put(t, "73");
    }
    put(t, "E E");
}

size_t qso_phrasing_render(const qso_style_t *s, const qso_message_t *m, char *out,
                           size_t size)
{
    if (out == NULL || size == 0U) return 0U;
    out[0] = '\0';
    if (s == NULL || m == NULL) return 0U;
    text_t t = { out, size, 0U };
    const char *bk = qso_phrasing_bk(s);
    switch (m->intent) {
    case QSO_INTENT_CALL:
    case QSO_INTENT_CQ:
    case QSO_INTENT_QRZ:
    case QSO_INTENT_QUERY_PILEUP:
    case QSO_INTENT_CLOSING:
        break;   /* no call opens with BK; a closing places its own */
    default:
        if (m->after_bk) put(&t, bk);
        break;
    }
    switch (m->intent) {
    case QSO_INTENT_CALL:
        /* D57: the full form names the activator: VA7DVO DE W7XYZ. */
        if (!m->p2p && m->to_call != NULL && m->to_call[0] != '\0') {
            put(&t, m->to_call);
            put(&t, "DE");
        }
        put_twice(&t, m->p2p ? "P2P" : m->own_call, s->call_twice);
        break;
    case QSO_INTENT_EXCHANGE:
        put_exchange(&t, s, m, true);
        break;
    case QSO_INTENT_P2P_EXCHANGE:
        if (s->de_lead) put(&t, "DE");
        put_twice(&t, m->own_call, s->call_twice);
        if (s->exchange_thanks) put(&t, thanks(s));
        put_report(&t, s, m);
        put(&t, "MY PARK");
        put_twice(&t, m->park, s->report_twice);
        if (!m->omit_hand_back) put(&t, bk);
        break;
    case QSO_INTENT_ACKNOWLEDGE:
        if (s->ack_form != 2U) put(&t, "R");
        put(&t, thanks(s));
        if (s->ack_form != 0U) put(&t, "73");
        put(&t, bk);
        break;
    case QSO_INTENT_FINAL:
        if (s->final_form >= 2U) put(&t, thanks(s));
        if (s->final_form == 3U) put(&t, conjunction());
        if (s->final_form >= 1U) put(&t, "73");
        put(&t, "E E");
        break;
    case QSO_INTENT_QUERY_REPORT: {
        static const char *const QUERIES[] = { "RST?", "UR RST?", "AGN?", "PSE RST?" };
        put(&t, QUERIES[s->report_query % 4U]);
        put(&t, bk);
        break;
    }
    case QSO_INTENT_QUERY_STATE: {
        static const char *const QUERIES[] = { "STATE?", "ST?", "QTH?", "STATE AGN?",
                                               "UR QTH?" };
        put(&t, QUERIES[s->state_query % 5U]);
        put(&t, bk);
        break;
    }
    case QSO_INTENT_QUERY_CALL: {
        static const char *const QUERIES[] = { "CALL?", "UR CALL?", "UR CALL AGN?" };
        put(&t, QUERIES[s->report_query % 3U]);
        put(&t, bk);
        break;
    }
    case QSO_INTENT_QUERY_PILEUP:
        put(&t, s->pileup_query == 1U ? "AGN?" : "QRZ?");
        put(&t, bk);
        break;
    case QSO_INTENT_REPEAT_REPORT:
        put_twice(&t, m->report, true);
        put(&t, bk);
        break;
    case QSO_INTENT_REPEAT_STATE: {
        put_twice(&t, m->state, true);
        put(&t, bk);
        break;
    }
    case QSO_INTENT_CORRECTION:
        if (m->with_exchange) {
            put_correction_exchange(&t, s, m);
        } else {
            if (s->de_lead) put(&t, "DE");
            put_twice(&t, m->own_call, true);
            put(&t, bk);
        }
        break;
    case QSO_INTENT_CQ:
        if (s->cq_form == 1U) {
            put(&t, "CQ CQ POTA DE");
            put(&t, m->own_call);
        } else {
            put(&t, "CQ POTA");
            if (s->cq_form == 2U) put(&t, m->park);
            put(&t, "DE");
            put_twice(&t, m->own_call, true);
        }
        put(&t, "K");
        break;
    case QSO_INTENT_QRZ:
        put(&t, "QRZ?");
        if (s->qrz_form == 1U) put(&t, "POTA");
        put(&t, "DE");
        put(&t, m->own_call);
        if (s->qrz_form != 2U) put(&t, "K");
        break;
    case QSO_INTENT_QUERY_FRAGMENT: {
        char word[16];
        snprintf(word, sizeof(word), "%s?", m->fragment != NULL ? m->fragment : "");
        if (s->fragment_form == 1U) {
            put(&t, m->fragment);
            put(&t, "AGN?");
        } else {
            put(&t, word);
        }
        put(&t, bk);
        break;
    }
    case QSO_INTENT_REPAIR: {
        static const char *const ACKS[] = { "R", "RR", "QSL" };
        put(&t, s->ack % 3U == 1U && s->rr_as_en_en ? "EN EN" : ACKS[s->ack % 3U]);
        put(&t, m->to_call);
        put(&t, bk);
        break;
    }
    case QSO_INTENT_CLOSING:
        put_closing(&t, s, m);
        break;
    case QSO_INTENT_CONFIRM_CALL:
        put(&t, s->rr_as_en_en ? "EN EN" : "RR");
        put(&t, bk);
        break;
    case QSO_INTENT_REPEAT_PARK:
        put_twice(&t, m->park, true);
        put(&t, bk);
        break;
    case QSO_INTENT_THANKS: {
        /* D57: RR TU ES 73 in its words; it ends the contact. */
        static const char *const ACKS[] = { "R", "RR", "QSL" };
        put(&t, s->ack % 3U == 1U && s->rr_as_en_en ? "EN EN" : ACKS[s->ack % 3U]);
        put(&t, thanks(s));
        if (s->final_form >= 2U) put(&t, conjunction());
        put(&t, "73");
        if (s->final_form % 2U == 1U) put(&t, "E E");
        break;
    }
    case QSO_INTENT_DUPE_ACK: {
        /* D57: it accepts that it is in the log already and leaves. */
        static const char *const ACKS[] = { "R", "RR", "QSL" };
        put(&t, ACKS[s->ack % 3U]);
        put(&t, s->final_form % 2U == 1U ? "SRI" : thanks(s));
        put(&t, "73");
        if (s->final_form >= 2U) put(&t, "E E");
        break;
    }
    default:
        break;
    }
    return t.len;
}
