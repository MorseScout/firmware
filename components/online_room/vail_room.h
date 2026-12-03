#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Vail repeater session logic for the Online Room spike (ticket 13).
 *
 * Pure C with no RTOS dependency, so it runs on the host in tests
 * (tests/test_vail_room.py). online_room.c feeds it key edges, received
 * WebSocket text and a monotonic millisecond clock, and sends or plays what
 * it returns. The caller serializes all calls on one session.
 *
 * Wire format: the JSON subprotocol `json.vailmorse.com`, as Vail's browser
 * client uses (vail_web_repeater, cmd/vail/message.go and
 * static/scripts/repeaters.mjs, read 2026-12-02):
 *  - join and keepalive (every 15 s):
 *    {"Timestamp":<ms>,"Duration":[],"Callsign":"..","TxTone":n,"Private":b}
 *  - one message per key-up: {"Timestamp":<key-down, server ms>,
 *    "Duration":[<tone ms>],"TxTone":n}
 *  - received: Timestamp, Clients, Duration (alternating tone/silence,
 *    starting with tone), optional TxTone and Text.
 * The server echoes every message to every client, including its sender.
 *
 * Clock: the device needs no wall clock. Every received packet without
 * durations or text was stamped by the server when it was sent, so
 * (local receive time - Timestamp) is the clock offset plus the one-way
 * latency. The session keeps the smallest such sample on a connection and
 * stamps its own tones in server time with it; the server rejects a tone more
 * than 10 s from its clock.
 */

#define VAIL_ROOM_MAX_JSON_BYTES 8192U
#define VAIL_ROOM_MAX_DURATIONS 64U
#define VAIL_ROOM_SENT_SLOTS 32U
#define VAIL_ROOM_CALLSIGN_MAX 16U
// A received tone longer than this plays only this long (as Computer Link's
// room audio, D63), so a stuck or hostile sender cannot hold the tone.
#define VAIL_ROOM_MAX_PLAY_TONE_MS 5000U
// Vail's default transmit tone (MIDI note 72) when a sender gives none.
#define VAIL_ROOM_DEFAULT_TX_TONE 72U

typedef struct {
    int64_t timestamp_ms;
    uint16_t clients;
    uint8_t tx_tone;      // 0 = not given
    bool has_text;        // a chat or history message, not keying
    size_t count;
    uint16_t duration[VAIL_ROOM_MAX_DURATIONS];
} vail_room_msg_t;

typedef struct {
    int64_t play_at_ms;   // local monotonic time
    uint16_t duration_ms;
    uint8_t tx_tone;
} vail_room_play_t;

typedef enum {
    VAIL_ROOM_RX_IGNORED = 0,  // text/history, or nothing to do
    VAIL_ROOM_RX_CLOCK,        // a clock packet (no durations, no text)
    VAIL_ROOM_RX_OWN,          // the echo of a tone this session sent
    VAIL_ROOM_RX_OTHER,        // another station's keying
} vail_room_rx_kind_t;

typedef struct {
    vail_room_rx_kind_t kind;
    int64_t rtt_ms;          // RX_OWN: key-up to echo arrival
    uint16_t own_duration_ms;
    size_t late;             // tones dropped because their time had passed
} vail_room_rx_t;

typedef struct {
    int64_t timestamp_ms;    // server time of key-down
    uint16_t duration_ms;
} vail_room_tone_t;

typedef struct {
    uint32_t tx_tones;
    uint32_t tx_unsent;      // key-ups before the clock was known
    uint32_t rx_messages;
    uint32_t rx_own;
    uint32_t rx_other_tones;
    uint32_t rx_late_tones;
    uint32_t rx_clipped_tones;
    int64_t rtt_min_ms;
    int64_t rtt_max_ms;
    int64_t rtt_sum_ms;
} vail_room_stats_t;

typedef struct {
    int64_t sent_ts;
    uint16_t sent_duration;
    int64_t sent_local_ms;
    bool used;
} vail_room_sent_t;

typedef struct {
    uint32_t rx_delay_ms;
    bool play_own;
    bool clock_known;
    int64_t clock_offset_ms;   // local monotonic - server
    bool key_down;
    int64_t key_down_ms;
    uint8_t next_sent;
    uint16_t clients;
    vail_room_sent_t sent[VAIL_ROOM_SENT_SLOTS];
    vail_room_stats_t stats;
} vail_room_t;

// play_own: also play this session's own echoes (the loopback test).
void vail_room_init(vail_room_t *room, uint32_t rx_delay_ms, bool play_own);

// A new WebSocket connection: the clock and the record of sent tones are
// forgotten, and a held key is released without sending it.
void vail_room_connection_reset(vail_room_t *room);

// Parses one received text message. Returns false for anything that is not
// a well-formed Vail message: not an object, a missing or non-integer
// Timestamp, Duration not an array of integers 0..65535 or longer than
// VAIL_ROOM_MAX_DURATIONS, or more than VAIL_ROOM_MAX_JSON_BYTES.
bool vail_room_parse(const char *json, size_t len, vail_room_msg_t *out);

// Join or keepalive message. The callsign is reduced to A-Z, 0-9 and '/'
// (lower case is raised), at most VAIL_ROOM_CALLSIGN_MAX characters;
// "MORSESCOUT" when nothing is left. Returns the length written, 0 if the
// buffer is too small.
size_t vail_room_encode_join(const vail_room_t *room, char *buf, size_t size,
                             int64_t local_ms, const char *callsign,
                             uint8_t tx_tone, bool private_room);

// One tone message. Returns the length written, 0 if the buffer is too small.
size_t vail_room_encode_tone(char *buf, size_t size,
                             const vail_room_tone_t *tone, uint8_t tx_tone);

// A change of the keyed output at local time now_ms. Returns true on a
// key-up whose tone must be sent (filled into *out); the tone is recorded so
// its echo is recognized. A key-up before the clock is known is counted in
// tx_unsent and not sent.
bool vail_room_key(vail_room_t *room, bool down, int64_t now_ms,
                   vail_room_tone_t *out);

// A received message at local time now_ms. Writes the tones to play, in
// time order, to out (at most out_max) and returns their number. Tones whose
// end has already passed are dropped and counted.
size_t vail_room_receive(vail_room_t *room, const vail_room_msg_t *msg,
                         int64_t now_ms, vail_room_play_t *out,
                         size_t out_max, vail_room_rx_t *info);

// MIDI note <-> Hz, equal temperament with A4 (note 69) = 440 Hz.
uint16_t vail_room_note_to_hz(uint8_t note);
uint8_t vail_room_hz_to_note(uint16_t hz);

#ifdef __cplusplus
}
#endif
