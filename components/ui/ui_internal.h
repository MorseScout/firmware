#pragma once

// Component-internal header: not exported outside the ui component.
// Provides queue access between ui_events.c and ui_app.c.

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

QueueHandle_t ui_events_get_queue(void);
