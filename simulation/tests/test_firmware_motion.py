"""The firmware's own motion service behind the simulated robot: what the wrapper adds, its clock, inputs and clips. The
motion itself is held by the firmware's host tests (esp32/test/host)."""
import numpy as np
import pytest

from src.leika.constants import Gait, Mode
from src.proto import animation_pb2, message_pb2 as pb
from src.robot.firmware_motion import FirmwareMotion, ImuReading

DT = 0.01


def _run(motion, seconds, imu=ImuReading()):
    for _ in range(round(seconds / DT)):
        state = motion.tick(DT, imu)
    return state


def _drive(motion, lx=0.0, ly=0.0, rx=0.0, hold_heading=False):
    motion.input(lx=lx, ly=ly, rx=rx, height=0.7, speed=0.5, step_height=0.5, hold_heading=hold_heading)


def _clip(name="lean"):
    clip = animation_pb2.Animation(name=name, schema=1, entry_time=0.2, exit_time=0.2)
    for time in (0.0, 0.5):
        clip.keyframes.add(time=time).body.roll = 5
    return clip


def test_the_body_rises_from_rest_to_the_height_asked_for():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    assert motion.tick(DT, ImuReading()).mode == Mode.DEACTIVATED.value
    motion.set_mode(Mode.REST)
    low = np.array(_run(motion, 1.0).angles)
    motion.set_mode(Mode.STAND)
    _drive(motion)
    first = np.array(motion.tick(DT, ImuReading()).angles)
    high = np.array(_run(motion, 1.0).angles)
    assert np.abs(first - low).max() < 2
    assert np.abs(high - low).max() > 20


def test_each_robot_keeps_its_own_clock_and_state():
    alone, a, b = (FirmwareMotion("SPOTMICRO_ESP32_MINI") for _ in range(3))
    b.set_mode(Mode.STAND)
    _run(b, 3.0)
    for motion in (alone, a):
        motion.set_mode(Mode.WALK)
    for _ in range(200):
        for motion in (alone, a):
            _drive(motion, ly=1.0)
        expected = list(alone.tick(DT, ImuReading()).angles)
        assert list(a.tick(DT, ImuReading()).angles) == expected
        b.tick(0.02, ImuReading())


def test_a_stick_left_unsent_stops_the_walk_as_a_lost_link_does():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.WALK)
    _drive(motion, ly=1.0)
    _run(motion, 2.0)
    stopped = motion.odometry.x
    _run(motion, 1.0)
    assert motion.odometry.x == pytest.approx(stopped, abs=1e-4) and stopped > 0.01


@pytest.mark.parametrize("hold", [False, True])
def test_a_drift_the_gyro_sees_turns_the_walk_back_only_when_asked_to(hold):
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.WALK)
    for _ in range(300):
        _drive(motion, ly=1.0, hold_heading=hold)
        motion.tick(DT, ImuReading(gyro=(0.0, 0.0, 0.1)))
    turned = motion.odometry.kinematic_yaw
    assert (turned < -0.05) if hold else (abs(turned) < 0.01)


def test_the_gaits_are_the_firmwares_own():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.WALK)
    motion.set_gait(Gait.CRAWL)
    state = _run(motion, 0.5)
    assert (state.gait, state.walked_gait) == (Gait.CRAWL.value, Gait.CRAWL.value)
    motion.set_gait(Gait.AUTO)
    for _ in range(300):
        _drive(motion, ly=1.0)
        state = motion.tick(DT, ImuReading())
    assert (state.gait, state.walked_gait) == (Gait.AUTO.value, Gait.TROT.value)


def test_a_robot_on_its_side_deactivates():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.STAND)
    assert _run(motion, 1.0, ImuReading(roll=0.9)).mode == Mode.STAND.value
    assert _run(motion, 1.0, ImuReading(roll=1.4)).mode == Mode.DEACTIVATED.value


def test_a_goal_runs_to_its_end_and_a_cancel_ends_it():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.STAND)
    _run(motion, 1.0)
    motion.goal(0.05, 0.0, 0.0, 1.0)
    while (state := motion.tick(DT, ImuReading())).goal_state == pb.GOAL_RUNNING:
        assert state.mode == Mode.WALK.value
    assert state.goal_state == pb.GOAL_REACHED and motion.odometry.x == pytest.approx(0.05, abs=0.01)
    motion.goal(0.0, 0.0, 1.0, 1.0)
    motion.tick(DT, ImuReading())
    motion.cancel_goal()
    assert motion.tick(DT, ImuReading()).goal_state == pb.GOAL_CANCELLED


def test_a_clip_plays_through_and_hands_back_to_stand():
    motion = FirmwareMotion("SPOTMICRO_ESP32_MINI")
    motion.set_mode(Mode.STAND)
    standing = np.array(_run(motion, 1.0).angles)
    motion.play(_clip())
    leaning = _run(motion, 0.4)
    assert (leaning.mode, leaning.clip_state) == (Mode.ANIMATE.value, pb.ANIM_PLAYING)
    assert np.abs(np.array(leaning.angles) - standing).max() > 2
    assert _run(motion, 1.0).mode == Mode.STAND.value


def test_a_clip_the_robot_would_refuse_is_refused_with_its_reason():
    clip = _clip()
    clip.keyframes[1].time = -1
    with pytest.raises(ValueError, match="time"):
        FirmwareMotion("SPOTMICRO_ESP32_MINI").play(clip)


def test_an_unknown_variant_is_refused():
    with pytest.raises(ValueError):
        FirmwareMotion("SPOTMICRO_HEXAPOD")
