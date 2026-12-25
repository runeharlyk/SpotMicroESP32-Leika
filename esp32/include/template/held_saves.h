#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <utility>

/**
 * Settings files written once the robot stands still. A flash write stops both cores, so a walking robot would miss
 * control ticks. The new value is in force at once; only its file waits, and power lost before then leaves the old one.
 */
namespace held_saves {

/** Whether the flash may be written now; unset, it may at any time. */
inline bool (*allowed)() = nullptr;

inline std::mutex lock;
inline std::map<const void *, std::function<void()>> waiting; // by the settings they save

/** `write` reads the settings when it runs, so one that waits already saves this change too. */
inline void save(const void *settings, std::function<void()> write) {
    std::lock_guard<std::mutex> held(lock);
    if (!allowed || allowed()) {
        waiting.erase(settings);
        write();
    } else {
        waiting[settings] = std::move(write);
    }
}

/** Writes what is held, for as long as the robot is still. */
inline void flush() {
    std::lock_guard<std::mutex> held(lock);
    while (!waiting.empty() && (!allowed || allowed())) {
        waiting.begin()->second();
        waiting.erase(waiting.begin());
    }
}

/** Before a restart, which would lose what is held. */
inline void writeAll() {
    std::lock_guard<std::mutex> held(lock);
    for (const auto &[settings, write] : waiting) write();
    waiting.clear();
}

/** Before the settings' files are erased, which a held save would bring back. */
inline void drop() {
    std::lock_guard<std::mutex> held(lock);
    waiting.clear();
}

} // namespace held_saves
