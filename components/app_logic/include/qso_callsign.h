#pragma once

#include "qso_call_areas.h"
#include "sender_profile.h"
#include <stdbool.h>
#include <stddef.h>

/*
 * Callsign identity for the QSO Practice (QG-33, QG-40, QG-57).
 *
 * Identity is strict: only an exact copy is the station's callsign. A near
 * miss is a bust, which the station hears as its own call sent wrongly and
 * corrects. A part of the call (prefix, suffix or middle) is a fragment, not
 * a bust; fragments belong to pileup selection (QG-53). Pure C, host-compilable.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* How strictly a word must look like a callsign. */
typedef enum {
    /* Letters with at least one digit, 3 to QSO_CALLSIGN_LEN - 1 characters:
     * the bust check (QG-33) and a station's own sending errors (QG-72). */
    QSO_CALLSIGN_SHAPE_LOOSE = 0,
    /* The same, beginning and ending with a letter, as a complete call is
     * sent: the learner's call in Hunter mode (QG-57), `DE <call>` (D35). A
     * fragment such as VA7 or 7DV, or a report, is not complete. */
    QSO_CALLSIGN_SHAPE_COMPLETE = 1,
} qso_callsign_shape_t;

/* True when the len characters at text have the given callsign shape. */
bool qso_callsign_shaped(const char *text, size_t len, qso_callsign_shape_t shape);

/* Edit distance with adjacent transpositions (optimal string alignment). */
size_t qso_callsign_distance(const char *a, const char *b);

/* True when sent is a busted copy of call: callsign-shaped (letters and a
 * digit), not the call itself, not a fragment of it, and within one edit (two
 * for calls of five or more characters). */
bool qso_callsign_is_bust(const char *sent, const char *call);

/* A realistic on-air bust of call (D41): usually one suffix letter replaced
 * by one whose Morse differs by a single element (flipped, dropped or added);
 * about 1 in 10, where one exists, a plausible prefix swap instead (VA<->VE in
 * Canadian areas 1-7, W<->A opening a two-letter US prefix such as WB<->AB).
 * Never K<->N, never the area digit, never call itself. The Hunter bot
 * activator's mis-copy (H5) and the simulated stations' callsign errors. */
void qso_callsign_bust(sender_rng_t *rng, const char *call, char out[QSO_CALLSIGN_LEN]);

#ifdef __cplusplus
}
#endif
