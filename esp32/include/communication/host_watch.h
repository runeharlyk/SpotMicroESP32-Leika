#pragma once

#include <cstdint>

/**
 * Tells a USB host that went away from a moment the driver misread. The USB-Serial-JTAG driver reads the host from
 * its start-of-frame packets, one a millisecond, in the FreeRTOS tick hook, and at a 1 kHz tick a late tick reads as
 * no host for a tick or two (usb_serial_jtag_connection_monitor.c): dropping the client's streams on that stopped the
 * telemetry of a host still reading.
 */
class HostWatch {
  public:
    explicit HostWatch(uint32_t limitMs) : limitMs_(limitMs) {}

    /** Records whether the driver sees a host now; true once when a host it saw has been missing for over the limit. */
    bool gone(bool connected, uint32_t nowMs) {
        if (connected) {
            seen_ = true;
            missing_ = false;
            return false;
        }
        if (!seen_) return false;
        if (!missing_) {
            missing_ = true;
            missingSince_ = nowMs;
        }
        if (nowMs - missingSince_ <= limitMs_) return false;
        seen_ = false;
        missing_ = false;
        return true;
    }

  private:
    const uint32_t limitMs_;
    bool seen_ = false;
    bool missing_ = false;
    uint32_t missingSince_ = 0;
};
