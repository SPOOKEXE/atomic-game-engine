"""Draws canvas tight over the hand of shape.py and closes it on the rim. Blender without a window; see shape.py."""

import bpy
import sys
import time
import numpy as np

A = sys.argv[sys.argv.index("--") + 1 :]
src, dst = A[0], A[1]
O = dict(a.split("=") for a in A[2:])
o = lambda k, d: float(O.get(k, d))
# The solver keeps better to shapes of its own size, so all is ten times as large in there.
S = 10.0
z = np.load(src)
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene


def obj(name, v, f):
    m = bpy.data.meshes.new(name)
    m.from_pydata((v * S).tolist(), [], f.tolist())
    m.update()
    b = bpy.data.objects.new(name, m)
    sc.collection.objects.link(b)
    return b


def solid(b, out, fr):
    b.modifiers.new("c", "COLLISION")
    b.collision.thickness_outer = out
    b.collision.cloth_friction = fr
    b.collision.damping = 0.6


solid(obj("hand", z["hv"], z["hf"]), o("hand", 0.012), o("fr", 12))
RIM = 0.0158
t = np.linspace(0, 2 * np.pi, 25)[:-1]
y = np.linspace(-0.14, 0.14, 41)
r = 0.165
v = np.array(
    [
        [(r + RIM * np.cos(a)) * np.cos(b / r) - r, (r + RIM * np.cos(a)) * np.sin(b / r), RIM * np.sin(a)]
        for b in y
        for a in t
    ]
)
f = np.array(
    [
        [i * 24 + j, i * 24 + (j + 1) % 24, (i + 1) * 24 + (j + 1) % 24, (i + 1) * 24 + j]
        for i in range(40)
        for j in range(24)
    ]
)
solid(obj("rim", v, f), 0.004, 20)
g = obj("glove", z["v"], z["f"])
vg = g.vertex_groups.new(name="pin")
p = z["v"]
R = np.hypot(p[:, 0], p[:, 2])
W = np.array([0.033, -0.031, 0.072])
ARM = np.array([0.375, -0.783, 0.496])
ARM /= np.linalg.norm(ARM)
down = (p - W) @ ARM
w = np.clip((RIM + 0.0040 - R) / 0.0025, 0, 1) * (down < 0.02)
w = np.maximum(w, o("hem", 1) * np.clip((down - 0.100) / 0.024, 0, 1))
for q in range(1, 6):
    i = np.nonzero(np.round(w * 5) == q)[0]
    if len(i):
        vg.add(i.tolist(), q / 5, "REPLACE")
c = g.modifiers.new("cloth", "CLOTH")
s = c.settings
s.quality = int(o("q", 8))
s.mass = o("mass", 0.02)
s.vertex_group_mass = "pin"
s.pin_stiffness = 5
s.tension_stiffness = o("ten", 40)
s.compression_stiffness = o("ten", 40)
s.shear_stiffness = o("she", 15)
s.bending_stiffness = o("bend", 400)
s.bending_damping = 1
s.tension_damping = 10
s.compression_damping = 10
s.air_damping = 3
s.shrink_min = o("shrink", -0.03)
s.use_pressure = True
s.uniform_pressure_force = o("press", -0.10)
c.collision_settings.collision_quality = 3
c.collision_settings.distance_min = 0.006
c.collision_settings.use_self_collision = o("self", 1) > 0
c.collision_settings.self_distance_min = 0.008
c.collision_settings.self_friction = 5
sc.gravity = (0, 0, 0)
N = int(o("n", 50))
c.point_cache.frame_start = 1
c.point_cache.frame_end = N
sc.frame_end = N
t0 = time.time()
for k in range(1, N + 1):
    sc.frame_set(k)
if o("sub", 1) > 0:
    b = g.modifiers.new("s", "SUBSURF")
    b.levels = int(o("sub", 1))
e = g.evaluated_get(bpy.context.evaluated_depsgraph_get())
m = e.to_mesh()
a = np.empty(len(m.vertices) * 3, "f4")
m.vertices.foreach_get("co", a)
a = a.reshape(-1, 3) / S
f = np.array([list(q.vertices) for q in m.polygons])
f = np.concatenate([f[:, :3], f[:, [0, 2, 3]]]) if f.shape[1] == 4 else f
a_ = a
a = a[: len(p)]
print(
    "SIM",
    round(time.time() - t0, 1),
    "s moved mm",
    np.percentile(np.linalg.norm(a - p, axis=1) * 1000, [50, 90, 99, 100]).round(2),
)
np.savez(dst, v=a_, f=f)
