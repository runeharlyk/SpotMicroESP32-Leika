// Host test of utils/sleep.h against a fake tick (stubs/freertos/task.h), built and run by test_host_programs.py.
#include <cstdio>
#include <initializer_list>
#include <utils/sleep.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

// vTaskDelay(n) wakes on the n-th tick interrupt, so from a call just before a tick it sleeps only n - 1
// whole ticks, and from a call just after one nearly n.
static uint64_t shortestWaitUs(uint32_t ticks, uint32_t tickUs) { return ticks ? (ticks - 1) * uint64_t(tickUs) : 0; }
static uint64_t longestWaitUs(uint32_t ticks, uint32_t tickUs) { return ticks * uint64_t(tickUs); }

static void ticksCoverTheRequestedTimeWhereverInATickTheCallFalls() {
    for (uint32_t hz : {100u, 1000u}) {
        const uint32_t tickUs = 1000000 / hz;
        for (uint32_t ms = 0; ms <= 1000; ms++) {
            const TickType_t ticks = ticksCovering(ms, hz);
            CHECK(shortestWaitUs(ticks, tickUs) >= ms * 1000ull);
            CHECK(longestWaitUs(ticks, tickUs) < ms * 1000ull + 2 * tickUs);
        }
    }
}

// The drivers' waits: BMP180 conversions (5 to 26 ms), PCA9685 oscillator start (5 ms) and the BNO055's 650 ms reset.
static void sleepsWaitAtLeastTheRequestedTimeAtTheFirmwaresTickRate() {
    const uint32_t tickUs = 1000000 / configTICK_RATE_HZ;
    for (uint32_t ms = 0; ms <= 1000; ms++) {
        fake_rtos::delayedTicks = 0;
        sleepAtLeastMs(ms);
        CHECK(shortestWaitUs(fake_rtos::delayedTicks, tickUs) >= ms * 1000ull);
        CHECK(longestWaitUs(fake_rtos::delayedTicks, tickUs) < ms * 1000ull + 2 * tickUs);
    }
}

// A BMP180 conversion of 5 ms sleeps rather than spinning on the sensor task's core, and still ends within 6 ms.
static void aShortWaitSleepsAndEndsWithinAMillisecondOfItsTime() {
    fake_rtos::delayedTicks = 0;
    sleepAtLeastMs(5);
    CHECK(longestWaitUs(fake_rtos::delayedTicks, 1000000 / configTICK_RATE_HZ) <= 6000);
}

int main() {
    ticksCoverTheRequestedTimeWhereverInATickTheCallFalls();
    sleepsWaitAtLeastTheRequestedTimeAtTheFirmwaresTickRate();
    aShortWaitSleepsAndEndsWithinAMillisecondOfItsTime();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
