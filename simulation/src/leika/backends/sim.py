"""The MuJoCo spot_pico simulation behind the backend interface, moved by the MINI firmware's own motion service
(src/robot/firmware_motion.py) stepped at the control rate, its joint angles through the fitted joint map.

A goal move so lands where the robot would, by its odometry, whose distances come within 8 % of MuJoCo's base and whose
heading, fused with MuJoCo's gyro, turns within 1 % of it.

Its telemetry is a TickSample at the end of every tick, on the simulation's clock, holding what state(), servo_output()
and odometry() report then: no compute, servo write or command times, no command and no magnetometer.
"""
import math
import re
import threading
import time
from collections.abc import Callable
from pathlib import Path

import mujoco
import numpy as np

from ...proto import api_pb2, message_pb2 as pb
from ...robot.firmware_motion import FirmwareMotion, ImuReading
from ...robot.stand_compensation import MODEL_TO_REP, imu_roll_pitch
from ...sim.mj_runtime import CONTROL_DT, SpotPicoSim
from ...sim.recording import to_model_joints
from .. import speed_model
from ..joint_scale import JOINT_DIRECTION, PWM_MAX, PWM_MIN, ServoSetup
from ..constants import Gait, Mode
from .base import ZERO, Calibration, GoalCancelled, Odometry, RobotError, RobotState, RobotTimeout, Velocity

VARIANT = "SPOTMICRO_ESP32_MINI"
STAND_HEIGHT = 0.7  # RealBackend's, until set_height gives another
NO_STICKS = speed_model.Sticks(0.0, 0.0, 0.0)
# The MINI's joint model (joint_model.h) at the factory centre PWM, each joint on its own channel: the PWM the simulated
# firmware writes, through the fitted joint map (src/sim/recording.py) between its angles and the model's joints.
PICO_SERVOS = ServoSetup(center_pwm=(306.0,) * 12, channels=tuple(range(12)),
                         direction=(1, 1, -1, 1, -1, 1, -1, 1, -1, -1, -1, 1),
                         center_angle=(0, -45, -90, 0, 45, 90, 0, -45, -90, 0, 45, 90), pwm_per_degree=2.0)
FACTORY_SETTINGS = Path(__file__).resolve().parents[4] / "esp32" / "factory_settings.ini"
TICK_US = round(CONTROL_DT * 1e6)
BATCH_TICKS = 10  # telemetry.h Telemetry::BATCH_TICKS
IMU_VALID = 1 | 2 | 8  # ImuSample.valid: accel, gyro and orientation


def firmware_version() -> str:
    """APP_VERSION, as esp32/factory_settings.ini gives it to every build and the robot reports it."""
    return re.search(r'APP_VERSION=\\"([^"\\]*)\\"', FACTORY_SETTINGS.read_text())[1]


class SimBackend:
    """`servo_scale` is the servos' true PWM counts per degree, where the firmware writes the joint model's: given, every
    joint goes where its PWM turns such a servo; None keeps each joint at its target, as without the PWM."""

    def __init__(self, realtime: bool = True, supply_volts: float = speed_model.DEFAULT_SUPPLY_VOLTS,
                 servo_scale: float | None = None):
        self.realtime = realtime
        self._supply_volts = supply_volts
        self.sim = SpotPicoSim()
        self.servos = PICO_SERVOS
        self._servo_scale = servo_scale
        self._output_angles = np.zeros(12)  # degrees, servo space, as the firmware's telemetry reports them
        self._output_pwm = np.zeros(12)
        self._held_pwm = None  # while a raw PWM holds the servos, as ServoController's PWM state
        self._gait = Gait.TROT
        self._height = STAND_HEIGHT
        self._sticks = NO_STICKS
        self._gyro = np.zeros(3)  # rad/s, REP-103, over the last control tick
        self._motion = FirmwareMotion(VARIANT)
        self._motion.use_servo_speed(speed_model.servo_speed_limit(supply_volts))
        self._motion.set_mode(Mode.REST)
        self._take_requests()
        self._t = 0.0
        self._ticks = 0
        self._telemetry: Callable[[bytes, int], None] | None = None
        self._batch = pb.TelemetryBatch()
        self._batches = 0
        self._lock = threading.Lock()
        self._running = False
        self._thread = None

    def connect(self) -> None:
        self.sim.reset_to_joints(to_model_joints(np.radians(self._now.angles)))
        if self.realtime:
            self._running = True
            self._thread = threading.Thread(target=self._run, daemon=True)
            self._thread.start()

    def close(self) -> None:
        self._running = False
        if self._thread:
            self._thread.join()

    def _run(self) -> None:
        while self._running:
            start = time.monotonic()
            self._step()
            time.sleep(max(0.0, CONTROL_DT - (time.monotonic() - start)))

    def _step(self) -> None:
        with self._lock:
            self._tick_motion(CONTROL_DT)
            self.sim.set_joint_targets(self._joint_targets())
            self._gyro = self._step_physics()
            self._ticks += 1
            self._t = self._ticks * CONTROL_DT
            if self._telemetry is not None:
                self._send_tick()

    def _tick_motion(self, dt: float) -> None:
        self._motion.input(lx=self._sticks.lx, ly=self._sticks.ly, rx=self._sticks.rx, height=self._height,
                           speed=speed_model.SPEED, step_height=speed_model.STEP_HEIGHT)
        roll, pitch = imu_roll_pitch(self.sim.base_quat())
        self._now = self._motion.tick(dt, ImuReading(roll, pitch, gyro=tuple(self._gyro)))

    # A request holds from here on rather than from the next tick, which a script stepping the simulation itself has
    # not taken yet when it reads the mode back.
    def _take_requests(self) -> None:
        self._tick_motion(0.0)

    # Steps the physics through one control tick and returns the gyro's mean rates over it, as the firmware takes the
    # yaw's (odometry.h GyroYawRate): the sensor task integrates every read, which the physics steps' samples stand for
    # here. MuJoCo's gyro has no bias.
    def _step_physics(self) -> np.ndarray:
        rates = []
        for _ in range(self.sim.frame_skip):
            self.sim.step_physics(1)
            rates.append(MODEL_TO_REP @ self.sim.gyro())
        return np.mean(rates, axis=0)

    # As ServoController: the motion's angles become PWMs, which a raw PWM replaces until a mode applies again; the
    # telemetry's angles and PWMs stay those of the last write the motion made.
    def _joint_targets(self) -> np.ndarray:
        if self._held_pwm is not None:
            return self._joints_at(self._held_pwm)
        self._output_angles = np.array(self._now.angles, dtype=float)
        self._output_pwm = self.servos.pwm(self._output_angles)
        if self._servo_scale is None:
            return to_model_joints(np.radians(self._output_angles))
        return self._joints_at(self._output_pwm)

    def _joints_at(self, pwm: np.ndarray) -> np.ndarray:
        scale = self._servo_scale or self.servos.pwm_per_degree
        return to_model_joints(np.radians(self.servos.servo_angles(pwm, scale)))

    def supports_goals(self) -> bool:
        return True

    def goal_move(self, forward: float, sideways: float, turn_deg: float, speed: float) -> None:
        with self._lock:
            if self._mode not in (Mode.STAND, Mode.WALK):
                raise RobotError(f"the robot is {self._mode.name}: a goal starts from STAND or WALK")
            self._motion.goal(forward, sideways, math.radians(turn_deg), speed)
            self._sticks = NO_STICKS
            self._take_requests()
        try:
            while self._now.goal_state == pb.GOAL_RUNNING:
                self.sleep(CONTROL_DT)
        finally:
            with self._lock:
                self._motion.cancel_goal()  # an exception, Ctrl-C included, leaves no goal walking
                self._take_requests()
        if self._now.goal_state == pb.GOAL_TIMED_OUT:
            raise RobotTimeout(f"the goal came {self._now.goal_progress:.3f} of {forward} m, {sideways} m, {turn_deg} deg "
                               f"in {self._now.goal_timeout:.1f} s")
        if self._now.goal_state == pb.GOAL_CANCELLED:
            raise GoalCancelled("the goal was cancelled")

    @property
    def _mode(self) -> Mode:
        return Mode(self._now.mode)

    def now(self) -> float:
        return self._t

    def sleep(self, seconds: float) -> None:
        if self.realtime:
            time.sleep(seconds)
            return
        for _ in range(round(seconds / CONTROL_DT)):
            self._step()

    def set_mode(self, mode: Mode) -> None:
        with self._lock:
            self._held_pwm = None
            self._motion.set_mode(mode)
            self._take_requests()

    def set_gait(self, gait: Gait) -> None:
        if gait is Gait.AUTO:
            raise RobotError("AUTO picks the gait from the sticks, so the speed model cannot choose sticks for a velocity")
        with self._lock:
            self._gait = gait
            self._motion.set_gait(gait)
            self._take_requests()

    def set_height(self, height: float) -> None:
        with self._lock:
            self._height = height

    def max_velocity(self) -> Velocity:
        return speed_model.max_velocity(VARIANT, self._gait, self._height, self._supply_volts)

    def set_velocity(self, velocity: Velocity) -> Velocity:
        top = self.max_velocity()
        clamp = lambda value, limit: max(-limit, min(limit, value))
        commanded = Velocity(clamp(velocity.vx, top.vx), clamp(velocity.vy, top.vy), clamp(velocity.yaw_rate, top.yaw_rate))
        sticks = speed_model.sticks_for(VARIANT, self._gait, commanded, self._height, self._supply_volts)
        with self._lock:
            self._sticks = sticks
        return commanded

    def state(self) -> RobotState:
        with self._lock:
            return self._state()

    def _state(self) -> RobotState:
        matrix = np.zeros(9)
        mujoco.mju_quat2Mat(matrix, self.sim.base_quat())
        r = MODEL_TO_REP @ matrix.reshape(3, 3) @ MODEL_TO_REP.T
        gyro = MODEL_TO_REP @ self.sim.gyro()
        accel = MODEL_TO_REP @ self.sim.accel()
        joints = np.degrees(self.sim.data.qpos[self.sim.qpos_adr])
        return RobotState(
            t=self._t,
            mode=self._mode,
            roll=math.degrees(math.atan2(r[2, 1], r[2, 2])),
            pitch=math.degrees(-math.asin(max(-1.0, min(1.0, r[2, 0])))),
            yaw=math.degrees(math.atan2(r[1, 0], r[0, 0])),
            gyro=tuple(float(g) for g in gyro),
            accel=tuple(float(a) for a in accel),
            joints=tuple(float(j) for j in joints),
            link_lost=False,
            link_drops=0,
        )

    @property
    def features(self) -> pb.FeaturesDataResponse:
        return pb.FeaturesDataResponse(variant=VARIANT, firmware_built_target="simulation",
                                       firmware_version=firmware_version(), imu=True, imu_detected=True, servo=True,
                                       servo_detected=True, device_id="simulation")

    # As the robot: a header on subscribing, then the ticks in batches; a batch not yet full when the stream stops is
    # dropped, as the robot drops what is left once nobody listens.
    def stream_telemetry(self, sink: Callable[[bytes, int], None] | None) -> None:
        with self._lock:
            self._telemetry = sink
            self._batch = pb.TelemetryBatch()
            if sink is not None:
                sink(pb.Message(telemetry_header=self._header()).SerializeToString(), round(self._t * 1e6))

    def _header(self) -> pb.TelemetryHeader:
        setup = self.servos
        settings = api_pb2.ServoSettings(servos=[api_pb2.Servo(center_pwm=pwm) for pwm in setup.center_pwm],
                                         channels=setup.channels, supply_voltage=self._supply_volts)
        settings.model.direction[:] = setup.direction
        settings.model.center_angle[:] = setup.center_angle
        settings.model.pwm_per_degree = setup.pwm_per_degree
        return pb.TelemetryHeader(firmware_version=firmware_version(), build_target="simulation", variant=VARIANT,
                                  device_id="simulation", imu_driver="simulation", imu_rate_hz=round(1 / CONTROL_DT),
                                  control_rate_hz=round(1 / CONTROL_DT), servo_settings=settings,
                                  batch_ticks=BATCH_TICKS, joint_direction=JOINT_DIRECTION)

    def _send_tick(self) -> None:
        state = self._state()
        estimate = self._motion.odometry
        t_us = round(self._t * 1e6)
        tick = self._batch.ticks.add(
            seq=self._ticks, t_us=t_us, period_us=TICK_US, angles=np.radians(self._output_angles),
            targets=np.radians(self._output_angles), pwm=self._output_pwm.astype(int), mode=self._mode.value,
            gait=self._now.gait, walked=self._now.walked_gait,
            odometry=pb.OdometryData(x=estimate.x, y=estimate.y, yaw=estimate.yaw, distance=estimate.distance,
                                     kinematic_yaw=estimate.kinematic_yaw))
        tick.imu.t_us = t_us
        tick.imu.valid = IMU_VALID
        tick.imu.accel[:] = state.accel
        tick.imu.gyro[:] = state.gyro
        tick.imu.rpy[:] = np.radians([state.roll, state.pitch, state.yaw])
        if len(self._batch.ticks) == BATCH_TICKS:
            self._batch.batch_seq = self._batches
            self._batches += 1
            self._telemetry(pb.Message(telemetry_batch=self._batch).SerializeToString(), t_us)
            self._batch = pb.TelemetryBatch()

    # --- the servos, as RealBackend reaches them -------------------------------------------------------------------
    def servo_settings(self) -> ServoSetup:
        return self.servos

    def servo_output(self) -> tuple[np.ndarray, np.ndarray]:
        """The last write's joint angles (degrees, servo space) and PWMs, in joint order."""
        with self._lock:
            return self._output_angles.copy(), self._output_pwm.copy()

    def set_servo_pwm(self, channel: int, pwm: int) -> None:
        """ServoController::setServoPWM: one channel, or every joint's for -1, to a raw PWM; the others hold theirs."""
        if not -1 <= channel < 16:
            raise ValueError(f"no channel {channel}")
        with self._lock:
            if self._held_pwm is None:
                self._held_pwm = self._output_pwm.copy()
            bounded = float(np.clip(pwm, PWM_MIN, PWM_MAX))
            if channel == -1:
                self._held_pwm[:] = bounded
            elif channel < 12:
                self._held_pwm[channel] = bounded

    def calibrate(self) -> Calibration:
        return Calibration(still=True, levelled=True, tilt_deg=0.0)

    def odometry(self) -> Odometry:
        with self._lock:
            return self._reported()

    def reset_odometry(self) -> Odometry:
        with self._lock:
            reached = self._reported()
            self._motion.reset_odometry()
            return reached

    def _reported(self) -> Odometry:
        e = self._motion.odometry
        return Odometry(x=e.x, y=e.y, yaw=math.degrees(e.yaw), distance=e.distance,
                        kinematic_yaw=math.degrees(e.kinematic_yaw))
