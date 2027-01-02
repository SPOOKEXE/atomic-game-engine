"""The queen's skeleton: places in Blender axes (metres, Z up, facing -Y, her left is +X), frames in engine axes.

Every joint's rest frame is a turn and a place in model space. Body joints and chains rest with the model's axes, so +X is
her left, +Y up and +Z the way she faces. Limb joints point along their own -Y, and a turn by +X closes them: an elbow
bends forward, a finger curls into the palm, a knee folds back.
"""
import numpy as np

from queen_sculpt import Curve

# Blender (x, y, z) to engine (x, z, -y), as the glTF exporter does.
TO_ENGINE = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], float)


def unit(v):
    v = np.asarray(v, float)
    return v / np.linalg.norm(v)


class Joint:
    def __init__(self, name, parent, at, turn=None):
        self.name, self.parent, self.at = name, parent, np.asarray(at, float)
        self.turn = np.eye(3) if turn is None else turn  # columns are the joint's axes, in engine axes


def limb(along, front):
    """Axes of a limb: -Y runs `along`, -Z looks to `front` (Blender axes)."""
    y = -unit(TO_ENGINE @ np.asarray(along, float))
    z = -(TO_ENGINE @ np.asarray(front, float))
    z = unit(z - y * (z @ y))
    return np.stack([np.cross(y, z), y, z], 1)


SHOULDER = np.array([0.150, 0.016, 1.432])
UPPER, LOWER = 0.275, 0.245
ARM_WAY = unit([0.700, 0.030, -0.714])
FOREARM_WAY = unit([0.660, -0.150, -0.736])
SHAWL_AT = 0.085  # how far down the forearm the shawl lies
# The palm looks down and in, the thumb forward.
PALM = unit(np.cross(FOREARM_WAY, [0, -1, 0]))
PALM = PALM if PALM[2] < 0 else -PALM

# Root of each finger from the wrist: along the hand, to the thumb's side, out of the back; then its three bones.
FINGERS = {
    "Index": ((0.0830, 0.0245, 0.0010), (0.0400, 0.0235, 0.0200), 0.050),
    "Middle": ((0.0850, 0.0060, 0.0030), (0.0440, 0.0270, 0.0210), 0.006),
    "Ring": ((0.0810, -0.0120, 0.0015), (0.0400, 0.0250, 0.0205), -0.040),
    "Little": ((0.0740, -0.0285, -0.0020), (0.0310, 0.0185, 0.0185), -0.100),
}
THUMB = ((0.0220, 0.0190, -0.0080), (0.0420, 0.0300, 0.0245))

HEAD_AT = np.array([0, 0.012, 1.560])
EYE = np.array([0.0322, -0.0578, 1.6600])  # the middle of her left eyeball
EYE_RADIUS = 0.0180


# The back hair at a height: half its breadth, how far behind it hangs and how far to her left its middle is.
HAIR_FALL = Curve([
    (0.00, 0.350, 0.375, -0.860), (0.08, 0.350, 0.390, -0.720), (0.18, 0.345, 0.400, -0.545), (0.32, 0.335, 0.382, -0.365), (0.50, 0.305, 0.330, -0.210), (0.68, 0.264, 0.262, -0.105),
    (0.85, 0.226, 0.214, -0.056), (0.98, 0.186, 0.176, -0.022), (1.09, 0.161, 0.146, -0.006), (1.20, 0.166, 0.172, 0.004), (1.31, 0.168, 0.206, 0.008), (1.42, 0.140, 0.186, 0.004),
    (1.52, 0.108, 0.150, 0.0), (1.66, 0.088, 0.116, 0.0),
])
HAIR_JOINTS = ((1.640, 0.105), (1.420, 0.185), (1.170, 0.195), (0.900, 0.215), (0.620, 0.300), (0.340, 0.390))


def hand_axes():
    """The hand's own axes in Blender axes: along the fingers, to the thumb, out of the back."""
    along, back = FOREARM_WAY, -PALM
    thumb = unit(np.cross(along, back))
    if thumb[1] > 0:
        thumb = -thumb
    return along, thumb, back


def build():
    joints = []
    add = lambda *a: joints.append(Joint(*a))
    add("Root", None, (0, 0, 0))
    add("Hips", "Root", (0, 0.004, 0.960))
    add("Spine", "Hips", (0, 0.010, 1.075))
    add("Chest", "Spine", (0, 0.018, 1.215))
    add("Neck", "Chest", (0, 0.030, 1.468))
    add("Head", "Neck", HEAD_AT)
    add("Jaw", "Head", (0, -0.006, 1.612))
    mirror = np.array([-1, 1, 1])
    for side, sign in (("Left", 1), ("Right", -1)):
        m = np.array([sign, 1, 1])
        add("Eye" + side, "Head", EYE * m)
        add("LidUpper" + side, "Head", EYE * m)
        add("LidLower" + side, "Head", EYE * m)
        add("Brow" + side, "Head", np.array([0.0330, -0.0760, 1.6830]) * m)
        add(side + "Shoulder", "Chest", np.array([0.030, 0.010, 1.440]) * m)
        elbow = SHOULDER + ARM_WAY * UPPER
        wrist = elbow + FOREARM_WAY * LOWER
        arm, fore = limb(ARM_WAY * m, (0, -1, 0)), limb(FOREARM_WAY * m, (0, -1, 0))
        add(side + "UpperArm", side + "Shoulder", SHOULDER * m, arm)
        add(side + "LowerArm", side + "UpperArm", elbow * m, fore)
        add(side + "ForearmTwist", side + "LowerArm", (elbow + FOREARM_WAY * LOWER * 0.55) * m, fore)
        palm = PALM * m
        hand = limb(FOREARM_WAY * m, palm)
        add(side + "Hand", side + "LowerArm", wrist * m, hand)
        along, thumb, back = hand_axes()
        for name, (root, bones, spread) in FINGERS.items():
            at = wrist + along * root[0] + thumb * root[1] + back * root[2]
            way = unit(along + thumb * spread)
            above = side + "Hand"
            for k, length in enumerate(bones):
                # Fingers rest a little closed, more at each joint.
                bend = (0.10, 0.22, 0.32)[k]
                turned = unit(way * np.cos(bend) + PALM * np.sin(bend))
                add(f"{side}{name}{k + 1}", above, at * m, limb(turned * m, unit(PALM * np.cos(bend) - way * np.sin(bend)) * m))
                above = f"{side}{name}{k + 1}"
                at = at + turned * length
        root, bones = THUMB
        at = wrist + along * root[0] + thumb * root[1] + back * root[2]
        above = side + "Hand"
        for k, length in enumerate(bones):
            way = unit(along * (0.70, 0.86, 0.95)[k] + thumb * (0.62, 0.42, 0.28)[k] + PALM * (0.34, 0.26, 0.20)[k])
            add(f"{side}Thumb{k + 1}", above, at * m, limb(way * m, unit(-thumb * 0.8 + PALM * 0.6) * m))
            above = f"{side}Thumb{k + 1}"
            at = at + way * length
        add(side + "UpperLeg", "Hips", np.array([0.082, 0.004, 0.905]) * m)
        add(side + "LowerLeg", side + "UpperLeg", np.array([0.072, -0.004, 0.492]) * m)
        add(side + "Foot", side + "LowerLeg", np.array([0.066, 0.018, 0.085]) * m)

    def chain(name, parent, points):
        above = parent
        for k, p in enumerate(points):
            add(f"{name}{k + 1}", above, p)
            above = f"{name}{k + 1}"

    # The back hair, three chains side by side, six bones each, from the nape's height to the floor. It widens as it falls
    # and sweeps to her right.
    for name, share in (("HairLeft", 0.85), ("HairMiddle", 0.0), ("HairRight", -0.85)):
        chain(name, "Head", [(HAIR_FALL(z)[2] + share * HAIR_FALL(z)[0], y, z) for z, y in HAIR_JOINTS])
    for name, sign in (("LockLeft", 1), ("LockRight", -1)):
        chain(name, "Head", [
            (sign * 0.082, -0.030, 1.640), (sign * 0.098, -0.062, 1.530), (sign * 0.112, -0.098, 1.400),
            (sign * 0.118, -0.128, 1.270), (sign * 0.120, -0.140, 1.140),
        ])
    for name, x in (("TrainLeft", 0.30), ("TrainMiddle", 0.0), ("TrainRight", -0.30)):
        chain(name, "Hips", [
            (x * 0.45, 0.120, 0.760), (x * 0.60, 0.200, 0.420), (x * 0.95, 0.420, 0.120),
            (x * 1.60, 0.900, 0.030), (x * 2.25, 1.450, 0.020), (x * 2.80, 2.000, 0.015),
        ])
    # The shawl: a swag behind her back from forearm to forearm, and an end that falls from each arm.
    for side, sign in (("Left", 1), ("Right", -1)):
        m = np.array([sign, 1, 1])
        tie = SHOULDER + ARM_WAY * UPPER + FOREARM_WAY * SHAWL_AT
        chain("Swag" + side, side + "LowerArm", [tie * m] + [np.array(p) * m for p in ((0.315, 0.175, 1.030), (0.195, 0.235, 0.930), (0.066, 0.255, 0.885))])
        chain("Shawl" + side, side + "LowerArm", [(tie + np.array([0.030, 0.014, -0.200]) * k) * m for k in range(5)])
    return joints


JOINTS = build()
NAMES = [j.name for j in JOINTS]
SLOT = {name: k for k, name in enumerate(NAMES)}
PARENT = [SLOT[j.parent] if j.parent else -1 for j in JOINTS]
AT = np.array([j.at for j in JOINTS])  # Blender axes
assert all(p < k for k, p in enumerate(PARENT)) and len(JOINTS) < 256


def frame(turn, at):
    m = np.eye(4)
    m[:3, :3], m[:3, 3] = turn, at
    return m


REST = [frame(j.turn, TO_ENGINE @ j.at) for j in JOINTS]  # model space, engine axes
LOCAL = [REST[k] if p < 0 else np.linalg.inv(REST[p]) @ REST[k] for k, p in enumerate(PARENT)]


def turn_xyz(x, y, z):
    """Rx * Ry * Rz in degrees, the order of CFrame.Angles."""
    a, b, c = np.radians([x, y, z])
    rx = np.array([[1, 0, 0], [0, np.cos(a), -np.sin(a)], [0, np.sin(a), np.cos(a)]])
    ry = np.array([[np.cos(b), 0, np.sin(b)], [0, 1, 0], [-np.sin(b), 0, np.cos(b)]])
    rz = np.array([[np.cos(c), -np.sin(c), 0], [np.sin(c), np.cos(c), 0], [0, 0, 1]])
    return rx @ ry @ rz


def solve(pose):
    """Model frames of every joint. A pose maps a joint to (x, y, z) degrees, or to a 4 x 4 or 3 x 3 matrix, in its own axes."""
    out = []
    for k, p in enumerate(PARENT):
        m = LOCAL[k] if p < 0 else out[p] @ LOCAL[k]
        move = pose.get(NAMES[k])
        if move is not None:
            move = np.asarray(move, float)
            if move.shape == (3,):
                move = turn_xyz(*move)
            m = m @ (frame(move, (0, 0, 0)) if move.shape == (3, 3) else move)
        out.append(m)
    return out


def skin(places, normals, joints, weights, pose):
    """Blender-axes places and normals of a skinned mesh in a pose, by the engine's own sum."""
    frames = solve(pose)
    palette = np.array([frames[k] @ np.linalg.inv(REST[k]) for k in range(len(JOINTS))])
    m = np.einsum("vk,vkij->vij", weights, palette[joints])
    p = places @ TO_ENGINE.T
    n = normals @ TO_ENGINE.T
    p = np.einsum("vij,vj->vi", m[:, :3, :3], p) + m[:, :3, 3]
    n = np.einsum("vij,vj->vi", m[:, :3, :3], n)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
    return p @ TO_ENGINE, n @ TO_ENGINE
