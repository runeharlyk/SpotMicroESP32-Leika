"""The firmware walk gait's velocity (esp32/include/motion_states/walk_state.h), for driving the real robot.

The sticks set the stroke: step_x = ly * stride * max_step_length, step_z = -lx * stride * max_step_length,
step_angle = rx * stride, in the firmware's body frame (x forward, y up, z left), so a stick to the right strafes right
and a positive rx turns left. A stance sweeps each foot through the stroke in the stance part of the cycle (duty), and
the body moves at the stance feet's speed, so vx = step_x * rate / duty. The cycle rate is max(s, 0.5) * cadence; the
client holds s at 0.5, the slowest the gait allows. The stride, duty and cadence are the gait's tuning, the robot's gait
settings (GaitTuning), each defaulting as WalkState::defaultTuning does.

That holds while every foot stays in reach and the joints keep under walk_state.h's cap: three quarters of the servo
controller's slew limit, which follows the servos' supply (servo_output.h); 540 deg/s at the default 6 V. Where the
stroke would take a foot out of reach, the firmware shortens it, and its step height, as WalkState::boundToReach does,
and the model does the same. Where the stroke or the lift would turn a joint faster, the firmware runs its clock only
the 64ths of each tick that keep the fastest joint at the cap, so the cycle takes longer and the body walks slower than
the stroke implies. The model works the slowing out the same way: it walks the cycle's phase through the firmware's own
kinematics at the client's body height and step height, and stretches each stretch of it that is too fast.
"""
import re
from dataclasses import dataclass

import numpy as np

from .backends.base import UnknownVariant, Velocity
from .constants import Gait

SPEED = 0.5
STEP_HEIGHT = 0.5  # s1: the swing lifts each foot this share of the firmware's max_step_height
# servo_output.h: the MG92B's rated speed at 4.8 and 6 V (0.13 and 0.08 s per 60 degrees), the supply the robot takes
# until its servo settings hold another, and the servo controller's slew limit there; walk_state.h's share of it.
MG92B_LOW_VOLTS, MG92B_HIGH_VOLTS = 4.8, 6.0
MG92B_LOW_SPEED_DEG_S, MG92B_HIGH_SPEED_DEG_S = 60 / 0.13, 60 / 0.08
DEFAULT_SUPPLY_VOLTS = MG92B_HIGH_VOLTS
SERVO_MAX_SPEED_DEG_S = 720.0
JOINT_SPEED_SHARE = 0.75
# coxa, coxa offset, femur, tibia, length, width (metres) per variant, from esp32/include/kinematics.h; pinned by
# tests/test_speed_model.py.
GEOMETRY = {
    "SPOTMICRO_ESP32": (0.0605, 0.01, 0.1112, 0.1185, 0.2075, 0.078),
    "SPOTMICRO_ESP32_MINI": (0.035, 0.0, 0.06, 0.06, 0.16, 0.08),
    "SPOTMICRO_YERTLE": (0.035, 0.0, 0.13, 0.13, 0.24, 0.078),
}
# Yertle's knee servo turns with its femur (KinConfig::kneeFollowsFemur).
KNEE_FOLLOWS_FEMUR = {"SPOTMICRO_YERTLE"}
# walk_state.h's schedules by default, cycles per second at a full speed slider and duty, and the share of the body
# length a variant's default stride keeps between the same side's feet where their swings reach furthest.
SCHEDULES = {Gait.TROT: (4.0, 0.75), Gait.CRAWL: (0.5, 0.85)}
SIDE_FEET_GAP_SHARE = 0.15
STEP_DEPTH = 0.002
TROT_OFFSETS = (0.0, 0.5, 0.5, 0.0)
CRAWL_OFFSETS = (0.25, 0.75, 0.5, 0.0)  # WalkState::set_mode_crawl's default order
SLOWDOWN_PARTS = 64
# The bends WalkState keeps every knee between, and the truncated DEG2RAD_F it turns them into radians with.
MIN_KNEE_BEND_DEG, MAX_KNEE_BEND_DEG = 10.0, 148.0
DEG2RAD_F = 0.0174532
# Points sampled along a cycle, and the halvings that find the sticks for a velocity.
SAMPLES = 400
HALVINGS = 30
BEZIER_STEPS = np.array([-1.0, -1.4, -1.5, -1.5, -1.5, 0.0, 0.0, 0.0, 1.5, 1.5, 1.4, 1.0])
BEZIER_HEIGHTS = np.array([0.0, 0.0, 0.9, 0.9, 0.9, 0.9, 0.9, 1.1, 1.1, 1.1, 0.0, 0.0])
BINOMIALS = np.array([1, 11, 55, 165, 330, 462, 462, 330, 165, 55, 11, 1], dtype=float)


def servo_speed_limit(supply_volts: float = DEFAULT_SUPPLY_VOLTS) -> float:
    """servoSpeedLimit: the MG92B's rated speed at this supply, linear between its ratings and held at them outside,
    with the servo controller's margin below it at 6 V."""
    below = MG92B_HIGH_VOLTS - min(max(supply_volts, MG92B_LOW_VOLTS), MG92B_HIGH_VOLTS)
    rated = MG92B_HIGH_SPEED_DEG_S - (MG92B_HIGH_SPEED_DEG_S - MG92B_LOW_SPEED_DEG_S) * below / (
        MG92B_HIGH_VOLTS - MG92B_LOW_VOLTS)
    return rated / MG92B_HIGH_SPEED_DEG_S * SERVO_MAX_SPEED_DEG_S


def max_joint_speed(supply_volts: float = DEFAULT_SUPPLY_VOLTS) -> float:
    """The fastest the walk turns a joint at this servo supply (deg/s), as WalkState::useServoSpeedLimit caps it."""
    return JOINT_SPEED_SHARE * servo_speed_limit(supply_volts)


MAX_JOINT_SPEED_DEG_S = max_joint_speed()


def _bezier_samples(points: np.ndarray, samples: int) -> np.ndarray:
    phases = np.linspace(0.0, 1.0, samples + 1)[:, None]
    return (BINOMIALS * phases ** np.arange(12) * (1 - phases) ** np.arange(12)[::-1]) @ points


# walk_state.h: the swing's furthest reach along the stroke, in half strokes, and the swing at SWING_SAMPLES + 1
# phases, how far along the stroke in half strokes and how high in step heights.
SWING_OVERSHOOT = float(np.abs(_bezier_samples(BEZIER_STEPS, 1024)).max())
SWING_SAMPLES = 64
SWING_ALONG = _bezier_samples(BEZIER_STEPS, SWING_SAMPLES)
SWING_LIFT = _bezier_samples(BEZIER_HEIGHTS, SWING_SAMPLES)


@dataclass(frozen=True)
class GaitTuning:
    """A gait's schedule, as the robot's gait settings tune it (WalkState's GaitTuning): the share of max_step_length a
    full stick strokes, the share of the cycle a foot stands, and the cycles per second at a full speed slider. A field
    of 0 is the variant's default (WalkState::useGaitTuning)."""
    stride: float = 0.0
    stand_ratio: float = 0.0
    cadence: float = 0.0


@dataclass(frozen=True)
class GaitSettings:
    """The robot's gait settings: the trot's and the crawl's schedules, each field as the gait walks it."""
    trot: GaitTuning
    crawl: GaitTuning

    def of(self, gait: Gait) -> GaitTuning:
        return self.crawl if gait is Gait.CRAWL else self.trot


def default_tuning(variant: str, gait: Gait) -> GaitTuning:
    """WalkState::defaultTuning: the stride keeps the same side's front and rear feet SIDE_FEET_GAP_SHARE of the body
    length apart where their swings reach SWING_OVERSHOOT half strokes past their spots."""
    length = GEOMETRY[variant][4]
    stride = min(1.0, (1 - SIDE_FEET_GAP_SHARE) * length / (SWING_OVERSHOOT * max_step_length(variant)))
    cadence, duty = SCHEDULES[gait]
    return GaitTuning(stride, duty, cadence)


def default_settings(variant: str) -> GaitSettings:
    return GaitSettings(default_tuning(variant, Gait.TROT), default_tuning(variant, Gait.CRAWL))


# settings/gait_settings.h's ranges: a field is 0, its default, or within its gait's range.
STRIDE_RANGE, CADENCE_RANGE = (0.2, 1.0), (0.25, 6.0)
STAND_RATIO_RANGES = {Gait.TROT: (0.5, 0.9), Gait.CRAWL: (0.8, 0.95)}


def refusal(gait: Gait, tuning: GaitTuning) -> str | None:
    """GaitSettings_refusal: why the robot refuses this tuning of the gait, in its words, or None."""
    name = gait.name.capitalize()
    fields = (("stride", STRIDE_RANGE, ""), ("stand ratio", STAND_RATIO_RANGES[gait], ""),
              ("cadence", CADENCE_RANGE, " cycles/s"))
    for (field, (low, high), unit), value in zip(fields, (tuning.stride, tuning.stand_ratio, tuning.cadence)):
        if value != 0 and not low <= value <= high:  # a NaN is in no range
            return f"{name} {field} must be {low:g} to {high:g}{unit}"
    return None


def tuned(variant: str, gait: Gait, tuning: GaitTuning | None = None) -> GaitTuning:
    """The schedule the gait walks: the tuning, its fields of 0 (or no tuning) the variant's defaults."""
    fallback = default_tuning(variant, gait)
    if tuning is None:
        return fallback
    return GaitTuning(tuning.stride or fallback.stride, tuning.stand_ratio or fallback.stand_ratio,
                      tuning.cadence or fallback.cadence)


@dataclass(frozen=True)
class Sticks:
    lx: float
    ly: float
    rx: float

    def scaled(self, share: float) -> "Sticks":
        return Sticks(self.lx * share, self.ly * share, self.rx * share)


def known_variant(reported: str) -> str:
    if not reported:
        raise UnknownVariant("the robot has no variant chosen yet; choose it in the app first")
    variant = re.sub(r"_V\d+$", "", reported)
    if variant not in GEOMETRY:
        raise UnknownVariant(f"no leg lengths for the robot's variant {reported!r}")
    return variant


def max_leg_reach(variant: str) -> float:
    _, coxa_offset, femur, tibia, _, _ = GEOMETRY[variant]
    return femur + tibia - coxa_offset


def max_step_length(variant: str) -> float:
    return 0.8 * max_leg_reach(variant)


def _rate(schedule: GaitTuning) -> float:
    return max(SPEED, 0.5) * schedule.cadence


def per_stick(variant: str, gait: Gait, tuning: GaitTuning | None = None) -> tuple[float, float]:
    """Metres per second of body speed, and radians per second of turn, for a full stick."""
    schedule = tuned(variant, gait, tuning)
    stances = _rate(schedule) / schedule.stand_ratio
    return schedule.stride * max_step_length(variant) * stances, schedule.stride * stances


def _legs(variant: str) -> tuple[np.ndarray, np.ndarray]:
    """Each leg's mount and home (KinConfig's mountOffsets and default_feet_positions), as (forward, left)."""
    coxa, _, _, _, length, width = GEOMETRY[variant]
    sides = np.array([[1, 1], [1, -1], [-1, 1], [-1, -1]], dtype=float)
    mounts = sides * [length / 2, width / 2]
    return mounts, mounts + sides * [0, coxa]


def _strokes(variant: str, sticks: Sticks, stride: float) -> tuple[np.ndarray, np.ndarray]:
    """Each foot's stroke (WalkState::strokeOf) at the settled command."""
    homes = _legs(variant)[1]
    return (stride * (sticks.ly * max_step_length(variant) - sticks.rx * homes[:, 1]),
            stride * (-sticks.lx * max_step_length(variant) + sticks.rx * homes[:, 0]))


def reach_spheres(variant: str) -> tuple[float, float]:
    """WalkState::configure: the squared distances from a leg's mount within which a foot is reachable with the knee
    bent at least MIN_KNEE_BEND_DEG, and beyond which with it bent at most MAX_KNEE_BEND_DEG."""
    coxa, coxa_offset, femur, tibia, _, _ = GEOMETRY[variant]

    def femur_to_foot(knee_bend_deg: float) -> float:
        return float(np.sqrt(femur ** 2 + tibia ** 2 + 2 * femur * tibia * np.cos(knee_bend_deg * DEG2RAD_F)))

    return (coxa ** 2 + femur_to_foot(MIN_KNEE_BEND_DEG) ** 2,
            coxa ** 2 + (femur_to_foot(MAX_KNEE_BEND_DEG) + coxa_offset) ** 2)


def reach_bound(variant: str, gait: Gait, sticks: Sticks, height: float,
                tuning: GaitTuning | None = None) -> tuple[float, float]:
    """The share of the stroke the firmware walks these sticks with, and the step height (m), as
    WalkState::boundToReach keeps every foot in reach."""
    coxa = GEOMETRY[variant][0]
    reach_out_sq, reach_in_sq = reach_spheres(variant)
    shift = float(np.hypot(*_legs(variant)[1].T).max() / 3) if gait is Gait.CRAWL else 0.0
    body_height = max_leg_reach(variant) * (0.45 + 0.45 * height)
    room = np.sqrt(max(0.0, reach_out_sq - (body_height + STEP_DEPTH) ** 2))
    least_offset = np.sqrt(max(0.0, reach_in_sq - body_height ** 2))

    stroke_x, stroke_z = _strokes(variant, sticks, tuned(variant, gait, tuning).stride)
    stroke = np.hypot(stroke_x, stroke_z)
    half = stroke / 2
    reach = SWING_OVERSHOOT * half
    # The share of each stroke that points away from the body: a left foot's left (+z) is outward.
    outward = np.divide(np.sign(_legs(variant)[1][:, 1]) * stroke_z, stroke, out=np.zeros(4), where=stroke > 0)
    sideways = np.abs(outward)
    inward = sideways * reach + shift
    a, b, c = reach ** 2 - shift ** 2, coxa * sideways * reach + room * shift, coxa ** 2 - room ** 2
    discriminant = b * b - a * c
    fits = (c < 0) & ((reach > 0) | (shift > 0)) & (discriminant >= 0)
    towards_body = (least_offset > 0) & (inward > 0)
    scale = float(min([1.0 if coxa < room and least_offset <= coxa else 0.0,
                       *(-c / (b[fits] + np.sqrt(discriminant[fits]))),
                       *((coxa - least_offset) / inward[towards_body])]))
    swing = slice(1, SWING_SAMPLES)
    offset = coxa + scale * (half[:, None] * SWING_ALONG[swing] * outward[:, None] - shift)
    clear = np.sqrt(np.maximum(0.0, reach_in_sq - np.where(offset > 0, offset, 0.0) ** 2))
    allowed = np.maximum(0.0, body_height - clear) / SWING_LIFT[swing]
    return scale, float(min(STEP_HEIGHT * max_leg_reach(variant) / 2, allowed.min()))


def leg_angles(variant: str, x, y, z) -> np.ndarray:
    """Kinematics::legIK in degrees, for feet at (x, y, z) in their legs' frames."""
    coxa, coxa_offset, femur, tibia, _, _ = GEOMETRY[variant]
    f = np.sqrt(np.maximum(0.0, x * x + y * y - coxa * coxa))
    g = f - coxa_offset
    h = np.sqrt(g * g + z * z)
    hip = -np.arctan2(y, x) - np.arctan2(f, -coxa)
    knee = np.arccos(np.clip((h * h - femur * femur - tibia * tibia) / (2 * femur * tibia), -1.0, 1.0))
    thigh = np.arctan2(z, g) - np.arctan2(tibia * np.sin(knee), femur + tibia * np.cos(knee))
    if variant in KNEE_FOLLOWS_FEMUR:
        knee = knee + thigh
    return np.degrees(np.stack([hip, thigh, knee]))


def joint_speeds(variant: str, gait: Gait, sticks: Sticks, height: float,
                 tuning: GaitTuning | None = None) -> np.ndarray:
    """The fastest joint's speed (deg/s) through each of SAMPLES stretches of a cycle, at the commanded clock.

    Every foot where walk_state.h puts it, through the firmware's kinematics, with the body level at `height` and the
    stroke and step height bounded to the legs' reach; the crawl's body shift is left out.
    """
    schedule = tuned(variant, gait, tuning)
    duty = schedule.stand_ratio
    reach = max_leg_reach(variant)
    mounts, homes = _legs(variant)
    scale, step_height = reach_bound(variant, gait, sticks, height, schedule)
    stroke_x, stroke_z = _strokes(variant, sticks, schedule.stride)
    half = (scale * np.hypot(stroke_x, stroke_z) / 2)[:, None]
    heading = np.arctan2(stroke_z, stroke_x)[:, None]
    walking = half > 0

    offsets = np.array(TROT_OFFSETS if gait is Gait.TROT else CRAWL_OFFSETS)[:, None]
    leg_phase = np.mod(np.linspace(0.0, 1.0, SAMPLES + 1) + offsets, 1.0)
    stance = leg_phase <= duty
    phase = np.where(stance, leg_phase / duty, (leg_phase - duty) / (1 - duty))
    powers = np.arange(12)
    weights = BINOMIALS * phase[..., None] ** powers * (1 - phase[..., None]) ** powers[::-1]
    along = np.where(stance, half * (1 - 2 * phase), half * (weights @ BEZIER_STEPS))
    dip = -STEP_DEPTH * np.cos(np.pi * along / (2 * np.where(walking, half, 1)))
    lift = np.where(walking, np.where(stance, dip, step_height * (weights @ BEZIER_HEIGHTS)), 0.0)

    # The foot from its mount, in the leg's frame as calculate_inverse_kinematics turns it.
    forward = homes[:, :1] - mounts[:, :1] + along * np.cos(heading)
    outward = homes[:, 1:] - mounts[:, 1:] + along * np.sin(heading)
    up = lift - reach * (0.45 + 0.45 * height)
    x = np.where(np.arange(4)[:, None] % 2 == 1, outward, -outward)
    angles = leg_angles(variant, x, up, forward)
    return np.abs(np.diff(angles, axis=-1)).max(axis=(0, 1)) * SAMPLES * _rate(schedule)


def slowdown(variant: str, gait: Gait, sticks: Sticks, height: float,
             supply_volts: float = DEFAULT_SUPPLY_VOLTS, tuning: GaitTuning | None = None) -> float:
    """The share of the commanded cadence the firmware walks these sticks at: 1 when the servos follow all of it.

    Each stretch runs at the most 64ths of the clock that keep its fastest joint at the cap the servos' supply sets, as
    WalkState::step finds.
    """
    allowed = max_joint_speed(supply_volts) / np.maximum(joint_speeds(variant, gait, sticks, height, tuning), 1e-9)
    parts = np.where(allowed >= 1, SLOWDOWN_PARTS, np.maximum(np.floor(allowed * SLOWDOWN_PARTS), 1))
    return float(1 / np.mean(SLOWDOWN_PARTS / parts))


def walked_share(variant: str, gait: Gait, sticks: Sticks, height: float,
                 supply_volts: float = DEFAULT_SUPPLY_VOLTS, tuning: GaitTuning | None = None) -> float:
    """The share of the sticks' velocity the firmware walks: its stroke bounded to the legs' reach, at its slowed
    cadence."""
    return (reach_bound(variant, gait, sticks, height, tuning)[0] *
            slowdown(variant, gait, sticks, height, supply_volts, tuning))


def velocity_of(variant: str, gait: Gait, sticks: Sticks, height: float,
                supply_volts: float = DEFAULT_SUPPLY_VOLTS, tuning: GaitTuning | None = None) -> Velocity:
    linear, angular = per_stick(variant, gait, tuning)
    share = walked_share(variant, gait, sticks, height, supply_volts, tuning)
    return Velocity(sticks.ly * linear * share, -sticks.lx * linear * share, sticks.rx * angular * share)


def sticks_for(variant: str, gait: Gait, velocity: Velocity, height: float,
               supply_volts: float = DEFAULT_SUPPLY_VOLTS, tuning: GaitTuning | None = None) -> Sticks:
    """The sticks that walk this velocity, or as near as the gait gets in its direction.

    A longer stick in the same direction walks no slower even where the firmware slows it or bounds its stroke, so the
    stick is found by halving between none and the longest in that direction.
    """
    linear, angular = per_stick(variant, gait, tuning)
    wanted = Sticks(-velocity.vy / linear, velocity.vx / linear, velocity.yaw_rate / angular)
    longest = max(abs(wanted.lx), abs(wanted.ly), abs(wanted.rx))
    if longest == 0:
        return wanted
    low, high = 0.0, 1.0 / longest
    if high * walked_share(variant, gait, wanted.scaled(high), height, supply_volts, tuning) <= 1:
        return wanted.scaled(high)
    for _ in range(HALVINGS):
        share = (low + high) / 2
        if share * walked_share(variant, gait, wanted.scaled(share), height, supply_volts, tuning) < 1:
            low = share
        else:
            high = share
    return wanted.scaled(low)


def max_velocity(variant: str, gait: Gait, height: float, supply_volts: float = DEFAULT_SUPPLY_VOLTS,
                 tuning: GaitTuning | None = None) -> Velocity:
    """The fastest the gait walks along each axis on its own, at this body height."""
    return Velocity(velocity_of(variant, gait, Sticks(0.0, 1.0, 0.0), height, supply_volts, tuning).vx,
                    velocity_of(variant, gait, Sticks(-1.0, 0.0, 0.0), height, supply_volts, tuning).vy,
                    velocity_of(variant, gait, Sticks(0.0, 0.0, 1.0), height, supply_volts, tuning).yaw_rate)
