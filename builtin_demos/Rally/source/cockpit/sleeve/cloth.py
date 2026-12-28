"""A sleeve of the overall: a tube of cloth cut straight, bent with the elbow and left to fall into folds.

    blender.sh cloth.py right|left <sleeve.npz> [name=value ...]      (builtin_demos/shared/tools; Blender without a window)
    uv run tex.py ...                                      pictures, baked light and the two .glb files

Metres in the upper arm's own frame, as Driver.luau has it: the shoulder at 0, the arm down -Z, the elbow's hinge along X, the
inside of the bend up. The cloth is cut a little longer than the arm and wider than it, so it lies on top of the arm, hangs
below it and creases at the elbow and the wrist. The mesh stays a grid, which is its place in the pictures too: round the
arm by down the arm. The left one is made as a right one too, from another cut, and mirrored at the end.
"""

import sys
import time

import bpy
import numpy as np

args = sys.argv[sys.argv.index("--") + 1 :]
# What the two are cut and hung with: how much too long, how stiff, and where the folds start.
CUTS = {
    "right": dict(seed=5, slack=0.17, bend=2800, frames=80),
    "left": dict(seed=8, slack=0.15, bend=2400, frames=70),
}
given = CUTS[args[0]] | dict(a.split("=") for a in args[2:])


def value(name, default):
    return float(given.get(name, default))


UPPER, FORE, BEND = 0.285, 0.262, np.radians(75)
START, END = -0.078, UPPER + FORE - 0.044  # it ends within the gauntlet
AROUND, ALONG = 64, 132
SCALE = 10.0  # the solver keeps better to things of its own size


def soft(a, b, x):
    x = np.clip((x - a) / (b - a), 0, 1)
    return x * x * (3 - 2 * x)


def bent(x, y, down, bend, turn):
    """A place `down` a straight arm, after the elbow has bent over a length of `turn`."""
    t = np.clip((down - UPPER) / turn + 0.5, 0, 1)
    angle = bend * t
    # The middle line is an arc round the elbow and straight beyond.
    arc = turn / bend if bend > 0 else 0
    first = UPPER - turn / 2
    back = np.maximum(down - UPPER - turn / 2, 0)
    if bend > 0:
        z = np.minimum(down, first) + arc * np.sin(angle) + back * np.cos(bend)
        h = arc * (1 - np.cos(angle)) + back * np.sin(bend)
    else:
        z, h = down, 0 * down
    return np.stack([x, h + y * np.cos(angle), -(z - y * np.sin(angle))], -1)


def tube(radius, bend, turn, around, downs):
    a = np.arange(around) / around * 2 * np.pi
    d, a = np.meshgrid(downs, a, indexing="ij")
    r = radius(d)
    v = bent(r * np.cos(a), r * np.sin(a), d, bend, turn).reshape(-1, 3)
    n = len(downs)
    i, j = np.meshgrid(np.arange(n - 1), np.arange(around), indexing="ij")
    k = (j + 1) % around
    f = np.stack([i * around + j, (i + 1) * around + j, (i + 1) * around + k, i * around + k], -1).reshape(-1, 4)
    return v, f


def arm(d):
    """The arm in it: thinner than the sleeve by up to two fingers, so that the cloth has room to hang."""
    thin = value("thin", 0.014) * soft(START + 0.03, START + 0.10, d) * soft(END + 0.01, END - 0.05, d)
    return sleeve(d) - 0.005 - thin - 0.004 * np.exp(-(((d - UPPER) / 0.06) ** 2))


def sleeve(d):
    """How the cloth is cut: wide at the shoulder, and narrow enough at the wrist for the gauntlet's hem to stand over it, as
    seen from behind the elbow too."""
    hem = UPPER + FORE - 0.068
    wide = (
        0.071 - 0.012 * soft(0.0, 0.22, d) - 0.013 * soft(UPPER, hem - 0.020, d) - 0.012 * soft(hem - 0.012, hem + 0.014, d)
    )
    # The upper end closes inside the shoulder.
    return wide * (0.45 + 0.55 * np.sqrt(np.clip((d - START) / 0.10, 0, 1)))


bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def thing(name, v, f):
    m = bpy.data.meshes.new(name)
    m.from_pydata((v * SCALE).tolist(), [], f.tolist())
    m.update()
    o = bpy.data.objects.new(name, m)
    scene.collection.objects.link(o)
    return o


v, f = tube(lambda d: arm(d), BEND, 0.05, 32, np.linspace(START - 0.03, UPPER + FORE, 90))
solid = thing("arm", v, f)
solid.modifiers.new("c", "COLLISION")
solid.collision.thickness_outer = 0.02
solid.collision.cloth_friction = value("friction", 8)
solid.collision.damping = 0.6

downs = np.linspace(START, END, ALONG)
v, f = tube(sleeve, BEND, value("turn", 0.10), AROUND, downs)
# Longer than the arm all along, and most where it creases: at the elbow and behind the gauntlet.
more = value("slack", 0) * (
    0.35 + np.exp(-(((downs - UPPER) / 0.07) ** 2)) + np.exp(-(((downs - END + 0.06) / 0.04) ** 2))
)
longer = START + np.concatenate([[0], np.cumsum(np.diff(downs) * (1 + (more[1:] + more[:-1]) / 2))])
flat, _ = tube(sleeve, 0, 1, AROUND, downs)
flat[:, 2] = -np.repeat(longer, AROUND)
# A cut that is not quite round lets the folds start somewhere.
rng = np.random.default_rng(int(value("seed", 0)))
a = np.tile(np.arange(AROUND) / AROUND * 2 * np.pi, ALONG)
d = np.repeat(downs, AROUND)
wave = sum(np.sin(a * k + d * w + rng.random() * 6.28) for k, w in ((2, 25), (3, -38), (1, 52), (2, -61))) * 0.0012
centre = bent(0 * d, 0 * d, d, BEND, value("turn", 0.10))
out = (v - centre) / np.linalg.norm(v - centre, axis=1, keepdims=True)
v = v + out * (wave * soft(START, START + 0.06, d) * soft(END, END - 0.04, d))[:, None]
cloth = thing("sleeve", v, f)
cloth.shape_key_add(name="Basis")
key = cloth.shape_key_add(name="cut")
key.data.foreach_set("co", (flat * SCALE).ravel())
key.value = 0
pins = cloth.vertex_groups.new(name="pin")
hold = np.maximum(soft(START + 0.07, START + 0.01, d), soft(END - 0.040, END - 0.020, d))
for q in range(1, 6):
    i = np.nonzero(np.round(hold * 5) == q)[0]
    if len(i):
        pins.add(i.tolist(), q / 5, "REPLACE")
c = cloth.modifiers.new("cloth", "CLOTH")
s = c.settings
s.quality = 8
s.mass = 0.02
s.rest_shape_key = key
s.vertex_group_mass = "pin"
s.pin_stiffness = 5
s.tension_stiffness = s.compression_stiffness = value("tension", 40)
s.shear_stiffness = value("shear", 15)
s.bending_stiffness = value("bend", 0)
s.bending_damping = 1
s.tension_damping = s.compression_damping = 10
s.air_damping = 3
s.shrink_min = value("shrink", 0)
s.use_pressure = True
s.uniform_pressure_force = value("press", 0)
c.collision_settings.collision_quality = 3
c.collision_settings.distance_min = 0.006
c.collision_settings.use_self_collision = True
c.collision_settings.self_distance_min = 0.02
c.collision_settings.self_friction = 5
# Straight down in the car, as the right arm lies with the hands at the wheel.
scene.gravity = tuple(np.array([-0.53, -0.63, -0.56]) * 9.8 * value("gravity", 1))
frames = int(value("frames", 0))
c.point_cache.frame_start, c.point_cache.frame_end = 1, frames
scene.frame_end = frames
began = time.time()
for frame in range(1, frames + 1):
    scene.frame_set(frame)
e = cloth.evaluated_get(bpy.context.evaluated_depsgraph_get())
m = e.to_mesh()
w = np.empty(len(m.vertices) * 3, "f4")
m.vertices.foreach_get("co", w)
w = w.reshape(-1, 3).astype(float) / SCALE
moved = np.linalg.norm(w - v, axis=1) * 1000
print("SIM", round(time.time() - began, 1), "s, moved mm", np.percentile(moved, [50, 90, 99, 100]).round(1))
np.savez(args[1], v=w.reshape(ALONG, AROUND, 3), down=downs)
