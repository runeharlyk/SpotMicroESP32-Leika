#pragma once
// Host stand-in for the FreeRTOS task API the firmware's host-tested headers use: vTaskDelay counts the ticks slept
// instead of sleeping, xTaskDelayUntil sleeps on the test's own tick count, and each core's idle task has a run time
// the test sets.
#include <freertos/FreeRTOS.h>
#include <cstdint>

namespace fake_rtos {
inline TickType_t delayedTicks = 0;
inline TickType_t tickCount = 0;
// Microseconds each core's idle task has run, in the 32-bit counter the firmware's configuration keeps.
inline uint32_t idleRunTimeUs[configNUMBER_OF_CORES] = {};
} // namespace fake_rtos

inline void vTaskDelay(TickType_t ticks) { fake_rtos::delayedTicks += ticks; }

inline TickType_t xTaskGetTickCount() { return fake_rtos::tickCount; }

inline BaseType_t xTaskDelayUntil(TickType_t *lastWake, TickType_t period) {
    *lastWake += period;
    if ((int32_t)(*lastWake - fake_rtos::tickCount) <= 0) return pdFALSE;
    fake_rtos::tickCount = *lastWake;
    return pdTRUE;
}

struct FakeTask {
    int core;
};
typedef FakeTask *TaskHandle_t;
typedef enum { eRunning, eReady, eBlocked, eSuspended, eDeleted, eInvalid } eTaskState;
struct TaskStatus_t {
    uint32_t ulRunTimeCounter;
};

inline TaskHandle_t xTaskGetIdleTaskHandleForCore(BaseType_t core) {
    static FakeTask idle[configNUMBER_OF_CORES] = {{0}, {1}};
    return &idle[core];
}

inline void vTaskGetInfo(TaskHandle_t task, TaskStatus_t *status, BaseType_t, eTaskState) {
    status->ulRunTimeCounter = fake_rtos::idleRunTimeUs[task->core];
}
