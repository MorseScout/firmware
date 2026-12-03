#include "activity_worker.h"

#include "app_task_config.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "activity_worker";

enum {
    // TTS Test falls back to SanoTTS synthesis on this task when its helper
    // task cannot be created, so this stack is far larger than the other
    // activities need. Keep it in PSRAM so it does not consume the scarce
    // internal heap. High-water mark not yet measured on hardware.
    ACTIVITY_WORKER_STACK = 48 * 1024,
    ACTIVITY_WORKER_PRIORITY = 6,
};

#define ACTIVITY_WORKER_IDLE_BIT (1U << 0)

/*
 * One reusable task executes mutually exclusive activities. This is a single
 * handoff slot, not a work queue: the action task must serialize start/stop.
 * The mutex protects publication of the callback and its borrowed argument;
 * the idle bit covers the entire callback lifetime, including its cleanup.
 * Never hold s_lock while running an activity: start/wait callers need to
 * coordinate with a callback that may run until explicitly asked to stop.
 */
static SemaphoreHandle_t s_lock;
static EventGroupHandle_t s_events;
static TaskHandle_t s_task;
static activity_worker_fn_t s_pending_function;
static void *s_pending_arg;

static void activity_worker_task(void *arg)
{
    (void)arg;

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        activity_worker_fn_t function = NULL;
        void *function_arg = NULL;
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
            function = s_pending_function;
            function_arg = s_pending_arg;
            s_pending_function = NULL;
            s_pending_arg = NULL;
            xSemaphoreGive(s_lock);
        }

        if (function != NULL) {
            function(function_arg);
        }
        /* Returning is the completion acknowledgement. Arguments and other
         * worker-owned session storage may be reused only after this point. */
        xEventGroupSetBits(s_events, ACTIVITY_WORKER_IDLE_BIT);
    }
}

static esp_err_t activity_worker_init(void)
{
    if (s_task != NULL) {
        return ESP_OK;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG,
                            "failed to create lock");
    }
    if (s_events == NULL) {
        s_events = xEventGroupCreate();
        ESP_RETURN_ON_FALSE(s_events != NULL, ESP_ERR_NO_MEM, TAG,
                            "failed to create event group");
        xEventGroupSetBits(s_events, ACTIVITY_WORKER_IDLE_BIT);
    }

    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(
        activity_worker_task, "activity", ACTIVITY_WORKER_STACK, NULL,
        ACTIVITY_WORKER_PRIORITY, &s_task, APP_TASK_CORE_APP,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(created == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "failed to create shared task");
    return ESP_OK;
}

esp_err_t activity_worker_start(activity_worker_fn_t function, void *arg,
                                TickType_t idle_timeout)
{
    ESP_RETURN_ON_FALSE(function != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "activity function is required");
    ESP_RETURN_ON_ERROR(activity_worker_init(), TAG, "worker init failed");

    EventBits_t bits = xEventGroupWaitBits(s_events, ACTIVITY_WORKER_IDLE_BIT,
                                           pdTRUE, pdTRUE, idle_timeout);
    ESP_RETURN_ON_FALSE((bits & ACTIVITY_WORKER_IDLE_BIT) != 0,
                        ESP_ERR_TIMEOUT, TAG,
                        "previous activity did not stop in time");

    if (xSemaphoreTake(s_lock, idle_timeout) != pdTRUE) {
        xEventGroupSetBits(s_events, ACTIVITY_WORKER_IDLE_BIT);
        return ESP_ERR_TIMEOUT;
    }
    s_pending_function = function;
    s_pending_arg = arg;
    xSemaphoreGive(s_lock);
    xTaskNotifyGive(s_task);
    return ESP_OK;
}

esp_err_t activity_worker_wait_idle(TickType_t timeout)
{
    ESP_RETURN_ON_ERROR(activity_worker_init(), TAG, "worker init failed");
    EventBits_t bits = xEventGroupWaitBits(s_events, ACTIVITY_WORKER_IDLE_BIT,
                                           pdFALSE, pdTRUE, timeout);
    return (bits & ACTIVITY_WORKER_IDLE_BIT) ? ESP_OK : ESP_ERR_TIMEOUT;
}
