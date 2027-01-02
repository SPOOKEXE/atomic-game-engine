"""Sets the sculpting tools of the ice throne's figure up for another person: this must be the first import.

The tools (clay, weights, glb, pictures) are in builtin_demos/IceThrone/source/queen and look everything up in `queen_rig`
when they are called, so a new skeleton and new folders are all they need. Blender axes: metres, Z up, she faces -Y.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DEMO = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(DEMO, "../IceThrone/source/queen"), os.path.join(DEMO, "../shared/tools")]

import queen_rig as rig  # noqa: E402

# What the ice queen wears and this mage does not.
_GONE = ("Hair", "Lock", "Train", "Swag", "Shawl")

# The coat's skirt hangs from the belt in seven chains: degrees from the front, positive to her left.
COAT_TURNS = {"CoatFrontLeft": 38, "CoatSideLeft": 88, "CoatBackLeft": 140, "CoatBack": 180, "CoatBackRight": 220, "CoatSideRight": 272, "CoatFrontRight": 322}
COAT_HEIGHTS = (0.985, 0.800, 0.600, 0.400)
COAT_LOW = 0.270  # the hem


def coat_reach(z, turn):
    """How far the skirt of the coat stands from her middle at a height, and a turn in degrees."""
    t = np.clip((1.02 - np.asarray(z, float)) / (1.02 - COAT_LOW), 0, 1)
    back = 0.5 - 0.5 * np.cos(np.radians(turn))
    wide = np.abs(np.sin(np.radians(turn)))
    hip = np.clip(t / 0.15, 0, 1)
    hip = hip * hip * (3 - 2 * hip)
    return 0.098 + 0.026 * wide + 0.010 * back + (0.033 + 0.030 * wide + 0.012 * back) * hip + (0.128 + 0.050 * back + 0.010 * wide) * t**1.2


def coat_at(z, turn, out=0.0):
    a = np.radians(turn)
    r = coat_reach(z, turn) + out
    return np.stack(np.broadcast_arrays(np.sin(a) * r, 0.014 - np.cos(a) * r * 0.86, z), -1)


SCARF_TAILS = {
    "ScarfLeft": ((0.060, 0.100, 1.455), (0.085, 0.150, 1.300), (0.100, 0.175, 1.130), (0.108, 0.190, 0.960), (0.112, 0.200, 0.790)),
    "ScarfRight": ((-0.030, 0.112, 1.450), (-0.050, 0.168, 1.310), (-0.062, 0.192, 1.160), (-0.070, 0.204, 1.010)),
}
# The long hair falls down her back in three chains: heights, then how far behind her and how broad it is there.
HAIR_ROWS = ((1.640, 0.100, 0.078), (1.480, 0.138, 0.112), (1.310, 0.166, 0.142), (1.130, 0.158, 0.152), (0.960, 0.158, 0.146))
HAIR_LOW = 0.820
HAIR_CHAINS = {"HairLeft": 0.8, "HairMiddle": 0.0, "HairRight": -0.8}


def _build():
    joints = [j for j in rig.build() if not j.name.startswith(_GONE)]

    def chain(name, parent, points):
        for k, p in enumerate(points):
            joints.append(rig.Joint(f"{name}{k + 1}", parent if k == 0 else f"{name}{k}", p))

    for name, turn in COAT_TURNS.items():
        chain(name, "Hips", [coat_at(z, turn) for z in COAT_HEIGHTS])
    for name, points in SCARF_TAILS.items():
        chain(name, "Chest", points)
    for name, share in HAIR_CHAINS.items():
        chain(name, "Head", [(share * wide, back, z) for z, back, wide in HAIR_ROWS])
    return joints


rig.JOINTS = _build()
rig.NAMES = [j.name for j in rig.JOINTS]
rig.SLOT = {name: k for k, name in enumerate(rig.NAMES)}
rig.PARENT = [rig.SLOT[j.parent] if j.parent else -1 for j in rig.JOINTS]
rig.AT = np.array([j.at for j in rig.JOINTS])
rig.REST = [rig.frame(j.turn, rig.TO_ENGINE @ j.at) for j in rig.JOINTS]
rig.LOCAL = [rig.REST[k] if p < 0 else np.linalg.inv(rig.REST[p]) @ rig.REST[k] for k, p in enumerate(rig.PARENT)]

import queen_glb as glb  # noqa: E402

glb.MESHES = os.path.join(DEMO, "assets/mesh/mage")
glb.IMAGES = os.path.join(DEMO, "assets/image/mage")
glb.LOW, glb.HIGH = np.array([-2.2, -1.2, -2.2]), np.array([2.2, 3.0, 2.2])
glb.SHEETS = ()


def write(material, mesh):
    return glb.write(material, mesh, os.path.join(glb.MESHES, f"mage__{material}.glb"))
