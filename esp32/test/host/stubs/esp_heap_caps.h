#pragma once
// Host stand-in: the internal heap's low-water mark, which the upload benchmark reports.
#include <cstddef>
#include <cstdint>

#define MALLOC_CAP_INTERNAL (1 << 11)

inline size_t heap_caps_get_minimum_free_size(uint32_t caps) { return 0; }
