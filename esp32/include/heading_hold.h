#pragma once

#include <goal_controller.h>
#include <algorithm>
#include <cmath>

/**
 * Holds the heading of a walk driven by the sticks while its client asks for it: slip and the body's rocking turn the
 * robot where its feet do not, so a straight stick walks an arc.
 *
 * It holds while the walk stick is off centre and the turn stick centred. A turn stick let go leaves the robot turning
 * on through the gait's smoothing, so the heading is taken once the turn stick has been centred for SETTLE_S. From
 * then on it steers the turn stick against how far the body has turned since, by the goals' law, outside a deadband
 * that keeps the gyro's noise from stepping the gait. A turn stick, a centred walk stick or a client that stops asking
 * lets the heading go, and the next walk takes its own.
 */
class HeadingHold {
  public:
    // The turn rate left of a let-go stick is then (1 + 4) exp(-4), 9 % of it, and falling.
    static constexpr float SETTLE_S = 2 * GoalController::STOP_S;
    static constexpr float DEADBAND_RAD = 1.0f * static_cast<float>(M_PI) / 180.0f;

    /**
     * One control tick: the client's sticks, whether it asks for the hold, and how far the body turned in the tick
     * (rad, counter-clockwise). Returns the turn stick, counter-clockwise positive as rx.
     */
    float update(float lx, float ly, float rx, bool asked, float turned, float dt) {
        if (!asked || rx != 0 || (lx == 0 && ly == 0)) {
            release();
            return 0;
        }
        if (settled < SETTLE_S) {
            settled += dt;
            return 0;
        }
        off += turned;
        if (std::fabs(off) <= DEADBAND_RAD) return 0;
        // No longer than the walk stick: AUTO picks its gait by the longer of the two, and stops the walk to swap it.
        const float most = std::min(GoalController::HEADING_STICK_MAX, std::hypot(lx, ly));
        return std::clamp(-GoalController::HEADING_GAIN * off, -most, most);
    }

    void release() { settled = off = 0; }

  private:
    float settled = 0; // s the turn stick has been centred
    float off = 0;     // rad the body has turned since the heading was taken, unwrapped
};
