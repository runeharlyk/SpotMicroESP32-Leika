"""The committed Spot Micro and Yertle scenes must be exactly what generate_scenes.py makes from
the app's URDF models, and must be complete enough for the web app's simulation to drive."""
import mujoco
import numpy as np
import pytest

from generate_scenes import ROBOTS, generate, mesh_assets, scene_path, urdf_mass

ROBOT_IDS = list(ROBOTS)


@pytest.mark.parametrize("robot", ROBOT_IDS)
def test_committed_scene_is_up_to_date(robot):
    with open(scene_path(robot), encoding="utf8") as f:
        committed = f.read()
    assert generate(robot) == committed, f"run: uv run python generate_scenes.py ({robot} changed)"


@pytest.mark.parametrize("robot", ROBOT_IDS)
def test_scene_has_what_the_simulation_drives(robot):
    with open(scene_path(robot), encoding="utf8") as f:
        model = mujoco.MjModel.from_xml_string(f.read(), mesh_assets(robot))

    names = lambda kind, count: {mujoco.mj_id2name(model, kind, i) for i in range(count)}
    assert model.nu == 12
    assert model.jnt_type[mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_JOINT, "root")] == mujoco.mjtJoint.mjJNT_FREE
    assert {"foot_fl", "foot_fr", "foot_rl", "foot_rr", "imu"} <= names(mujoco.mjtObj.mjOBJ_SITE, model.nsite)
    assert "floor" in names(mujoco.mjtObj.mjOBJ_GEOM, model.ngeom)
    assert sum(model.body_mass) == pytest.approx(urdf_mass(robot)), "the robot keeps its URDF mass"


@pytest.mark.parametrize("robot", ROBOT_IDS)
def test_actuators_drive_the_twelve_leg_joints_by_name(robot):
    with open(scene_path(robot), encoding="utf8") as f:
        model = mujoco.MjModel.from_xml_string(f.read(), mesh_assets(robot))
    for i in range(model.nu):
        joint = model.actuator_trnid[i][0]
        assert mujoco.mj_id2name(model, mujoco.mjtObj.mjOBJ_ACTUATOR, i) == mujoco.mj_id2name(
            model, mujoco.mjtObj.mjOBJ_JOINT, joint
        )


def _lowest_point(model, data, geom) -> float:
    """The height of a geom's lowest point."""
    z = data.geom_xpos[geom][2]
    up = data.geom_xmat[geom].reshape(3, 3)[2]
    size = model.geom_size[geom]
    kind = model.geom_type[geom]
    if kind == mujoco.mjtGeom.mjGEOM_SPHERE:
        return z - size[0]
    if kind == mujoco.mjtGeom.mjGEOM_BOX:
        return z - abs(up) @ size
    if kind == mujoco.mjtGeom.mjGEOM_MESH:
        mesh = model.geom_dataid[geom]
        start = model.mesh_vertadr[mesh]
        return z + (model.mesh_vert[start:start + model.mesh_vertnum[mesh]] @ up).min()
    raise AssertionError(f"geom type {kind} is not handled")


@pytest.mark.parametrize("robot", ROBOT_IDS)
def test_a_lower_leg_touches_the_floor_only_at_the_firmware_foot_point(robot):
    """The firmware's inverse kinematics places a point foot at the toe frame. Upright, a foot's lowest point is that
    frame; however the shin tilts, nothing else on the lower leg reaches below the foot sphere, so the leg stands on
    its foot and not on its shin."""
    with open(scene_path(robot), encoding="utf8") as f:
        model = mujoco.MjModel.from_xml_string(f.read(), mesh_assets(robot))
    data = mujoco.MjData(model)
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    touches_floor = lambda g: g != floor and (model.geom_contype[g] & model.geom_conaffinity[floor]
                                              or model.geom_conaffinity[g] & model.geom_contype[floor])
    for leg in ("fl", "fr", "rl", "rr"):
        site = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_SITE, f"foot_{leg}")
        toe = model.site_bodyid[site]
        shin = model.body_parentid[toe]
        knee = model.jnt_qposadr[model.body_jntadr[shin]]
        lower_leg = [g for g in range(model.ngeom) if model.geom_bodyid[g] in (shin, toe) and touches_floor(g)]
        feet = [g for g in lower_leg if model.geom_bodyid[g] == toe and model.geom_type[g] == mujoco.mjtGeom.mjGEOM_SPHERE]
        assert len(feet) == 1, f"{leg}: one foot sphere"
        for tilt in np.radians(np.arange(-60, 61, 5)):
            data.qpos[:] = model.qpos0
            data.qpos[knee] = tilt
            mujoco.mj_kinematics(model, data)
            foot = _lowest_point(model, data, feet[0])
            if tilt == 0:
                assert foot == pytest.approx(data.site_xpos[site][2], abs=1e-4), f"{leg}: foot point"
            for geom in lower_leg:
                assert _lowest_point(model, data, geom) >= foot - 1e-9, f"{leg} at {np.degrees(tilt):.0f} deg: geom {geom}"
