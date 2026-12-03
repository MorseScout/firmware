#include "ui_events.h"
#include "ui_internal.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "ui_events";

#define UI_EVENT_QUEUE_LEN 32U
#define UI_EVENT_POST_TIMEOUT_TICKS 0
/* The allocation mask and full-pool test below assume exactly 32 slots.
 * Changing queue capacity requires revisiting both, not just this alias. */
#define UI_RECEIVE_BOOK_STATE_POOL_LEN UI_EVENT_QUEUE_LEN

static QueueHandle_t s_ui_queue = NULL;
static _Atomic(uintptr_t) s_consumer_task = 0;
EXT_RAM_BSS_ATTR static ui_receive_book_state_t
    s_receive_book_state_pool[UI_RECEIVE_BOOK_STATE_POOL_LEN];
static _Atomic(uint32_t) s_receive_book_state_used = 0;

_Static_assert(sizeof(ui_event_t) <= 1024U,
               "ui_event_t is too large for small producer task stacks");

esp_err_t ui_events_init(void)
{
    // Queue storage lives in PSRAM: every slot is sizeof(ui_event_t)
    // (~270 B — the union carries timing-check snapshots inline), so internal
    // RAM is too precious for it. Safe because this queue is task-context
    // only by contract (see ui_events.h: ISRs must never post directly).
    s_ui_queue = xQueueCreateWithCaps(UI_EVENT_QUEUE_LEN, sizeof(ui_event_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_ui_queue == NULL) {
        ESP_LOGW(TAG, "PSRAM UI event queue failed; falling back to internal");
        s_ui_queue = xQueueCreate(UI_EVENT_QUEUE_LEN, sizeof(ui_event_t));
    }
    if (s_ui_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create UI event queue (OOM?)");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "UI event queue created (capacity: %u events, %u B/slot)",
             (unsigned)UI_EVENT_QUEUE_LEN, (unsigned)sizeof(ui_event_t));
    return ESP_OK;
}

/* Nonblocking task-context handoff. A full queue drops the new event; callers
 * with owned pointer payloads must release them on failure. The notification
 * is only a wakeup hint after enqueueing: the queue remains the source of truth
 * and notifications need not correspond one-for-one with consumed events. */
esp_err_t ui_event_post(const ui_event_t *event)
{
    if (s_ui_queue == NULL || event == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xQueueSend(s_ui_queue, event, UI_EVENT_POST_TIMEOUT_TICKS) != pdTRUE) {
        ESP_LOGW(TAG, "UI event queue full - event type %d dropped", (int)event->type);
        return ESP_FAIL;
    }
    TaskHandle_t consumer =
        (TaskHandle_t)atomic_load_explicit(&s_consumer_task, memory_order_acquire);
    if (consumer != NULL) {
        xTaskNotifyGive(consumer);
    }
    return ESP_OK;
}

/* Reserve before writing. The producer owns the slot until a successful post
 * transfers it to the UI consumer, which releases it after applying the state.
 * A failed post must return the slot here via release; otherwise repeated queue
 * pressure would permanently exhaust the pool. Never mutate a posted slot. */
ui_receive_book_state_t *ui_receive_book_state_acquire(void)
{
    uint32_t used = atomic_load_explicit(&s_receive_book_state_used,
                                         memory_order_acquire);
    for (;;) {
        for (uint32_t i = 0; i < UI_RECEIVE_BOOK_STATE_POOL_LEN; i++) {
            uint32_t bit = UINT32_C(1) << i;
            if ((used & bit) != 0U) continue;
            uint32_t desired = used | bit;
            if (atomic_compare_exchange_weak_explicit(
                    &s_receive_book_state_used, &used, desired,
                    memory_order_acq_rel, memory_order_acquire)) {
                ui_receive_book_state_t *state = &s_receive_book_state_pool[i];
                memset(state, 0, sizeof(*state));
                return state;
            }
            break;
        }
        if (used == UINT32_MAX) return NULL;
    }
}

void ui_receive_book_state_release(ui_receive_book_state_t *state)
{
    if (state == NULL) return;
    for (uint32_t i = 0; i < UI_RECEIVE_BOOK_STATE_POOL_LEN; i++) {
        if (state == &s_receive_book_state_pool[i]) {
            atomic_fetch_and_explicit(&s_receive_book_state_used,
                                      ~(UINT32_C(1) << i),
                                      memory_order_release);
            return;
        }
    }
    ESP_LOGE(TAG, "attempted to release an invalid Receive Book snapshot");
}

QueueHandle_t ui_events_get_queue(void)
{
    return s_ui_queue;
}

void ui_events_set_consumer_task(TaskHandle_t task)
{
    atomic_store_explicit(&s_consumer_task, (uintptr_t)task, memory_order_release);
}
