"""AUTO's change of gait on MuJoCo's Pico: it walks on through it, on its feet, wherever in the cycle the stick moves."""
import numpy as np
import pytest

from src.leika.backends.sim import SimBackend
from src.leika.constants import Gait, Mode
from src.leika.speed_model import Sticks

SLOW, FAST = 0.15, 0.6  # either side of AUTO's boundary
DIRECTIONS = {"forward": Sticks(0.0, 1.0, 0.0), "sideways": Sticks(1.0, 0.0, 0.0), "turning": Sticks(0.0, 0.0, 1.0)}
# The way gone in the first second after the stick rises, as a share of a second's at the new speed: 0.38 to 1.07 here,
# -0.28 to 0.61 when AUTO stopped the walk first. The tilt over the change came to 13 degrees, and to 9 with the stop.
COVERED = 0.3
TIPPED_DEG = 20.0


@pytest.fixture
def robot():
    # The client refuses AUTO, which has no sticks for a velocity: the sticks are moved behind it.
    backend = SimBackend(realtime=False)
    backend.connect()
    backend._motion.set_gait(Gait.AUTO)
    backend.set_mode(Mode.WALK)
    yield backend
    backend.close()


def _walk(robot, share, direction, seconds):
    """After every 0.1 s, the gait walked, the tilt in degrees and the way gone the way the sticks point, in m or deg."""
    robot._sticks = DIRECTIONS[direction].scaled(share)
    rows = []
    for _ in range(round(seconds / 0.1)):
        robot.sleep(0.1)
        odometry = robot.odometry()
        gone = {"forward": odometry.x, "sideways": -odometry.y, "turning": -odometry.kinematic_yaw}[direction]
        rows.append((robot._now.walked_gait, robot.sim.tilt_deg(), gone))
    return np.array(rows)


@pytest.mark.parametrize("direction", DIRECTIONS)
@pytest.mark.parametrize("delay", [0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5])  # through the crawl's cycle of 4 s
def test_the_robot_walks_on_through_a_change_of_gait(robot, direction, delay):
    robot.sleep(1.0)
    slow = _walk(robot, SLOW, direction, 5.0 + delay)
    rise = _walk(robot, FAST, direction, 3.0)
    fall = _walk(robot, SLOW, direction, 3.0)
    assert [phase[-1, 0] for phase in (slow, rise, fall)] == [Gait.CRAWL.value, Gait.TROT.value, Gait.CRAWL.value]
    assert max(rise[:, 1].max(), fall[:, 1].max()) < TIPPED_DEG
    travelled = np.append(slow[-1, 2], rise[:, 2])
    covered = (travelled[10] - travelled[0]) / (travelled[-1] - travelled[-11])
    assert covered > COVERED
