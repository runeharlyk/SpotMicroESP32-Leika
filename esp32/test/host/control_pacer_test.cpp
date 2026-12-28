// Host test of utils/control_pacer.h on a tick count the test advances (stubs/freertos/task.h), built and run by
// test_host_programs.py.
#include <cstdio>
#include <utils/control_pacer.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void ticksInTimeKeepTheirSchedule() {
    fake_rtos::tickCount = 500;
    ControlPacer pacer(10);
    pacer.start();
    for (int i = 0; i < 3; i++) {
        fake_rtos::tickCount += 4;
        pacer.wait();
    }
    CHECK(fake_rtos::tickCount == 530);
    CHECK(pacer.ticks() == 3);
    CHECK(pacer.lateTicks() == 0);
}

// One stall of several periods is one late tick, and the ticks after it are neither late nor run back to back.
static void aStallIsOneLateTickAndStartsTheScheduleAfresh() {
    fake_rtos::tickCount = 500;
    ControlPacer pacer(10);
    pacer.start();
    fake_rtos::tickCount += 57;
    pacer.wait();
    CHECK(fake_rtos::tickCount == 557);
    fake_rtos::tickCount += 4;
    pacer.wait();
    CHECK(fake_rtos::tickCount == 567);
    CHECK(pacer.ticks() == 2);
    CHECK(pacer.lateTicks() == 1);
}

int main() {
    ticksInTimeKeepTheirSchedule();
    aStallIsOneLateTickAndStartsTheScheduleAfresh();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
