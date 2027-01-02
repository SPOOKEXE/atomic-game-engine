"""Where the regalia sits on her: asset, joint, and the frame in the joint's axes. One list for Luau, the notes and previews."""
import numpy as np

import queen_rig as rig


def on(joint, at, turn=(0, 0, 0)):
    """A frame in the joint's axes from a place in Blender axes and a turn in model axes, x y z degrees."""
    model = rig.frame(rig.turn_xyz(*turn), rig.TO_ENGINE @ np.asarray(at, float))
    return np.linalg.inv(rig.REST[rig.SLOT[joint]]) @ model


def along(joint, down, turn_y=0, out=(0, 0, 0)):
    """A frame that runs with a limb: `down` metres from the joint toward the next, turned about the limb."""
    m = rig.frame(rig.turn_xyz(0, turn_y, 0), (out[0], -down + out[1], out[2]))
    return m


def cuff(side, down):
    """The cuff's up looks to the elbow and its outer side to the back of the arm."""
    sign = 1 if side == "Left" else -1
    # The limb's axes: Y to the elbow, Z behind; the outer side is away from the body.
    j = rig.JOINTS[rig.SLOT[side + "ForearmTwist"]].turn
    outer = j.T @ np.array([sign, 0, 0.0])
    x = np.array([outer[0], 0, outer[2]]) * sign
    x /= np.linalg.norm(x)
    y = np.array([0, 1.0, 0])
    return rig.frame(np.stack([x, y, np.cross(x, y)], 1), (0, -down, 0))


WEAR = [
    ("crown", "Head", on("Head", (0, 0.010, 1.7300), (-7, 0, 0))),
    ("earring", "Head", on("Head", (0.0735, 0.0180, 1.6170))),
    ("earring", "Head", on("Head", (-0.0735, 0.0180, 1.6170))),
    ("choker", "Neck", on("Neck", (0, 0.0270, 1.4930), (4, 0, 0))),
    ("cuff-left", "LeftForearmTwist", cuff("Left", 0.020)),
    ("cuff-right", "RightForearmTwist", cuff("Right", 0.020)),
    ("pauldron-left", "LeftShoulder", on("LeftShoulder", (0.150, 0.016, 1.428), (0, 0, -14))),
    ("pauldron-right", "RightShoulder", on("RightShoulder", (-0.150, 0.016, 1.428), (0, 0, 14))),
    ("belt-gem", "Hips", on("Hips", (0, -0.0800, 1.0550), (-4, 0, 0))),
]


def notes(path):
    text = [
        "# Where things hang on the queen", "",
        "Made by builtin_demos/IceThrone/source/queen/queen_wear.py. Metres at scale 1. Model axes are the engine's: +X her left, +Y up, +Z the way she faces; origin on the floor between her feet.",
        "In Luau: `queen:Frame(\"Head\") * CFrame.new(...)` is the place in the world with the scale in it, and `queen:Attach(asset, bone, offset)` hangs an asset there and moves it each Step. Queen.new wears the list below by itself when the pack holds the asset, so the scene does not place them.",
        "Limb joints (UpperArm, LowerArm, ForearmTwist, Hand, fingers): -Y runs down the limb to the next joint. Arms: -Z looks to her front. Hand and fingers: -Z looks out of the palm. All other joints rest with the model's axes.", "",
        "| Joint | Rest place in the model |", "|---|---|",
    ]
    for name in ("Head", "Neck", "Chest", "Hips", "LeftShoulder", "LeftUpperArm", "LeftLowerArm", "LeftForearmTwist", "LeftHand", "LeftIndex1", "LeftIndex3"):
        p = rig.REST[rig.SLOT[name]][:3, 3]
        text.append(f"| {name} | ({p[0]:.4f}, {p[1]:.4f}, {p[2]:.4f}) |")
    text += ["", "| Asset | Bone | Offset in the bone's axes (x y z, then the turn's rows) |", "|---|---|---|"]
    for asset, joint, m in WEAR:
        text.append(f"| {asset} | {joint} | {' '.join(f'{v:.4f}' for v in m[:3, 3])}; {' / '.join(' '.join(f'{v:.3f}' for v in row) for row in m[:3, :3])} |")
    text += [
        "", "Sizes to make things against: neck 0.100 wide and 0.102 deep where the choker sits; forearm radius 0.030 near the elbow, 0.024 x 0.019 at the wrist; skull with hair about 0.170 x 0.206 where the crown sits; ear lobe at (+-0.0735, 1.617, -0.018).",
        "Middle of a grip in the hand: `LeftHand * (0.004, -0.072, -0.024)`; a rod in the fist runs along the hand's X. Open palm for floating things: `RightHand * (0, -0.080, -0.12)`.",
        "Star charms hang from the lower edge of the shawl: joints ShawlLeft3 and SwagLeft3, and from both forearms. The queen's script hangs eight of them and swings them.", "",
    ]
    with open(path, "w") as out:
        out.write("\n".join(text))

# Star charms on threads: asset, joint, where the thread is tied in the joint's axes, the thread's length, and how many times
# its made size: as broad as her palm, as in the painting. One hangs under each wrist, the others from the shawl's edge.
HANGING = [
    ("star-charm", "LeftForearmTwist", rig.frame(np.eye(3), (0.012, -0.070, -0.030)), 0.03, 1.55),
    ("star-charm", "RightForearmTwist", rig.frame(np.eye(3), (-0.012, -0.070, -0.030)), 0.03, 1.55),
    ("star-charm", "LeftLowerArm", rig.frame(np.eye(3), (0.040, -0.110, 0.010)), 0.10, 1.35),
    ("star-charm", "RightLowerArm", rig.frame(np.eye(3), (-0.040, -0.110, 0.010)), 0.10, 1.35),
    ("star-charm", "ShawlLeft3", rig.frame(np.eye(3), (0.0, -0.02, 0.05)), 0.04, 1.5),
    ("star-charm", "ShawlRight3", rig.frame(np.eye(3), (0.0, -0.02, 0.05)), 0.04, 1.5),
    ("star-charm", "SwagLeft3", rig.frame(np.eye(3), (0.0, -0.17, 0.0)), 0.04, 1.4),
    ("star-charm", "SwagRight3", rig.frame(np.eye(3), (0.0, -0.17, 0.0)), 0.04, 1.4),
]
