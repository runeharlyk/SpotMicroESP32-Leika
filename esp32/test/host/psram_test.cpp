// Host test of utils/psram.h, built and run by test_host_programs.py.
#include <cstdio>
#include <utils/psram.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

struct Counted {
    static inline int live = 0;
    int a, b;
    Counted(int a, int b) : a(a), b(b) { live++; }
    ~Counted() { live--; }
};

// Without PSRAM it falls back to internal RAM that takes byte access, never to the classic ESP32's 32-bit-only IRAM.
static void itAsksForPsramThenByteAccessibleInternalRam() {
    InPsram<Counted> value {1, 2};
    CHECK(heapCapsPreferred[0] == MALLOC_CAP_SPIRAM);
    CHECK(heapCapsPreferred[1] == (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    CHECK(heapCapsPreferred[2] == 0);
}

static void itConstructsWithTheArgumentsAndDestroysOnce() {
    {
        InPsram<Counted> value {3, 4};
        CHECK(Counted::live == 1);
        CHECK(value->a == 3 && (*value).b == 4);
    }
    CHECK(Counted::live == 0);
}

// Value-initialised, as a zero-initialised static was: a proto message starts as its init_zero.
static void aPlainStructStartsZeroed() {
    struct Plain {
        int values[64];
    };
    void *reused = heap_caps_malloc_prefer(sizeof(Plain), 1, MALLOC_CAP_SPIRAM);
    for (int &value : static_cast<Plain *>(reused)->values) value = -1;
    heap_caps_free(reused);
    InPsram<Plain> plain;
    bool zero = true;
    for (int value : plain->values) zero = zero && value == 0;
    CHECK(zero);
}

int main() {
    itAsksForPsramThenByteAccessibleInternalRam();
    itConstructsWithTheArgumentsAndDestroysOnce();
    aPlainStructStartsZeroed();
    if (failures == 0) std::printf("psram_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
