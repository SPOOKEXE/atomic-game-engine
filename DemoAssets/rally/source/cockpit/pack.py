"""What the scripts of the gloves and the sleeves share: pictures over a mesh, the cabin as a thing that throws shade, .glb."""

import json
import struct
import sys
from pathlib import Path

import numpy as np
from embreex.mesh_construction import TriangleMesh
from embreex.rtcore_scene import EmbreeScene
from PIL import Image
from scipy.ndimage import distance_transform_edt
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parent))
import light

light.STEPS, light.NEAR = 9, 24
# What the light pictures hold is the root of the ratio over this.
MOST = 2.6


def raster(v, n, f, uv, size):
    """The place and the direction of every texel of a square picture that a triangle covers, and which those are."""
    p = np.zeros((size, size, 3))
    q = np.zeros((size, size, 3))
    on = np.zeros((size, size), bool)
    t = uv * size - 0.5
    t = np.stack([t[..., 0], size - 1 - t[..., 1]], -1)
    for k in range(len(f)):
        a, b, c = t[k]
        lo = np.maximum(np.floor(t[k].min(0) - 0.7), 0).astype(int)
        hi = np.minimum(np.ceil(t[k].max(0) + 0.7), size - 1).astype(int)
        x, y = np.meshgrid(np.arange(lo[0], hi[0] + 1), np.arange(lo[1], hi[1] + 1))
        d = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(d) < 1e-9:
            continue
        s = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / d
        r = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / d
        g = 1 / np.sqrt(abs(d)) * 1.0
        i = (s >= -g) & (r >= -g) & (s + r <= 1 + g) & (~on[y, x] | ((s >= 0) & (r >= 0) & (s + r <= 1)))
        s, r = np.clip(s[i], 0, 1), np.clip(r[i], 0, 1)
        X, Y = x[i], y[i]
        w = np.stack([1 - s - r, s, r], 1)
        p[Y, X] = w @ v[f[k]]
        q[Y, X] = w @ n[f[k]]
        on[Y, X] = True
    return p[on], q[on] / np.linalg.norm(q[on], axis=1, keepdims=True), on


def spread(on, vals):
    """A picture of what `raster` gave places for, its margins filled from the nearest one."""
    im = np.zeros(on.shape + (vals.shape[1],))
    im[on] = vals
    i = distance_transform_edt(~on, return_distances=False, return_indices=True)
    return im[i[0], i[1]]


rng = np.random.default_rng(5)
T = rng.random((64, 64, 64))


def noise(p):
    c = np.floor(p).astype(int)
    w = p - c
    w = w * w * (3 - 2 * w)
    o = 0
    for i in range(8):
        d = np.array([i & 1, i >> 1 & 1, i >> 2])
        q = (c + d) & 63
        o = o + T[q[:, 0], q[:, 1], q[:, 2]] * np.prod(np.where(d, w, 1 - w), 1)
    return o


def R(a, b, x):
    """0 at `a`, 1 at `b`, smooth between."""
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def rays(scene, p, q, count, far):
    """How open every place lies: 1 where nothing is within `far` metres."""
    s = np.cross(q, np.where(abs(q[:, :1]) > 0.7, [[0, 1, 0]], [[1, 0, 0]]))
    s /= np.linalg.norm(s, axis=1, keepdims=True)
    u = np.cross(q, s)
    o = 0
    for k in range(count):
        r = ((k + rng.random(len(p))) / count)[:, None]
        t = (2 * np.pi * (k * 0.618034 + rng.random(len(p)) * 0.1))[:, None]
        w = (s * np.cos(t) + u * np.sin(t)) * np.sqrt(r) + q * np.sqrt(1 - r)
        o = o + np.clip(scene.run((p + q * 0.0006).astype("f4"), w.astype("f4"), query="DISTANCE") / far, 0, 1) / count
    return o


def scene_of(corners):
    scene = EmbreeScene()
    TriangleMesh(scene, corners.astype("f4"))
    return scene


def quat(m):
    w = np.sqrt(max(0, 1 + m[0, 0] + m[1, 1] + m[2, 2])) / 2
    return np.array([(m[2, 1] - m[1, 2]) / (4 * w), (m[0, 2] - m[2, 0]) / (4 * w), (m[1, 0] - m[0, 1]) / (4 * w), w])


def turn(t, x):
    c = 2 * np.cross(t[:, :3], x)
    return x + t[:, 3:] * c + np.cross(t[:, :3], c)


def posed(x, m, frame, joint, share, bend):
    """Bends places `x` and directions `m` about `joint` by their `share` of the quaternion `bend`, as the shader does it, and
    puts them where `frame` lies in the car."""
    t = np.array([0, 0, 0, 1]) * (1 - share[:, None]) + bend * share[:, None]
    t /= np.linalg.norm(t, axis=1, keepdims=True)
    return (turn(t, x - joint) + joint) @ frame[0].T + frame[1], turn(t, m) @ frame[0].T


def cabin(folder, body, but):
    """The frames of the parts that dump.luau wrote, and the corners of all triangles but those of the slots in `but`."""
    frames, solid = {}, []
    for part in json.load(open(folder + "/parts.json")):
        m, at = np.array(part["At"][3:]).reshape(3, 3), np.array(part["At"][:3])
        frames[part["Name"]] = (m, at)
        if part["Name"] in [f"Piece{slot}" for slot in but]:
            continue
        r = np.fromfile(f"{folder}/{part['Name']}.vtx", "f4").reshape(-1, 22)
        g = np.fromfile(f"{folder}/{part['Name']}.idx", "u4").reshape(-1, 3)
        solid.append((r[:, :3] @ m.T + at)[g[np.round(r[g[:, 0], 17]) != light.WIPER]])
    solid.append(np.load(body)[:, :3].reshape(-1, 3, 3))
    return frames, solid


def paint(file, picture):
    Image.fromarray((np.clip(picture, 0, 1) * 255 + 0.5).astype("u1")).save(file)
    # Numbers, not colours: assetc keeps them linear.
    file = Path(file)
    file.with_suffix(".mat").write_text(f"# Numbers, not colour: assetc keeps them linear.\npacked_pbr = {file.name}\n")


def paint_light(file, scene, x, m, on, sunk=None, closed=None):
    """What every texel sees of the windscreen, the left and the right window.

    An arm at a turned wheel lies otherwise than here, and turns places to a window that see none now. So a place that lies
    open gets a share of every window, and shadows get soft edges: a sharp one is a black patch on the cloth elsewhere.
    What a window gives edge on is a wild number, and a pale patch elsewhere, so there is a most.
    `sunk` says how deep a place lies in what the hand holds, metres, or below 0. No light gets there now, but a hand that has
    moved a little shows it. So it takes the light of the open skin next to it, less the deeper it lies.
    `closed`, 0 to 1, is what a hand or an elbow hides while it is bent: when it opens that gets some light, at least a part of
    what the rest has."""
    marks = light.marks(scene, x, m)
    marks = np.clip(marks[:, :3], 0.45 * marks[:, 3:] ** 2, 1.5)
    # Near means a few millimetres away and turned much the same way.
    places = np.concatenate([x, m * 0.012], 1)
    some = rng.permutation(len(x))[: len(x) // 4]
    if sunk is not None:
        some = some[sunk[some] < 0]
    far, near = cKDTree(places[some]).query(places, 60, workers=4)
    share = np.exp(-((far / 0.009) ** 2)) + 1e-6
    marks = (marks[some][near] * share[..., None]).sum(1) / share.sum(1)[:, None]
    if sunk is not None:
        marks *= 1 - 0.5 * np.clip(sunk / 0.005, 0, 1)[:, None]
    if closed is not None:
        marks = np.maximum(marks, 0.55 * closed[:, None] * np.median(marks[closed == 0], axis=0))
    print(Path(file).stem, "middle and high", np.percentile(marks, [50, 90], axis=0).round(2).tolist())
    paint(file, np.sqrt(np.clip(spread(on, marks) / MOST, 0, 1)))


def bent(share, first, between, last):
    """Bone numbers and shares of a joint whose bone `between` has half the turn of `last`, which keeps the bend round."""
    low = share < 0.5
    joints = np.where(low[:, None], [[first, between]], [[between, last]])
    weight = np.where(low, 2 * share, 2 * share - 1)
    return joints, np.stack([1 - weight, weight], 1)


def write(file, v, n, uv, f, side, middle, bones, joints, weights):
    """One .glb of the right hand's or arm's mesh, or of its mirror with `side` -1. `uv` runs down the picture.

    Its points stand round `middle`, which must be the middle of their box: the engine puts that on the part's own place.
    `bones` are (name, number of the parent or -1, pivot), and every point follows two of them by `joints` and `weights`."""
    flip = np.array([side, 1, 1])
    P, N = ((a * flip).astype("f4") for a in (v - middle, n))
    U, I = uv.astype("f4"), (f if side > 0 else f[:, ::-1]).astype("u4")
    J, S = np.pad(joints, ((0, 0), (0, 2))).astype("u2"), np.pad(weights, ((0, 0), (0, 2))).astype("f4")
    pivots = [(pivot - middle) * flip for _, _, pivot in bones]
    back = np.tile(np.eye(4, dtype="f4"), (len(bones), 1, 1))
    back[:, 3, :3] = -np.array(pivots)
    views, accessors, b = [], [], b""
    for a, kind, target, more in (
        (P, "VEC3", 34962, dict(min=P.min(0).tolist(), max=P.max(0).tolist())),
        (N, "VEC3", 34962, {}),
        (U, "VEC2", 34962, {}),
        (J, "VEC4", 34962, {}),
        (S, "VEC4", 34962, {}),
        (I.reshape(-1), "SCALAR", 34963, {}),
        (back, "MAT4", None, {}),
    ):
        views.append(dict(buffer=0, byteOffset=len(b), byteLength=a.nbytes, **({"target": target} if target else {})))
        accessors.append(
            dict(
                bufferView=len(accessors),
                componentType={"f4": 5126, "u2": 5123, "u4": 5125}[a.dtype.str[1:]],
                count=len(a),
                type=kind,
                **more,
            )
        )
        b += a.tobytes()
    nodes = [dict(mesh=0, skin=0, name=Path(file).stem)]
    for k, (name, parent, _) in enumerate(bones):
        node = dict(name=name, translation=(pivots[k] - (pivots[parent] if parent >= 0 else 0)).tolist())
        below = [c + 1 for c, bone in enumerate(bones) if bone[1] == k]
        nodes.append(node | ({"children": below} if below else {}))
    doc = dict(
        asset=dict(version="2.0"),
        scene=0,
        scenes=[dict(nodes=[0] + [k + 1 for k, bone in enumerate(bones) if bone[1] < 0])],
        nodes=nodes,
        skins=[dict(joints=[k + 1 for k in range(len(bones))], inverseBindMatrices=6)],
        meshes=[
            dict(primitives=[dict(attributes=dict(POSITION=0, NORMAL=1, TEXCOORD_0=2, JOINTS_0=3, WEIGHTS_0=4), indices=5)])
        ],
        accessors=accessors,
        bufferViews=views,
        buffers=[dict(byteLength=len(b))],
    )
    j = json.dumps(doc).encode()
    j += b" " * (-len(j) % 4)
    open(file, "wb").write(
        struct.pack("<4sII", b"glTF", 2, 28 + len(j) + len(b))
        + struct.pack("<I4s", len(j), b"JSON")
        + j
        + struct.pack("<I4s", len(b), b"BIN\0")
        + b
    )
    print(Path(file).stem, len(P), len(I) // 3 if I.ndim == 1 else len(I), "middle", np.round(middle, 6).tolist())
