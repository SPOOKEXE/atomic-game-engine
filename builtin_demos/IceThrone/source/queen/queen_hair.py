"""Her hair: floor long, white, in layers of tapered locks, with bangs and two side bundles that end in big curls."""
import numpy as np

import queen_bind as bind
import queen_glb as glb
import queen_rig as rig
from queen_bind import step
from queen_dress import sheet, smooth_normals
from queen_paint import noise, rgb, save
from queen_sculpt import Curve

SKULL, RADII = np.array([0, 0.016, 1.692]), np.array([0.0770, 0.0960, 0.0870])
AROUND = 9  # points round a lock, the last on the first
BROAD = 13  # and round a broad one, which has ridges


def path(points, count):
    """A smooth line through points, cut into `count` rings."""
    points = np.asarray(points, float)
    far = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(points, axis=0), axis=1))])
    line = Curve(np.column_stack([far, points]))(np.linspace(0, far[-1], count * 6))
    walked = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))])
    # More rings where the line bends, so the skull's curve does not break into flats.
    way = np.gradient(line, axis=0)
    way /= np.maximum(np.linalg.norm(way, axis=1, keepdims=True), 1e-9)
    bend = np.linalg.norm(np.gradient(way, axis=0), axis=1) / max(walked[-1] / len(line), 1e-9)
    need = 1 + 0.35 * np.convolve(np.pad(bend, 4, "edge"), np.ones(9) / 9, "valid")
    grown = np.concatenate([[0], np.cumsum((need[1:] + need[:-1]) / 2 * np.diff(walked))])
    want = np.interp(np.linspace(0, grown[-1], count), grown, walked)
    return np.stack([np.interp(want, walked, line[:, k]) for k in range(3)], 1), walked[-1]


def on_skull(turn, height, lift):
    """A place `lift` off the skull: `turn` from the back in degrees, positive to her left, `height` degrees up from its middle."""
    a, b = np.radians(turn), np.radians(height)
    n = np.stack([np.sin(a) * np.cos(b), np.cos(a) * np.cos(b), np.sin(b)], -1)
    return SKULL + n * (RADII + np.asarray(lift)[..., None])


class Hair:
    def __init__(self, seed):
        self.rng = np.random.default_rng(seed)
        self.parts = []

    def lock(self, points, wide, thick, out, weigh, rows=26, tone=0.5, taper=1.4, root=0.35, blunt=0.0, full=0.35, around=AROUND, ridges=0.0, hollow=1.0):
        """One lock along `points`. `wide` and `thick` are its half sizes at its fullest, `out` the way its broad side looks:
        a direction, or a function of the line. `tone` picks the shade, 0 deep to 1 bright. `ridges` parts its face into strands.
        `hollow` 1 is a lens with a flat, bent under side, 0 a round one."""
        line, long = path(points, rows)
        s = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))])
        s /= s[-1]
        size = np.minimum(1, root + (1 - root) * step(0, 0.22, s)) * np.maximum(1 - np.clip((s - full) / (1 - full), 0, 1) ** taper, blunt)
        size = np.maximum(size, 0.012)
        ahead = np.gradient(line, axis=0)
        ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
        look = out(line, s) if callable(out) else np.tile(np.asarray(out, float), (rows, 1))
        look = look - ahead * (look * ahead).sum(1, keepdims=True)
        look /= np.maximum(np.linalg.norm(look, axis=1, keepdims=True), 1e-6)
        side = np.cross(ahead, look)
        turn = np.linspace(0, 2 * np.pi, around)
        # The section is a lens: broad, a little hollow under, its edges thin.
        across, up = np.cos(turn), np.sin(turn)
        up = np.where(up > 0, up * (1 + ridges * np.cos(across * 7.5 + 0.8)), up * (0.85 - 0.30 * hollow)) - 0.22 * hollow * across**2
        if not np.isscalar(wide):
            wide = np.interp(s, np.linspace(0, 1, len(wide)), wide)
        if not np.isscalar(thick):
            thick = np.interp(s, np.linspace(0, 1, len(thick)), thick)
        grid = line[:, None] + side[:, None] * (across[None] * (wide * size)[:, None])[..., None] + look[:, None] * (up[None] * (thick * size**0.8)[:, None])[..., None]
        n = smooth_normals(grid, True)
        # Outward, whichever way the lock was wound.
        n = n * np.sign((n * (grid - line[:, None])).sum())
        band = 0.04 + 0.92 * np.clip(tone + self.rng.uniform(-0.06, 0.06), 0, 1) * 0.78
        spread = np.clip(np.max(np.atleast_1d(wide)) / 0.040, 0.25, 1) * 0.17
        u = band + (np.cos(turn) * 0.5 + 0.5) * spread
        v = self.rng.uniform() + s * long / 0.55
        uv = np.stack(np.broadcast_arrays(u[None], v[:, None]), -1)
        p = grid.reshape(-1, 3)
        joints, weights = glb.top_four(weigh(p))
        self.parts.append(glb.Mesh(p, n.reshape(-1, 3), uv.reshape(-1, 2), sheet(rows, around), joints, weights))


FALL = rig.HAIR_FALL


def weigh_back(p):
    """The back hair: with the head above the ears, then down three chains, shared by how far to the side a point hangs."""
    z = p[:, 2]
    fall = FALL(np.clip(z, 0, 1.66))
    side = (p[:, 0] - fall[:, 2]) / (fall[:, 0] * 0.85)
    left, right = np.clip(side, 0, 1), np.clip(-side, 0, 1)
    table = np.zeros((len(p), len(rig.JOINTS)))
    knots = [0, 0.22, 0.47, 0.74, 1.02, 1.30]
    for name, share in (("Left", left), ("Middle", 1 - left - right), ("Right", right)):
        table += bind.along(1.64 - z, [f"Hair{name}{k}" for k in range(1, 7)], knots) * share[:, None]
    return bind.mix(table, bind.one(len(p), "Head"), step(1.585, 1.665, z))


def weigh_lock(name):
    def weigh(p):
        z = p[:, 2]
        table = bind.along(1.64 - z, [f"Lock{name}{k}" for k in range(1, 6)], [0, 0.11, 0.24, 0.37, 0.50])
        return bind.mix(table, bind.one(len(p), "Head"), step(1.56, 1.64, z))

    return weigh


weigh_head = lambda p: bind.one(len(p), "Head")
PART = 0.024  # the parting lies to her left, and the fringe is combed over to her right


def away_from_skull(line, s):
    d = (line - SKULL) / RADII**2
    behind = np.array([0, 1.0, 0.0])
    t = step(1.66, 1.50, line[:, 2])[:, None]
    d = d / np.linalg.norm(d, axis=1, keepdims=True)
    return d * (1 - t) + (behind + np.stack([line[:, 0] * 3.0, 0 * s, 0 * s], 1)) * t


def cap(hair):
    """The hair that lies on the skull, one smooth shell, combed from the parting down and back."""
    turn = np.radians(np.linspace(-180, 180, 73))
    rows = np.linspace(0, 1, 26)
    a, s = np.meshgrid(turn, rows, indexing="xy")
    # The lower edge: the hairline in front, over the ears, low at the nape.
    front = np.abs(np.degrees(a))  # 180 is the face
    low = np.interp(front, [0, 60, 95, 118, 140, 180], [-58, -52, -34, 4, 30, 40])
    b = np.radians(90 + (low - 90) * s)
    n = np.stack([np.sin(a) * np.cos(b), np.cos(a) * np.cos(b), np.sin(b)], -1)
    ridge = 0.0012 * np.sin(np.degrees(a) * 0.55) * np.sin(np.pi * s) * step(0.15, 0.5, s)
    lift = 0.0070 + 0.0050 * np.sin(np.pi * np.clip(s * 1.15, 0, 1)) + ridge
    lift = lift * step(1.0, 0.90, s) ** 0.5 - 0.004 * step(0.90, 1.0, s)
    grid = SKULL + n * (RADII + lift[..., None])
    # The parting: a fine groove from the brow to the crown.
    groove = np.exp(-(((grid[..., 0] - PART) / 0.0045) ** 2)) * step(0.05, 0.0, grid[..., 1]) * (n[..., 2] > 0)
    grid = grid - n * (0.0050 * groove)[..., None]
    m = smooth_normals(grid, True)
    m = m * np.sign((m * (grid - SKULL)).sum())
    m[0] = [0, 0, 1]  # one point: the crown
    uv = np.stack([0.10 + (a / (2 * np.pi) + 0.5) * 0.75, s * 0.36], -1)
    p = grid.reshape(-1, 3)
    joints, weights = glb.top_four(weigh_back(p))
    hair.parts.append(glb.Mesh(p, m.reshape(-1, 3), uv.reshape(-1, 2), sheet(*a.shape), joints, weights))


# The fall is a mean over a hand's height, so its bends are round and the light slides over them without an edge.
SOFT = ((-0.15, 0.10), (-0.10, 0.15), (-0.05, 0.17), (0.0, 0.16), (0.05, 0.17), (0.10, 0.15), (0.15, 0.10))


def fallen(f, z, lift):
    """A place of the back hair: `f` from -1 at her right edge to 1 at her left, a height, and how far above the lowest layer.
    Layers lie behind each other down her back and on top of each other where the hair sweeps out over the floor. They close
    at both edges, like a sheaf, so no light shows between them from the side."""
    z = np.maximum(z, 0.0)
    lift = lift * (1 - 0.92 * np.clip(np.abs(f), 0, 1) ** 1.7)
    w, y, c = np.moveaxis(sum(k * FALL(np.clip(z + d, 0, 1.66)) for d, k in SOFT), -1, 0)
    grown = step(1.50, 0.75, z)
    x = c + f * w + (0.020 + 0.016 * step(0.8, 0.2, z)) * np.sin(z * 5.2 + 0.7 + 1.4 * f + lift * 12) * grown
    # The outer layers bend later than the inner ones, so they part from each other and close again.
    out = (0.010 + 0.06 * lift) * np.sin(z * 6.8 + 1.7 * f + 9 * lift) * grown * step(0.05, 0.45, z)
    wrap = 0.050 * f * f * step(1.35, 1.60, z) + 0.034 * f * f
    over = step(0.56, 0.10, z)
    # Gathered at her waist, full over the shoulder blades and the hips.
    open_ = (0.35 + 0.65 * step(1.70, 1.16, z)) * (1 - 0.27 * np.exp(-(((z - 1.07) / 0.17) ** 2)))
    # As the fall turns aside its breadth turns too: her right edge comes to lie on top, and the hem opens like a fan.
    fan = np.clip(0.5 - 0.5 * f, 0, 1.1)
    return np.stack([x + 0.16 * fan * over, y + lift * open_ * (1 - 0.8 * over) + out - wrap - 0.13 * fan * over, z + (0.8 * lift + 0.13 * fan) * over], -1)


HEIGHTS = np.array([1.58, 1.52, 1.46, 1.40, 1.34, 1.28, 1.22, 1.16, 1.10, 1.04, 0.98, 0.92, 0.86, 0.80, 0.74, 0.67, 0.60, 0.51, 0.40, 0.30, 0.21, 0.14, 0.08])


def strand_back(f, end, lift, low):
    """The line of a lock of the back hair, from the crown to a height `low`: it grows at `f` and ends at `end`."""
    turn, near = f * 112, min(lift, 0.034) * 0.45
    points = [on_skull(turn * 0.55 + (6 if f > 0 else -6), 80 - 6 * abs(f), near + 0.004), on_skull(turn * 0.86, 56, near + 0.007), on_skull(turn, 26, near + 0.010), on_skull(turn, 0, near + 0.011)]
    for z in [h for h in HEIGHTS if h - low > 0.035] + [low]:
        # A lock wanders from where it grows to where it ends, so the locks cross and lie on each other.
        # The ends turn over to one side together, and up a little.
        t = np.clip((low + 0.30 - z) / 0.30, 0, 1) ** 2
        points.append(fallen(f + (end - f) * step(1.40, 0.25, z), np.asarray(z), lift) + t * np.array([-0.070 + 0.022 * np.sin(end * 5 + 1), 0.0, 0.018]))
    return points


def pane(hair, grows, ends, lift, thick, low, tips, shade, columns=21, rows=44, seed=0.0):
    """A broad sheet of the back hair, closed all round: it grows between two places, ends between two others, and its hem runs
    out in `tips` soft points of unlike length."""
    u = np.linspace(-1, 1, columns)
    lobe = (u + 1) / 2 * tips
    nearest = np.clip(np.floor(lobe), 0, tips - 1)
    off = (lobe - nearest - 0.5) * 2  # -1 to 1 over one tip
    # How much of its length each strand gives up at the hem: little at the middle of a tip, more between two of them.
    short = 0.050 + 0.045 * np.sin(nearest * 2.4 + seed) + 0.075 * np.abs(off) ** 2.4 + 0.10 * np.abs(u) ** 6
    lines = []
    for k, side in enumerate(u):
        grow = grows[0] + (grows[1] - grows[0]) * (side + 1) / 2
        middle = (nearest[k] + 0.5) / tips * 2 - 1
        end = ends[0] + (ends[1] - ends[0]) * ((side * 0.72 + middle * 0.28) + 1) / 2
        line, length = path(strand_back(grow, end, lift, low), rows * 3)
        at = np.linspace(0, 1, rows) * (1 - short[k] / length) * (rows * 3 - 1)
        lines.append(np.stack([np.interp(at, np.arange(rows * 3), line[:, i]) for i in range(3)], 1))
    grid = np.stack(lines, 1)
    s = np.linspace(0, 1, rows)[:, None]

    def outward(g):
        n = smooth_normals(g)
        return n * np.sign((n * (g - np.array([0, -0.4, 0]))).sum(-1).mean())

    n = outward(grid)
    furrow = np.sin(u[None] * 10 + 2.0 * np.sin(s * 5 + seed) + seed) * 0.6 + np.sin(u[None] * 19 - 1.6 * np.sin(s * 7 + 1) + seed) * 0.4
    body = np.clip(1 - u[None] ** 2, 0, 1) ** 0.5 * step(0, 0.25, s) * step(1.0, 0.86, s) ** 0.6
    front = grid + n * (body * (thick + 0.0042 * furrow))[..., None]
    behind = (grid - n * (body * thick * 1.2)[..., None])[:, ::2]
    tone = 0.04 + 0.72 * shade + 0.20 * (u[None] * 0.5 + 0.5) + 0.035 * furrow
    v = seed * 0.37 + s * 3.0
    for g, way, t in ((front, 1, tone), (behind, -1, tone[:, ::2] * 0.85)):
        m = outward(g) * way
        p = g.reshape(-1, 3)
        joints, weights = glb.top_four(weigh_back(p))
        uv = np.stack(np.broadcast_arrays(np.clip(t, 0.01, 0.99), v), -1).reshape(-1, 2)
        hair.parts.append(glb.Mesh(p, m.reshape(-1, 3), uv, sheet(*g.shape[:2]), joints, weights))


def back(hair):
    """The long fall: broad sheets over each other from her nape to the end of the sweep, then locks and strays on them."""
    rng = hair.rng
    #  grows between, ends between, lift, half thick, lowest place, tips, shade
    panes = (
        ((-1.00, 1.00), (-1.00, 1.00), 0.000, 0.004, 0.10, 6, 0.30, 41), ((-1.00, -0.10), (-1.05, -0.25), 0.034, 0.017, 0.05, 3, 0.55, 21), ((-0.05, 1.00), (-0.30, 0.95), 0.030, 0.017, 0.16, 3, 0.48, 21),
        ((-0.60, 0.50), (-0.80, 0.25), 0.066, 0.020, 0.07, 4, 0.72, 25), ((0.15, 0.95), (0.10, 0.80), 0.072, 0.018, 0.34, 3, 0.62, 19), ((-0.95, -0.25), (-0.95, -0.55), 0.090, 0.019, 0.06, 2, 0.80, 19),
        # What fills the sheaf at its edges, seen from beside her.
        ((-1.00, -0.50), (-1.02, -0.62), 0.064, 0.024, 0.06, 2, 0.42, 13), ((0.55, 1.00), (0.45, 0.92), 0.052, 0.022, 0.26, 2, 0.40, 13),
        ((-0.86, -0.10), (-0.92, -0.40), 0.078, 0.034, 0.09, 2, 0.60, 13),
        ((-0.35, 0.55), (-0.50, 0.40), 0.112, 0.019, 0.24, 3, 0.92, 21),
    )
    for k, (grows, ends, lift, thick, low, tips, shade, columns) in enumerate(panes):
        pane(hair, grows, ends, lift, thick, low, tips, shade, columns, 44, k * 1.7)
    #     where it grows and ends, half breadth, lift, shade, lowest place
    broad = (
        (-0.98, -0.99, 0.036, 0.050, 0.44, 0.05), (0.98, 0.93, 0.036, 0.046, 0.52, 0.22), (-0.62, -0.84, 0.040, 0.104, 0.96, 0.05), (0.62, 0.52, 0.038, 0.092, 0.88, 0.42),
        (-0.15, -0.55, 0.040, 0.132, 0.98, 0.14), (0.28, -0.02, 0.038, 0.136, 0.84, 0.30), (0.80, 0.72, 0.030, 0.060, 0.90, 0.55), (-0.40, -0.20, 0.032, 0.130, 0.70, 0.46),
    )
    for grows, ends, wide, lift, shade, low in broad:
        hair.lock(strand_back(grows, ends, lift, low), [wide * k for k in (0.55, 0.60, 0.80, 0.95, 1.15, 1.30, 1.30)], [0.0035, 0.0060, 0.0095, 0.0115, 0.0110, 0.0080],
                  away_from_skull, weigh_back, rows=44, tone=shade, taper=2.2, root=0.75, full=0.80, around=BROAD, ridges=0.22)
    for _ in range(9):
        grows = rng.uniform(-0.95, 0.95)
        ends = np.clip(grows + rng.uniform(-0.45, 0.25), -1.10, 1.00)
        hair.lock(strand_back(grows, ends, rng.uniform(0.05, 0.145), rng.uniform(0.10, 0.80)), rng.uniform(0.004, 0.009), 0.0028, away_from_skull, weigh_back, rows=40, tone=0.98, taper=1.2, root=0.7, full=0.45, around=6)


def bangs(hair):
    """Pointed locks over the brow, longer to the sides, one long wisp between the eyes."""
    rng = hair.rng
    front = lambda x, z, lift: np.array([x, -(np.sqrt(max(1 - (x / 0.074) ** 2, 0.02)) ** 0.75) * 0.0900 + 0.008 - lift, z])

    def face(line, s):
        return np.stack([line[:, 0] * 14, -np.ones(len(s)), 0.25 + 0.5 * (1 - s)], 1)

    # Four broad locks, combed over from the parting, each lying on the one before; the third ends between her eyes.
    #  root back, tip x, tip z, half width, lift, shade
    combed = (
        (0.010, 0.0690, 1.6300, 0.0230, 0.0100, 0.60), (0.002, 0.0480, 1.6660, 0.0215, 0.0135, 0.86),
        (0.012, -0.0700, 1.6260, 0.0240, 0.0100, 0.56), (0.004, -0.0500, 1.6580, 0.0265, 0.0130, 0.78), (-0.006, -0.0130, 1.6620, 0.0245, 0.0160, 0.92),
    )
    for behind, tip, low, wide, lift, shade in combed:
        # The sweep: from the parting out to the side, over the brow, and in again to a point.
        way = tip - PART
        at = lambda t, z, up: front(PART + way * t, z, up)
        points = [
            np.array([PART + way * 0.05, 0.004 + behind, 1.7900]), np.array([PART + way * 0.22, -0.036 + behind, 1.7855]), at(0.46, 1.757, lift) + np.array([0, 0.004, 0]),
            at(0.76, 1.728, lift + 0.0015), at(1.02, 1.700 - 0.2 * (1.70 - low), lift), at(1.08, 0.45 * 1.700 + 0.55 * low, lift - 0.0015), at(1.00, low, lift - 0.004),
        ]
        hair.lock(points, [wide * 0.80, wide, wide * 1.05, wide * 0.90, wide * 0.62], [0.0048, 0.0068, 0.0064, 0.0046], face, weigh_head, rows=26, tone=shade, taper=1.7, root=0.7, full=0.45, around=BROAD, ridges=0.12, hollow=0.4)

def curl(start, down, wide, turns, count, phase, lean):
    """Points of a spiral that hangs from `start`: `wide` are its radii from the top to the end. It turns only as fast as it
    has opened, so it leaves the straight hair in a sweep and never in a knot."""
    s = np.linspace(0, 1, count)
    r = Curve(np.column_stack([np.linspace(0, 1, len(wide)), wide]))(s)[:, 0]
    pace = np.clip(r / max(wide), 0.12, 1) ** 0.8
    a = np.concatenate([[0], np.cumsum((pace[1:] + pace[:-1]) / 2)])
    a = phase + 2 * np.pi * turns * a / a[-1]
    ring = np.stack([np.cos(a) * r, np.sin(a) * r * 0.9], 1)
    return np.asarray(start) + np.stack([ring[:, 0] - ring[0, 0] + lean[0] * s**1.3, ring[:, 1] - ring[0, 1] + lean[1] * s, -down * (s - 0.16 * step(0.70, 1.0, s))], 1)


def sides(hair):
    """Three broad locks a side that lie over each other: one frames the cheek, one falls over the ear, one behind the
    shoulder. Each bends in at the jaw and out again, and breaks into a curl on her breast. No two sides alike."""
    rng = hair.rng
    # Each line in x to the outside, y and z, down to where its curl begins.
    cheek = [(0.026, -0.022, 1.7905), (0.058, -0.052, 1.7580), (0.0775, -0.062, 1.7080), (0.0830, -0.063, 1.6560), (0.0735, -0.071, 1.6070), (0.0770, -0.082, 1.5560), (0.0935, -0.095, 1.5030), (0.0850, -0.112, 1.4450)]
    ear = [(0.030, -0.006, 1.7930), (0.067, -0.022, 1.7590), (0.0935, -0.030, 1.7050), (0.1060, -0.034, 1.6440), (0.0965, -0.042, 1.5840), (0.0840, -0.058, 1.5260), (0.1000, -0.084, 1.4640), (0.1210, -0.106, 1.3950)]
    nape = [(0.030, 0.012, 1.7930), (0.072, 0.006, 1.7590), (0.1020, 0.004, 1.7000), (0.1150, 0.000, 1.6340), (0.1080, -0.006, 1.5700), (0.1140, -0.022, 1.5100), (0.1380, -0.052, 1.4620), (0.1500, -0.082, 1.3900)]
    under = [(0.026, 0.000, 1.7870), (0.062, -0.010, 1.7520), (0.0850, -0.014, 1.7000), (0.0930, -0.014, 1.6400), (0.0860, -0.018, 1.5800), (0.0840, -0.030, 1.5200), (0.0960, -0.050, 1.4600)]
    plans = {
        # line, grown by, half width, curl radii, turns, drop, phase, lean, shade
        1: (
            (nape, 0.0, 0.0240, (0.004, 0.032, 0.046, 0.038, 0.018), 1.7, 0.300, 5.2, (0.034, 0.006), 0.46),
            (ear, 0.0, 0.0260, (0.004, 0.030, 0.050, 0.043, 0.022), 1.9, 0.330, 0.3, (0.020, -0.020), 0.72),
            (cheek, 0.0, 0.0200, (0.004, 0.026, 0.040, 0.034, 0.016), 1.6, 0.250, 2.4, (0.012, -0.026), 0.92),
        ),
        -1: (
            (nape, 0.004, 0.0250, (0.004, 0.034, 0.050, 0.040, 0.020), 1.5, 0.250, 1.4, (0.040, 0.004), 0.44),
            (ear, 0.003, 0.0250, (0.004, 0.032, 0.046, 0.036, 0.016), 1.7, 0.280, 3.4, (0.028, -0.018), 0.76),
            (cheek, -0.002, 0.0215, (0.004, 0.030, 0.048, 0.042, 0.020), 2.0, 0.350, 5.8, (0.010, -0.024), 0.90),
        ),
    }
    for name, m in (("Left", 1), ("Right", -1)):
        weigh = weigh_lock(name)
        flip = np.array([m, 1, 1])

        def grown(line, by, bend=1.0):
            """The line set outward by `by`, its bends made stronger on one side than on the other."""
            q = np.array(line, float)
            wave = np.interp(q[:, 2], [1.44, 1.51, 1.60, 1.66, 1.75], [0.0, 0.004, -0.004, 0.004, 0.0]) * (bend - 1) * 3
            q[:, 0] += by + wave
            return q

        def hang(line, wide, thick, radii, turns, drop, phase, lean, shade, rows=66, **more):
            end = line[-1]
            tail = curl(end + np.array([0.003, -0.004, -0.030]), drop, radii, turns, 34, phase, lean)
            middle = lambda z: np.stack([end[0] + lean[0] * np.clip((end[2] - z) / drop, 0, 1), end[1] + lean[1] * np.clip((end[2] - z) / drop, 0, 1), z], 1)

            def outward(at, s):
                q = at * flip
                # On the head it lies flat to the skull, below it faces forward and out.
                skull = (q - SKULL) / RADII**2
                skull /= np.maximum(np.linalg.norm(skull, axis=1, keepdims=True), 1e-6)
                hung = np.tile(rig.unit([0.55, -0.85, 0.08]), (len(s), 1))
                k = step(1.66, 1.57, q[:, 2])[:, None]
                straight = skull * (1 - k) + hung * k
                spiral = q - middle(q[:, 2])
                spiral /= np.maximum(np.linalg.norm(spiral, axis=1, keepdims=True), 0.006)
                t = step(end[2] - 0.02, end[2] - 0.10, q[:, 2])[:, None]
                return (straight * (1 - t) + spiral * t) * flip

            hair.lock([q * flip for q in [*line, *tail]], [wide * k for k in (0.80, 0.95, 1.00, 1.05, 0.95, 0.75, 0.55)], thick, outward, weigh, rows=rows, tone=shade, taper=2.2, root=0.6, full=0.55, **more)

        # What lies behind them, so no light shows between the locks and the long hair.
        for by, back_by in ((0.0, 0.0), (0.008, 0.024), (0.016, 0.046)):
            q = grown(under, by) + np.array([0, back_by, 0])
            hair.lock([v * flip for v in q], 0.0310, 0.0050, lambda at, s: np.stack([m * np.ones(len(s)), -0.35 * np.ones(len(s)), 0 * s], 1), weigh, rows=24, tone=0.22, taper=2.4, root=0.6, full=0.75)
        for line, by, wide, radii, turns, drop, phase, lean, shade in plans[m]:
            hang(grown(line, by, 1.0 if m > 0 else 1.5), wide, [0.0085, 0.0125, 0.0130, 0.0115, 0.0090, 0.0060], radii, turns, drop, phase, lean, shade, around=BROAD, ridges=0.10, hollow=0.15)
        # Slim ones that leave the bundle and curl by themselves.
        for line, out in ((ear, -0.004), (cheek, 0.002), (nape, -0.006), (ear, -0.016)):
            # On the head they lie on the broad ones; only at the neck do they go their own way.
            q = grown(line, 0, 1.0 if m > 0 else 1.5)
            free = step(1.66, 1.50, q[:, 2])
            q += np.stack([out + 0.016 * free * rng.uniform(-0.6, 1), -0.006 - 0.008 * free, 0 * free], 1)
            q[-1, 2] += rng.uniform(-0.03, 0.03)
            r = rng.uniform(0.022, 0.044)
            hang(q, rng.uniform(0.0045, 0.0075), 0.0040, (0.003, r * 0.8, r, r * 0.6), rng.uniform(0.7, 1.3), rng.uniform(0.12, 0.26), rng.uniform(0, 6.28), (rng.uniform(0.01, 0.05), -0.018), 0.96, rows=46, around=6)


def paint_hair(size=1024):
    """Strands along v, deeper blue at u 0 and near white at u 1, and the relief that goes with them."""
    rng = np.random.default_rng(9)
    base = np.zeros((size, size))
    for cells, amount in ((24, 0.55), (70, 0.75), (180, 0.80), (420, 0.55)):
        base += amount * noise((size, size), (max(cells // 30, 2), cells), int(rng.integers(1e6)))
    base /= np.abs(base).max()
    # Each strand wanders a little as it falls.
    drift = (noise((size, 1), (4, 1), 5)[:, 0] * 5).astype(int)
    base = np.stack([np.roll(row, k) for row, k in zip(base, drift)])
    u = np.linspace(0, 1, size)[None, :, None]
    deep, mid, pale = rgb(168, 188, 230), rgb(224, 234, 251), rgb(253, 254, 255)
    tone = np.where(u < 0.5, deep + (mid - deep) * u * 2, mid + (pale - mid) * (u * 2 - 1))
    shade = np.clip(0.5 + 0.62 * base, 0, 1)[..., None]
    colour = tone * (0.80 + 0.22 * shade) + rgb(10, 4, 22) * (1 - shade) * 0.5
    save("hair-color.png", np.clip(colour, 0, 1))
    height = base * 1.5
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / 2
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / 2
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    save("hair-normal.png", n * 0.5 + 0.5, "normal")


def make():
    hair = Hair(21)
    cap(hair)
    back(hair)
    sides(hair)
    bangs(hair)
    paint_hair()
    return glb.Mesh.join(hair.parts)
