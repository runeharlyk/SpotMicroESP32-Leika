#pragma once

#include <cstddef>

/**
 * The order and pace in which limp servos are switched on. Each starts from an unknown angle and draws its stall
 * current until it turns, so all twelve at once pull the servo supply down. A quarter turn takes an unloaded MG92B
 * 0.12 to 0.2 s (servo_output.h), so GAP_S apart two or three turn at once. The hips go first and the knees, which push
 * the body up, last; legs that follow each other are diagonal ones.
 */
class ServosInTurn {
  public:
    static constexpr float GAP_S = 0.1f, LAST_JUMP_S = 0.2f;

    void begin() {
        _seconds = 0;
        _running = true;
    }
    void end() { _running = false; }
    /** Until the last servo has had time for its jump. */
    bool running() const { return _running; }
    void step(float dt) {
        _seconds += dt;
        if (_seconds >= (JOINT_KINDS * LEGS - 1) * GAP_S + LAST_JUMP_S) _running = false;
    }
    /** Whether the joint, in IK order, is to be driven by now. */
    bool started(size_t joint) const {
        constexpr int LEG_TURN[LEGS] = {0, 2, 3, 1};
        const int turn = joint % JOINT_KINDS * LEGS + LEG_TURN[joint / JOINT_KINDS];
        return !_running || _seconds >= turn * GAP_S;
    }

  private:
    static constexpr int LEGS = 4, JOINT_KINDS = 3;

    float _seconds = 0;
    bool _running = false;
};
