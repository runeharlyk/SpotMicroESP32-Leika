"""The port of the firmware stand state's IMU compensation, and what it does to a robot on a slope."""
import math

import numpy as np
import pytest

from src.robot import stand_compensation
from src.robot.firmware_gait import BodyState
from src.robot.stand_compensation import (
    FEET_EASE_S,
    LEVEL_DEADBAND,
    CriticalDamper,
    StandCompensation,
    SMOOTHING_OMEGA,
    apply_firmware_attitude,
    imu_roll_pitch,
)
from src.sim.mj_runtime import CONTROL_DT, SpotPicoSim
from src.sim.lifted_stand import lift_then_put_down
from src.sim.rise_stand import LAGGING_LEG, rise_to_stand, settle_time
from src.sim.slope_stand import LEFT_UP, NOSE_DOWN, stand_on_slope

DEG = math.radians(1)


def settle(roll, pitch, ticks=300):
    compensation = StandCompensation()
    for _ in range(ticks):
        attitude = compensation.step(roll, pitch, CONTROL_DT, True)
    return attitude


def test_the_damper_settles_a_step_to_95_percent_in_a_third_of_a_second():
    damper, value, path = CriticalDamper(), 0.0, []
    for _ in range(round(0.333 / CONTROL_DT)):
        value = damper.step(value, 1.0, CONTROL_DT, SMOOTHING_OMEGA)
        path.append(value)
    assert path[-1] == pytest.approx(0.95, abs=0.01)
    assert max(path) <= 1.0


def test_a_tilt_is_answered_with_the_reversed_offsets_like_the_firmware_host_test():
    """stand_compensation_test.cpp: left side up rolls the body back (omega > 0), nose down lifts it (psi > 0)."""
    omega, psi = settle(5 * DEG, 0, ticks=70)
    assert omega > 1 and abs(psi) < 1e-6
    omega, psi = settle(0, 5 * DEG, ticks=70)
    assert psi > 1 and abs(omega) < 1e-6


def test_a_tilt_the_body_does_not_follow_is_answered_by_the_proportional_term_alone():
    """Held off the floor the legs cannot tilt the body: the integral stops two degrees in and bleeds back, where it
    ran on to the limits (MotionState::LEVEL_WINDOW, like the firmware host test)."""
    compensation, most = StandCompensation(), 0.0
    for _ in range(3000):
        attitude = compensation.step(-5 * DEG, 5 * DEG, CONTROL_DT, True)
        most = max(most, abs(compensation.omega_levelling.integral), abs(compensation.psi_levelling.integral))
    assert attitude == pytest.approx((-5, 5), abs=1e-3)
    assert most < 2.1


def test_the_compensation_holds_until_the_takeover_has_settled_like_the_firmware_host_test():
    compensation = StandCompensation()
    for _ in range(round(FEET_EASE_S / CONTROL_DT)):
        attitude = compensation.step(6 * DEG, 8 * DEG, CONTROL_DT, True)
    assert attitude == (0, 0)
    assert compensation.omega_levelling.integral == compensation.psi_levelling.integral == 0
    for _ in range(50):
        attitude = compensation.step(6 * DEG, 8 * DEG, CONTROL_DT, True)
    assert min(attitude) > 1


def test_a_state_taking_over_starts_without_the_last_ones_integral():
    """Stopped before the response check holds the integral, which the body here never follows."""
    compensation = StandCompensation()
    for _ in range(80):
        compensation.step(5 * DEG, 5 * DEG, CONTROL_DT, True)
    assert compensation.psi_levelling.integral > 1
    compensation.reset()
    for _ in range(100):
        attitude = compensation.step(0, 0, CONTROL_DT, True)
    assert attitude == pytest.approx((0, 0), abs=1e-3)


def test_outside_stand_the_attitude_eases_back_to_level():
    compensation = StandCompensation()
    for _ in range(300):
        compensation.step(5 * DEG, 5 * DEG, CONTROL_DT, True)
    compensation.reset()
    for _ in range(100):
        attitude = compensation.step(5 * DEG, 5 * DEG, CONTROL_DT, False)
    assert attitude == pytest.approx((0, 0), abs=1e-3)


def hold_attitude(omega_deg, psi_deg, seconds=1.5):
    sim = SpotPicoSim()
    sim.reset_to_stand()
    body = BodyState()
    apply_firmware_attitude(body, omega_deg, psi_deg)
    for _ in range(round(seconds / CONTROL_DT)):
        sim.set_joint_targets(sim.body_targets_from_feet(body))
        sim.step_physics()
    return np.degrees(imu_roll_pitch(sim.base_quat()))


def test_the_attitude_moves_the_simulated_body_as_measured_on_the_pico():
    """2026-10-01, Pico in STAND: a positive omega lowered the REP-103 roll and a positive psi lowered the pitch."""
    roll, pitch = hold_attitude(6, 0)
    assert roll < -4 and abs(pitch) < 0.5
    roll, pitch = hold_attitude(0, 6)
    assert pitch < -4 and abs(roll) < 0.5


@pytest.mark.parametrize("axis, column", [(NOSE_DOWN, 1), (LEFT_UP, 0)])
def test_on_a_slope_the_proportional_term_alone_levels_the_body_halfway(axis, column, monkeypatch):
    """At gain 1 it leaves body = -slope / 2, so the IMU reads half the slope: what the integral action is for."""
    monkeypatch.setattr(stand_compensation, "IMU_INTEGRAL_GAIN", 0.0)
    off = stand_on_slope(axis, 8, False)[-100:, column]
    on = stand_on_slope(axis, 8, True)[-100:, column]
    assert off.mean() == pytest.approx(8, abs=0.5)
    assert on.mean() == pytest.approx(off.mean() / 2, abs=0.3)
    assert np.ptp(on) < 0.1


@pytest.mark.parametrize("axis, column", [(NOSE_DOWN, 1), (LEFT_UP, 0)])
def test_on_a_slope_the_integral_action_levels_the_body_to_the_deadband_without_overshoot(axis, column):
    """Measured: within 1.5 degrees 1.9 s after the compensation starts, 1.45 degrees after 10 s."""
    tilt = stand_on_slope(axis, 8, True, seconds=10)[:, column]
    assert abs(tilt[250:]).max() < LEVEL_DEADBAND
    assert abs(tilt[-100:]).max() > LEVEL_DEADBAND - 0.1
    assert tilt.min() > -0.1


def test_on_a_flat_floor_the_levelled_stand_holds_still():
    tilt = stand_on_slope(NOSE_DOWN, 0, True, seconds=8)
    assert np.abs(tilt[-500:]).max() < 0.05
    assert np.ptp(tilt[-500:], axis=0).max() < 0.01


def test_the_rise_to_stand_on_a_flat_floor_does_not_tip_the_simulated_robot_at_all():
    """The Pico tipped by up to 13 degrees here (2026-10-01); the simulation does not reproduce it, with or without
    the compensation: its legs track their targets, and the 720 deg/s servo limit never binds on the rise."""
    for compensate in (False, True):
        tilt = rise_to_stand(compensate)[:, 1:]
        assert np.abs(tilt).max() < 0.5


def test_holding_the_compensation_through_the_rise_leaves_no_tilt_to_unwind():
    """Levelling from the first tick integrates the rise's own tilt and takes seconds to give it back; held, the body
    settles about as soon as the leg catches up. The price: the rise's peak tilt is the uncompensated one.

    Measured: uncompensated, the body settles in 1.09 s; held in 1.21 s, and 0.36 degrees off level after 4 s; unheld
    it never comes within 0.5 degrees, as the deadband keeps the 1.1 degrees its integral took from the rise."""
    off = rise_to_stand(False, servo_speed_deg_s=LAGGING_LEG)
    unheld = rise_to_stand(True, servo_speed_deg_s=LAGGING_LEG, hold_s=0)
    held = rise_to_stand(True, servo_speed_deg_s=LAGGING_LEG)
    assert np.abs(off[:, 1:]).max() > 3
    assert settle_time(held) < settle_time(off) + 0.25 < 2.0 < settle_time(unheld)
    assert np.abs(held[-100:, 1:]).max() < 0.4 < np.abs(unheld[-100:, 1:]).max()
    assert np.abs(held[:, 1:]).max() <= np.abs(off[:, 1:]).max() + 0.05


@pytest.mark.parametrize("axis, column", [(NOSE_DOWN, 2), (LEFT_UP, 1)])
def test_a_rise_on_a_slope_is_still_levelled_without_overshoot(axis, column):
    half = math.radians(8) / 2
    floor = [math.cos(half), *(math.sin(half) * np.array(axis))]
    tilt = rise_to_stand(True, seconds=6, floor_quat=floor)[:, column]
    assert abs(tilt[400:]).max() < LEVEL_DEADBAND
    assert tilt.min() > -0.1


@pytest.mark.parametrize("axis, held_deg", [(NOSE_DOWN, 1), (NOSE_DOWN, 5), (LEFT_UP, -5)])
def test_held_in_the_air_the_legs_settle_and_put_down_the_robot_stands_level_at_once(axis, held_deg):
    """As on the Pico on a stand (2026-10-30): the legs cannot tilt the body, and the integral ran on to its limit.

    Measured: held 20 s, the joints keep still for the last 10 s, and 1 s after the drop the body is within 0.4
    degrees of level. Before the guard, held at 1 degree the joints drifted 35 degrees in those 10 s, and put down the
    body was 3 to 4.4 degrees off 1 s later and took 6 s to come within 0.35."""
    ticks = lift_then_put_down(axis, held_deg, held_s=20, down_s=2)
    held, down = ticks[:2000], ticks[2000:]
    assert np.degrees(np.ptp(held[1000:, 3:], axis=0)).max() < 0.01
    assert np.hypot(down[100:, 1], down[100:, 2]).max() < 0.5
