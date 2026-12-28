"""The firmware's MotionService (esp32/src/motion.cpp) as a native library, for the simulated robot to run the code the
robot runs: esp32/test/host/motion_api.cpp behind ctypes, built on first use (host_build.py says what that needs)."""
import ctypes
import functools
import hashlib
import os
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

from ..leika.constants import Gait, Mode
from ..proto import animation_pb2, message_pb2 as pb
from . import host_build

SOURCES = [host_build.HOST_TESTS / "motion_api.cpp", host_build.MOTION, *host_build.NANOPB_SOURCES,
           *host_build.protocol("animation")]
FLAGS = ["-shared", "-static"] if sys.platform == "win32" else ["-shared", "-fPIC"]
BUILD_DIR = Path(__file__).resolve().parents[2] / "build"
PREFIX = "firmware_motion-"


class Snapshot(ctypes.Structure):
    """MotionSnapshot of motion_api.cpp up to the body, which only the web app reads: angles in degrees, servo space;
    modes, gaits and states as the protocol's."""

    _fields_ = [("angles", ctypes.c_float * 12), ("mode", ctypes.c_int32), ("gait", ctypes.c_int32),
                ("walked_gait", ctypes.c_int32), ("lx", ctypes.c_float), ("ly", ctypes.c_float), ("rx", ctypes.c_float),
                ("goal_state", ctypes.c_int32), ("goal_progress", ctypes.c_float), ("goal_timeout", ctypes.c_float),
                ("clip_state", ctypes.c_int32), ("clip_time", ctypes.c_float), ("clip_clamped", ctypes.c_uint32)]


class OdometryEstimate(ctypes.Structure):
    """MotionOdometry of motion_api.cpp: metres and radians."""

    _fields_ = [(name, ctypes.c_float) for name in ("x", "y", "yaw", "distance", "kinematic_yaw")]


@dataclass(frozen=True)
class ImuReading:
    """REP-103: the angles in rad, the gyro's rates in rad/s over the time since the last tick."""

    roll: float = 0.0
    pitch: float = 0.0
    gyro: tuple[float, float, float] = (0.0, 0.0, 0.0)


# Everything the library is made of, so a changed firmware is built anew under another name: a library in use cannot be
# replaced on Windows, and test workers that start together each find a whole one.
def _fingerprint() -> str:
    digest = hashlib.sha256(" ".join(host_build.command(SOURCES, Path("motion"), FLAGS)).encode())
    headers = [path for root in (*host_build.FIRMWARE_INCLUDES, host_build.HOST_TESTS / "stubs", host_build.NANOPB)
               for path in (root.glob("*.h") if root == host_build.NANOPB else root.rglob("*.h"))
               if path.name != "WWWData.h"]  # the app a firmware build embeds
    for path in [*SOURCES, *sorted(headers)]:
        digest.update(path.read_bytes())
    return digest.hexdigest()[:16]


def _build() -> Path:
    library = BUILD_DIR / f"{PREFIX}{_fingerprint()}{'.dll' if sys.platform == 'win32' else '.so'}"
    if library.exists():
        return library
    BUILD_DIR.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=BUILD_DIR) as directory:
        built = Path(directory) / library.name
        host_build.compile_firmware(SOURCES, built, FLAGS)
        try:
            os.replace(built, library)
        except PermissionError:  # another process built it meanwhile and has it loaded
            if not library.exists():
                raise
    for old in BUILD_DIR.glob(f"{PREFIX}*"):
        if old != library:
            try:
                old.unlink()
            except OSError:
                pass  # in use, or gone already
    return library


# PyDLL holds the GIL through each call, as motion_api.cpp needs: its robots share one clock.
@functools.cache
def _library() -> ctypes.PyDLL:
    library = ctypes.PyDLL(str(_build()))
    robot, real, whole = ctypes.c_void_p, ctypes.c_float, ctypes.c_int
    signatures = {
        "motion_new": (robot, [whole]),
        "motion_free": (None, [robot]),
        "motion_set_mode": (None, [robot, whole]),
        "motion_set_gait": (None, [robot, whole]),
        "motion_input": (None, [robot, *[real] * 7, whole, whole]),
        "motion_servo_speed": (None, [robot, real]),
        "motion_play": (ctypes.c_char_p, [robot, ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_int32),
                                          ctypes.POINTER(real), whole]),
        "motion_stop_clip": (None, [robot]),
        "motion_goal": (whole, [robot, *[real] * 4]),
        "motion_cancel_goal": (None, [robot]),
        "motion_odometry": (ctypes.POINTER(OdometryEstimate), [robot]),
        "motion_reset_odometry": (None, [robot]),
        "motion_tick": (ctypes.POINTER(Snapshot), [robot, *[real] * 6]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(library, name)
        function.restype, function.argtypes = result, arguments
    return library


class FirmwareMotion:
    """One robot's motion service, deactivated at first. What a call asks for is taken by the next tick, as the robot's
    control loop takes its messages."""

    def __init__(self, variant: str):
        self._library = _library()
        self._robot = self._library.motion_new(pb.KinematicsVariant.Value(variant))
        if not self._robot:
            raise ValueError(f"the firmware does not drive {variant}")

    def __del__(self):
        if getattr(self, "_robot", None):
            self._library.motion_free(self._robot)

    def set_mode(self, mode: Mode) -> None:
        self._library.motion_set_mode(self._robot, mode.value)

    def set_gait(self, gait: Gait) -> None:
        self._library.motion_set_gait(self._robot, gait.value)

    def input(self, *, lx: float, ly: float, rx: float, height: float, speed: float, step_height: float,
              ry: float = 0.0, hold_heading: bool = False, climb: bool = False) -> None:
        """The app's controller message: a stick off centre must be sent again within half a second, or the robot takes
        the link for lost and stops."""
        self._library.motion_input(self._robot, lx, ly, rx, ry, height, speed, step_height, hold_heading, climb)

    def use_servo_speed(self, limit: float) -> None:
        """How fast the servos turn a joint (deg/s), which caps the walk."""
        self._library.motion_servo_speed(self._robot, limit)

    def play(self, clip: animation_pb2.Animation, params: dict[int, float] | None = None) -> None:
        params = params or {}
        encoded = clip.SerializeToString()
        refused = self._library.motion_play(self._robot, encoded, len(encoded), (ctypes.c_int32 * len(params))(*params),
                                            (ctypes.c_float * len(params))(*params.values()), len(params))
        if refused:
            raise ValueError(refused.decode())

    def stop_clip(self) -> None:
        self._library.motion_stop_clip(self._robot)

    def goal(self, forward: float, sideways: float, turn: float, speed: float) -> None:
        """Metres forward or to the left, or radians counter-clockwise, at a share of the gait's top speed."""
        if not self._library.motion_goal(self._robot, forward, sideways, turn, speed):
            raise ValueError(f"a goal takes one target at a speed up to 1, not {forward}, {sideways}, {turn} at {speed}")

    def cancel_goal(self) -> None:
        self._library.motion_cancel_goal(self._robot)

    @property
    def odometry(self) -> OdometryEstimate:
        return OdometryEstimate.from_buffer_copy(self._library.motion_odometry(self._robot).contents)

    def reset_odometry(self) -> None:
        self._library.motion_reset_odometry(self._robot)

    def tick(self, dt: float, imu: ImuReading) -> Snapshot:
        """One control tick `dt` seconds after the last; a tick of 0 s only takes what was asked for."""
        snapshot = self._library.motion_tick(self._robot, dt, imu.roll, imu.pitch, *imu.gyro)
        return Snapshot.from_buffer_copy(snapshot.contents)
