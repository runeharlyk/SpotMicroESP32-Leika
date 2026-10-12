#pragma once

#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <platform_shared/message.pb.h>
#include <atomic>
#include <cstdint>

/**
 * Measures an upload for comparing upload designs: how long the socket's task spends receiving a chunk's frame and
 * handling it, how long fwrite takes, and the longest gap between pings from any client while it runs, which is how
 * long a controller's keep-alive could wait on the transfer. The socket's task records all but the writes, which a
 * writer task may record, so every field is atomic. One upload at a time.
 */
namespace UploadBench {

// Frames smaller than this are not chunks: pings and requests from other clients arrive in between.
constexpr size_t MIN_CHUNK_FRAME = 1024;

struct Window {
    std::atomic<bool> active {false};
    std::atomic<int64_t> startedUs {0};
    std::atomic<int64_t> lastPingUs {0};
    std::atomic<uint32_t> pingGapUsMax {0};
    std::atomic<uint32_t> receiveUsTotal {0};
    std::atomic<uint32_t> receiveUsMax {0};
    std::atomic<uint32_t> handlerUsTotal {0};
    std::atomic<uint32_t> handlerUsMax {0};
    std::atomic<uint32_t> fwriteUsTotal {0};
    std::atomic<uint32_t> fwriteUsMax {0};
};

inline Window window;

inline void add(std::atomic<uint32_t>& total, std::atomic<uint32_t>& max, uint32_t us) {
    total += us;
    if (us > max) max = us;
}

inline void begin() {
    window.startedUs = esp_timer_get_time();
    window.lastPingUs = 0;
    window.pingGapUsMax = 0;
    window.receiveUsTotal = 0;
    window.receiveUsMax = 0;
    window.handlerUsTotal = 0;
    window.handlerUsMax = 0;
    window.fwriteUsTotal = 0;
    window.fwriteUsMax = 0;
    window.active = true;
}

inline void noteReceive(size_t frameLen, uint32_t us) {
    if (window.active && frameLen >= MIN_CHUNK_FRAME) add(window.receiveUsTotal, window.receiveUsMax, us);
}

inline void noteHandler(uint32_t us) { add(window.handlerUsTotal, window.handlerUsMax, us); }

inline void noteWrite(uint32_t us) { add(window.fwriteUsTotal, window.fwriteUsMax, us); }

// The first ping of an upload measures from its start, so a stall before any ping arrived counts too.
inline void notePing() {
    if (!window.active) return;
    const int64_t now = esp_timer_get_time();
    const int64_t last = window.lastPingUs ? window.lastPingUs.load() : window.startedUs.load();
    const uint32_t gap = static_cast<uint32_t>(now - last);
    if (gap > window.pingGapUsMax) window.pingGapUsMax = gap;
    window.lastPingUs = now;
}

/** Ends the window and writes what it measured into the upload's completion. */
inline void finish(socket_message_FSUploadComplete& complete) {
    window.active = false;
    complete.elapsed_ms = static_cast<uint32_t>((esp_timer_get_time() - window.startedUs) / 1000);
    complete.receive_us_total = window.receiveUsTotal;
    complete.receive_us_max = window.receiveUsMax;
    complete.handler_us_total = window.handlerUsTotal;
    complete.handler_us_max = window.handlerUsMax;
    complete.fwrite_us_total = window.fwriteUsTotal;
    complete.fwrite_us_max = window.fwriteUsMax;
    complete.ping_gap_ms_max = window.pingGapUsMax / 1000;
    complete.min_free_heap = esp_get_minimum_free_heap_size();
    complete.min_free_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
}

inline void reportHeap(socket_message_FSDownloadComplete& complete) {
    complete.min_free_heap = esp_get_minimum_free_heap_size();
    complete.min_free_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
}

/** Runs `work` and hands `note` the microseconds it took. */
template <typename Note, typename Work>
inline void timed(Note note, Work work) {
    const int64_t start = esp_timer_get_time();
    work();
    note(static_cast<uint32_t>(esp_timer_get_time() - start));
}

} // namespace UploadBench
