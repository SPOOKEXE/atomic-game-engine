"""Rolls the glove's hem in, thins its triangles and cuts its charts. Blender without a window; see shape.py."""

import itertools
import sys

import bpy
import numpy as np
from mathutils import kdtree

A = sys.argv[sys.argv.index("--") + 1 :]
shape, out, want = A[0], A[1], int(A[2]) if len(A) > 2 else 17000
W = np.array([0.033, -0.031, 0.072])
ARM = np.array([0.375, -0.783, 0.496])
ARM /= np.linalg.norm(ARM)
z = np.load(shape)
v = z["v"].astype(float)
f = z["f"]
k, c = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), 1), axis=0, return_counts=True)
rim = k[c == 1]
rim = rim[((v[rim] - W) @ ARM).min(1) > 0.045]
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
for a, b in itertools.pairwise(rows):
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
# The thinned mesh keeps the light of the full one: its directions, wherever that lies close by.
way = np.cross(v[f[:, 1]] - v[f[:, 0]], v[f[:, 2]] - v[f[:, 0]])
full = np.zeros_like(v)
for k in range(3):
    np.add.at(full, f[:, k], way)
full /= np.maximum(np.linalg.norm(full, axis=1, keepdims=True), 1e-12)
tree = kdtree.KDTree(len(v))
for k, p in enumerate(v.tolist()):
    tree.insert(p, k)
tree.balance()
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
faces = np.array([p.vertices[:] for p in m.polygons])
centre = own.reshape(-1, 3)[faces].mean(1)


def shared():
    """How many places of the picture belong to two faces that lie apart on the glove."""
    flat = np.empty(len(m.loops) * 2)
    m.uv_layers.active.data.foreach_get("uv", flat)
    corners = flat.reshape(-1, 3, 2)
    grid = [(i / 6, j / 6) for i in range(1, 5) for j in range(1, 6 - i)]
    spots = np.concatenate([corners[:, 0] * a + corners[:, 1] * c + corners[:, 2] * (1 - a - c) for a, c in grid])
    face = np.tile(np.arange(len(corners)), len(grid))
    cell = (spots * 1024).astype(int) @ [1, 1024]
    order = np.argsort(cell, kind="stable")
    cell, at = cell[order], centre[face[order]]
    twice = (cell[1:] == cell[:-1]) & (np.linalg.norm(at[1:] - at[:-1], axis=1) > 0.004)
    return len(np.unique(cell[1:][twice]))


def unwrap(limit):
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=limit, island_margin=0.004, area_weight=0.6)
    bpy.ops.object.mode_set(mode="OBJECT")
    return shared()


# A wide chart has few cuts, but where fingers and thumb come close it can fold over itself, and the thumb then wears the
# dark of a finger's inside.
LIMITS = (1.15, 1.10, 1.05, 1.00, 0.92, 0.84)
folded = [unwrap(limit) for limit in LIMITS]
best = LIMITS[int(np.argmin(folded))]
unwrap(best)
print("shared places", dict(zip(LIMITS, folded)), "taken", best)
b.data.vertices.foreach_set("co", own)
b.data.update()
m = b.data
m.shade_smooth()
nv = len(m.vertices)
a = np.empty(nv * 3)
m.vertices.foreach_get("co", a)
no = np.empty(nv * 3)
m.vertices.foreach_get("normal", no)
no = no.reshape(-1, 3)
for k, p in enumerate(a.reshape(-1, 3).tolist()):
    near = [(i, d) for _, i, d in tree.find_n(p, 5) if d < 0.002 and full[i] @ no[k] > 0.3]
    if near:
        own = sum(full[i] / (d + 0.0003) for i, d in near)
        no[k] = own / np.linalg.norm(own)
t = np.array([p.vertices[:] for p in m.polygons])
uv = np.empty(len(m.loops) * 2)
m.uv_layers.active.data.foreach_get("uv", uv)
print("low", nv, len(t))
np.savez(out, v=a.reshape(-1, 3), n=no, f=t, uv=uv.reshape(-1, 3, 2))
