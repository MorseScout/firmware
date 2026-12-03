// Computer Link (Elecrow): J16 enumerates as a composite HID keyboard + MIDI
// device while the Send Practice online panel has an output switched on (see
// usb_link.h). Vail's control messages and room audio are decided by
// vail_link.c and applied through the registered effects. UI-FR-057A;
// ADR 0006 and ADR 0007.

#include "usb_link.h"

#if MORSESCOUT_USB_LINK

#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "class/audio/audio.h"
#include "class/hid/hid_device.h"
#include "class/midi/midi.h"
#include "device/usbd_pvt.h"
#include "vail_link.h"

static const char *TAG = "usb_link";

// Same affinity as app_task_config.h's APP_TASK_CORE_PRO; usb_link does not
// depend on app_logic so that the ui component can call it.
#if (configNUM_CORES > 1)
#define USB_LINK_CORE 0
#else
#define USB_LINK_CORE tskNO_AFFINITY
#endif

enum {
    USB_LINK_TASK_STACK = 4096,
    USB_LINK_TASK_PRIORITY = 6,
    USB_LINK_TINYUSB_PRIORITY = 6,
    USB_LINK_IDLE_WAIT_MS = 50,
    USB_LINK_STATS_INTERVAL_US = 5000000,
    // Vail adapter mapping (computer-link-usb.md): MIDI channel 1 note 0 is
    // the keyed output; the keyboard follows Passthrough, dit (or a straight
    // key) Left Ctrl and dah Right Ctrl (ADR 0008).
    USB_LINK_MIDI_KEY_NOTE = 0,
    // High-speed bulk endpoints are 512 bytes.
    USB_LINK_MIDI_EP_MAX = 512,
};

enum {
    OUT_KEYBOARD = 1u << 0,
    OUT_MIDI = 1u << 1,
};

// Saved Vail preferences: NVS namespace "usb_link", key "vail_v1", one byte.
enum {
    PREF_VAIL = 1u << 0,
    PREF_ROOM_AUDIO = 1u << 1,
    PREF_LOCAL_SIDETONE = 1u << 2,
    PREF_SETS_SPEED = 1u << 3,
    PREF_SETS_PITCH = 1u << 4,
    PREF_ALL = (1u << 5) - 1u,
    // D61 defaults: Vail, Room audio and Local sidetone on.
    PREF_DEFAULTS = PREF_VAIL | PREF_ROOM_AUDIO | PREF_LOCAL_SIDETONE,
};
#define USB_LINK_NVS_NAMESPACE "usb_link"
#define USB_LINK_NVS_PREFS_KEY "vail_v1"

enum {
    ITF_NUM_HID = 0,
    ITF_NUM_MIDI,
    ITF_NUM_MIDI_STREAMING,
    ITF_COUNT,
};

enum {
    EPNUM_HID = 1,
    EPNUM_MIDI = 2,
};

enum {
    STR_LANGID = 0,
    STR_MANUFACTURER,
    STR_PRODUCT,
    STR_SERIAL,
    STR_HID,
    STR_MIDI,
    STR_COUNT,
};

#define USB_LINK_CONFIG_TOTAL_LEN \
    (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN + TUD_MIDI_DESC_LEN)

static const uint8_t s_hid_report_descriptor[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(),
};

// Full speed: HID polled every 1 ms. High speed: bInterval 1 = every
// microframe (125 us). MIDI bulk endpoints are 64 bytes at full speed and must
// be 512 at high speed (Espressif's tusb_midi example does the same).
static const uint8_t s_fs_config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, USB_LINK_CONFIG_TOTAL_LEN, 0, 100),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, STR_HID, HID_ITF_PROTOCOL_KEYBOARD,
                       sizeof(s_hid_report_descriptor), 0x80 | EPNUM_HID, 16, 1),
    TUD_MIDI_DESCRIPTOR(ITF_NUM_MIDI, STR_MIDI, EPNUM_MIDI, 0x80 | EPNUM_MIDI, 64),
};

#if TUD_OPT_HIGH_SPEED
static const uint8_t s_hs_config_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, USB_LINK_CONFIG_TOTAL_LEN, 0, 100),
    TUD_HID_DESCRIPTOR(ITF_NUM_HID, STR_HID, HID_ITF_PROTOCOL_KEYBOARD,
                       sizeof(s_hid_report_descriptor), 0x80 | EPNUM_HID, 16, 1),
    TUD_MIDI_DESCRIPTOR(ITF_NUM_MIDI, STR_MIDI, EPNUM_MIDI, 0x80 | EPNUM_MIDI, 512),
};
#endif // TUD_OPT_HIGH_SPEED

static char s_serial[13];
static const char *s_strings[STR_COUNT] = {
    [STR_LANGID] = (const char[]){0x09, 0x04},
    [STR_MANUFACTURER] = "Morse Scout",
    [STR_PRODUCT] = "Morse Scout",
    [STR_SERIAL] = s_serial,
    [STR_HID] = "Morse Scout Keyboard",
    [STR_MIDI] = "Morse Scout MIDI",
};

static TaskHandle_t s_task;
static atomic_bool s_key_down = false;
static atomic_uint s_contacts = 0;           // USB_LINK_CONTACT_* bits
static _Atomic int64_t s_key_change_us = 0; // last key or contact change
static atomic_uint s_outputs = 0;        // OUT_* bits, written by the UI
static atomic_uint s_prefs = PREF_DEFAULTS; // PREF_* bits
static atomic_bool s_installed = false;    // TinyUSB installed (owned by the task)
static atomic_bool s_start_failed = false; // the last install attempt failed
static atomic_bool s_mounted = false;     // configured by the host
static atomic_bool s_suspended = false;

// Vail session (vail_link.h) and the room audio applied from it. The TinyUSB
// task (host MIDI, connection events) and the usb_link task (switches,
// connection state, clock) both use them, under s_vail_lock. The effects
// called with it held never block.
static SemaphoreHandle_t s_vail_lock;
static StaticSemaphore_t s_vail_lock_storage;
static vail_link_t s_vail;
static usb_link_effects_t s_effects;
static struct {
    bool active;
    bool tone;
    uint16_t pitch_hz;
} s_room_applied;
static bool s_room_retry;      // a room change was not queued; retry soon
static uint32_t s_room_drops;  // room changes the audio queue refused (each once)

// Diagnostic counters, owned by the usb_link task.
static uint32_t s_edges_sent;
static uint32_t s_hid_busy_waits;
static int64_t s_max_submit_latency_us;

static void notify_task(void)
{
    TaskHandle_t task = s_task;
    if (task != NULL) {
        xTaskNotifyGive(task);
    }
}

// --- TinyUSB HID callbacks -------------------------------------------------

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_hid_report_descriptor;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize)
{
    // Keyboard LED output reports (Caps Lock and so on); ignored.
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)bufsize;
}

// --- Vail session -------------------------------------------------------------

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void vail_lock(void)
{
    xSemaphoreTake(s_vail_lock, portMAX_DELAY);
}

static void vail_unlock(void)
{
    xSemaphoreGive(s_vail_lock);
}

// Brings the room voice to what vail_link decided. Called with s_vail_lock
// held, from either task, so edges are applied in the order they happened.
// Break-in starts before the first tone and ends after the last.
static void room_reconcile_locked(void)
{
    const vail_link_state_t state = vail_link_state(&s_vail);
    bool ok = true;
    if (state.room_active && !s_room_applied.active) {
        if (s_effects.room_active == NULL || s_effects.room_active(true)) {
            s_room_applied.active = true;
        } else {
            ok = false;
        }
    }
    if (state.room_tone != s_room_applied.tone ||
        (state.room_tone && state.room_pitch_hz != s_room_applied.pitch_hz)) {
        if (s_effects.room_tone == NULL ||
            s_effects.room_tone(state.room_tone, state.room_pitch_hz)) {
            s_room_applied.tone = state.room_tone;
            s_room_applied.pitch_hz = state.room_pitch_hz;
        } else {
            ok = false;
        }
    }
    if (!state.room_active && s_room_applied.active && !s_room_applied.tone) {
        if (s_effects.room_active == NULL || s_effects.room_active(false)) {
            s_room_applied.active = false;
        } else {
            ok = false;
        }
    }
    if (!ok && !s_room_retry) {
        // A full audio queue: count the refused change once; the usb_link
        // task retries it.
        s_room_drops++;
    }
    s_room_retry = !ok;
}

// Vail resends its whole setup many times when a room is picked; log changes
// only. 0xFF = not received yet. Owned by the TinyUSB task.
#define USB_LINK_LOGGED_CCS 8
static uint8_t s_vail_last_cc[USB_LINK_LOGGED_CCS];
static uint8_t s_vail_last_program = 0xFF;

static bool is_control_change(const uint8_t packet[4])
{
    return (packet[0] & 0x0F) == 0x0B && (packet[1] & 0xF0) == 0xB0;
}

// Logs Vail's control messages; the notes are not logged.
static void log_host_midi(const uint8_t packet[4])
{
    const uint8_t cin = packet[0] & 0x0F;

    if (is_control_change(packet)) {
        const uint8_t controller = packet[2] & 0x7F;
        const uint8_t value = packet[3] & 0x7F;
        if (controller >= USB_LINK_LOGGED_CCS || s_vail_last_cc[controller] == value) {
            return;
        }
        s_vail_last_cc[controller] = value;
        switch (controller) {
        case 0:
            ESP_LOGI(TAG, "Vail: %s mode", value < 0x40 ? "MIDI" : "keyboard");
            break;
        case 1:
            ESP_LOGI(TAG, "Vail speed: dit %u ms (%u WPM)", value * 2u,
                     vail_link_cc1_to_wpm(value, 1, 255));
            break;
        case 2:
            ESP_LOGI(TAG, "Vail transmit tone: note %u (%u Hz)", value,
                     vail_link_note_to_hz(value));
            break;
        default:
            // CC3 paddle swap, CC4 radio mode, CC5 buzzer, CC6 reset (D62).
            ESP_LOGI(TAG, "Vail CC%u %u; never applied", controller, value);
            break;
        }
        return;
    }
    if (cin == 0x0C && (packet[1] & 0xF0) == 0xC0) {
        if (s_vail_last_program != packet[2]) {
            s_vail_last_program = packet[2];
            ESP_LOGI(TAG, "Vail asks keyer type %u; not applied", packet[2]);
        }
        return;
    }
    if (cin != 0x08 && cin != 0x09) {
        ESP_LOGI(TAG, "host MIDI: %02X %02X %02X %02X",
                 packet[0], packet[1], packet[2], packet[3]);
    }
}

// One bulk OUT transfer of USB-MIDI packets, on the TinyUSB task. Room notes
// are applied at once and never wait for the audio queue (PROD-NFR-001).
static void handle_host_midi(const uint8_t *data, uint32_t length)
{
    bool control_change = false;
    const uint32_t now = now_ms();
    vail_lock();
    for (uint32_t i = 0; i + 4 <= length; i += 4) {
        log_host_midi(&data[i]);
        // A Control Change may change an overlay the usb_link task applies.
        control_change |= is_control_change(&data[i]);
        vail_link_midi(&s_vail, &data[i], now);
    }
    room_reconcile_locked();
    const bool retry = s_room_retry;
    vail_unlock();
    if (control_change || retry) {
        notify_task();
    }
}

// --- MIDI class driver -------------------------------------------------------
//
// esp_tinyusb 3.0.1 hard-codes TinyUSB's MIDI receive FIFO at 64 bytes
// (tusb_config.h), so the built-in driver cannot open the 512-byte bulk OUT
// endpoint that high speed requires (midid_open asserts and the host rejects
// the configuration). CONFIG_TINYUSB_MIDI_COUNT is therefore 0 and this
// minimal driver, registered through usbd_app_driver_get_cb(), owns the MIDI
// interfaces with buffers sized for high speed.

typedef struct {
    TUD_EPBUF_DEF(epin, USB_LINK_MIDI_EP_MAX);
    TUD_EPBUF_DEF(epout, USB_LINK_MIDI_EP_MAX);
} usb_link_midi_epbuf_t;

CFG_TUD_MEM_SECTION static usb_link_midi_epbuf_t s_midi_epbuf;

static struct {
    uint8_t rhport;
    uint8_t ep_in;
    uint8_t ep_out;
    uint16_t out_size;
    volatile bool opened;
} s_midi;

static void midi_driver_init(void)
{
    memset(&s_midi, 0, sizeof(s_midi));
}

static bool midi_driver_deinit(void)
{
    return true;
}

static void midi_driver_reset(uint8_t rhport)
{
    (void)rhport;
    memset(&s_midi, 0, sizeof(s_midi));
}

static bool midi_arm_out(void)
{
    return usbd_edpt_xfer(s_midi.rhport, s_midi.ep_out, s_midi_epbuf.epout, s_midi.out_size, false);
}

static uint16_t midi_driver_open(uint8_t rhport, tusb_desc_interface_t const *desc_itf, uint16_t max_len)
{
    const uint8_t *p_desc = (const uint8_t *)desc_itf;
    const uint8_t *desc_end = p_desc + max_len;

    // Optional Audio Control interface and its class-specific descriptors.
    if (desc_itf->bInterfaceClass == TUSB_CLASS_AUDIO &&
        desc_itf->bInterfaceSubClass == AUDIO_SUBCLASS_CONTROL) {
        p_desc = tu_desc_next(p_desc);
        while (tu_desc_in_bounds(p_desc, desc_end) && tu_desc_type(p_desc) == TUSB_DESC_CS_INTERFACE) {
            p_desc = tu_desc_next(p_desc);
        }
    }
    if (!tu_desc_in_bounds(p_desc, desc_end) || tu_desc_type(p_desc) != TUSB_DESC_INTERFACE) {
        return 0;
    }
    const tusb_desc_interface_t *desc_midi = (const tusb_desc_interface_t *)p_desc;
    if (desc_midi->bInterfaceClass != TUSB_CLASS_AUDIO ||
        desc_midi->bInterfaceSubClass != AUDIO_SUBCLASS_MIDI_STREAMING) {
        return 0;
    }

    s_midi.rhport = rhport;
    p_desc = tu_desc_next(p_desc);
    uint8_t found = 0;
    while (found < desc_midi->bNumEndpoints && tu_desc_in_bounds(p_desc, desc_end)) {
        if (tu_desc_type(p_desc) == TUSB_DESC_ENDPOINT) {
            const tusb_desc_endpoint_t *desc_ep = (const tusb_desc_endpoint_t *)p_desc;
            TU_ASSERT(tu_edpt_packet_size(desc_ep) <= USB_LINK_MIDI_EP_MAX, 0);
            TU_ASSERT(usbd_edpt_open(rhport, desc_ep), 0);
            if (tu_edpt_dir(desc_ep->bEndpointAddress) == TUSB_DIR_IN) {
                s_midi.ep_in = desc_ep->bEndpointAddress;
            } else {
                s_midi.ep_out = desc_ep->bEndpointAddress;
                s_midi.out_size = tu_edpt_packet_size(desc_ep);
            }
            found++;
            p_desc = tu_desc_next(p_desc); // class-specific endpoint descriptor
        }
        p_desc = tu_desc_next(p_desc);
    }
    TU_ASSERT(s_midi.ep_in != 0 && s_midi.ep_out != 0, 0);
    TU_ASSERT(midi_arm_out(), 0);
    s_midi.opened = true;
    return (uint16_t)(p_desc - (const uint8_t *)desc_itf);
}

static bool midi_driver_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    (void)rhport;
    (void)stage;
    (void)request;
    return false;
}

static bool midi_driver_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    (void)rhport;
    if (ep_addr == s_midi.ep_out) {
        if (result == XFER_RESULT_SUCCESS) {
            handle_host_midi(s_midi_epbuf.epout, xferred_bytes);
        }
        return midi_arm_out();
    }
    return true; // IN completion: usbd has released the endpoint.
}

static const usbd_class_driver_t s_app_drivers[] = {
    {
        .name = "MorseScoutMIDI",
        .init = midi_driver_init,
        .deinit = midi_driver_deinit,
        .reset = midi_driver_reset,
        .open = midi_driver_open,
        .control_xfer_cb = midi_driver_control_xfer_cb,
        .xfer_cb = midi_driver_xfer_cb,
        .xfer_isr = NULL,
        .sof = NULL,
    },
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = TU_ARRAY_SIZE(s_app_drivers);
    return s_app_drivers;
}

// --- Events ----------------------------------------------------------------

static const char *event_name(tinyusb_event_id_t id)
{
    switch (id) {
    case TINYUSB_EVENT_ATTACHED: return "attached (configured by host)";
    case TINYUSB_EVENT_DETACHED: return "detached";
    case TINYUSB_EVENT_SUSPENDED: return "suspended";
    case TINYUSB_EVENT_RESUMED: return "resumed";
    default: return "unknown";
    }
}

static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        // A new configuration: Vail announces its mode and settings again
        // when it opens the MIDI port.
        vail_lock();
        vail_link_connection_reset(&s_vail);
        room_reconcile_locked();
        vail_unlock();
        memset(s_vail_last_cc, 0xFF, sizeof(s_vail_last_cc));
        s_vail_last_program = 0xFF;
        atomic_store_explicit(&s_suspended, false, memory_order_release);
        atomic_store_explicit(&s_mounted, true, memory_order_release);
        break;
    case TINYUSB_EVENT_DETACHED:
        atomic_store_explicit(&s_mounted, false, memory_order_release);
        break;
    case TINYUSB_EVENT_SUSPENDED:
        atomic_store_explicit(&s_suspended, true, memory_order_release);
        break;
    case TINYUSB_EVENT_RESUMED:
        atomic_store_explicit(&s_suspended, false, memory_order_release);
        break;
    default:
        break;
    }
    ESP_LOGI(TAG, "USB %s at %" PRId64 " ms (key %s)", event_name(event->id),
             esp_timer_get_time() / 1000,
             atomic_load_explicit(&s_key_down, memory_order_acquire) ? "down" : "up");
    notify_task();
}

void usb_link_key_output(bool down, void *arg)
{
    (void)arg;
    atomic_store_explicit(&s_key_change_us, esp_timer_get_time(), memory_order_relaxed);
    atomic_store_explicit(&s_key_down, down, memory_order_release);
    notify_task();
}

// --- Task ------------------------------------------------------------------

void usb_link_key_contacts(uint8_t contacts, void *arg)
{
    (void)arg;
    atomic_store_explicit(&s_key_change_us, esp_timer_get_time(), memory_order_relaxed);
    atomic_store_explicit(&s_contacts, contacts, memory_order_release);
    notify_task();
}

// Raw paddles as the Vail adapter's Passthrough sends them (ADR 0008).
static uint8_t contacts_to_modifiers(unsigned contacts)
{
    return (uint8_t)(((contacts & USB_LINK_CONTACT_DIT) ? KEYBOARD_MODIFIER_LEFTCTRL : 0) |
                     ((contacts & USB_LINK_CONTACT_DAH) ? KEYBOARD_MODIFIER_RIGHTCTRL : 0));
}

static bool send_hid(uint8_t modifiers)
{
    if (!tud_hid_ready()) {
        s_hid_busy_waits++;
        return false;
    }
    return tud_hid_keyboard_report(0, modifiers, NULL);
}

static bool send_midi(bool down)
{
    // USB-MIDI event packet, cable 0: CIN 0x9 Note On / 0x8 Note Off. Key-up
    // is a real Note Off (computer-link-usb.md), not Note On velocity 0.
    const uint8_t packet[4] = {
        down ? 0x09 : 0x08,
        down ? 0x90 : 0x80,
        USB_LINK_MIDI_KEY_NOTE,
        down ? 0x7F : 0x00,
    };
    if (!s_midi.opened || !usbd_edpt_claim(s_midi.rhport, s_midi.ep_in)) {
        return false;
    }
    memcpy(s_midi_epbuf.epin, packet, sizeof(packet));
    if (!usbd_edpt_xfer(s_midi.rhport, s_midi.ep_in, s_midi_epbuf.epin, sizeof(packet), false)) {
        usbd_edpt_release(s_midi.rhport, s_midi.ep_in);
        return false;
    }
    return true;
}

static bool install_stack(void)
{
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG(usb_event_cb, NULL);
    config.task.priority = USB_LINK_TINYUSB_PRIORITY;
    config.task.xCoreID = USB_LINK_CORE;
    config.descriptor.string = s_strings;
    config.descriptor.string_count = STR_COUNT;
    config.descriptor.full_speed_config = s_fs_config_descriptor;
#if TUD_OPT_HIGH_SPEED
    config.descriptor.high_speed_config = s_hs_config_descriptor;
#endif
    // The Elecrow build has no automatic light sleep (CONFIG_PM_ENABLE off).
    // If it is enabled, also enable CONFIG_TINYUSB_PM and pm_lock_enable so
    // light sleep cannot interrupt an active USB connection.

    atomic_store_explicit(&s_mounted, false, memory_order_release);
    atomic_store_explicit(&s_suspended, false, memory_order_release);
    esp_err_t ret = tinyusb_driver_install(&config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TinyUSB install failed (%s)", esp_err_to_name(ret));
        atomic_store_explicit(&s_start_failed, true, memory_order_release);
        return false;
    }
    atomic_store_explicit(&s_start_failed, false, memory_order_release);
    atomic_store_explicit(&s_installed, true, memory_order_release);
    ESP_LOGI(TAG, "J16 %s device started, serial %s",
             TUD_OPT_HIGH_SPEED ? "high-speed" : "full-speed", s_serial);
    return true;
}

static void uninstall_stack(void)
{
    // The host sees an unplug; nothing is held (the caller checked).
    esp_err_t ret = tinyusb_driver_uninstall();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TinyUSB uninstall failed (%s)", esp_err_to_name(ret));
        return;
    }
    atomic_store_explicit(&s_installed, false, memory_order_release);
    atomic_store_explicit(&s_mounted, false, memory_order_release);
    atomic_store_explicit(&s_suspended, false, memory_order_release);
    ESP_LOGI(TAG, "J16 device stopped (all outputs off)");
}

static void bits_to_config(unsigned outputs, unsigned prefs, vail_link_config_t *config)
{
    *config = (vail_link_config_t){
        .midi = (outputs & OUT_MIDI) != 0,
        .vail = (prefs & PREF_VAIL) != 0,
        .room_audio = (prefs & PREF_ROOM_AUDIO) != 0,
        .local_sidetone = (prefs & PREF_LOCAL_SIDETONE) != 0,
        .sets_speed = (prefs & PREF_SETS_SPEED) != 0,
        .sets_pitch = (prefs & PREF_SETS_PITCH) != 0,
    };
}

// What the usb_link task last applied outside USB (D62 overlays, Local
// sidetone). Owned by the task.
typedef struct {
    uint8_t speed_wpm;
    uint32_t speed_seq;
    uint16_t pitch_hz;
    uint32_t pitch_seq;
    bool sidetone_muted;
} applied_overlays_t;

// Returns true while a speed change could not be queued and must be retried.
static bool apply_overlays(const vail_link_state_t *state, applied_overlays_t *applied)
{
    bool retry = false;
    if (state->speed_wpm != applied->speed_wpm ||
        (state->speed_wpm != 0 && state->speed_seq != applied->speed_seq)) {
        if (s_effects.speed_overlay == NULL || s_effects.speed_overlay(state->speed_wpm)) {
            if (state->speed_wpm != 0) {
                ESP_LOGI(TAG, "Vail sets speed %u WPM", state->speed_wpm);
            } else {
                ESP_LOGI(TAG, "Vail speed overlay ended");
            }
            applied->speed_wpm = state->speed_wpm;
            applied->speed_seq = state->speed_seq;
        } else {
            retry = true;
        }
    }
    if (state->pitch_hz != applied->pitch_hz ||
        (state->pitch_hz != 0 && state->pitch_seq != applied->pitch_seq)) {
        if (state->pitch_hz != 0) {
            ESP_LOGI(TAG, "Vail sets sidetone pitch %u Hz", state->pitch_hz);
        } else {
            ESP_LOGI(TAG, "Vail pitch overlay ended");
        }
        if (s_effects.pitch_overlay != NULL) {
            s_effects.pitch_overlay(state->pitch_hz);
        }
        applied->pitch_hz = state->pitch_hz;
        applied->pitch_seq = state->pitch_seq;
    }
    if (state->sidetone_muted != applied->sidetone_muted) {
        if (s_effects.sidetone_muted != NULL) {
            s_effects.sidetone_muted(state->sidetone_muted);
        }
        applied->sidetone_muted = state->sidetone_muted;
    }
    return retry;
}

static void usb_link_task(void *arg)
{
    (void)arg;
    // What the host was last told.
    uint8_t host_mods = 0;
    bool host_note = false;
    // Windows keeps a key held if the keyboard vanishes mid-press (unplug
    // shows up here as a suspend). On the next connection send one press and
    // release of both Ctrl keys, which clears them. 0 = none, 1 = press due,
    // 2 = release due.
    int ctrl_clear_step = 0;
    bool pending = false;
    bool install_failed = false;
    bool last_key = false;
    unsigned last_contacts = 0;
    int64_t pending_since_us = 0;
    int64_t last_stats_us = 0;
    uint32_t last_stats_edges = 0;
    uint32_t last_stats_room_drops = 0;
    applied_overlays_t applied = {0};

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pending ? 1 : pdMS_TO_TICKS(USB_LINK_IDLE_WAIT_MS));
        pending = false;
        const unsigned outputs = atomic_load_explicit(&s_outputs, memory_order_acquire);
        const unsigned prefs = atomic_load_explicit(&s_prefs, memory_order_acquire);
        const bool key = atomic_load_explicit(&s_key_down, memory_order_acquire);
        const unsigned contacts = atomic_load_explicit(&s_contacts, memory_order_acquire);
        bool installed = atomic_load_explicit(&s_installed, memory_order_relaxed);
        if (outputs != 0 && !installed && !install_failed) {
            installed = install_stack();
            install_failed = !installed;
        } else if (outputs == 0) {
            install_failed = false; // retry on the next enable
        }
        const bool active = installed &&
                            atomic_load_explicit(&s_mounted, memory_order_acquire) &&
                            !atomic_load_explicit(&s_suspended, memory_order_acquire);

        // The Vail session follows the switches, the connection and the clock.
        vail_link_config_t config;
        bits_to_config(outputs, prefs, &config);
        vail_lock();
        vail_link_configure(&s_vail, &config);
        vail_link_set_connected(&s_vail, active);
        vail_link_tick(&s_vail, now_ms());
        room_reconcile_locked();
        const vail_link_state_t vail = vail_link_state(&s_vail);
        const bool room_retry = s_room_retry;
        const uint32_t room_drops = s_room_drops;
        vail_unlock();
        const bool overlay_retry = apply_overlays(&vail, &applied);

        const bool ctrl_on = (outputs & OUT_KEYBOARD) && !vail.suppress_ctrl;
        const bool note_on = (outputs & OUT_MIDI) != 0;
        const uint8_t want_mods = ctrl_on ? contacts_to_modifiers(contacts) : 0;
        const bool want_note = key && note_on;

        if (key != last_key || contacts != last_contacts) {
            last_key = key;
            last_contacts = contacts;
            s_edges_sent++;
            if (pending_since_us == 0) {
                pending_since_us = atomic_load_explicit(&s_key_change_us, memory_order_relaxed);
            }
        }

        if (!active) {
            if (host_mods != 0) {
                ctrl_clear_step = 1;
            }
            host_mods = 0;
            host_note = false;
            pending_since_us = 0;
        } else {
            if (ctrl_clear_step == 1 &&
                send_hid(KEYBOARD_MODIFIER_LEFTCTRL | KEYBOARD_MODIFIER_RIGHTCTRL)) {
                ctrl_clear_step = 2;
            } else if (ctrl_clear_step == 2 && send_hid(0)) {
                ctrl_clear_step = 0;
                ESP_LOGI(TAG, "sent Ctrl press/release to clear keys held over a lost connection");
            } else if (ctrl_clear_step == 0 && want_mods != host_mods && send_hid(want_mods)) {
                host_mods = want_mods;
            }
            if (want_note != host_note && send_midi(want_note)) {
                host_note = want_note;
            }
            pending = ctrl_clear_step != 0 || want_mods != host_mods || want_note != host_note;
            if (!pending && pending_since_us != 0) {
                int64_t latency = esp_timer_get_time() - pending_since_us;
                if (latency > s_max_submit_latency_us) {
                    s_max_submit_latency_us = latency;
                }
                pending_since_us = 0;
            }
        }
        pending = pending || room_retry || overlay_retry;

        // The device exists for the host only while an output is switched
        // on. Before removing it, release whatever the host holds.
        if (outputs == 0 && installed && host_mods == 0 && !host_note && !pending) {
            uninstall_stack();
        }

        int64_t now = esp_timer_get_time();
        if ((s_edges_sent != last_stats_edges || room_drops != last_stats_room_drops) &&
            now - last_stats_us >= USB_LINK_STATS_INTERVAL_US) {
            ESP_LOGI(TAG, "key changes %" PRIu32 ", HID busy waits %" PRIu32
                     ", max key-change-to-submit %" PRId64 " us, room edges dropped %" PRIu32,
                     s_edges_sent, s_hid_busy_waits, s_max_submit_latency_us, room_drops);
            last_stats_edges = s_edges_sent;
            last_stats_room_drops = room_drops;
            last_stats_us = now;
        }
    }
}

// --- Public API --------------------------------------------------------------

void usb_link_set_outputs(const usb_link_outputs_t *outputs)
{
    unsigned bits = (outputs->keyboard ? OUT_KEYBOARD : 0u) |
                    (outputs->midi ? OUT_MIDI : 0u);
    unsigned old = atomic_exchange_explicit(&s_outputs, bits, memory_order_acq_rel);
    if (old != bits) {
        ESP_LOGI(TAG, "outputs: keyboard %s, MIDI %s",
                 outputs->keyboard ? "on" : "off", outputs->midi ? "on" : "off");
        notify_task();
    }
}

usb_link_outputs_t usb_link_get_outputs(void)
{
    unsigned bits = atomic_load_explicit(&s_outputs, memory_order_acquire);
    return (usb_link_outputs_t){
        .keyboard = (bits & OUT_KEYBOARD) != 0,
        .midi = (bits & OUT_MIDI) != 0,
    };
}

static unsigned prefs_to_bits(const usb_link_vail_prefs_t *prefs)
{
    return (prefs->vail ? PREF_VAIL : 0u) |
           (prefs->room_audio ? PREF_ROOM_AUDIO : 0u) |
           (prefs->local_sidetone ? PREF_LOCAL_SIDETONE : 0u) |
           (prefs->sets_speed ? PREF_SETS_SPEED : 0u) |
           (prefs->sets_pitch ? PREF_SETS_PITCH : 0u);
}

static void load_prefs(void)
{
    nvs_handle_t handle;
    uint8_t bits = PREF_DEFAULTS;
    esp_err_t ret = nvs_open(USB_LINK_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_OK) {
        ret = nvs_get_u8(handle, USB_LINK_NVS_PREFS_KEY, &bits);
        nvs_close(handle);
    }
    if (ret != ESP_OK || (bits & ~PREF_ALL) != 0) {
        if (ret != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "Vail preferences unavailable (%s); using defaults",
                     esp_err_to_name(ret));
        }
        bits = PREF_DEFAULTS;
    }
    atomic_store_explicit(&s_prefs, bits, memory_order_release);
}

static void save_prefs(unsigned bits)
{
    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open(USB_LINK_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret == ESP_OK) ret = nvs_set_u8(handle, USB_LINK_NVS_PREFS_KEY, (uint8_t)bits);
    if (ret == ESP_OK) ret = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot save Vail preferences (%s)", esp_err_to_name(ret));
    }
}

void usb_link_set_vail_prefs(const usb_link_vail_prefs_t *prefs)
{
    unsigned bits = prefs_to_bits(prefs);
    unsigned old = atomic_exchange_explicit(&s_prefs, bits, memory_order_acq_rel);
    if (old != bits) {
        ESP_LOGI(TAG, "Vail %s, room audio %s, local sidetone %s, sets speed %s, sets pitch %s",
                 prefs->vail ? "on" : "off", prefs->room_audio ? "on" : "off",
                 prefs->local_sidetone ? "on" : "off", prefs->sets_speed ? "on" : "off",
                 prefs->sets_pitch ? "on" : "off");
        save_prefs(bits);
        notify_task();
    }
}

usb_link_vail_prefs_t usb_link_get_vail_prefs(void)
{
    unsigned bits = atomic_load_explicit(&s_prefs, memory_order_acquire);
    return (usb_link_vail_prefs_t){
        .vail = (bits & PREF_VAIL) != 0,
        .room_audio = (bits & PREF_ROOM_AUDIO) != 0,
        .local_sidetone = (bits & PREF_LOCAL_SIDETONE) != 0,
        .sets_speed = (bits & PREF_SETS_SPEED) != 0,
        .sets_pitch = (bits & PREF_SETS_PITCH) != 0,
    };
}

void usb_link_set_effects(const usb_link_effects_t *effects)
{
    if (s_task != NULL) {
        ESP_LOGE(TAG, "effects must be set before usb_link_start");
        return;
    }
    s_effects = effects != NULL ? *effects : (usb_link_effects_t){0};
}

usb_link_status_t usb_link_get_status(void)
{
    if (atomic_load_explicit(&s_outputs, memory_order_acquire) == 0) {
        return USB_LINK_STATUS_OFF;
    }
    if (atomic_load_explicit(&s_start_failed, memory_order_acquire)) {
        return USB_LINK_STATUS_ERROR;
    }
    if (atomic_load_explicit(&s_installed, memory_order_acquire) &&
        atomic_load_explicit(&s_mounted, memory_order_acquire) &&
        !atomic_load_explicit(&s_suspended, memory_order_acquire)) {
        return USB_LINK_STATUS_CONNECTED;
    }
    return USB_LINK_STATUS_READY;
}

esp_err_t usb_link_start(void)
{
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        snprintf(s_serial, sizeof(s_serial), "000000000000");
    }

    memset(s_vail_last_cc, 0xFF, sizeof(s_vail_last_cc));
    load_prefs();
    s_vail_lock = xSemaphoreCreateMutexStatic(&s_vail_lock_storage);
    vail_link_init(&s_vail,
                   s_effects.speed_min_wpm != 0 ? s_effects.speed_min_wpm : 1,
                   s_effects.speed_max_wpm != 0 ? s_effects.speed_max_wpm : 255);

    // The TinyUSB stack is installed only while an output is switched on.
    BaseType_t created = xTaskCreatePinnedToCore(usb_link_task, "usb_link", USB_LINK_TASK_STACK,
                                                 NULL, USB_LINK_TASK_PRIORITY, &s_task,
                                                 USB_LINK_CORE);
    if (created != pdPASS) {
        s_task = NULL;
        atomic_store_explicit(&s_start_failed, true, memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

#endif // MORSESCOUT_USB_LINK
