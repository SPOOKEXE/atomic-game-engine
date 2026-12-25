"""Smooths the cloth, rolls its hem in, thins its triangles and cuts its charts. Blender without a window; see shape.py."""

import bpy
import sys
import numpy as np

A = sys.argv[sys.argv.index("--") + 1 :]
shape, cloth, out, want = A[0], A[1], A[2], int(A[3]) if len(A) > 3 else 11000
W = np.array([0.033, -0.031, 0.072])
ARM = np.array([0.375, -0.783, 0.496])
ARM /= np.linalg.norm(ARM)
END = 0.128
z = np.load(cloth)
v = z["v"].astype(float)
f = z["f"]
e = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), 1), axis=0)
deg = np.bincount(e.ravel(), minlength=len(v))[:, None]
k, c = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), 1), axis=0, return_counts=True)
rim = k[c == 1]
isrim = np.zeros(len(v), bool)
isrim[rim] = True


def smooth(v, l):
    s = np.zeros_like(v)
    np.add.at(s, e[:, 0], v[e[:, 1]])
    np.add.at(s, e[:, 1], v[e[:, 0]])
    return v + l * (s / deg - v) * (~isrim)[:, None]


# Wide soft folds all over; the narrow ones stay only at the root of the thumb and where the wrist bends.
tight = v
for _ in range(8):
    tight = smooth(smooth(tight, 0.5), -0.52)
soft = tight
for _ in range(int(A[4]) if len(A) > 4 else 160):
    soft = smooth(smooth(soft, 0.5), -float(A[5]) if len(A) > 5 else -0.502)
thumb = np.linalg.norm(v - np.array([0.012, 0.006, 0.048]), axis=1)
keep = np.maximum(np.exp(-((thumb / 0.017) ** 2)), 0.8 * np.exp(-((((v - W) @ ARM - 0.002) / 0.011) ** 2)))
v = soft + (tight - soft) * keep[:, None]
# The gauntlet opens towards its hem and stands off the sleeve.
along = np.clip(((v - W) @ ARM - 0.045) / (END - 0.045), 0, 1)
stand = v - W
v = v + (stand - ARM * (stand @ ARM)[:, None]) * (0.06 * along * along)[:, None]
# the hem: its loop in order, evened out, then rolled inwards
nb = {}
for a, b in rim:
    nb.setdefault(a, []).append(b)
    nb.setdefault(b, []).append(a)
loop = [rim[0, 0]]
prev = -1
while True:
    q = [x for x in nb[loop[-1]] if x != prev]
    prev = loop[-1]
    if q[0] == loop[0] or len(loop) > len(rim) + 2:
        break
    loop.append(q[0])
print("hem", len(loop), len(rim))
loop = np.array(loop)
h = v[loop]
for _ in range(14):
    h = 0.5 * h + 0.25 * (np.roll(h, 1, 0) + np.roll(h, -1, 0))
v[loop] = h
mid = h.mean(0)
axis = ARM
r = h - mid
r -= axis * (r @ axis)[:, None]
inw = -r / np.linalg.norm(r, axis=1, keepdims=True)
rows = [loop]
print("hem's radius", np.linalg.norm(r, axis=1).min(), np.linalg.norm(r, axis=1).max())
# The last three close it round the sleeve, or the eye looks through a wide hem at what lies behind the arm.
turn_in = ((0.0012, 0.0010), (0.0006, 0.0028), (-0.003, 0.0040), (-0.009, 0.0052))
for down, into in (*turn_in, (-0.014, 0.0075), (-0.018, 0.018), (-0.018, 0.034)):
    rows.append(np.arange(len(v), len(v) + len(loop)))
    v = np.concatenate([v, h + axis * down + inw * into])
extra = []
for a, b in zip(rows, rows[1:]):
    a2, b2 = np.roll(a, -1), np.roll(b, -1)
    extra += [np.stack([a, a2, b2], 1), np.stack([a, b2, b], 1)]
extra = np.concatenate(extra)
# which way round: like the face at the loop's first edge
own = f[(np.isin(f, [loop[0]]).any(1)) & (np.isin(f, [loop[1]]).any(1))][0].tolist()
i = own.index(loop[0])
if own[(i + 1) % 3] == loop[1]:
    extra = extra[:, ::-1]
f = np.concatenate([f, extra])
bpy.ops.wm.read_factory_settings(use_empty=True)
m = bpy.data.meshes.new("glove")
m.from_pydata(v.tolist(), [], f.tolist())
m.update()
b = bpy.data.objects.new("glove", m)
bpy.context.scene.collection.objects.link(b)
bpy.context.view_layer.objects.active = b
b.select_set(True)
d = b.modifiers.new("d", "DECIMATE")
d.ratio = want * 2 / len(f)
bpy.ops.object.modifier_apply(modifier="d")
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
bpy.ops.mesh.normals_make_consistent(inside=False)
bpy.ops.object.mode_set(mode="OBJECT")
# The charts are cut on a copy without folds, or every fold gets a chart of its own.
m = b.data
nv = len(m.vertices)
own = np.empty(nv * 3)
m.vertices.foreach_get("co", own)
g = np.empty(len(m.edges) * 2, int)
m.edges.foreach_get("vertices", g)
g = g.reshape(-1, 2)
s = own.reshape(-1, 3).copy()
dg = np.bincount(g.ravel(), minlength=nv)[:, None]
for _ in range(60):
    q = np.zeros_like(s)
    np.add.at(q, g[:, 0], s[g[:, 1]])
    np.add.at(q, g[:, 1], s[g[:, 0]])
    s = 0.4 * s + 0.6 * q / np.maximum(dg, 1)
m.vertices.foreach_set("co", s.ravel())
m.update()
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
bpy.ops.uv.smart_project(angle_limit=1.15, island_margin=0.004, area_weight=0.6)
bpy.ops.object.mode_set(mode="OBJECT")
b.data.vertices.foreach_set("co", own)
b.data.update()
m = b.data
m.shade_smooth()
nv = len(m.vertices)
a = np.empty(nv * 3)
m.vertices.foreach_get("co", a)
no = np.empty(nv * 3)
m.vertices.foreach_get("normal", no)
t = np.array([p.vertices[:] for p in m.polygons])
uv = np.empty(len(m.loops) * 2)
m.uv_layers.active.data.foreach_get("uv", uv)
print("low", nv, len(t))
np.savez(out, v=a.reshape(-1, 3), n=no.reshape(-1, 3), f=t, uv=uv.reshape(-1, 3, 2))
