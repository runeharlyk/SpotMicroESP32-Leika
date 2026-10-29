"""Generates MuJoCo scenes for Spot Micro and Yertle from the web app's URDF models (app/static).

The web app's simulation drives them like the Pico's hand-made scene: a floor, a free-floating
base named "root", a "foot_<leg>" site at each toe, an "imu" site on the base, and one position
actuator per leg joint, named after the joint. The legs are built to the firmware's dimensions for
the robot's variant (KinConfig in esp32/include/kinematics.h), which the URDFs do not match, so the
feet land where the firmware aims them. Meshes are referenced by file name and supplied at load
time from the app's own files, so they are not copied here.
Run from simulation/: uv run python generate_scenes.py
tests/test_generated_scenes.py fails when a committed scene is out of date.
"""
import math
import os
import re

import mujoco
import xacro

from src.leika.speed_model import GEOMETRY, MG92B_HIGH_SPEED_DEG_S

HERE = os.path.dirname(os.path.abspath(__file__))
STATIC = os.path.normpath(os.path.join(HERE, "..", "app", "static"))

# Servo stand-ins are estimates, not measurements: position servos with the given stiffness
# (N m/rad) and torque limit (N m), and joint damping chosen for a stable simulation. A servo's
# motor brakes in proportion to its speed (back-EMF), by torque limit / no-load speed, with the
# MG92B's no-load speed at 6 V, which the firmware's servo slew limit and walk assume for every
# variant (peripherals/servo_output.h). A joint then trails a moving target by (damping /
# stiffness), about 12 ms, as the Pico's servos do; damping set for a critically damped joint with
# a 0.01 kg m^2 armature trailed it by about 50 ms, which at the walk's joint speeds put the swing
# feet down late and short.
# Both URDFs carry placeholder inertia tensors (Spot Micro: 100 and 1000 kg m^2 on parts of a few
# hundred grams; Yertle: all 0.4, not positive definite), so their masses are kept and each tensor
# becomes that of a solid sphere of the given radius (m), heavier parts larger.
PLACEHOLDER_INERTIA = lambda mass: 0.08 if mass >= 1 else 0.03

ROBOTS = {
    "spot_micro": dict(
        source="spot_micro.urdf.xacro",
        variant="SPOTMICRO_ESP32",
        mesh_dir=None,  # its collision shapes are all boxes and spheres
        toes={"fl": "front_left_toe_link", "fr": "front_right_toe_link",
              "rl": "rear_left_toe_link", "rr": "rear_right_toe_link"},
        placeholder_inertia=PLACEHOLDER_INERTIA,
        kp=30.0, force=3.0,
    ),
    "yertle": dict(
        source="yertle.URDF",
        variant="SPOTMICRO_YERTLE",
        mesh_dir="URDF",
        toes={"fl": "lf_toe", "fr": "rf_toe", "rl": "lb_toe", "rr": "rb_toe"},
        placeholder_inertia=PLACEHOLDER_INERTIA,
        kp=20.0, force=2.0,
    ),
}
JOINT_DAMPING = 0.1
NO_LOAD_SPEED = math.radians(MG92B_HIGH_SPEED_DEG_S)  # rad/s


def scene_path(robot: str) -> str:
    return os.path.join(HERE, "src", "resources", robot, "scene.xml")


def mesh_assets(robot: str) -> dict[str, bytes]:
    mesh_dir = ROBOTS[robot]["mesh_dir"]
    if not mesh_dir:
        return {}
    folder = os.path.join(STATIC, mesh_dir)
    return {name: open(os.path.join(folder, name), "rb").read()
            for name in sorted(os.listdir(folder)) if name.endswith(".stl")}


def _source(robot: str) -> str:
    path = os.path.join(STATIC, ROBOTS[robot]["source"])
    return xacro.process_file(path).toxml() if path.endswith(".xacro") else open(path, encoding="utf8").read()


def urdf_mass(robot: str) -> float:
    return sum(float(m) for m in re.findall(r'<mass value="([^"]+)"', _source(robot)))


def _sphere_inertia(inertial: re.Match, radius_of) -> str:
    block = inertial.group(0)
    mass = float(re.search(r'<mass value="([^"]+)"', block).group(1))
    moment = 0.4 * mass * radius_of(mass) ** 2
    tensor = f'<inertia ixx="{moment:.6g}" ixy="0" ixz="0" iyy="{moment:.6g}" iyz="0" izz="{moment:.6g}"/>'
    return re.sub(r"<inertia\b[^>]*/>", tensor, block)


def _urdf(robot: str) -> str:
    config = ROBOTS[robot]
    text = _source(robot)
    if config["placeholder_inertia"]:
        text = re.sub(r"<inertial>.*?</inertial>", lambda m: _sphere_inertia(m, config["placeholder_inertia"]),
                      text, flags=re.S)
    # package://<pkg>/<file> becomes the bare file name the mesh assets are keyed by.
    text = re.sub(r'filename="package://[^/"]+/([^"]+)"', r'filename="\1"', text)
    compiler = ('<mujoco><compiler meshdir="meshes/" strippath="false" fusestatic="false" '
                'discardvisual="true" balanceinertia="true" inertiafromgeom="false"/></mujoco>')
    return re.sub(r"(<robot\b[^>]*>)", r"\1" + compiler, text, count=1)


def _stand_on_foot_point(toe: mujoco.MjsBody) -> None:
    """The firmware's kinematics end each leg in a point foot at the toe frame. The toe's collision
    sphere is set on that point, its lowest point there with the shin upright, as Spot Micro's URDF
    has it. Yertle's URDF centres a 2 cm sphere on the toe, which stood the robot 2 cm taller than
    the firmware's body height and, the sphere turning about its centre with the shin, made the
    stance feet slip. The shins' collision shapes are rough stand-ins that reach below the foot
    (the convex hull of Yertle's tibia mesh, by 4 mm) or come within 3 mm of it (Spot Micro's box),
    about as far as the soft contacts let a loaded foot sink, and took weight in stance; they are
    left out, so a leg stands on its foot."""
    (foot,) = (geom for geom in toe.geoms if geom.type == mujoco.mjtGeom.mjGEOM_SPHERE)
    foot.pos = [0, 0, foot.size[0]]
    for geom in toe.parent.geoms:
        geom.contype, geom.conaffinity = 0, 0


def _build_to_firmware(toe: mujoco.MjsBody, leg: str, variant: str) -> None:
    """Moves one leg's joints to the firmware's KinConfig: the hip axis at the body's corner
    (length / 2, width / 2), the femur axis coxa beside it and coxa_offset below, the knee femur
    below that and the foot tibia below the knee. The URDFs' own legs differ: Spot Micro's are
    another Spot Micro's (hips 186 mm apart against 207.5, femur 107.5 mm against 111.2, tibia 130
    against 118.5), Yertle's coxa is 27 mm against 35."""
    coxa, coxa_offset, femur, tibia, length, width = GEOMETRY[variant]
    forward = 1 if leg[0] == "f" else -1
    left = 1 if leg[1] == "l" else -1
    shin = toe.parent
    thigh = shin.parent
    hip = thigh.parent
    # A femur axis set off along the hip axis (Yertle's) turns the same.
    hip.pos = [forward * length / 2 - thigh.pos[0], left * width / 2, hip.pos[2]]
    thigh.pos = [thigh.pos[0], left * coxa, -coxa_offset]
    shin.pos = [0, 0, -femur]
    toe.pos = [0, 0, -tibia]


def _spec(robot: str) -> mujoco.MjSpec:
    config = ROBOTS[robot]
    spec = mujoco.MjSpec.from_string(_urdf(robot), assets=mesh_assets(robot))
    base = spec.worldbody.first_body()
    base.add_freejoint(name="root")
    base.add_site(name="imu")
    spec.worldbody.add_geom(name="floor", type=mujoco.mjtGeom.mjGEOM_PLANE, size=[0, 0, 0.05])
    # The robot collides with the floor only: URDF collision boxes overlap between neighbouring
    # links, and self-contacts would lock the legs.
    for geom in spec.geoms:
        if geom.name != "floor":
            geom.contype, geom.conaffinity = 0, 1
    for leg, link in config["toes"].items():
        toe = spec.body(link)
        toe.add_site(name=f"foot_{leg}")
        _build_to_firmware(toe, leg, config["variant"])
        _stand_on_foot_point(toe)

    for joint in spec.joints:
        if joint.type != mujoco.mjtJoint.mjJNT_HINGE:
            continue
        joint.damping = [JOINT_DAMPING, 0, 0]
        actuator = spec.add_actuator(name=joint.name, target=joint.name, trntype=mujoco.mjtTrn.mjTRN_JOINT)
        actuator.set_to_position(kp=config["kp"], kv=config["force"] / NO_LOAD_SPEED)
        actuator.forcelimited = mujoco.mjtLimited.mjLIMITED_TRUE
        actuator.forcerange = [-config["force"], config["force"]]
    return spec


def generate(robot: str) -> str:
    spec = _spec(robot)
    spec.compile()
    header = (f"<!-- Generated by simulation/generate_scenes.py from app/static/{ROBOTS[robot]['source']};"
              " do not edit.\n     Servo stiffness and torque, joint damping and replaced inertia tensors"
              " are estimates. -->\n")
    xml = spec.to_xml()
    first_line_end = xml.index("\n") + 1 if xml.startswith("<?xml") else 0
    return xml[:first_line_end] + header + xml[first_line_end:]


def main() -> None:
    for robot in ROBOTS:
        path = scene_path(robot)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf8", newline="\n") as f:
            f.write(generate(robot))
        print(f"{robot}: {os.path.relpath(path, HERE)}")


if __name__ == "__main__":
    main()
