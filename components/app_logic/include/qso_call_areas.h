#pragma once

#include "sender_profile.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * US and Canadian call areas for the QSO Practice (QG-70).
 *
 * Each call area maps to the two-letter states or provinces a station of that
 * area plausibly operates from. Park country follows the callsign: VA, VE, VO
 * and VY are Canadian, everything else is US. Pure C, host-compilable.
 */

#ifdef __cplusplus
extern "C" {
#endif

#define QSO_CALLSIGN_LEN 13U   /* 12 characters and the terminator */
#define QSO_STATE_LEN 3U       /* two letters and the terminator */
#define QSO_PARK_LEN 9U        /* "US-12345" and the terminator */

/* True for a VA, VE, VO or VY prefix. */
bool qso_call_areas_is_canadian(const char *callsign);

/* True for a US (K, N, W, AA-AL) or Canadian (VA-VG, VO, VY) prefix; any
 * other callsign is a DX station (D36). */
bool qso_call_areas_is_us_or_canadian(const char *callsign);

/* The country of a DX callsign as an operator spells it in CW ("JAPAN"), or
 * NULL when its prefix is not one of the common ones known. */
const char *qso_call_areas_dx_country(const char *callsign);

/* True for a two-letter US state or Canadian province code (D35). */
bool qso_call_areas_is_state_code(const char *code);

/* The states or provinces plausible for the callsign's call area. Returns
 * the count (0 when the callsign has no recognizable area digit). */
size_t qso_call_areas_states(const char *callsign, const char *const **out_states);

/* Generates a US (about 85 %) or Canadian callsign with no portable suffix
 * and one state or province plausible for its call area. */
void qso_call_areas_generate(sender_rng_t *rng, char callsign[QSO_CALLSIGN_LEN],
                             char state[QSO_STATE_LEN]);

/* A fictional park reference: "US-####", "US-#####", "CA-####" or
 * "CA-#####", country from the callsign (US when it is empty). */
void qso_call_areas_park(sender_rng_t *rng, const char *callsign,
                         char park[QSO_PARK_LEN]);

#ifdef __cplusplus
}
#endif
