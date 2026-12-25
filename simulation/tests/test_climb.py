"""The climb on MuJoCo's Pico: onto a step the plain crawl does not get up, wherever in its stride it meets it."""
import functools
from types import SimpleNamespace

import mujoco
import numpy as np
import pytest

from src.leika.backends.sim import SimBackend
from src.leika.constants import Gait, Mode
from src.leika.speed_model import Sticks

STEP_M = 0.04
DISTANCES_M = np.linspace(0.16, 0.24, 6).round(3)  # from the spawn to the step, through the climb's stroke of 7 cm
FAR_M = 10.0
FULL_STICK = Sticks(0.0, 1.0, 0.0)
CLIMB_S = 26.0
TIPPED_CLIMBING_DEG = 30.0  # 24 here, a 40 mm step under a 177 mm wheelbase tilting it 13 by itself
TIPPED_DEG = 15.0  # on the flat: 8 at most here, and 18 backing off with a lean the way it goes


@pytest.fixture
def pico(monkeypatch):
    robots = []

    def start(distance: float, climb: bool) -> SimBackend:
        robots.append(_robot(monkeypatch, distance, climb))
        return robots[-1]

    yield start
    for robot in robots:
        robot.close()


def _robot(monkeypatch, distance: float, climb: bool) -> SimBackend:
    """The Pico with a step across its way, `distance` ahead: the model walks to -y."""
    from_file = mujoco.MjSpec.from_file

    def with_step(path):
        spec = from_file(path)
        spec.worldbody.add_geom(name="step", type=mujoco.mjtGeom.mjGEOM_BOX, size=[1, 1, STEP_M / 2],
                                pos=[0, -(distance + 1), STEP_M / 2], contype=1, conaffinity=1,
                                friction=spec.geom("floor").friction)
        return spec

    with monkeypatch.context() as patched:
        patched.setattr(mujoco, "MjSpec", SimpleNamespace(from_file=with_step))
        robot = SimBackend(realtime=False)
    # The client has no climb: the flag is set behind it.
    robot._motion.input = functools.partial(robot._motion.input, climb=climb)
    robot.connect()
    robot.set_gait(Gait.CRAWL)
    robot.set_mode(Mode.STAND)
    robot.sleep(1.0)
    robot.set_mode(Mode.WALK)
    robot._sticks = FULL_STICK
    return robot


def _climbs(robot: SimBackend, distance: float) -> tuple[bool, float]:
    """Whether every foot gets onto the step, and the most it tilts, in degrees, until then or for CLIMB_S."""
    worst = 0.0
    for _ in range(round(CLIMB_S / 0.05)):
        robot.sleep(0.05)
        worst = max(worst, robot.sim.tilt_deg())
        if np.all(robot.sim.data.site_xpos[robot.sim.foot_site_ids][:, 1] < -distance - 0.01):
            return True, worst
    return False, worst


@pytest.mark.parametrize("distance", DISTANCES_M)
def test_the_climb_gets_onto_a_step_the_crawl_does_not(pico, distance):
    climbed, tilt = _climbs(pico(distance, climb=True), distance)
    assert climbed and tilt < TIPPED_CLIMBING_DEG
    crawled, _ = _climbs(pico(distance, climb=False), distance)
    assert not crawled


@pytest.mark.parametrize("sticks", [Sticks(0.0, 1.0, 0.0), Sticks(0.0, -1.0, 0.0), Sticks(1.0, 0.0, 0.0),
                                    Sticks(0.0, 0.0, 1.0), Sticks(0.5, -0.5, 0.0)])
def test_the_climb_walks_the_flat_every_way(pico, sticks):
    robot = pico(FAR_M, climb=True)
    robot._sticks = sticks
    start, worst = robot.odometry(), 0.0
    for _ in range(400):
        robot.sleep(0.05)
        worst = max(worst, robot.sim.tilt_deg())
    gone = robot.odometry()
    assert worst < TIPPED_DEG
    assert np.hypot(gone.x - start.x, gone.y - start.y) > 0.2 or abs(gone.kinematic_yaw - start.kinematic_yaw) > 90
