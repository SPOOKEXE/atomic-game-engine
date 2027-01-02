"""Her poses and clips, told in model space (engine axes, metres, she faces +Z) and written to Luau as joint moves."""
import os

import numpy as np

import queen_rig as rig
from queen_luau import LIBRARY, cframe, number
from queen_rig import NAMES, PARENT, REST, SLOT, frame, turn_xyz, unit

LID_SHUT = 35.0  # degrees the upper lid turns from its modelled height to shut
CALM = 11.0  # and to rest half closed
THRONE_AWAY = 0.95  # how far in front of the throne's middle she stands after she rose


def lerp(a, b, t):
    return a + (b - a) * t


class Pose:
    def __init__(self, other=None):
        self.moves = dict(other.moves) if other else {}
        self.seated = other.seated if other else False
        self.tuck = dict(other.tuck) if other else {}  # how far a side lock is laid aside at its end: x and z

    def copy(self):
        return Pose(self)

    def turn(self, name, x=0, y=0, z=0):
        m = self.moves.get(name, np.eye(4)).copy()
        self.moves[name] = m @ frame(turn_xyz(x, y, z), (0, 0, 0))
        return self

    def shift(self, name, x=0, y=0, z=0):
        m = self.moves.get(name, np.eye(4)).copy()
        self.moves[name] = frame(np.eye(3), (x, y, z)) @ m
        return self

    def frames(self):
        return rig.solve(self.moves)

    def put(self, name, turn=None, at=None):
        """Gives a joint a turn, and maybe a place, in model space."""
        k = SLOT[name]
        self.moves.pop(name, None)
        stands = self.frames()[k]
        wanted = stands.copy()
        if turn is not None:
            wanted[:3, :3] = turn
        if at is not None:
            wanted[:3, 3] = at
        self.moves[name] = np.linalg.inv(stands) @ wanted
        return self

    def follow(self, name, other):
        """Moves a joint as if it were stuck to another."""
        m = self.frames()[SLOT[other]] @ np.linalg.inv(REST[SLOT[other]]) @ REST[SLOT[name]]
        return self.put(name, m[:3, :3], m[:3, 3])

    def arm(self, side, wrist, elbow, fingers, palm):
        """Reaches the wrist to a place. `elbow` is the way the elbow points, `fingers` and `palm` where the hand looks."""
        shoulder = self.frames()[SLOT[side + "UpperArm"]][:3, 3]
        wrist = np.asarray(wrist, float)
        way = wrist - shoulder
        long = min(np.linalg.norm(way), (rig.UPPER + rig.LOWER) * 0.997)
        way = unit(way)
        wrist = shoulder + way * long
        along = (rig.UPPER**2 - rig.LOWER**2 + long**2) / (2 * long)
        out = np.asarray(elbow, float)
        out = unit(out - way * (out @ way))
        joint = shoulder + way * along + out * np.sqrt(max(rig.UPPER**2 - along**2, 0))
        upper, fore = unit(joint - shoulder), unit(wrist - joint)
        x = unit(np.cross(fore, upper))  # -Y turned by +X goes toward -Z, the way the elbow closes
        for name, way in ((side + "UpperArm", upper), (side + "LowerArm", fore)):
            y = -way
            self.put(name, np.stack([x, y, np.cross(x, y)], 1))
        y = -unit(fingers)
        z = -np.asarray(palm, float)
        z = unit(z - y * (z @ y))
        self.put(side + "Hand", np.stack([np.cross(y, z), y, z], 1))
        # Half of the wrist's roll goes into the forearm.
        k, f = SLOT[side + "Hand"], SLOT[side + "ForearmTwist"]
        move = self.moves[side + "Hand"][:3, :3]
        rest = rig.LOCAL[k][:3, :3]
        turned = rest @ move @ rest.T  # the hand's move in the forearm's axes
        roll = np.degrees(np.arctan2(turned[0, 2] - turned[2, 0], turned[0, 0] + turned[2, 2]))
        self.moves.pop(side + "ForearmTwist", None)
        return self.turn(side + "ForearmTwist", 0, roll * 0.55, 0)

    def fingers(self, side, curls, spread=0.0, thumb=(0, 0, 0)):
        """Curl of index, middle, ring and little finger, degrees at the root; the other joints follow it."""
        for name, curl, fan in zip(rig.FINGERS, curls, (1, 0.25, -0.5, -1.3)):
            sign = 1 if side == "Left" else -1
            self.turn(f"{side}{name}1", curl, 0, fan * spread * sign)
            self.turn(f"{side}{name}2", curl * 0.9 + 4)
            self.turn(f"{side}{name}3", curl * 0.55 + 2)
        self.turn(side + "Thumb1", *thumb)
        return self

    def lids(self, degrees):
        for side in ("Left", "Right"):
            self.moves["LidUpper" + side] = frame(turn_xyz(degrees, 0, 0), (0, 0, 0))
        return self

    def brows(self, tilt, lift):
        """Tilts both brows, degrees: above 0 the inner ends rise, as in sorrow. `lift` in millimetres."""
        for side, sign in (("Left", 1), ("Right", -1)):
            self.moves["Brow" + side] = frame(turn_xyz(0, 0, -tilt * sign), (0, lift / 1000, 0))
        return self

    def train(self, points, first=3, narrow=(1, 1, 1, 1)):
        """Lays the train's three chains side by side along a line on the floor, (x, z) points from joint `first` on.
        `narrow` draws the sides nearer to the middle, one share a joint."""
        points = np.asarray(points, float)
        far = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(points, axis=0), axis=1))])
        rest = np.array([REST[SLOT[f"TrainMiddle{k}"]][:3, 3] for k in range(first, 7)])
        steps = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(rest, axis=0), axis=1))])
        ahead = 0.25
        for k, s, share in zip(range(first, 7), steps, narrow):
            at = np.array([np.interp(s, far, points[:, i]) for i in range(2)])
            before = np.array([np.interp(max(s - ahead, 0), far, points[:, i]) for i in range(2)])
            after = np.array([np.interp(s + ahead, far, points[:, i]) for i in range(2)])
            if s + ahead > far[-1]:
                after = after + unit(points[-1] - points[-2]) * (s + ahead - far[-1])
            way = unit(after - before)
            yaw = np.degrees(np.arctan2(-way[0], -way[1]))  # rest runs to -Z
            turn = turn_xyz(0, yaw, 0)
            for name in ("Left", "Middle", "Right"):
                r = REST[SLOT[f"Train{name}{k}"]][:3, 3]
                side = turn @ np.array([r[0] * share, 0, 0])
                self.put(f"Train{name}{k}", turn, (at[0] + side[0], r[1], at[1] + side[2]))
        return self


def stand():
    """Weight on her right leg, one hip out, the arms held off the gown with soft wrists."""
    p = Pose()
    p.shift("Hips", -0.012, -0.004, 0).turn("Hips", 0, 5, -2.2)
    p.turn("LeftUpperLeg", -4, 0, 3).turn("LeftLowerLeg", 7).turn("RightUpperLeg", 0, 0, 2.5)
    p.turn("Spine", -2.5, -3, 2.6).turn("Chest", -3.5, -4, 2.2)
    p.turn("LeftShoulder", 0, 0, -3).turn("RightShoulder", 0, 0, 2)
    p.turn("Neck", 3, 3, -1.5).turn("Head", 3.5, 4, 2.0)
    # One forearm lies across her waist, the other arm hangs with a soft wrist.
    p.arm("Left", (0.098, 1.085, 0.200), (0.80, -0.50, -0.30), (-0.86, -0.22, -0.36), (-0.36, 0.0, -0.93))
    p.arm("Right", (-0.335, 0.945, 0.110), (-0.55, -0.1, -0.8), (-0.12, -0.95, 0.30), (0.88, -0.15, -0.15))
    p.fingers("Left", (6, 10, 14, 18), 3, (4, 0, 0)).fingers("Right", (4, 12, 18, 22), 4)
    p.lids(CALM).brows(5, 0.4)
    return p


# Where the train lies before the throne, from the throne's middle: clear of its arm and the crystals beside it. She rises
# and steps forward along it, so it stays where it is.
LAID = [(0.10, 0.36), (0.22, 0.66), (0.50, 0.92), (0.88, 1.22), (1.16, 1.66), (1.26, 2.20)]
NARROW = (0.40, 0.66, 0.92, 1)


def laid_at(away, start):
    """The train's line for a pose that stands `away` before the throne: from `start`, then on along the line."""
    return [start] + [(x, z - away) for x, z in LAID if z - away > start[1] + 0.12]


STRAIGHT = [(0, -0.42), (0, -0.9), (0, -1.45), (0, -2.0), (0, -2.6)]


def sit():
    """On the throne: hips deep, knees together and turned to her left, one arm along the rest, a hand in her lap."""
    p = Pose()
    p.seated = True
    p.shift("Hips", 0, -0.268, -0.045).turn("Hips", -4, 0, 0)
    p.turn("Spine", 3, 0, -1.5).turn("Chest", 0.5, 2, -2.5)
    p.turn("LeftShoulder", 0, 0, -1).turn("RightShoulder", 0, 0, -3)
    # Her head leans to one side, a little bowed.
    p.turn("Neck", 3, 4, 4).turn("Head", 5, 6, 7.0)
    for side, sign in (("Left", 1), ("Right", -1)):
        p.turn(side + "UpperLeg", -72, 0, 0)
        p.turn(side + "UpperLeg", 0, 0, 5 - sign * 1.5)
        k = p.frames()[SLOT[side + "LowerLeg"]]
        p.put(side + "LowerLeg", turn_xyz(3, 6, 5), (k[0, 3], k[1, 3] + 0.030, k[2, 3]))
        p.put(side + "Foot", turn_xyz(8, 6, 0))
    p.arm("Right", (-0.425, 0.775, 0.160), (-0.75, 0.25, -0.6), (-0.10, -0.16, 1.0), (0.05, -1, -0.15))
    p.arm("Left", (0.150, 0.735, 0.215), (0.8, -0.2, -0.45), (-0.62, -0.22, 0.60), (-0.10, -1, -0.1))
    p.fingers("Right", (12, 16, 18, 20), 5, (0, 0, 0)).fingers("Left", (4, 9, 13, 15), 3)
    p.lids(CALM + 4).brows(8, 0.8)
    # The back of the skirt goes under her thighs and behind her calves, the train out over the step to her left.
    for name in ("Left", "Middle", "Right"):
        side = "Left" if name == "Left" else "Right"
        p.follow(f"Train{name}1", side + "UpperLeg")
        p.follow(f"Train{name}2", side + "LowerLeg")
    p.train(LAID, narrow=NARROW)
    # Her hair goes behind her elbow as one sheaf, over the arm of the throne, and falls straight down close to its side.
    return bundle(p, [(-0.030, 1.14, -0.175), (-0.205, 0.950, -0.190), (-0.455, 0.805, -0.150), (-0.772, 0.780, -0.070), (-0.868, 0.485, -0.030), (-0.875, 0.165, 0.020)])


def bundle(p, line):
    """Her long hair as one sheaf along `line`, from its second joint on. A quarter turn sends its sweep forward."""
    turned, spread = (15, 40, 65, 85, 90, 90), (0.10, 0.080, 0.065, 0.070, 0.110, 0.110)
    for name, share in (("HairLeft", 1), ("HairMiddle", 0), ("HairRight", -1)):
        points = [np.array(q) + share * w * turn_xyz(0, a, 0)[:, 0] for q, a, w in zip(line, turned, spread)]
        laid(p, name, points, (0, *turned[:5]))
    return p


def laid(p, name, points, yaws=None):
    """Puts a chain's joints on places, each turned as the line between them turns from where it hangs. `yaws` first turns
    each joint about the vertical, degrees. One point more than there are joints is where the last one looks."""
    count = sum(1 for n in NAMES if n.startswith(name) and n[len(name):].isdigit())
    head = p.frames()[SLOT[f"{name}1"]][:3, 3]
    line = [head] + [np.asarray(q, float) for q in points]
    if len(line) == count:
        line.append(line[-1] * 2 - line[-2])
    for k in range(1, count + 1):
        rest = REST[SLOT[f"{name}{min(k + 1, count)}"]][:3, 3] - REST[SLOT[f"{name}{min(k, count - 1)}"]][:3, 3]
        yaw = turn_xyz(0, yaws[k - 1] if yaws else 0, 0)
        turn = between(yaw @ rest, line[k] - line[k - 1]) @ yaw
        if k == 1:
            turn = p.frames()[SLOT[f"{name}1"]][:3, :3]
        p.put(f"{name}{k}", turn, line[k - 1])


def fall(p):
    """Lets the long hair hang from the head's place instead of its tilt, and keeps it as far behind her as it is at rest."""
    frames = p.frames()
    core = lambda f, y: np.interp(y, [f("Hips")[1], f("Neck")[1]], [f("Hips")[2], f("Neck")[2]])
    rest_at, now_at = lambda n: REST[SLOT[n]][:3, 3], lambda n: frames[SLOT[n]][:3, 3]
    for name in ("HairLeft", "HairMiddle", "HairRight"):
        count = sum(1 for n in NAMES if n.startswith(name))
        rest = np.array([rest_at(f"{name}{k}") for k in range(1, count + 1)])
        points = now_at(f"{name}1") + rest - rest[0]
        for k in range(1, count):
            y = points[k][1]
            points[k][2] = min(points[k][2], core(now_at, y) + rest[k][2] - core(rest_at, rest[k][1]))
        laid(p, name, points[1:])
    return p


def locks(p):
    """Lets the side locks hang from the head's place too, before her breast and never in it."""
    frames = p.frames()
    core = lambda f, y: np.interp(y, [f("Hips")[1], f("Neck")[1]], [f("Hips")[2], f("Neck")[2]])
    rest_at, now_at = lambda n: REST[SLOT[n]][:3, 3], lambda n: frames[SLOT[n]][:3, 3]
    chest = frames[SLOT["Chest"]][:3, :3]
    yaw = turn_xyz(0, np.degrees(np.arctan2(chest[0, 2], chest[2, 2])), 0)
    for name in ("LockLeft", "LockRight"):
        rest = np.array([rest_at(f"{name}{k}") for k in range(1, 6)])
        points = now_at(f"{name}1") + (rest - rest[0]) @ yaw.T
        aside = p.tuck.get(name[4:], (0, 0))
        for k in range(1, 5):
            y = points[k][1]
            points[k] += np.array([aside[0], 0, aside[1]]) * min(k / 2, 1)
            points[k][2] = max(points[k][2], core(now_at, y) + rest[k][2] - core(rest_at, rest[k][1]))
        laid(p, name, points[1:])
    return p


def drape(p):
    """Hangs the shawl for the pose: a swag behind her from forearm to forearm, and an end falling off each arm."""
    frames = p.frames()
    ties = {}
    for side in ("Left", "Right"):
        arm = frames[SLOT[side + "LowerArm"]]
        ties[side] = (arm @ [0, -rig.SHAWL_AT, 0, 1])[:3]
    chest = frames[SLOT["Chest"]]
    behind = -unit(chest[:3, 2] * [1, 0, 1])
    # A rope that falls, held at both arms and kept off her back.
    count = 41
    a, b = ties["Left"], ties["Right"]
    rope = a + (b - a) * np.linspace(0, 1, count)[:, None] + behind * (0.30 * np.sin(np.linspace(0, np.pi, count)))[:, None]
    long = max(1.06, np.linalg.norm(b - a) * 1.12) / (count - 1)
    hips, neck = frames[SLOT["Hips"]][:3, 3], frames[SLOT["Neck"]][:3, 3]
    for _ in range(900):
        rope[1:-1] += np.array([0, -0.0006, 0])
        for _ in range(4):
            gap = np.diff(rope, axis=0)
            far = np.linalg.norm(gap, axis=1, keepdims=True)
            fix = gap * np.maximum(1 - long / far, 0) * 0.5
            rope[:-1] += fix
            rope[1:] -= fix
            rope[0], rope[-1] = a, b
        # She is about an ellipse from above: 0.18 wide and 0.15 deep, wider by the hips.
        t = np.clip((rope[:, 1] - hips[1]) / (neck[1] - hips[1]), -0.6, 1)
        core = hips + (neck - hips) * t[:, None]
        off = rope - core
        flat = np.sqrt((off[:, 0] / 0.185) ** 2 + ((off[:, 2]) / 0.165) ** 2)
        inside = (flat < 1) & (np.arange(count) > 0) & (np.arange(count) < count - 1)
        rope[inside] += off[inside] * [1, 0, 1] * (1 / np.maximum(flat[inside], 0.2) - 1)[:, None]
        wrong = ((rope - core) @ behind < 0.02) & (np.abs(off[:, 0]) < 0.17)
        rope[wrong] += behind * 0.01
    at = lambda s: np.array([np.interp(s, np.linspace(0, 1, count), rope[:, i]) for i in range(3)])
    line = [at(s) for s in (0, 0.143, 0.286, 0.429, 0.571, 0.714, 0.857, 1.0)]
    for side, points in (("Left", line[:5]), ("Right", line[::-1][:5])):
        for k in range(1, 5):
            rest = REST[SLOT[f"Swag{side}{min(k + 1, 4)}"]][:3, 3] - REST[SLOT[f"Swag{side}{min(k, 3)}"]][:3, 3]
            p.put(f"Swag{side}{k}", between(rest * [1, 0.25, 1], (points[k] - points[k - 1]) * [1, 0.25, 1]), points[k - 1])
    for side, sign in (("Left", 1), ("Right", -1)):
        out = unit((ties[side] - chest[:3, 3]) * [1, 0, 1])
        points, here = [ties[side]], ties[side].copy()
        for k in range(4):
            here = here + unit(np.array([0, -1, 0]) + out * (0.16 + 0.03 * k) + behind * 0.10) * 0.205
            here[1] = max(here[1], 0.03)
            points.append(here.copy())
        points.append(points[-1] * 2 - points[-2])
        for k in range(1, 6):
            rest = REST[SLOT[f"Shawl{side}{min(k + 1, 5)}"]][:3, 3] - REST[SLOT[f"Shawl{side}{min(k, 4)}"]][:3, 3]
            p.put(f"Shawl{side}{k}", between(rest, points[k] - points[k - 1]), points[k - 1])
    return p


def between(a, b):
    """The shortest turn from one way to another."""
    a, b = unit(a), unit(b)
    v, c = np.cross(a, b), a @ b
    if c < -0.9999:
        return turn_xyz(180, 0, 0)
    m = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + m + m @ m / (1 + c)


class Clip:
    def __init__(self, keys, loops=False, after=None, travel=0.0):
        self.times = [t for t, _ in keys]
        self.poses = [p for _, p in keys]
        self.loops, self.after, self.travel = loops, after, travel
        self.length = self.times[-1]
        self.tracks = {}  # joints with keys of their own: name to a list of moves, `FINE` seconds apart

    def at(self, seconds):
        """The pose as the Luau side draws it at a time, but for the joints with keys of their own."""
        out = Pose()
        for name in {n for p in self.poses for n in p.moves}:
            k, t = self.between(seconds - delay(name))
            out.moves[name] = blend(self.poses[k], self.poses[k + 1], t, (name,)).moves[name]
        return out

    def between(self, seconds):
        """The key before a time, and the eased way from it to the next, 0 to 1."""
        k = int(np.clip(np.searchsorted(self.times, seconds, "right") - 1, 0, len(self.times) - 2))
        t = np.clip((seconds - self.times[k]) / (self.times[k + 1] - self.times[k]), 0, 1)
        return k, t * t * (3 - 2 * t)


FINE = 0.1  # seconds between the keys of the long hair
TRAIL = 0.09  # how much later each joint of it moves than the one above


def swept(clip):
    """The long hair between the keys of a clip. Joints that turn each in its parent's axes swing the whole sheaf out like a
    stick, so here each stretch turns in the room: what lies below goes on hanging until its own time comes."""
    chains = [[n for n in NAMES if n.startswith(side) and n[len(side):].isdigit()] for side in ("HairLeft", "HairMiddle", "HairRight")]
    keys = [p.frames() for p in clip.poses]
    tracks = {name: [] for chain in chains for name in chain[1:]}
    for seconds in np.arange(0, clip.length + FINE / 2, FINE):
        p = clip.at(seconds)
        for chain in chains:
            place = p.frames()[SLOT[chain[0]]][:3, 3]
            for k, name in enumerate(chain[1:], 1):
                # The ends come later, but they too begin and end with the clip.
                key, t = clip.between(seconds - TRAIL * k * np.sin(np.pi * min(seconds / clip.length, 1)))
                (a, b), (c, d) = [[keys[i][SLOT[n]] for n in (chain[k - 1], name)] for i in (key, key + 1)]
                one, two = b[:3, 3] - a[:3, 3], d[:3, 3] - c[:3, 3]
                way = unit(lerp(unit(one), unit(two), t)) * lerp(np.linalg.norm(one), np.linalg.norm(two), t)
                place = place + way
                p.put(name, turned(b[:3, :3], d[:3, :3], t), place)
                tracks[name].append(p.moves[name])
    return tracks


DELAY = {"Spine": 0.03, "Chest": 0.06, "Neck": 0.08, "Head": 0.11, "Shoulder": 0.05, "UpperArm": 0.07, "LowerArm": 0.12, "ForearmTwist": 0.14, "Hand": 0.18}


def delay(name):
    for key, late in DELAY.items():
        if name.endswith(key):
            return late
    if any(f in name for f in (*rig.FINGERS, "Thumb")):
        return 0.24
    return 0.0


def clips():
    seated, still = sit(), stand().train(laid_at(THRONE_AWAY, (0.03, -0.28)), narrow=NARROW)
    # Sitting and standing are held poses that drift: the breath and the sway come from the Luau side.
    rest = seated.copy().turn("Head", -1.5, -6, -1).turn("Neck", 0, -3, 0).turn("Chest", 0, -1, 0.6)
    drift = still.copy().turn("Hips", 0, 0, 0.8).turn("Chest", 0, 1.5, -0.8).turn("Head", 0, -6, -2.5)
    out = {
        "Sit": Clip([(0, seated), (5, rest), (11, seated)], loops=True),
        "Stand": Clip([(0, still), (4.5, drift), (10, still)], loops=True),
    }

    # Rise: she gathers herself, leans over her feet, then grows tall and glides clear of the throne.
    lean = seated.copy()
    lean.shift("Hips", 0, 0.012, 0.06).turn("Hips", 14).turn("Spine", 6).turn("Chest", 5).turn("Neck", -9, -2).turn("Head", -10, -4, -2)
    bundle(lean, [(-0.030, 1.16, -0.020), (-0.200, 0.965, -0.070), (-0.450, 0.825, -0.050), (-0.772, 0.798, 0.030), (-0.868, 0.500, 0.065), (-0.875, 0.180, 0.110)])
    half = stand()
    half.shift("Hips", 0, -0.125, 0.02).turn("Hips", 17).turn("Spine", 5).turn("Chest", 2).turn("Neck", -6).turn("Head", -7)
    for side in ("Left", "Right"):
        half.turn(side + "UpperLeg", -48).turn(side + "LowerLeg", 50)
    half.arm("Right", (-0.40, 0.86, 0.12), (-0.7, 0.1, -0.7), (-0.35, -0.5, 0.8), (0.1, -1, 0)).arm("Left", (0.38, 0.88, 0.14), (0.7, 0.1, -0.7), (0.35, -0.5, 0.8), (-0.1, -1, 0))
    half.shift("Root", 0, 0, 0.42)
    half.train(laid_at(0, (0.07, 0.46)), narrow=NARROW)  # her root has moved already, so this is from the throne's middle
    # The sheaf slides forward along the arm of the throne with her.
    bundle(half, [(-0.040, 1.24, 0.290), (-0.190, 1.050, 0.230), (-0.430, 0.900, 0.260), (-0.750, 0.820, 0.320), (-0.862, 0.535, 0.355), (-0.870, 0.215, 0.395)])
    half.seated = True
    tall = still.copy().turn("Chest", -3).turn("Head", -4).shift("Hips", 0, 0.006, 0).shift("Root", 0, 0, THRONE_AWAY * 0.93)
    there = still.copy().shift("Root", 0, 0, THRONE_AWAY)
    out["Rise"] = Clip([(0, seated), (0.75, lean), (1.6, half), (2.7, tall), (3.4, there)], after="Stand", travel=THRONE_AWAY)
    # Settle: the way back. She sinks as her hair comes round over the arm of the throne.
    out["Settle"] = Clip([(0, there), (1.35, half), (2.05, lean), (2.8, seated)], after="Sit")

    # Cast: both arms draw in low, sweep up and out, the right palm opens over her head; she holds it, then lets it sink.
    gather = still.copy().turn("Spine", 5, 8, 0).turn("Chest", 6, 7, 0).turn("Head", 6, -4, 0)
    gather.arm("Right", (-0.080, 1.060, 0.255), (-0.9, -0.3, -0.2), (0.55, 0.20, 0.55), (0.0, 0.8, -0.5)).arm("Left", (0.160, 0.990, 0.235), (0.9, -0.2, -0.3), (-0.55, 0.05, 0.60), (0.0, 0.9, -0.3))
    gather.lids(18).brows(-3, -1)
    sweep = still.copy().turn("Spine", -3, -5, 0).turn("Chest", -5, -6, 1).turn("Head", 3, 2, 0)
    sweep.arm("Right", (-0.480, 1.450, 0.260), (-0.4, -0.9, -0.1), (-0.65, 0.35, 0.60), (0.2, 0.3, 0.9)).arm("Left", (0.500, 1.180, 0.200), (0.3, -0.9, -0.2), (0.80, -0.10, 0.45), (-0.1, 0.9, 0.35))
    sweep.fingers("Right", (-8, -6, -2, 0), 8, (-12, 0, 0)).lids(4).brows(-13, -3.0)
    high = still.copy().turn("Spine", -5, -8, 1).turn("Chest", -7, -8, 2).turn("Neck", 2, 3, 1).turn("Head", 7, 7, -1).turn("RightShoulder", 0, 0, -8).turn("LeftShoulder", 0, 0, 5)
    high.arm("Right", (-0.500, 1.735, 0.210), (-0.75, -0.65, 0.0), (-0.38, 0.88, 0.28), (0.15, 0.10, 0.95)).arm("Left", (0.560, 1.300, 0.140), (0.2, -0.9, -0.2), (0.86, 0.30, 0.35), (0.0, 0.85, 0.45))
    high.fingers("Right", (-12, -12, -10, -8), 11, (-16, 0, 0)).lids(1).brows(-17, -4.0)
    # The lock on the side of the raised arm lies before her breast, so the shoulder is seen.
    high.tuck = {"Right": (0.090, 0.03)}
    hold = high.copy().turn("Chest", -1.5, -1, 0).turn("RightUpperArm", 3)
    out["Cast"] = Clip([(0, still), (0.7, gather), (1.15, sweep), (1.5, high), (3.2, hold), (4.6, still)], after="Stand")

    # Beckon: the left hand floats forward, palm up, and the fingers fold one after another.
    offer = still.copy().turn("Chest", 1, -5, 0).turn("Head", 2, 2, 4)
    offer.arm("Left", (0.270, 1.190, 0.330), (0.6, -0.8, -0.2), (0.10, 0.08, 1.0), (-0.12, 1, 0.05)).fingers("Left", (-9, -5, -2, 0), 6, (-8, 0, 0))
    fold = offer.copy()
    for finger, curl in (("Index", 26), ("Middle", 38), ("Ring", 46), ("Little", 50)):
        fold.turn(f"Left{finger}1", curl).turn(f"Left{finger}2", curl * 0.8).turn(f"Left{finger}3", curl * 0.4)
    fold.turn("LeftHand", 16)
    out["Beckon"] = Clip([(0, still), (0.9, offer), (1.25, offer), (1.7, fold), (2.1, offer), (2.55, fold), (3.0, offer), (4.0, still)], after="Stand")

    # Walk: a glide. The gown hides the steps; hips turn and dip a little, the arms trail, the train runs straight behind.
    def pace(sign):
        p = stand().turn("Hips", 2, -5 + sign * 4, 2.2 - sign * 1.6).shift("Hips", 0.012 + sign * 0.008, 0, 0)
        p.turn("LeftUpperLeg", 4 - sign * 13).turn("LeftLowerLeg", 4 + 5 * (sign < 0)).turn("RightUpperLeg", sign * 13).turn("RightLowerLeg", 6 * (sign > 0))
        p.turn("Spine", 1, -sign * 2, sign * 1.2).turn("Chest", 1, -sign * 3.5, sign * 1.0).turn("Head", 0, -4 + sign * 1.5, -2)
        p.arm("Left", (0.345, 0.950, 0.060 - sign * 0.045), (0.5, 0, -0.85), (0.20, -0.95, 0.16), (-0.88, -0.15, 0)).arm("Right", (-0.340, 0.945, 0.060 + sign * 0.045), (-0.5, 0, -0.85), (-0.18, -0.95, 0.16), (0.88, -0.15, 0))
        return p.train(STRAIGHT)

    def passing(sign):
        a, b = pace(1), pace(-1)
        p = blend(a, b, 0.5)
        return p.shift("Hips", sign * 0.006, 0.012, 0)

    one, two = pace(1), pace(-1)
    out["Walk"] = Clip([(0, one), (0.55, passing(-1)), (1.1, two), (1.65, passing(1)), (2.2, one)], loops=True)
    for clip in out.values():
        done = {}
        for p in clip.poses:
            if id(p) not in done:
                done[id(p)] = drape(locks(p if p.seated else fall(p)))
        clip.poses = [done[id(p)] for p in clip.poses]
    for name in ("Rise", "Settle"):
        out[name].tracks = swept(out[name])
    return out


def quaternion(m):
    w = np.sqrt(max(0, 1 + m[0, 0] + m[1, 1] + m[2, 2])) / 2
    x = np.sqrt(max(0, 1 + m[0, 0] - m[1, 1] - m[2, 2])) / 2
    y = np.sqrt(max(0, 1 - m[0, 0] + m[1, 1] - m[2, 2])) / 2
    z = np.sqrt(max(0, 1 - m[0, 0] - m[1, 1] + m[2, 2])) / 2
    q = np.array([np.copysign(x, m[2, 1] - m[1, 2]), np.copysign(y, m[0, 2] - m[2, 0]), np.copysign(z, m[1, 0] - m[0, 1]), w])
    return q / np.linalg.norm(q)


def matrix(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)], [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)], [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def turned(m, n, t):
    """The turn between two turns."""
    p, q = quaternion(m), quaternion(n)
    r = lerp(p, q if p @ q > 0 else -q, t)
    return matrix(r / np.linalg.norm(r))


def blend(a, b, t, names=None):
    out = Pose()
    for name in names or {**a.moves, **b.moves}:
        m, n = a.moves.get(name, np.eye(4)), b.moves.get(name, np.eye(4))
        out.moves[name] = frame(turned(m[:3, :3], n[:3, :3], t), lerp(m[:3, 3], n[:3, 3], t))
    return out


def write():
    lines = [
        "--!strict", "-- Made by builtin_demos/IceThrone/source/queen/queen_clips.py. Do not edit.", "--",
        "-- A clip holds the moves of its joints at a few keys. A move stands in the joint's own rest axes: `rest * move`.", "-- A track with `Every` has keys of its own, so many seconds apart.", "",
        "export type Track = { Delay: number, Every: number?, Values: { CFrame } }",
        "export type Clip = { Length: number, Loops: boolean, Keys: { number }, Joints: { [number]: Track }, Next: string?, Travel: number }", "",
        "local Clips = {}", "", f"Clips.LidShut = {number(LID_SHUT)}", "", "local f = CFrame.new", "", "Clips.List = {",
    ]
    for name, clip in clips().items():
        after = f'"{clip.after}"' if clip.after else "nil"
        lines.append(f"\t{name} = {{")
        lines.append(f"\t\tLength = {number(clip.length)}, Loops = {str(clip.loops).lower()}, Next = {after}, Travel = {number(clip.travel)},")
        lines.append(f"\t\tKeys = {{ {', '.join(number(t) for t in clip.times)} }},")
        lines.append("\t\tJoints = {")
        moved = [n for n in NAMES if any(not np.allclose(p.moves.get(n, np.eye(4)), np.eye(4), atol=1e-5) for p in clip.poses)]
        for joint in moved:
            values = []
            own = clip.tracks.get(joint)
            for m in own or [p.moves.get(joint, np.eye(4)) for p in clip.poses]:
                q = quaternion(m[:3, :3])
                values.append("f(" + ", ".join(number(round(v, 4)) for v in (*m[:3, 3], *q)) + ")")
            lines.append(f"\t\t\t[{SLOT[joint] + 1}] = {{ Delay = {number(delay(joint))}, {f'Every = {number(FINE)}, ' if own else ''}Values = {{ {', '.join(values)} }} }}, -- {joint}")
        lines += ["\t\t},", "\t},"]
    lines += ["} :: { [string]: Clip }", "", "return Clips", ""]
    with open(os.path.join(LIBRARY, "Clips.luau"), "w") as out:
        out.write("\n".join(lines))


def write_wear():
    from queen_wear import HANGING, WEAR

    lines = ["--!strict", "-- Made by builtin_demos/IceThrone/source/queen/queen_wear.py. Do not edit.", "--", "-- What she wears of the regalia: frames in the joint's axes, metres at scale 1.", "", "local Wear = {}", "",
             "Wear.Fixed = {"]
    lines += [f'\t{{ Asset = "queen/{a}", Bone = "{j}", Offset = {cframe(m)} }},' for a, j, m in WEAR]
    lines += ["}", "", "-- These swing on a thread of `Length`, `Size` times as large as they were made.", "Wear.Hanging = {"]
    lines += [f'\t{{ Asset = "queen/{a}", Bone = "{j}", Offset = {cframe(m)}, Length = {number(length)}, Size = {number(size)} }},' for a, j, m, length, size in HANGING]
    lines += ["}", "", "return Wear", ""]
    with open(os.path.join(LIBRARY, "Wear.luau"), "w") as out:
        out.write("\n".join(lines))


if __name__ == "__main__":
    write()
    write_wear()
