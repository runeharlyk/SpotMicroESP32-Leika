"""spot_pico held still in the air, as on a stand or in a hand, with the ported stand compensation on, then let go."""

from __future__ import annotations

import math

import mujoco
import numpy as np

from src.robot.firmware_gait import STAND_Z, BodyState
from src.robot.stand_compensation import StandCompensation, apply_firmware_attitude, imu_roll_pitch
from src.sim.mj_runtime import CONTROL_DT, SpotPicoSim
from src.sim.slope_stand import IMPRATIO


def lift_then_put_down(tilt_axis, held_deg: float, held_s: float, down_s: float, lift_m: float = 0.04):
    """Holds the robot tilted by `held_deg` about `tilt_axis` (model frame) with its base `lift_m` above where it
    stands on the flat floor, for `held_s`, then lets it drop onto the floor and stand for `down_s`. Held, the base is
    pinned at every physics step, so the legs move freely and cannot tilt it.

    Returns, for every control tick, the time (s), the IMU's REP-103 roll and pitch (degrees) and the 12 joint targets
    (rad), one row each."""
    sim = SpotPicoSim()
    sim.model.opt.cone = mujoco.mjtCone.mjCONE_ELLIPTIC
    sim.model.opt.impratio = IMPRATIO
    sim.reset_to_stand()
    half = math.radians(held_deg) / 2
    pose = np.array([0.0, 0.0, STAND_Z + lift_m, math.cos(half), *(math.sin(half) * np.asarray(tilt_axis, float))])
    base = sim.base_qposadr
    base_dof = sim.model.jnt_dofadr[mujoco.mj_name2id(sim.model, mujoco.mjtObj.mjOBJ_JOINT, "root")]
    sim.data.qpos[base:base + 7] = pose
    mujoco.mj_forward(sim.model, sim.data)

    compensation, body = StandCompensation(), BodyState()
    held_ticks, ticks = round(held_s / CONTROL_DT), []
    for tick in range(held_ticks + round(down_s / CONTROL_DT)):
        roll, pitch = imu_roll_pitch(sim.base_quat())
        omega, psi = compensation.step(roll, pitch, CONTROL_DT, True)
        apply_firmware_attitude(body, omega, psi)
        targets = sim.body_targets_from_feet(body)
        sim.set_joint_targets(targets)
        ticks.append([tick * CONTROL_DT, math.degrees(roll), math.degrees(pitch), *targets])
        for _ in range(sim.frame_skip):
            mujoco.mj_step(sim.model, sim.data)
            if tick < held_ticks:
                sim.data.qpos[base:base + 7] = pose
                sim.data.qvel[base_dof:base_dof + 6] = 0
    return np.array(ticks)
