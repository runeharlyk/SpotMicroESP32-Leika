#pragma once
// Host stand-in for the ROM busy-wait: returns at once.
#include <cstdint>
inline void esp_rom_delay_us(uint32_t) {}
