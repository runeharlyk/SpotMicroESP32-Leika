// Host test of host_watch.h, built and run by test_host_programs.py.
#include <cstdio>
#include <communication/host_watch.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void aHostGoneForLongerThanTheLimitHasGone() {
    HostWatch watch(1000);
    CHECK(!watch.gone(true, 0));
    CHECK(!watch.gone(false, 500));
    CHECK(!watch.gone(false, 1500));
    CHECK(watch.gone(false, 1501));
}

// At a 1 kHz tick the driver misses a start-of-frame packet now and then and reports no host for a tick or two.
static void aHostMissingForAMomentHasNotGone() {
    HostWatch watch(1000);
    watch.gone(true, 0);
    for (uint32_t ms = 1; ms < 5000; ms += 3) {
        CHECK(!watch.gone(false, ms));
        CHECK(!watch.gone(true, ms + 1));
    }
}

static void aHostThatReturnsStartsOver() {
    HostWatch watch(1000);
    watch.gone(true, 0);
    watch.gone(false, 100);
    CHECK(!watch.gone(true, 900));
    CHECK(!watch.gone(false, 1200));
    CHECK(!watch.gone(false, 2200));
    CHECK(watch.gone(false, 2201));
}

// Once per departure: a host that stays away is not dropped again on every pass.
static void aGoneHostIsReportedOnce() {
    HostWatch watch(1000);
    watch.gone(true, 0);
    watch.gone(false, 10);
    CHECK(watch.gone(false, 1011));
    CHECK(!watch.gone(false, 5000));
    CHECK(!watch.gone(true, 6000));
    watch.gone(false, 6010);
    CHECK(watch.gone(false, 7011));
}

// Before any host came there is no client to drop.
static void noHostYetIsNotGone() {
    HostWatch watch(1000);
    CHECK(!watch.gone(false, 0));
    CHECK(!watch.gone(false, 5000));
}

int main() {
    aHostGoneForLongerThanTheLimitHasGone();
    aHostMissingForAMomentHasNotGone();
    aHostThatReturnsStartsOver();
    aGoneHostIsReportedOnce();
    noHostYetIsNotGone();
    if (failures) std::printf("%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
