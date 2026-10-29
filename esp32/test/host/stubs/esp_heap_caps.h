#pragma once
// Host stand-in: one heap, which every capability asks of. heapCapsPreferred holds the capabilities of the latest
// heap_caps_malloc_prefer in order of preference, for a test to check what the firmware would ask the ESP32 for.
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
inline uint32_t heapCapsPreferred[4] = {};
inline void *heap_caps_malloc_prefer(size_t size, size_t num, ...) {
    va_list caps;
    va_start(caps, num);
    for (size_t i = 0; i < 4; i++) heapCapsPreferred[i] = i < num ? va_arg(caps, uint32_t) : 0;
    va_end(caps);
    return malloc(size);
}
inline void heap_caps_free(void *ptr) { free(ptr); }
