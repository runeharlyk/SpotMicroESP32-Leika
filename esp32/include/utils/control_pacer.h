#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <atomic>

/** The control loop's schedule, and how many of its ticks ran past their period. One task waits; any task reads. */
class ControlPacer {
  public:
    explicit ControlPacer(TickType_t period) : _period(period) {}

    void start() { _lastWake = xTaskGetTickCount(); }

    // A late tick (a servo board that times out, a slow bus) starts the schedule afresh: catching up would run every
    // missed tick back to back once the stall ends.
    void wait() {
        _ticks++;
        if (xTaskDelayUntil(&_lastWake, _period) == pdTRUE) return;
        _lateTicks++;
        start();
    }

    uint32_t ticks() const { return _ticks.load(); }
    uint32_t lateTicks() const { return _lateTicks.load(); }

  private:
    const TickType_t _period;
    TickType_t _lastWake = 0;
    std::atomic<uint32_t> _ticks {0};
    std::atomic<uint32_t> _lateTicks {0};
};
