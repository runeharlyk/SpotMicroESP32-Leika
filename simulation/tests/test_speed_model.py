"""The firmware walk gait's velocity model, against the firmware's own motion traces."""
import json
import re
from itertools import dropwhile
from dataclasses import astuple
from pathlib import Path

import numpy as np
import pytest

from src.leika.backends.base import UnknownVariant, Velocity
from src.leika.constants import Gait
from src.leika import speed_model
from src.leika.speed_model import (
    GEOMETRY, SCHEDULES, SPEED, STEP_HEIGHT, GaitTuning, Sticks, known_variant, max_velocity, slowdown, sticks_for,
    velocity_of,
)

REPO = Path(__file__).resolve().parents[2]
TRACES = REPO / "app" / "tests" / "fixtures"
FIRMWARE = REPO / "esp32" / "include"
VARIANTS = ["SPOTMICRO_ESP32", "SPOTMICRO_ESP32_MINI", "SPOTMICRO_YERTLE"]
WALK, SETTLE_TICKS = 5, 60  # the 333 ms command filter has settled after 60 ticks
HEIGHT = 0.7


def _trace(variant):
    return json.loads((TRACES / f"firmware-trace-{variant}.json").read_text())


def _walk_runs(trace):
    """Runs of ticks walking one fixed gait with one constant, non-zero command at the client's speed and step height,
    which the model is for, with the gait's tuning, None for the defaults; AUTO stops a walk to swap its gait, and a gait
    chosen mid-stride walks only once the walk has stopped and taken it, so the settling starts there."""
    runs, current, key, tunings = [], [], None, None
    for tick in trace["ticks"]:
        tunings = tick.get("tunings", tunings)
        this = (tick["mode"], tick["gait"], tuple(sorted(tick["cmd"].items())), tunings and tuple(map(tuple, tunings)))
        if this != key and current:
            runs.append((key, current))
            current = []
        key = this
        current.append(tick)
    runs.append((key, current))
    for (mode, gait, cmd, tuned), ticks in runs:
        cmd = dict(cmd)
        at_client = (cmd["s"], cmd["s1"]) == (SPEED, STEP_HEIGHT)
        if mode == WALK and Gait(gait) in SCHEDULES and (cmd["lx"] or cmd["ly"] or cmd["rx"]) and at_client:
            walking = list(dropwhile(lambda tick: tick["walked"] != gait, ticks))
            yield Gait(gait), cmd, tuned and GaitTuning(*tuned[gait]), walking[SETTLE_TICKS:]


@pytest.mark.parametrize("variant", VARIANTS)
def test_the_geometry_is_the_firmwares(variant):
    kin = _trace(variant)["kin"]
    names = ("coxa", "coxa_offset", "femur", "tibia", "L", "W")
    assert GEOMETRY[variant] == pytest.approx(tuple(kin[name] for name in names), abs=1e-6)


def _body_velocity(trace, ticks) -> Velocity:
    """The body velocity the stance feet imply, averaged over the run's whole cycles.

    A stance foot is fixed on the ground, so in the body frame it moves as -(v + w x r), r its home: each tick's stance
    feet give v and w by least squares. The firmware slows its clock in the fast part of a step, so the velocity varies
    through a cycle and only whole cycles average to the model's. The trace's body frame is x forward, y up, z left;
    REP-103 is x, z. The trace cannot tell z left from right (mirroring it flips the model's lateral and yaw signs
    alike), so the side is from the robot: state.h's IMU offsets, measured on the Pico, have a positive omega tilt the
    body's top to +z and lower REP-103 roll, and the app's keys strafe left on a = -lx and turn left on ArrowLeft = +rx.
    A foot is in stance while it is not lifted, and a cycle runs from one foot's lift to its next.
    """
    rest = np.array(trace["ticks"][0]["body"]["feet"])
    feet = np.array([t["body"]["feet"] for t in ticks])
    lifts = max(([i for i in range(1, len(feet)) if feet[i - 1, leg, 1] <= 1e-6 < feet[i, leg, 1]] for leg in range(4)),
                key=len)
    assert len(lifts) >= 2, "the run walks no whole cycle"
    velocities = []
    for i in range(lifts[0] + 1, lifts[-1] + 1):
        stance = [leg for leg in range(4) if max(feet[i - 1, leg, 1], feet[i, leg, 1]) <= 1e-6]
        moved = (feet[i] - feet[i - 1]) / trace["dt"]
        rows = [row for leg in stance for row in ([-1, 0, rest[leg, 2]], [0, -1, -rest[leg, 0]])]
        observed = [value for leg in stance for value in (moved[leg, 0], moved[leg, 2])]
        velocities.append(np.linalg.lstsq(np.array(rows), np.array(observed), rcond=None)[0])
    return Velocity(*np.mean(velocities, axis=0))


# The trace walks its trots at full stick, which the firmware slows; the model must say by how much.
@pytest.mark.parametrize("variant", VARIANTS)
def test_the_model_is_the_body_velocity_the_firmware_walks(variant):
    trace = _trace(variant)
    checked = 0
    for gait, cmd, tuning, ticks in _walk_runs(trace):
        model = velocity_of(variant, gait, Sticks(cmd["lx"], cmd["ly"], cmd["rx"]), cmd["h"], tuning=tuning)
        measured = _body_velocity(trace, ticks)
        # A turn's error weighs as much as a stride's at a tenth of a metre from the centre.
        scale = max(abs(model.vx), abs(model.vy), abs(model.yaw_rate) * 0.1)
        assert (measured.vx, measured.vy, measured.yaw_rate * 0.1) == pytest.approx(
            (model.vx, model.vy, model.yaw_rate * 0.1), abs=0.03 * scale), (gait, cmd)
        checked += 1
    assert checked >= 5  # forward, sideways and turning trot, a crawl and a tuned trot


@pytest.mark.parametrize("gait", list(SCHEDULES))
def test_sticks_invert_the_model(gait):
    v = Velocity(0.008, -0.004, 0.04)  # inside what the reach bound leaves the Pico's crawl in this direction
    sticks = sticks_for("SPOTMICRO_ESP32_MINI", gait, v, HEIGHT)
    assert astuple(velocity_of("SPOTMICRO_ESP32_MINI", gait, sticks, HEIGHT)) == pytest.approx(astuple(v))


def test_a_full_trot_on_the_pico_is_slowed_and_its_top_speed_says_so():
    full = Sticks(0.0, 1.0, 0.0)
    share = slowdown("SPOTMICRO_ESP32_MINI", Gait.TROT, full, HEIGHT)
    top = max_velocity("SPOTMICRO_ESP32_MINI", Gait.TROT, HEIGHT)
    assert 0 < share < 1
    assert top.vx == pytest.approx(velocity_of("SPOTMICRO_ESP32_MINI", Gait.TROT, full, HEIGHT).vx)


def test_the_servo_ratings_and_the_walk_share_are_the_firmwares():
    servo_output = (FIRMWARE / "peripherals" / "servo_output.h").read_text()
    walk_state = (FIRMWARE / "motion_states" / "walk_state.h").read_text()

    def number(pattern, text):
        return float(re.search(pattern, text).group(1))

    assert speed_model.MG92B_LOW_VOLTS == number(r"MG92B_LOW_VOLTS = ([\d.]+)f", servo_output)
    assert speed_model.MG92B_HIGH_VOLTS == number(r"MG92B_HIGH_VOLTS = ([\d.]+)f", servo_output)
    assert speed_model.MG92B_LOW_SPEED_DEG_S == 60 / number(r"MG92B_LOW_SPEED_DEG_S = 60 / ([\d.]+)f", servo_output)
    assert speed_model.MG92B_HIGH_SPEED_DEG_S == 60 / number(r"MG92B_HIGH_SPEED_DEG_S = 60 / ([\d.]+)f", servo_output)
    assert speed_model.SERVO_MAX_SPEED_DEG_S == number(r"SERVO_MAX_SPEED_DEG_S = ([\d.]+);", servo_output)
    assert speed_model.JOINT_SPEED_SHARE == number(r"JOINT_SPEED_SHARE = ([\d.]+)f;", walk_state)


def test_the_cap_follows_the_supply_between_the_ratings_and_holds_outside():
    assert speed_model.max_joint_speed() == speed_model.MAX_JOINT_SPEED_DEG_S == 540
    assert speed_model.servo_speed_limit(4.8) == pytest.approx(60 / 0.13 * 720 / 750)
    assert speed_model.servo_speed_limit(5.4) == pytest.approx((60 / 0.13 + 750) / 2 * 720 / 750)
    assert speed_model.servo_speed_limit(7.4) == 720
    assert speed_model.servo_speed_limit(3.0) == speed_model.servo_speed_limit(4.8)


def test_a_lower_supply_slows_the_pico_and_asks_for_longer_sticks():
    full = Sticks(0.0, 1.0, 0.0)
    nominal = slowdown("SPOTMICRO_ESP32_MINI", Gait.TROT, full, HEIGHT)
    low = slowdown("SPOTMICRO_ESP32_MINI", Gait.TROT, full, HEIGHT, supply_volts=4.8)
    assert low < 0.9 * nominal
    v = Velocity(0.5 * max_velocity("SPOTMICRO_ESP32_MINI", Gait.TROT, HEIGHT, supply_volts=4.8).vx, 0.0, 0.0)
    sticks = sticks_for("SPOTMICRO_ESP32_MINI", Gait.TROT, v, HEIGHT, supply_volts=4.8)
    assert velocity_of("SPOTMICRO_ESP32_MINI", Gait.TROT, sticks, HEIGHT, supply_volts=4.8).vx == pytest.approx(v.vx)
    assert sticks.ly >= sticks_for("SPOTMICRO_ESP32_MINI", Gait.TROT, v, HEIGHT).ly


def test_sticks_for_a_velocity_beyond_the_gait_reach_the_rim_in_its_direction():
    top = max_velocity("SPOTMICRO_ESP32_MINI", Gait.TROT, HEIGHT)
    sticks = sticks_for("SPOTMICRO_ESP32_MINI", Gait.TROT, Velocity(10 * top.vx, 0, 10 * top.yaw_rate), HEIGHT)
    assert max(abs(sticks.ly), abs(sticks.rx)) == pytest.approx(1.0)
    assert sticks.lx == 0 and sticks.ly > 0 and sticks.rx > 0


def test_a_reported_variant_loses_its_version_and_an_unknown_one_is_refused():
    assert known_variant("SPOTMICRO_ESP32_MINI_V2") == "SPOTMICRO_ESP32_MINI"
    with pytest.raises(UnknownVariant):
        known_variant("SPOTMICRO_GIANT")


# A freshly flashed robot reports no variant and refuses to move until one is chosen.
def test_a_robot_without_a_variant_is_refused_with_the_way_out():
    with pytest.raises(UnknownVariant, match="choose it in the app"):
        known_variant("")


def test_the_schedules_and_the_gait_settings_ranges_are_the_firmwares():
    walk_state = (FIRMWARE / "motion_states" / "walk_state.h").read_text()
    settings = (FIRMWARE / "settings" / "gait_settings.h").read_text()

    def numbers(pattern, text):
        return tuple(float(value) for value in re.search(pattern, text).groups())

    crawl_cadence, crawl_duty, trot_cadence, trot_duty = numbers(
        r"CRAWL_CADENCE = ([\d.]+)f?, CRAWL_DUTY = ([\d.]+)f?, TROT_CADENCE = ([\d.]+)f?, TROT_DUTY = ([\d.]+)f?",
        walk_state)
    assert SCHEDULES == {Gait.TROT: (trot_cadence, trot_duty), Gait.CRAWL: (crawl_cadence, crawl_duty)}
    assert speed_model.STRIDE_RANGE == numbers(r"STRIDE_RANGE \{([\d.]+)f?, ([\d.]+)f?\}", settings)
    assert speed_model.CADENCE_RANGE == numbers(r"CADENCE_RANGE \{([\d.]+)f?, ([\d.]+)f?\}", settings)
    assert speed_model.STAND_RATIO_RANGES[Gait.TROT] == numbers(r"TROT_STAND_RATIO_RANGE \{([\d.]+)f?, ([\d.]+)f?\}",
                                                                 settings)
    assert speed_model.STAND_RATIO_RANGES[Gait.CRAWL] == numbers(
        r"CRAWL_STAND_RATIO_RANGE \{([\d.]+)f?, ([\d.]+)f?\}", settings)


# The firmware's default stride, from its traces: a settled full forward trot strokes it, before any tuning.
@pytest.mark.parametrize("variant", VARIANTS)
def test_the_default_stride_is_the_firmwares(variant):
    settled = [tick for gait, cmd, tuning, ticks in _walk_runs(_trace(variant)) for tick in ticks
               if gait is Gait.TROT and tuning is None and (cmd["lx"], cmd["ly"], cmd["rx"]) == (0, 1, 0)]
    stride = speed_model.default_tuning(variant, Gait.TROT).stride
    assert settled[-1]["walk"]["step_x"] == pytest.approx(stride * speed_model.max_step_length(variant), rel=1e-5)


# The gait settings' refusals, in the firmware's words (esp32/test/host/gait_settings_test.cpp).
def test_a_tuning_out_of_its_gaits_range_is_refused_with_the_firmwares_reason():
    assert speed_model.refusal(Gait.TROT, GaitTuning()) is None
    assert speed_model.refusal(Gait.TROT, GaitTuning(1, 0.9, 6)) is None
    assert speed_model.refusal(Gait.TROT, GaitTuning(stride=1.1)) == "Trot stride must be 0.2 to 1"
    assert speed_model.refusal(Gait.TROT, GaitTuning(cadence=float("nan"))) == "Trot cadence must be 0.25 to 6 cycles/s"
    assert speed_model.refusal(Gait.CRAWL, GaitTuning(stand_ratio=0.75)) == "Crawl stand ratio must be 0.8 to 0.95"
