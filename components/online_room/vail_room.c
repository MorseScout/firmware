#include "vail_room.h"

#include "cJSON.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_SAFE_INTEGER 9007199254740991.0

void vail_room_init(vail_room_t *room, uint32_t rx_delay_ms, bool play_own)
{
    memset(room, 0, sizeof(*room));
    room->rx_delay_ms = rx_delay_ms;
    room->play_own = play_own;
}

void vail_room_connection_reset(vail_room_t *room)
{
    room->clock_known = false;
    room->clock_offset_ms = 0;
    room->key_down = false;
    room->clients = 0;
    memset(room->sent, 0, sizeof(room->sent));
    room->next_sent = 0;
}

// An integral JSON number within [min, max].
static bool json_integer(const cJSON *item, double min, double max, double *out)
{
    if (!cJSON_IsNumber(item)) {
        return false;
    }
    double value = item->valuedouble;
    if (!(value >= min && value <= max) || floor(value) != value) {
        return false;
    }
    *out = value;
    return true;
}

bool vail_room_parse(const char *json, size_t len, vail_room_msg_t *out)
{
    if (json == NULL || out == NULL || len == 0 ||
        len > VAIL_ROOM_MAX_JSON_BYTES) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_ParseWithLength(json, len);
    if (root == NULL) {
        return false;
    }
    bool ok = false;
    double value = 0;
    if (!cJSON_IsObject(root)) {
        goto done;
    }
    if (!json_integer(cJSON_GetObjectItemCaseSensitive(root, "Timestamp"),
                      0, MAX_SAFE_INTEGER, &value)) {
        goto done;
    }
    out->timestamp_ms = (int64_t)value;

    const cJSON *clients = cJSON_GetObjectItemCaseSensitive(root, "Clients");
    if (clients != NULL) {
        if (!json_integer(clients, 0, UINT16_MAX, &value)) {
            goto done;
        }
        out->clients = (uint16_t)value;
    }
    const cJSON *tone = cJSON_GetObjectItemCaseSensitive(root, "TxTone");
    if (tone != NULL) {
        if (!json_integer(tone, 0, 127, &value)) {
            goto done;
        }
        out->tx_tone = (uint8_t)value;
    }
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "Text");
    out->has_text = cJSON_IsString(text) && text->valuestring[0] != '\0';

    const cJSON *durations = cJSON_GetObjectItemCaseSensitive(root, "Duration");
    if (durations != NULL && !cJSON_IsNull(durations)) {
        if (!cJSON_IsArray(durations)) {
            goto done;
        }
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, durations) {
            if (out->count >= VAIL_ROOM_MAX_DURATIONS ||
                !json_integer(item, 0, UINT16_MAX, &value)) {
                goto done;
            }
            out->duration[out->count++] = (uint16_t)value;
        }
    }
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static void clean_callsign(const char *in, char *out)
{
    size_t n = 0;
    for (; in != NULL && *in != '\0' && n < VAIL_ROOM_CALLSIGN_MAX; in++) {
        char c = *in;
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/') {
            out[n++] = c;
        }
    }
    out[n] = '\0';
    if (n == 0) {
        strcpy(out, "MORSESCOUT");
    }
}

static int64_t server_time(const vail_room_t *room, int64_t local_ms)
{
    return local_ms - room->clock_offset_ms;
}

size_t vail_room_encode_join(const vail_room_t *room, char *buf, size_t size,
                             int64_t local_ms, const char *callsign,
                             uint8_t tx_tone, bool private_room)
{
    char call[VAIL_ROOM_CALLSIGN_MAX + 1];
    clean_callsign(callsign, call);
    // Before the first clock packet the server time is unknown; the server
    // does not check the time of a message without durations.
    int64_t ts = room->clock_known ? server_time(room, local_ms) : 0;
    if (ts < 0) {
        ts = 0;
    }
    int n = snprintf(buf, size,
                     "{\"Timestamp\":%" PRId64 ",\"Duration\":[],"
                     "\"Callsign\":\"%s\",\"TxTone\":%u,\"Private\":%s}",
                     ts, call, (unsigned)tx_tone,
                     private_room ? "true" : "false");
    return (n > 0 && (size_t)n < size) ? (size_t)n : 0U;
}

size_t vail_room_encode_tone(char *buf, size_t size,
                             const vail_room_tone_t *tone, uint8_t tx_tone)
{
    int n = snprintf(buf, size,
                     "{\"Timestamp\":%" PRId64 ",\"Duration\":[%u],"
                     "\"TxTone\":%u}",
                     tone->timestamp_ms, (unsigned)tone->duration_ms,
                     (unsigned)tx_tone);
    return (n > 0 && (size_t)n < size) ? (size_t)n : 0U;
}

bool vail_room_key(vail_room_t *room, bool down, int64_t now_ms,
                   vail_room_tone_t *out)
{
    if (down) {
        if (!room->key_down) {
            room->key_down = true;
            room->key_down_ms = now_ms;
        }
        return false;
    }
    if (!room->key_down) {
        return false;
    }
    room->key_down = false;
    int64_t duration = now_ms - room->key_down_ms;
    if (duration < 1) {
        duration = 1;
    }
    if (duration > UINT16_MAX) {
        duration = UINT16_MAX;
    }
    if (!room->clock_known) {
        room->stats.tx_unsent++;
        return false;
    }
    out->timestamp_ms = server_time(room, room->key_down_ms);
    out->duration_ms = (uint16_t)duration;

    vail_room_sent_t *slot = &room->sent[room->next_sent];
    room->next_sent = (uint8_t)((room->next_sent + 1U) % VAIL_ROOM_SENT_SLOTS);
    slot->sent_ts = out->timestamp_ms;
    slot->sent_duration = out->duration_ms;
    slot->sent_local_ms = now_ms;
    slot->used = true;
    room->stats.tx_tones++;
    return true;
}

static bool take_own(vail_room_t *room, const vail_room_msg_t *msg,
                     int64_t now_ms, vail_room_rx_t *info)
{
    if (msg->count != 1U) {
        return false;
    }
    for (size_t i = 0; i < VAIL_ROOM_SENT_SLOTS; i++) {
        vail_room_sent_t *slot = &room->sent[i];
        if (slot->used && slot->sent_ts == msg->timestamp_ms &&
            slot->sent_duration == msg->duration[0]) {
            slot->used = false;
            info->rtt_ms = now_ms - slot->sent_local_ms;
            info->own_duration_ms = slot->sent_duration;
            return true;
        }
    }
    return false;
}

size_t vail_room_receive(vail_room_t *room, const vail_room_msg_t *msg,
                         int64_t now_ms, vail_room_play_t *out,
                         size_t out_max, vail_room_rx_t *info)
{
    vail_room_rx_t local_info;
    if (info == NULL) {
        info = &local_info;
    }
    memset(info, 0, sizeof(*info));
    room->stats.rx_messages++;
    room->clients = msg->clients;  // the server sets it on every message

    if (msg->has_text) {
        // Chat history replayed on join carries old timestamps.
        return 0;
    }
    if (msg->count == 0U) {
        int64_t offset = now_ms - msg->timestamp_ms;
        if (!room->clock_known || offset < room->clock_offset_ms) {
            room->clock_offset_ms = offset;
            room->clock_known = true;
        }
        info->kind = VAIL_ROOM_RX_CLOCK;
        return 0;
    }
    if (!room->clock_known) {
        return 0;
    }

    if (take_own(room, msg, now_ms, info)) {
        info->kind = VAIL_ROOM_RX_OWN;
        room->stats.rx_own++;
        if (room->stats.rx_own == 1U || info->rtt_ms < room->stats.rtt_min_ms) {
            room->stats.rtt_min_ms = info->rtt_ms;
        }
        if (info->rtt_ms > room->stats.rtt_max_ms) {
            room->stats.rtt_max_ms = info->rtt_ms;
        }
        room->stats.rtt_sum_ms += info->rtt_ms;
        if (!room->play_own) {
            return 0;
        }
    } else {
        info->kind = VAIL_ROOM_RX_OTHER;
    }

    uint8_t tone = msg->tx_tone != 0U ? msg->tx_tone : VAIL_ROOM_DEFAULT_TX_TONE;
    int64_t at = msg->timestamp_ms + room->clock_offset_ms + room->rx_delay_ms;
    size_t written = 0;
    for (size_t i = 0; i < msg->count; i++) {
        uint16_t duration = msg->duration[i];
        if ((i % 2U) == 0U && duration > 0U) {
            if (info->kind == VAIL_ROOM_RX_OTHER) {
                room->stats.rx_other_tones++;
            }
            if (at < now_ms) {
                info->late++;
                room->stats.rx_late_tones++;
            } else if (written < out_max) {
                if (duration > VAIL_ROOM_MAX_PLAY_TONE_MS) {
                    duration = VAIL_ROOM_MAX_PLAY_TONE_MS;
                    room->stats.rx_clipped_tones++;
                }
                out[written].play_at_ms = at;
                out[written].duration_ms = duration;
                out[written].tx_tone = tone;
                written++;
            }
        }
        at += msg->duration[i];
    }
    return written;
}

uint16_t vail_room_note_to_hz(uint8_t note)
{
    double hz = 440.0 * pow(2.0, ((double)note - 69.0) / 12.0);
    return (uint16_t)(hz + 0.5);
}

uint8_t vail_room_hz_to_note(uint16_t hz)
{
    if (hz == 0U) {
        return VAIL_ROOM_DEFAULT_TX_TONE;
    }
    double note = 69.0 + 12.0 * log2((double)hz / 440.0);
    if (note < 0.0) {
        return 0;
    }
    if (note > 127.0) {
        return 127;
    }
    return (uint8_t)(note + 0.5);
}
