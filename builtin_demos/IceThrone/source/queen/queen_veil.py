"""What is sheer on her: the shawl over both forearms, and an organza frill that shows under the gown's hem."""
import numpy as np

import queen_bind as bind
import queen_glb as glb
import queen_rig as rig
from queen_bind import step
from queen_dress import build, fold, sheet, smooth_normals
from queen_hair import path
from queen_paint import noise, rgb, save

HALF = 0.200  # half the shawl's breadth where it hangs free


def shawl(rows=150, across=21):
    at = lambda name: rig.AT[rig.SLOT[name]]
    sides = {}
    for side, sign in (("Left", 1), ("Right", -1)):
        tie = at(f"Swag{side}1")
        arm = rig.unit((rig.FOREARM_WAY * [sign, 1, 1]))
        up = rig.unit(np.cross(np.cross(arm, [0, 0, 1]), arm))
        end = at(f"Shawl{side}5") * 2 - at(f"Shawl{side}4")
        out = np.array([sign, 0, 0]) - arm * (arm[0] * sign)
        out = rig.unit(out - up * (out @ up))
        # Up the outside of the arm, over it, and away behind her.
        fall = [end] + [at(f"Shawl{side}{k}") for k in (5, 4, 3)] + [at(f"Shawl{side}2") + out * 0.012, tie + out * 0.044 - up * 0.030]
        sides[side] = fall + [tie + out * 0.034 + up * 0.026, tie + up * 0.043, tie - out * 0.034 + up * 0.020 + np.array([0, 0.010, 0]), tie - out * 0.050 - up * 0.020 + np.array([0, 0.035, 0])]
    swag = [at(f"SwagLeft{k}") for k in (2, 3, 4)] + [at(f"SwagRight{k}") for k in (4, 3, 2)]
    points = sides["Left"] + swag + sides["Right"][::-1]
    line, long = path(points, rows)
    s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))])
    ties = [s[np.argmin(np.linalg.norm(line - at(f"Swag{side}1"), axis=1))] for side in ("Left", "Right")]
    # The cloth's breadth lies along the arm where it crosses it, hangs down behind her and turns along her walk at the ends.
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    near = [np.exp(-(((s - t) / 0.085) ** 2)) for t in ties]
    behind = ((s > ties[0]) & (s < ties[1])).astype(float)
    behind = step(ties[0] + 0.02, ties[0] + 0.22, s) * step(ties[1] - 0.02, ties[1] - 0.22, s)
    breadth = np.outer(behind, [0, 0.16, -1.0]) + np.outer((1 - behind), [0, 0.9, 0.0]) + np.outer(1 - behind, [0.42, 0, 0]) * np.sign(line[:, :1])
    for t, n, sign in zip(ties, near, (1, -1)):
        arm = rig.FOREARM_WAY * [sign, 1, 1]
        breadth = breadth * (1 - n[:, None]) + arm * n[:, None]
    breadth -= ahead * (breadth * ahead).sum(1, keepdims=True)
    breadth /= np.linalg.norm(breadth, axis=1, keepdims=True)
    out = np.cross(ahead, breadth)
    q = np.linspace(-1, 1, across)
    gathered = np.maximum(near[0], near[1])
    ends = np.minimum(s, s[-1] - s)
    wide = HALF * (1 - 0.62 * gathered) * (0.80 + 0.20 * step(0, 0.5, ends)) * (1 - 0.12 * behind)
    # Folds run along its length, tight where the arm gathers it.
    deep = 0.020 + 0.012 * step(0.05, 0.7, ends) * (1 - gathered) - 0.012 * gathered
    wave = np.sin(q[None] * 8.5 + 1.3 * np.sin(s * 5.1)[:, None] + 0.7) * 0.62 + np.sin(q[None] * 15.0 - 1.9 * np.sin(s * 3.7 + 1)[:, None]) * 0.38
    grid = line[:, None] + breadth[:, None] * (q[None] * wide[:, None])[..., None] + out[:, None] * (wave * deep[:, None])[..., None]
    # The lower edge behind her swings out a little; the ends are cut on a slant.
    grid[..., 2] += (0.050 * step(0.10, 0, ends))[:, None] * q[None] ** 2 + (0.060 * step(0.35, 0, ends))[:, None] * q[None]
    n = smooth_normals(grid)
    table = np.zeros((rows, len(rig.JOINTS)))
    for side, t, way in (("Left", ties[0], 1), ("Right", ties[1], -1)):
        past = (s - t) * way  # inside her arms it is above 0
        steps = np.concatenate([[0], np.cumsum([np.linalg.norm(at(f"Swag{side}{k + 1}") - at(f"Swag{side}{k}")) for k in (1, 2, 3)])]) + 0.03
        inner = bind.along(past, [f"Swag{side}{k}" for k in (1, 2, 3, 4)], steps)
        outer = bind.along(-past, [f"Shawl{side}{k}" for k in (1, 2, 3, 4, 5)], np.arange(5) * 0.203 + 0.03)
        half = step(-0.5, 0.5, (ties[0] + ties[1] - 2 * s) * way / 0.22)
        table += bind.mix(outer, inner, step(-0.03, 0.03, past)) * half[:, None]
    joints, weights = glb.top_four(np.repeat(table, across, 0))
    uv = np.stack(np.broadcast_arrays((q * 0.5 + 0.5)[None] * 0.46 + 0.02, (s / 0.92)[:, None]), -1)
    return glb.Mesh(grid.reshape(-1, 3), n.reshape(-1, 3), uv.reshape(-1, 2), sheet(rows, across), joints, weights)


def frill(rows=9):
    """Goes on from the gown's hem: a finer, sheerer layer in small ruffles."""
    grid, tail, turn = build()
    last, above = grid[-1], grid[-7]
    way = last - above
    way[:, 2] = 0
    way /= np.linalg.norm(way, axis=1, keepdims=True)
    fine = np.linspace(0, len(turn) - 1, (len(turn) - 1) * 2 + 1)
    pick = lambda v: np.stack([np.interp(fine, np.arange(len(turn)), v[:, k]) for k in range(3)], 1)
    last, way = pick(last), pick(way)
    far = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(last, axis=0), axis=1))])
    a = far / far[-1] * 2 * np.pi
    s = np.linspace(-0.6, 1, rows)[:, None]
    long = 0.105 + 0.020 * np.sin(a * 7)
    ripple = fold(a * 74 + 0.8 * np.sin(a * 9), 0.3)
    out = last[None] + way[None] * (s * long)[..., None]
    out[..., 2] = 0.006 + 0.034 * step(-0.2, 1.0, s) * ripple * (0.6 + 0.4 * np.sin(a * 13 + 1)) + np.maximum(last[None, :, 2] - 0.006, 0) * step(0.6, -0.4, s) * 0.8
    n = smooth_normals(out, True)
    n *= np.sign(n[..., 2:].mean())
    p = out.reshape(-1, 3)
    joints, weights = glb.top_four(bind.gown(p, np.full(len(p), 1.0)))
    uv = np.stack(np.broadcast_arrays(0.53 + 0.44 * (s + 0.6) / 1.6, (far / 0.62)[None]), -1)
    return glb.Mesh(p, n.reshape(-1, 3), uv.reshape(-1, 2), sheet(*out.shape[:2]), joints, weights)


def paint_veil(size=1024):
    """The left half is the shawl, its breadth across u; the right half the frill, free edge at the right."""
    from queen_dress import star

    v, u = np.meshgrid((np.arange(size) + 0.5) / size, (np.arange(size) + 0.5) / size, indexing="ij")
    base = np.ones((size, size, 3)) * rgb(208, 226, 255)
    threads = 0.5 + 0.5 * noise((size, size), (6, 160), 2)
    base *= (0.90 + 0.10 * threads)[..., None]
    q = (u - 0.02) / 0.46
    edge = np.exp(-(((q - 0.022) / 0.012) ** 4)) + np.exp(-(((q - 0.978) / 0.012) ** 4)) + 0.7 * np.exp(-(((q - 0.055) / 0.005) ** 4)) + 0.7 * np.exp(-(((q - 0.945) / 0.005) ** 4))
    ink = np.where(u < 0.5, edge, np.exp(-(((u - 0.955) / 0.012) ** 4)))
    for k in range(9):
        cx, cy, r = ((0.14, 0.20, 0.032), (0.36, 0.09, 0.024), (0.27, 0.36, 0.040), (0.10, 0.52, 0.022), (0.39, 0.55, 0.030), (0.21, 0.68, 0.028), (0.37, 0.80, 0.036), (0.12, 0.86, 0.030), (0.25, 0.95, 0.018))[k]
        dy = (v - cy + 0.5) % 1 - 0.5
        ink = np.maximum(ink, 0.8 * star(u - cx, dy, r))
    colour = base * (1 - np.clip(ink, 0, 1)[..., None]) + rgb(255, 255, 255) * np.clip(ink, 0, 1)[..., None]
    save("veil-color.png", np.clip(colour, 0, 1))


def make():
    paint_veil()
    return glb.Mesh.join([shawl(), frill()])
