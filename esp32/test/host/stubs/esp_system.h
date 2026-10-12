#pragma once
// Host stand-in: the heap's low-water mark, which the upload benchmark reports.
#include <cstdint>

inline uint32_t esp_get_minimum_free_heap_size() { return 0; }
