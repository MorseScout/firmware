#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Central affinity policy: PRO hosts application coordination/UI work; APP
 * hosts the shared activity worker and timing-sensitive work selected by its
 * call sites. Affinity is not synchronization: shared state still needs locks
 * or atomics. The fallback permits builds without a second scheduling core. */
#if (configNUM_CORES > 1)
#define APP_TASK_CORE_PRO 0
#define APP_TASK_CORE_APP 1
#else
#define APP_TASK_CORE_PRO tskNO_AFFINITY
#define APP_TASK_CORE_APP tskNO_AFFINITY
#endif

#ifdef __cplusplus
}
#endif
