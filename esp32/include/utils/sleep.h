#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

/**
 * vTaskDelay(n) wakes on the n-th tick interrupt and the current tick is already under way, so it can return
 * a whole tick early, and pdMS_TO_TICKS rounds down: at a 100 Hz tick, vTaskDelay(pdMS_TO_TICKS(5)) does not wait
 * at all. These round up and add the tick in progress.
 */
constexpr TickType_t ticksCovering(uint32_t ms, uint32_t tickRateHz = configTICK_RATE_HZ) {
    return (ms * tickRateHz + 999) / 1000 + 1;
}

// At the firmware's 1 ms tick a wait overshoots by at most a tick, so even the shortest sleeps rather than spins.
inline void sleepAtLeastMs(uint32_t ms) { vTaskDelay(ticksCovering(ms)); }
