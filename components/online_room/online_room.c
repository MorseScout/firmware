#include "online_room.h"

#if MORSESCOUT_ONLINE_ROOM

#include "vail_room.h"

#include "app_settings.h"
#include "app_task_config.h"
#include "morse_audio.h"
#include "send_practice.h"
#include "wifi_manager.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "online_room";

#ifndef MORSESCOUT_ONLINE_ROOM_URL
#define MORSESCOUT_ONLINE_ROOM_URL "wss://vailmorse.com/chat?repeater=MorseScoutTest"
#endif
#ifndef MORSESCOUT_ONLINE_ROOM_LOOPBACK
#define MORSESCOUT_ONLINE_ROOM_LOOPBACK 1
#endif
#ifndef MORSESCOUT_ONLINE_ROOM_RX_DELAY_MS
#define MORSESCOUT_ONLINE_ROOM_RX_DELAY_MS 2000
#endif
#ifndef MORSESCOUT_ONLINE_ROOM_PRIVATE
#define MORSESCOUT_ONLINE_ROOM_PRIVATE 1
#endif

#define ROOM_VOICE 1U               // Computer Link's room audio uses voice 0
#define TASK_STACK 6144
#define TASK_PRIORITY 4             // below morse_input and morse_audio (8)
#define QUEUE_DEPTH 16
#define PLAYOUT_SLOTS 64
#define POLL_MS 100
#define KEEPALIVE_MS 15000          // as Vail's browser client
#define SUMMARY_MS 30000
#define SEND_TIMEOUT_MS 200

typedef enum {
    EVENT_KEY = 0,
    EVENT_CONNECTED,
    EVENT_DISCONNECTED,
    EVENT_MESSAGE,
    EVENT_BAD_MESSAGE,
} event_type_t;

typedef struct {
    event_type_t type;
    bool down;
    int64_t at_ms;      // monotonic, stamped where the event happened
    vail_room_msg_t msg;
} room_event_t;

typedef struct {
    int64_t on_ms;
    int64_t off_ms;
    uint8_t tx_tone;
} playout_t;

static QueueHandle_t s_queue;
static volatile bool s_session;          // read by the key observer
static uint32_t s_dropped_events;

// WebSocket task only: reassembly of one text frame.
static char *s_frame;
static size_t s_frame_len;
static bool s_frame_overflow;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void post(const room_event_t *event)
{
    if (s_queue == NULL || xQueueSend(s_queue, event, 0) != pdTRUE) {
        s_dropped_events++;
    }
}

void online_room_key_output(bool down, void *arg)
{
    (void)arg;
    if (!s_session) {
        return;
    }
    room_event_t event = {.type = EVENT_KEY, .down = down, .at_ms = now_ms()};
    post(&event);
}

static void websocket_event(void *arg, esp_event_base_t base, int32_t id,
                            void *data)
{
    (void)arg;
    (void)base;
    const esp_websocket_event_data_t *ev = data;
    room_event_t event = {.at_ms = now_ms()};
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        event.type = EVENT_CONNECTED;
        post(&event);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
        event.type = EVENT_DISCONNECTED;
        post(&event);
        break;
    case WEBSOCKET_EVENT_DATA:
        if (ev->op_code != 0x1 && ev->op_code != 0x0) {
            break;  // only text frames and their continuations
        }
        if (ev->payload_offset == 0) {
            s_frame_len = 0;
            s_frame_overflow = ev->payload_len > VAIL_ROOM_MAX_JSON_BYTES;
        }
        if (!s_frame_overflow && ev->data_len > 0) {
            if (s_frame_len + (size_t)ev->data_len > VAIL_ROOM_MAX_JSON_BYTES) {
                s_frame_overflow = true;
            } else {
                memcpy(s_frame + s_frame_len, ev->data_ptr, (size_t)ev->data_len);
                s_frame_len += (size_t)ev->data_len;
            }
        }
        if (ev->payload_offset + ev->data_len < ev->payload_len) {
            break;  // more of this frame follows
        }
        if (s_frame_overflow) {
            // Room lists and user lists may be long; they carry no keying.
            event.type = EVENT_BAD_MESSAGE;
            post(&event);
            break;
        }
        event.type = vail_room_parse(s_frame, s_frame_len, &event.msg)
                         ? EVENT_MESSAGE : EVENT_BAD_MESSAGE;
        post(&event);
        break;
    default:
        break;
    }
}

typedef struct {
    vail_room_t room;
    esp_websocket_client_handle_t client;
    bool joined;
    int64_t started_ms;
    int64_t next_open_ms;
    int64_t keepalive_due_ms;
    int64_t summary_due_ms;
    char callsign[VAIL_ROOM_CALLSIGN_MAX + 1];
    uint8_t tx_tone;
    playout_t playout[PLAYOUT_SLOTS];
    size_t head;
    size_t count;
    bool gate_on;
    uint8_t voice_tone;
    uint32_t playout_overflow;
    uint32_t bad_messages;
    int64_t playout_late_max_ms;
    size_t heap_before;
} session_t;

static session_t s;

static void log_heap(const char *when)
{
    ESP_LOGI(TAG, "heap %s: internal free=%u min=%u largest=%u, psram free=%u",
             when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void send_text(const char *text, size_t len)
{
    if (s.client == NULL || !esp_websocket_client_is_connected(s.client)) {
        return;
    }
    int sent = esp_websocket_client_send_text(s.client, text, (int)len,
                                              pdMS_TO_TICKS(SEND_TIMEOUT_MS));
    if (sent < 0) {
        ESP_LOGW(TAG, "send failed");
    }
}

static void send_join(void)
{
    char buf[160];
    size_t n = vail_room_encode_join(&s.room, buf, sizeof(buf), now_ms(),
                                     s.callsign, s.tx_tone,
                                     MORSESCOUT_ONLINE_ROOM_PRIVATE != 0);
    if (n > 0) {
        send_text(buf, n);
    }
    s.keepalive_due_ms = now_ms() + KEEPALIVE_MS;
}

static void gate(bool on, uint8_t tx_tone)
{
    if (on && tx_tone != s.voice_tone) {
        const morse_audio_voice_config_t config = {
            .pitch_hz = vail_room_note_to_hz(tx_tone),
            .level_permille = 1000,
        };
        if (morse_audio_voice_configure(ROOM_VOICE, &config) == ESP_OK) {
            s.voice_tone = tx_tone;
        }
    }
    if (morse_audio_voice_gate(ROOM_VOICE, on) == ESP_OK) {
        s.gate_on = on;
    }
}

static void playout_clear(void)
{
    s.head = 0;
    s.count = 0;
    if (s.gate_on) {
        gate(false, 0);
    }
    (void)morse_audio_voice_gate(ROOM_VOICE, false);
}

static void playout_add(const vail_room_play_t *play)
{
    if (s.count >= PLAYOUT_SLOTS) {
        s.playout_overflow++;
        return;
    }
    playout_t *slot = &s.playout[(s.head + s.count) % PLAYOUT_SLOTS];
    slot->on_ms = play->play_at_ms;
    slot->off_ms = play->play_at_ms + play->duration_ms;
    slot->tx_tone = play->tx_tone;
    s.count++;
}

// Runs due edges; returns the time of the next one, or -1.
static int64_t playout_run(int64_t now)
{
    while (s.count > 0) {
        playout_t *p = &s.playout[s.head];
        if (!s.gate_on) {
            if (now < p->on_ms) {
                return p->on_ms;
            }
            int64_t late = now - p->on_ms;
            if (late > s.playout_late_max_ms) {
                s.playout_late_max_ms = late;
            }
            // Overlapping stations merge into one tone, as Vail's room does.
            gate(true, p->tx_tone);
        }
        if (now < p->off_ms) {
            // The next tone may start before this one ends: keep sounding.
            return p->off_ms;
        }
        s.head = (s.head + 1) % PLAYOUT_SLOTS;
        s.count--;
        if (s.count == 0 || s.playout[s.head].on_ms > now) {
            gate(false, 0);
        }
    }
    return -1;
}

static void log_summary(void)
{
    const vail_room_stats_t *st = &s.room.stats;
    ESP_LOGI(TAG,
             "summary: up=%" PRId64 " s clients=%u tx=%" PRIu32 " unsent=%" PRIu32
             " rx=%" PRIu32 " own=%" PRIu32 " other_tones=%" PRIu32
             " late=%" PRIu32 " clipped=%" PRIu32 " rtt_ms min=%" PRId64
             " avg=%" PRId64 " max=%" PRId64 " playout_late_max=%" PRId64
             " ms overflow=%" PRIu32 " bad=%" PRIu32 " dropped=%" PRIu32
             " offset=%" PRId64,
             (now_ms() - s.started_ms) / 1000, s.room.clients, st->tx_tones,
             st->tx_unsent, st->rx_messages, st->rx_own, st->rx_other_tones,
             st->rx_late_tones, st->rx_clipped_tones, st->rtt_min_ms,
             st->rx_own ? st->rtt_sum_ms / (int64_t)st->rx_own : 0,
             st->rtt_max_ms, s.playout_late_max_ms, s.playout_overflow,
             s.bad_messages, s_dropped_events, s.room.clock_offset_ms);
    log_heap("now");
}

static bool wifi_connected(void)
{
    ui_wifi_conn_state_t state = UI_WIFI_CONN_IDLE;
    return wifi_manager_get_connection(&state, NULL, NULL, NULL) &&
           state == UI_WIFI_CONN_CONNECTED;
}

static void session_begin(void)
{
    memset(&s, 0, sizeof(s));
    vail_room_init(&s.room, MORSESCOUT_ONLINE_ROOM_RX_DELAY_MS,
                   MORSESCOUT_ONLINE_ROOM_LOOPBACK != 0);
    app_station_settings_t station;
    if (app_settings_get_station(&station)) {
        strlcpy(s.callsign, station.callsign, sizeof(s.callsign));
    }
    app_settings_t settings;
    app_settings_get(&settings);
    s.tx_tone = vail_room_hz_to_note(settings.sidetone.frequency_hz);
    s.started_ms = now_ms();
    s.summary_due_ms = s.started_ms + SUMMARY_MS;
    s_frame_len = 0;
    s_frame_overflow = false;
    if (MORSESCOUT_ONLINE_ROOM_LOOPBACK == 0) {
        // Semi break-in as Computer Link's room audio (D63).
        uint8_t wpm = settings.speed.char_wpm ? settings.speed.char_wpm : 20;
        (void)morse_audio_set_break_in(true, wpm);
    }
    wifi_manager_set_online_lease(true);
    s_session = true;
    ESP_LOGI(TAG, "session start: url=%s loopback=%d rx_delay=%d ms call=%s tx_tone=%u",
             MORSESCOUT_ONLINE_ROOM_URL, MORSESCOUT_ONLINE_ROOM_LOOPBACK,
             MORSESCOUT_ONLINE_ROOM_RX_DELAY_MS,
             s.callsign[0] ? s.callsign : "(none)", s.tx_tone);
}

static void client_open(void)
{
    s.heap_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    log_heap("before connect");
    const esp_websocket_client_config_t config = {
        .uri = MORSESCOUT_ONLINE_ROOM_URL,
        .subprotocol = "json.vailmorse.com",
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 1024,
        .task_prio = TASK_PRIORITY,
        .task_stack = 6144,
        .network_timeout_ms = 10000,
        .reconnect_timeout_ms = 5000,
        .ping_interval_sec = 10,
    };
    s.client = esp_websocket_client_init(&config);
    if (s.client == NULL) {
        ESP_LOGE(TAG, "websocket client init failed");
        return;
    }
    esp_websocket_register_events(s.client, WEBSOCKET_EVENT_ANY,
                                  websocket_event, NULL);
    s.started_ms = now_ms();
    esp_err_t ret = esp_websocket_client_start(s.client);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "websocket start failed (%s)", esp_err_to_name(ret));
        esp_websocket_client_destroy(s.client);
        s.client = NULL;
    }
}

static void session_end(void)
{
    s_session = false;
    if (s.client != NULL) {
        if (esp_websocket_client_is_connected(s.client)) {
            (void)esp_websocket_client_close(s.client, pdMS_TO_TICKS(2000));
        }
        esp_websocket_client_destroy(s.client);
        s.client = NULL;
    }
    playout_clear();
    if (MORSESCOUT_ONLINE_ROOM_LOOPBACK == 0) {
        (void)morse_audio_set_break_in(false, 0);
    }
    wifi_manager_set_online_lease(false);
    log_summary();
    ESP_LOGI(TAG, "session end");
    xQueueReset(s_queue);
}

static void handle_event(const room_event_t *event)
{
    switch (event->type) {
    case EVENT_KEY: {
        vail_room_tone_t tone;
        if (vail_room_key(&s.room, event->down, event->at_ms, &tone)) {
            char buf[96];
            size_t n = vail_room_encode_tone(buf, sizeof(buf), &tone, s.tx_tone);
            if (n > 0) {
                send_text(buf, n);
            }
        }
        break;
    }
    case EVENT_CONNECTED:
        ESP_LOGI(TAG, "connected after %" PRId64 " ms (TLS + upgrade)",
                 event->at_ms - s.started_ms);
        log_heap("connected");
        ESP_LOGI(TAG, "connection cost: internal heap %d bytes",
                 (int)s.heap_before -
                     (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        vail_room_connection_reset(&s.room);
        playout_clear();
        s.joined = true;
        send_join();
        break;
    case EVENT_DISCONNECTED:
        if (s.joined) {
            ESP_LOGW(TAG, "disconnected; the client reconnects");
        }
        s.joined = false;
        playout_clear();
        break;
    case EVENT_BAD_MESSAGE:
        s.bad_messages++;
        break;
    case EVENT_MESSAGE: {
        vail_room_play_t plays[VAIL_ROOM_MAX_DURATIONS];
        vail_room_rx_t info;
        bool had_clock = s.room.clock_known;
        size_t n = vail_room_receive(&s.room, &event->msg, event->at_ms, plays,
                                     VAIL_ROOM_MAX_DURATIONS, &info);
        if (!had_clock && s.room.clock_known) {
            ESP_LOGI(TAG, "clock from server: offset %" PRId64 " ms, clients %u",
                     s.room.clock_offset_ms, s.room.clients);
        }
        if (info.kind == VAIL_ROOM_RX_OWN) {
            ESP_LOGI(TAG, "echo: tone %u ms, key-up to echo %" PRId64 " ms",
                     info.own_duration_ms, info.rtt_ms);
        }
        for (size_t i = 0; i < n; i++) {
            playout_add(&plays[i]);
        }
        break;
    }
    }
}

static void online_room_task(void *arg)
{
    (void)arg;
    bool active = false;
    int64_t next_poll = 0;
    for (;;) {
        int64_t now = now_ms();
        if (now >= next_poll) {
            next_poll = now + POLL_MS;
            bool want = send_practice_active();
            if (want && !active) {
                session_begin();
                active = true;
            } else if (!want && active) {
                session_end();
                active = false;
            }
            if (active && s.client == NULL && now >= s.next_open_ms &&
                wifi_connected()) {
                s.next_open_ms = now + 5000;
                client_open();
            }
        }
        if (active) {
            if (s.joined && now >= s.keepalive_due_ms) {
                send_join();
            }
            if (now >= s.summary_due_ms) {
                s.summary_due_ms = now + SUMMARY_MS;
                log_summary();
            }
        }

        int64_t next = next_poll;
        if (active) {
            int64_t edge = playout_run(now_ms());
            if (edge >= 0 && edge < next) {
                next = edge;
            }
        }
        int64_t wait = next - now_ms();
        TickType_t ticks = wait > 0 ? pdMS_TO_TICKS((uint32_t)wait) : 0;
        room_event_t event;
        if (xQueueReceive(s_queue, &event, ticks) == pdTRUE && active) {
            handle_event(&event);
        }
    }
}

esp_err_t online_room_start(void)
{
    if (s_queue != NULL) {
        return ESP_OK;
    }
    s_frame = heap_caps_malloc(VAIL_ROOM_MAX_JSON_BYTES,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(room_event_t));
    if (s_frame == NULL || s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    BaseType_t ok = xTaskCreatePinnedToCore(online_room_task, "online_room",
                                            TASK_STACK, NULL, TASK_PRIORITY,
                                            NULL, APP_TASK_CORE_PRO);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGW(TAG, "Online Room spike build: opens %s while Send Practice is open",
             MORSESCOUT_ONLINE_ROOM_URL);
    return ESP_OK;
}

#else  // !MORSESCOUT_ONLINE_ROOM

esp_err_t online_room_start(void)
{
    return ESP_OK;
}

void online_room_key_output(bool down, void *arg)
{
    (void)down;
    (void)arg;
}

#endif  // MORSESCOUT_ONLINE_ROOM
