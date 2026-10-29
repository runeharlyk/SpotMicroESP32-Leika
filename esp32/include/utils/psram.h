#pragma once

#include <esp_heap_caps.h>
#include <cstdlib>
#include <new>
#include <utility>

/**
 * One T in PSRAM on a board that has it, else in internal RAM: for a buffer too large to spend internal RAM on, which
 * internal RAM is short of beside WiFi, Bluetooth and the camera.
 *
 * Only task code that runs from flash may touch it. PSRAM is out of reach while the flash cache is off, as during a
 * flash write, when only IRAM code such as an IRAM-safe ISR runs; few peripherals can DMA from it; and Xtensa's atomic
 * read-modify-write (S32C1I) does not work on it, so a T holds no std::atomic that is incremented, exchanged or
 * compared, and no spinlock. Loads and stores of a std::atomic are plain ones there, and fine.
 */
template <typename T>
class InPsram {
  public:
    template <typename... Args>
    explicit InPsram(Args &&...args) : value_(new (allocate()) T(std::forward<Args>(args)...)) {}

    ~InPsram() {
        value_->~T();
        heap_caps_free(value_);
    }

    InPsram(const InPsram &) = delete;
    InPsram &operator=(const InPsram &) = delete;

    T &operator*() const { return *value_; }
    T *operator->() const { return value_; }

  private:
    // Internal RAM that takes byte access: on the classic ESP32, MALLOC_CAP_INTERNAL alone also matches the IRAM heap,
    // which takes 32-bit access only. Allocated at boot or on a task's first pass, so no memory is not a state to run
    // on.
    static void *allocate() {
        void *memory = heap_caps_malloc_prefer(sizeof(T), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!memory) abort();
        return memory;
    }

    T *value_;
};
