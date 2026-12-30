"""What she wears: a long indigo coat that opens in front, a pointed hat, a wide scarf, dark trousers, boots and silver fittings.

Every maker answers one mesh. UVs of cloth are metres, so one woven picture fits all of it, but the coat's skirt has a
picture of its own for the star chart that is stitched round its hem.
"""
import numpy as np

import mage_base as base
import queen_bind as bind
from mage_base import glb, rig
from queen_bind import step
from queen_body import trunk
from queen_dress import sheet, smooth_normals
from queen_hair import path
from queen_paint import bake, noise, rgb, save, spread
from queen_sculpt import Curve, bump, cone, ellipsoid, mesh, settle, smax, smin, thin

F32 = np.float32
DOWN = np.array([0, 0, -1.0])


def part(grid, uv, weigh, wrap=False, inside=False, keep=None):
    """A mesh of a grid of points. `inside` turns it to look inward."""
    n = smooth_normals(grid, wrap)
    if keep is not None:
        n = n * np.sign((n * keep).sum())
    if inside:
        n = -n
    p = grid.reshape(-1, 3)
    joints, weights = glb.top_four(weigh(p))
    return glb.Mesh(p, n.reshape(-1, 3), uv.reshape(-1, 2), sheet(*grid.shape[:2]), joints, weights)


# ---- the coat -----------------------------------------------------------------------------------------------------


def form(p):
    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    d = smin(trunk(q), ellipsoid(q, (0.050, -0.058, 1.290), (0.060, 0.052, 0.066)), 0.060)
    return smin(d, ellipsoid(q, (0, -0.052, 1.275), (0.080, 0.050, 0.100)), 0.050)


def lie(turn, z):
    """Where the coat's body lies on her, looked for along a level ray."""
    turn, z = np.broadcast_arrays(np.radians(turn), z)
    away = np.stack([np.sin(turn), -np.cos(turn), 0 * turn], -1).reshape(-1, 3)
    middle = np.stack([0 * z.ravel(), 0 * z.ravel() + 0.014, z.ravel()], 1)
    low, high = np.full(len(middle), 0.01), np.full(len(middle), 0.30)
    for _ in range(18):
        mid = (low + high) / 2
        out = form((middle + away * mid[:, None]).astype(F32)) > 0
        high, low = np.where(out, mid, high), np.where(out, low, mid)
    return (middle + away * high[:, None]).reshape(*turn.shape, 3)


def weigh_body(p):
    # The side under the armpit stays with the body when an arm goes up.
    table = bind.spine(p[:, 2])
    x = np.abs(p[:, 0])
    for side, sign in (("Left", 1), ("Right", -1)):
        mine = p[:, 0] * sign > 0
        pull = step(0.045, 0.125, x) * step(1.33, 1.42, p[:, 2]) * mine
        table = bind.mix(table, bind.one(len(p), side + "Shoulder"), 0.85 * pull)
        way = (p * [sign, 1, 1] - rig.SHOULDER) @ rig.ARM_WAY
        table = bind.mix(table, bind.one(len(p), side + "UpperArm"), step(-0.030, 0.045, way) * step(0.105, 0.150, x) * step(1.300, 1.375, p[:, 2]) * mine)
    return table


def weigh_skirt(p):
    """Seven chains round her, each point between the two next to it."""
    turn = np.degrees(np.arctan2(p[:, 0], -(p[:, 1] - 0.014) / 0.86)) % 360
    names = list(base.COAT_TURNS)
    knots = np.array([base.COAT_TURNS[n] for n in names], float)
    table = np.zeros((len(p), len(rig.JOINTS)))
    at = np.clip(turn, knots[0], knots[-1])
    k = np.clip(np.searchsorted(knots, at, "right") - 1, 0, len(knots) - 2)
    t = step(0, 1, (at - knots[k]) / (knots[k + 1] - knots[k]))
    down = [base.COAT_HEIGHTS[0] - z for z in base.COAT_HEIGHTS]
    for j, name in enumerate(names):
        share = np.where(k == j, 1 - t, np.where(k + 1 == j, t, 0))
        table += bind.along(base.COAT_HEIGHTS[0] - p[:, 2], [f"{name}{i}" for i in range(1, 5)], down) * share[:, None]
    return bind.mix(table, bind.one(len(p), "Hips"), step(0.90, 0.985, p[:, 2]))


WAIST = 1.035


def coat():
    parts = []
    # The body, closed in front with a lap to her right.
    turn = np.linspace(-180, 180, 145)
    # Close rows over the shoulders, where the cloth runs level to the neck.
    z = np.concatenate([np.linspace(1.512, 1.440, 26)[:-1], np.linspace(1.440, WAIST - 0.030, 56)])[:, None]
    grid = lie(turn[None], z)
    n = smooth_normals(grid, True)
    a = np.radians(turn)[None]
    # Seams that run from the shoulders to the waist, and soft pulls round the waist and under the arms.
    seam = sum(np.exp(-(((turn[None] - s) / 2.2) ** 2)) for s in (-62, 62, -146, 146, 180, -180))
    pull = 0.0030 * np.sin(z * 95 + 5 * np.sin(a * 2)) * step(1.19, 1.06, z) + 0.0024 * np.sin(z * 60 - 7 * np.abs(np.sin(a))) * step(1.24, 1.38, z)
    lap = 0.0055 * step(-26, -22, turn)[None] * step(40, 30, turn)[None]
    grid = grid + n * (0.0110 + 0.0065 * step(1.440, 1.470, z) * step(20, 50, np.abs(np.abs(turn[None]) - 90) * -1 + 90) + pull + lap - 0.0022 * seam)[..., None]
    grid[:, -1] = grid[:, 0]
    uv = np.stack(np.broadcast_arrays(np.radians(turn)[None] * 0.15, z), -1)
    parts.append(part(grid, uv, weigh_body, True, keep=n))
    # The collar stands and falls open.
    ring = np.linspace(-164, 164, 81)
    base_line = lie(ring, np.full(81, 1.500))
    out = np.stack([np.sin(np.radians(ring)), -np.cos(np.radians(ring)), 0 * ring], -1)
    s = np.linspace(0, 1, 9)[:, None, None]
    tall = (0.052 - 0.016 * step(110, 164, np.abs(ring)))[None, :, None]
    rise = base_line[None] + out[None] * (0.010 + 0.020 * s**2 - 0.012 * s) + np.array([0, 0, 1.0]) * tall * s
    outer = np.stack(np.broadcast_arrays(np.radians(ring)[None] * 0.10, s[..., 0] * 0.05), -1)
    for g, look in ((rise, out[None]), (rise - out[None] * 0.005, -out[None])):
        parts.append(part(g, outer, lambda p: bind.mix(bind.one(len(p), "Chest"), bind.one(len(p), "Neck"), step(1.490, 1.55, p[:, 2]) * 0.7), keep=np.broadcast_to(look, g.shape)))
    parts += [sleeve(1), sleeve(-1)]
    # A yoke over the shoulders, where the rows above lie too level to follow her.
    parts.append(clay(lambda p: form(p) - 0.0165, (-0.215, -0.135, 1.385), (0.215, 0.150, 1.527), 0.0055, 7000, weigh_body))
    return glb.Mesh.join(parts)


def arm_line(sign, count):
    m = np.array([sign, 1, 1])
    s, e, w = (rig.AT[rig.SLOT[n]] for n in ("LeftUpperArm", "LeftLowerArm", "LeftHand"))
    back = s - rig.ARM_WAY * 0.030
    line, _ = path([back, s + rig.ARM_WAY * 0.09, s + rig.ARM_WAY * 0.20, e, e + rig.FOREARM_WAY * 0.10, w + rig.FOREARM_WAY * 0.006], count)
    return line * m


def weigh_arm(sign):
    side = "Left" if sign > 0 else "Right"

    def weigh(p):
        q = p * [sign, 1, 1]
        elbow = rig.AT[rig.SLOT["LeftLowerArm"]]
        far = np.where((q - elbow) @ (rig.ARM_WAY + rig.FOREARM_WAY) > 0, rig.UPPER + (q - elbow) @ rig.FOREARM_WAY, (q - rig.SHOULDER) @ rig.ARM_WAY)
        table = bind.one(len(p), side + "UpperArm")
        table = bind.mix(table, bind.one(len(p), side + "LowerArm"), step(rig.UPPER - 0.045, rig.UPPER + 0.045, far))
        table = bind.mix(table, bind.one(len(p), side + "ForearmTwist"), 0.8 * step(rig.UPPER + 0.09, rig.UPPER + 0.19, far))
        return bind.mix(table, bind.one(len(p), side + "Shoulder"), step(0.035, -0.035, far) * 0.75)

    return weigh


def tube(line, radius, around, across=(0, -1.0, 0)):
    """A tube round a line. `radius` may be a function of (s, angle). The line may not run along `across`."""
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    side = np.cross(ahead, across)
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    up = np.cross(side, ahead)
    a = np.linspace(0, 2 * np.pi, around)
    s = np.linspace(0, 1, len(line))[:, None]
    r = np.broadcast_to(radius(s, a[None]), (len(line), around))
    look = np.cos(a)[None, :, None] * side[:, None] + np.sin(a)[None, :, None] * up[:, None]
    return line[:, None] + look * r[..., None], look


def sleeve(sign):
    line = arm_line(sign, 74)

    def radius(s, a):
        r = np.interp(s, [0, 0.03, 0.065, 0.12, 0.30, 0.52, 0.70, 0.86, 1.0], [0.022, 0.040, 0.049, 0.052, 0.046, 0.042, 0.041, 0.045, 0.052])
        # Cloth gathers at the elbow and stacks above the cuff.
        elbow = np.exp(-(((s - 0.53) / 0.11) ** 2))
        r = r + 0.0040 * elbow * np.sin(s * 120 + 2.2 * np.sin(a + 0.6)) * (0.6 + 0.4 * np.cos(a))
        r = r + 0.0028 * np.exp(-(((s - 0.84) / 0.09) ** 2)) * np.sin(s * 150 + 1.7 * np.sin(a * 2 + 1))
        return r + 0.0018 * np.sin(a * 3 + s * 14) * step(0.05, 0.3, s)

    grid, look = tube(line, radius, 33)
    s = np.linspace(0, 1, len(line))[:, None]
    uv = np.stack(np.broadcast_arrays(np.linspace(0, 0.28, 33)[None], s * 0.56), -1)
    outside = part(grid, uv, weigh_arm(sign), True, keep=look)
    # The lining shows at the wrist.
    inside = part(grid[-16:] - look[-16:] * 0.004, uv[-16:], weigh_arm(sign), True, keep=-look[-16:])
    return glb.Mesh.join([outside, inside])


SKIRT_FRONT = 13.0


def skirt():
    """From the belt to the shins, open in front, thick at its edges, with a slit behind her that the folds hide."""
    rows, columns = 78, 260
    u = np.linspace(0, 1, columns)
    s = np.linspace(0, 1, rows)[:, None]
    z = WAIST + (base.COAT_LOW - WAIST) * s
    # The front edges part as they fall.
    gap = SKIRT_FRONT + 15 * s**1.3
    turn = gap + (360 - 2 * gap) * u[None]
    a = np.radians(turn)
    deep = step(0.04, 0.75, s)
    edge = np.minimum(u, 1 - u)[None]
    folds = (0.5 + 0.5 * np.sin(a * 11 + 1.1 * np.sin(a * 3 + 0.4) + 0.5 * s)) ** 1.3 * (0.020 + 0.016 * np.sin(a * 4 + 1)) + 0.006 * np.sin(a * 27 + 2 * s)
    out = folds * deep * step(0.0, 0.035, edge) - 0.010 * deep + 0.013 * step(0.10, 0.0, s)
    hem = 0.018 * np.sin(a * 5 + 0.7) * s**3 - 0.050 * np.cos(a) * -1 * s**2 * 0.6
    grid = base.coat_at(z + hem * 0, turn, out)
    grid[..., 2] += hem
    look = np.stack([np.sin(a), -np.cos(a), 0 * a], -1)
    uv = np.stack(np.broadcast_arrays(0.01 + 0.98 * u[None], 0.02 + 0.96 * (1 - s)), -1)
    n = smooth_normals(grid)
    n = n * np.sign((n * look).sum())
    thick = 0.0045 * step(0.0, 0.012, edge) * step(1.0, 0.985, s)
    parts = [part(grid + n * thick[..., None], uv, weigh_skirt, keep=look)]
    lining = np.stack([uv[..., 0] * 0.9, uv[..., 1] * 0 + 0.006], -1)
    parts.append(part(grid - n * thick[..., None], lining, weigh_skirt, keep=-look))
    whole = glb.Mesh.join(parts)
    paint_skirt(parts[0], grid, n, turn, s)
    return whole


def paint_skirt(cloth, grid, n, turn, s, size=2048):
    """Indigo wool, darker in the folds, with a star chart in silver thread that climbs from the hem."""
    around = sum(np.roll(grid, k, 1) for k in (-6, -4, -2, 2, 4, 6)) / 6
    hollow = np.clip(((around - grid) * n).sum(-1) / 0.012, -1, 1)
    hollow[:, :7] = hollow[:, -7:] = 0
    fields = np.stack([hollow, np.broadcast_to(turn, hollow.shape), np.broadcast_to(s, hollow.shape)], -1).reshape(-1, 3)
    mask, (got,) = bake(size, cloth.uvs, cloth.triangles, fields)
    h, t, down = np.moveaxis(got.astype(float), -1, 0)
    down = np.clip(down, 0, 1)
    mix = lambda c, k, w: c * (1 - w[..., None]) + k * w[..., None]
    colour = np.ones((size, size, 3)) * rgb(24, 32, 74)
    colour = mix(colour, rgb(10, 13, 36), np.clip(h, 0, 1) * 0.85)
    colour = mix(colour, rgb(46, 58, 118), np.clip(-h, 0, 1) * 0.55)
    colour = mix(colour, rgb(12, 14, 38), 0.55 * step(0.55, 1.0, down))
    x, y = np.radians(t) * 0.33, (1 - down) * (WAIST - base.COAT_LOW)  # metres along the hem and up from it
    thread, stars = np.zeros((size, size)), np.zeros((size, size))
    line = lambda d, w: np.exp(-((d / w) ** 4))
    for at, w in ((0.014, 0.0050), (0.028, 0.0016), (0.178, 0.0014)):
        thread = np.maximum(thread, line(y - at, w))
    # Great circles: arcs with ticks, as on an astrolabe's plate.
    rng = np.random.default_rng(6)
    for k in range(9):
        cx, cy, r = 0.12 + k * 0.235, 0.034, 0.125 + 0.018 * (k % 2)
        d = np.hypot(x - cx, y - cy)
        above = y > cy
        thread = np.maximum(thread, above * line(d - r, 0.0017))
        thread = np.maximum(thread, above * line(d - r * 0.86, 0.0010))
        thread = np.maximum(thread, above * line(d - r * 0.42, 0.0012))
        angle = np.arctan2(y - cy, x - cx)
        tick = np.abs((angle * 36 / np.pi + 0.5) % 1 - 0.5) < 0.09
        thread = np.maximum(thread, above * tick * (d < r) * (d > r * 0.86))
        spoke = np.abs((angle * 6 / np.pi + 0.5) % 1 - 0.5) * np.pi / 6 * d
        thread = np.maximum(thread, above * (d < r * 0.80) * (d > r * 0.46) * line(spoke, 0.0010))
    points = np.stack([rng.uniform(0.1, 2.05, 90), 0.20 + 0.34 * rng.beta(1.0, 2.6, 90)], 1)
    for k, (px, py) in enumerate(points):
        big = rng.uniform(0.0022, 0.0060)
        dx, dy = np.abs(x - px), np.abs(y - py)
        near = (dx < 0.03) & (dy < 0.03)
        stars[near] = np.maximum(stars[near], np.clip(1.6 - (np.sqrt(dx[near]) + np.sqrt(dy[near])) ** 2 / big, 0, 1))
        # Lines between near ones make constellations.
        others = points[np.argsort(((points - points[k]) ** 2).sum(1))[1:3]]
        for q in others[: 1 + k % 2]:
            way = q - points[k]
            long = np.hypot(*way)
            if long > 0.16:
                continue
            f = np.clip(((x - px) * way[0] + (y - py) * way[1]) / long**2, 0, 1)
            off = np.hypot(x - px - f * way[0], y - py - f * way[1])
            thread = np.maximum(thread, 0.6 * line(off, 0.0008) * (np.minimum(f, 1 - f) * long > 0.006))
    silver = np.clip(np.maximum(thread, stars), 0, 1)
    side = np.minimum(t - (SKIRT_FRONT + 15 * down**1.3), 360 - (SKIRT_FRONT + 15 * down**1.3) - t)
    silver = np.maximum(silver, step(3.6, 2.8, side) * step(0.6, 1.2, side))
    twist = 0.75 + 0.25 * np.sin((x + y) * 2 * np.pi / 0.0032)
    weave = noise((size, size), (size // 3, size // 3), 4) * 0.6 + noise((size, size), (220, 220), 7) * 0.4
    colour = colour * (1 + 0.12 * weave)[..., None]
    colour = mix(colour, rgb(206, 214, 232) * twist[..., None], silver * 0.95)
    # The lining's strip.
    foot = int(size * 0.985)
    colour[foot:], mask[foot:] = rgb(52, 66, 112), True
    silver[foot:] = 0
    save("skirt-color.png", np.clip(spread(colour, mask), 0, 1))
    save("skirt-rough.png", (0.86 - 0.46 * silver * twist)[::2, ::2], "roughness")
    # Silver thread gives off a little light when she casts: the mask of it.
    save("skirt-glow.png", silver[::2, ::2, None] * rgb(130, 180, 255))
    height = weave * 0.45 + silver * twist * 1.5
    dx, dy = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / 2, (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / 2
    m = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save("skirt-normal.png", (m / np.linalg.norm(m, axis=-1, keepdims=True))[::2, ::2] * 0.5 + 0.5, "normal")


def paint_wool(size=1024):
    """Twill that repeats each 6 centimetres; the colour is near white, for the part gives it its dye."""
    y, x = np.meshgrid(np.arange(size) / size, np.arange(size) / size, indexing="ij")
    twill = 0.5 + 0.5 * np.sin((x + y) * 2 * np.pi * 26)
    cross = 0.5 + 0.5 * np.sin((x - y) * 2 * np.pi * 78)
    fuzz = noise((size, size), (150, 150), 2) * 0.5 + noise((size, size), (40, 40), 3) * 0.5
    height = twill * 0.8 + cross * 0.3 + fuzz * 0.5
    shade = 0.78 + 0.16 * twill + 0.08 * fuzz
    save("wool-color.png", np.clip(shade, 0, 1)[..., None] * np.ones(3))
    h = height * 1.3
    dx, dy = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / 2, (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2
    m = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save("wool-normal.png", m / np.linalg.norm(m, axis=-1, keepdims=True) * 0.5 + 0.5, "normal")


# ---- the scarf ----------------------------------------------------------------------------------------------------


def scarf():
    parts = []
    # Two loose turns round her neck.
    for k, (z, wide, tall, lean, seed) in enumerate(((1.470, 0.088, 0.034, 0.18, 0.0), (1.502, 0.078, 0.030, -0.12, 2.0))):
        a = np.linspace(0, 2 * np.pi, 97)
        line = np.stack([np.sin(a) * wide * 1.06, 0.022 - np.cos(a) * wide, z + 0.016 * np.cos(a) * -1 + lean * 0.08 * np.sin(a)], -1)
        b = np.linspace(0, 2 * np.pi, 29)
        out = np.stack([np.sin(a), -np.cos(a), 0 * a], -1)
        ripple = 0.0055 * np.sin(b[None] * 4 + a[:, None] * 2 + seed) + 0.0035 * np.sin(b[None] * 7 - a[:, None] * 5 + seed)
        r1, r2 = 0.024 + ripple * 0.7, tall + ripple
        grid = line[:, None] + out[:, None] * (np.cos(b)[None] * r1)[..., None] + np.array([0, 0, 1.0]) * (np.sin(b)[None] * r2)[..., None]
        grid[-1] = grid[0]
        look = grid - line[:, None]
        uv = np.stack(np.broadcast_arrays(np.linspace(0, 0.6, 97)[:, None], np.linspace(0, 0.18, 29)[None]), -1)
        weigh = lambda p: bind.mix(bind.one(len(p), "Chest"), bind.one(len(p), "Neck"), step(1.445, 1.530, p[:, 2]) * 0.8)
        parts.append(part(grid, uv, weigh, True, keep=look))
    for name, points in base.SCARF_TAILS.items():
        points = [np.asarray(p) for p in points]
        end = points[-1] * 2 - points[-2]
        line, long = path([points[0] + [0, -0.030, 0.020], *points, end], 60)
        s = np.linspace(0, 1, 60)[:, None]
        w = np.linspace(-1, 1, 17)[None]
        half = np.interp(s, [0, 0.12, 0.5, 1], [0.026, 0.044, 0.062, 0.072])
        wave = 0.012 * np.sin(w * 5 + s * 5) * step(0, 0.3, s) + 0.010 * np.cos(w * 3.2 - s * 9)
        base_ = line[:, None] + np.array([1.0, 0, 0]) * (w * half)[..., None] + np.array([0, 1.0, 0]) * wave[..., None]
        names = [f"{name}{k + 1}" for k in range(len(points))]
        knots = [points[0][2] - p[2] for p in points]
        weigh = lambda p, names=names, knots=knots, top=points[0][2]: bind.along(top - p[:, 2], names, knots)
        uv = np.stack(np.broadcast_arrays(w * half, s * long), -1)
        for sign in (1, -1):
            parts.append(part(base_ + np.array([0, sign * 0.0028, 0]), uv, weigh, keep=np.broadcast_to([0, sign * 1.0, 0], base_.shape)))
        # A fringe of twisted cords.
        for k in range(15):
            at = base_[-1, 1 + k]
            thread, _ = path([at, at + [0.001 * np.sin(k * 3), 0.003 * np.cos(k * 5), -0.030], at + [0.004 * np.sin(k * 7), 0.004 * np.cos(k * 2), -0.058 - 0.006 * np.sin(k * 4)]], 9)
            grid, look = tube(thread, lambda s, a: 0.0024 * (1 - 0.4 * s) + 0 * a, 6)
            parts.append(part(grid, np.zeros((*grid.shape[:2], 2)) + 0.02, weigh, True, keep=look))
    return glb.Mesh.join(parts)


# ---- trousers and boots -------------------------------------------------------------------------------------------


def mirrored(p):
    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    return q


HIP, KNEE, ANKLE = (rig.AT[rig.SLOT[n]].astype(F32) for n in ("LeftUpperLeg", "LeftLowerLeg", "LeftFoot"))


def trousers_field(p):
    # They end inside the boots.
    q = mirrored(p)
    d = smin(cone(q, HIP + [0.004, 0.008, 0.02], KNEE, 0.094, 0.062), cone(q, KNEE, ANKLE + [0.004, 0.006, 0.215], 0.062, 0.047), 0.05)
    d = smin(d, ellipsoid(q, (0.0, 0.014, 0.935), (0.150, 0.110, 0.110)), 0.05)
    z, a = q[:, 2], np.arctan2(q[:, 0] - KNEE[0], -(q[:, 1]))
    crease = np.exp(-(((z - 0.50) / 0.075) ** 2)) * np.sin(z * 150 + 2.4 * np.sin(a)) + 0.8 * np.exp(-(((z - 0.345) / 0.045) ** 2)) * np.sin(z * 190 + 2 * np.cos(a))
    crease = crease + 0.7 * np.exp(-(((z - 0.83) / 0.05) ** 2)) * np.sin(z * 110 - 3 * np.abs(np.sin(a)))
    return (d - 0.0032 * crease).astype(F32)


def boot_field(p):
    q = mirrored(p)
    x, y, z = q[:, 0], q[:, 1], q[:, 2]
    foot = ANKLE
    d = cone(q, (foot[0] + 0.004, foot[1] + 0.006, 0.36), (foot[0], foot[1] + 0.002, 0.11), 0.0630, 0.0440)
    d = smin(d, ellipsoid(q, (foot[0], foot[1] + 0.012, 0.050), (0.0370, 0.0480, 0.0480)), 0.030)
    d = smin(d, ellipsoid(q, (foot[0] + 0.004, foot[1] - 0.095, 0.036), (0.0420, 0.0820, 0.0360)), 0.050)
    d = smin(d, cone(q, (foot[0], foot[1] - 0.015, 0.105), (foot[0] + 0.004, foot[1] - 0.095, 0.050), 0.036, 0.030), 0.030)
    # Folds over the ankle and laced ridges down the front.
    d -= 0.0030 * np.exp(-(((z - 0.135) / 0.035) ** 2)) * np.sin(z * 210 + 14 * (y - foot[1]))
    front = np.exp(-(((x - foot[0]) / 0.017) ** 2)) * (y < foot[1])
    d -= 0.0028 * front * np.maximum(np.sin(z * 270), 0) * step(0.075, 0.10, z) * step(0.33, 0.31, z)
    # The turned cuff at the top.
    d = smin(d, np.maximum(np.abs(z - 0.335) - 0.026, cone(q, (foot[0] + 0.004, foot[1] + 0.006, 0.37), (foot[0] + 0.004, foot[1] + 0.006, 0.30), 0.071, 0.067)), 0.004)
    d = smax(d, z - 0.358, 0.004)
    return smax(d, 0.016 - z, 0.004).astype(F32)


def sole_field(p):
    q = mirrored(p)
    foot = ANKLE
    y = q[:, 1] - foot[1]
    wide = np.interp(y, [-0.180, -0.150, -0.095, -0.03, 0.03, 0.062], [0.010, 0.032, 0.046, 0.034, 0.038, 0.022])
    side = np.abs(q[:, 0] - foot[0] - 0.004) - wide
    d = smax(side, np.maximum(-0.182 - y, y - 0.064), 0.03)
    top = np.interp(y, [-0.18, 0.0], [0.024, 0.026])
    d = smax(d, np.maximum(q[:, 2] - top, 0.001 - q[:, 2]), 0.004)
    # The heel stands off the sole.
    return smax(d, -np.maximum(np.abs(y + 0.018) - 0.020, q[:, 2] - 0.012), 0.004).astype(F32)


def clay(field, low, high, fine, count, weigh, scale=1.0):
    p, q = mesh(field, low, high, fine)
    p, t = thin(p, np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]]), count)
    p, n = settle(field, p, 2)
    # Cloth from the side that a triangle's vertices look to; seams hide in the grain.
    a = np.arctan2(p[:, 0] - np.sign(p[:, 0]) * 0.07, -p[:, 1])
    uv = np.stack([a * 0.06 * scale, p[:, 2] * scale], 1)
    joints, weights = glb.top_four(weigh(p))
    return glb.Mesh(p, n, uv, t, joints, weights)


def weigh_leg(p):
    z = p[:, 2]
    left = step(-0.012, 0.012, p[:, 0])[:, None]
    table = 0
    for side, share in (("Left", left), ("Right", 1 - left)):
        leg = bind.mix(bind.one(len(p), side + "UpperLeg"), bind.one(len(p), side + "LowerLeg"), step(0.545, 0.440, z))
        leg = bind.mix(leg, bind.one(len(p), side + "Foot"), step(0.150, 0.080, z))
        table = table + leg * share
    return bind.mix(table, bind.one(len(p), "Hips"), step(0.84, 0.96, z))


def trousers():
    return clay(trousers_field, (-0.24, -0.16, 0.24), (0.24, 0.20, 1.03), 0.0042, 14000, weigh_leg)


def boots():
    return glb.Mesh.join([
        clay(boot_field, (-0.17, -0.20, 0.0), (0.17, 0.13, 0.38), 0.0024, 16000, weigh_leg),
        clay(sole_field, (-0.17, -0.20, -0.01), (0.17, 0.13, 0.05), 0.0024, 3000, weigh_leg),
    ])


def belts():
    """The belt, a strap from her right shoulder to it, and cuffs, in the boots' leather."""
    parts = []
    ring = np.linspace(-180, 180, 97)

    def strap(line, out, along_up, wide, thick, weigh):
        b = np.linspace(0, 2 * np.pi, 17)
        c, s = np.cos(b), np.sin(b)
        box = lambda v: np.sign(v) * np.abs(v) ** 0.35
        grid = line[:, None] + along_up[:, None] * (box(s)[None] * wide)[..., None] + out[:, None] * (box(c)[None] * thick)[..., None]
        uv = np.stack(np.broadcast_arrays(np.linspace(0, 1.4, len(line))[:, None], np.linspace(0, 0.2, 17)[None]), -1)
        parts.append(part(grid, uv, weigh, False, keep=grid - line[:, None]))

    out = np.stack([np.sin(np.radians(ring)), -np.cos(np.radians(ring)), 0 * ring], -1)
    up = np.tile([0, 0, 1.0], (97, 1))
    line = lie(ring, np.full(97, WAIST)) + out * 0.022
    strap(line, out, up, 0.027, 0.0050, lambda p: bind.one(len(p), "Hips"))
    # Across her chest.
    t = np.linspace(0, 1, 60)
    turn = np.interp(t, [0, 1], [-68, 44])
    z = np.interp(t, [0, 0.5, 1], [1.432, 1.250, 1.050])
    line = lie(turn, z)
    n = np.stack([np.sin(np.radians(turn)), -np.cos(np.radians(turn)), 0 * turn + 0.12], -1)
    way = np.gradient(line, axis=0)
    way /= np.linalg.norm(way, axis=1, keepdims=True)
    strap(line + n * 0.021, n, np.cross(n, way), 0.015, 0.0036, lambda p: bind.spine(p[:, 2]))
    for sign in (1, -1):
        line = arm_line(sign, 74)[-13:-3]
        grid, look = tube(line, lambda s, a: 0.0530 + 0.0030 * np.sin(np.pi * s) + 0 * a, 33)
        uv = np.stack(np.broadcast_arrays(np.linspace(0, 0.3, 33)[None], np.linspace(0, 0.08, len(line))[:, None]), -1)
        parts.append(part(grid, uv, weigh_arm(sign), True, keep=look))
    return glb.Mesh.join(parts)


# ---- silver -------------------------------------------------------------------------------------------------------


def torus(at, normal, big, small, around=48, rows=10, weigh=None, start=0.0, end=1.0):
    n = rig.unit(normal)
    u = rig.unit(np.cross(n, [0.3, 0.9, 0.2]))
    v = np.cross(n, u)
    a = np.linspace(start, end, around) * 2 * np.pi
    b = np.linspace(0, 2 * np.pi, rows)
    way = np.cos(a)[:, None] * u + np.sin(a)[:, None] * v
    grid = np.asarray(at) + way[:, None] * (big + small * np.cos(b))[None, :, None] + n * (small * np.sin(b))[None, :, None]
    middle = np.asarray(at) + way[:, None] * big
    return part(grid, np.zeros((*grid.shape[:2], 2)) + np.linspace(0, 1, rows)[None, :, None], weigh, end - start >= 1, keep=grid - middle)


def ball(at, r, weigh, squash=1.0, axis=(0, 0, 1)):
    a, b = np.meshgrid(np.linspace(0, np.pi, 11), np.linspace(0, 2 * np.pi, 19), indexing="ij")
    k = np.stack([np.sin(a) * np.cos(b), np.sin(a) * np.sin(b), np.cos(a)], -1)
    axis = rig.unit(axis)
    k2 = k - axis * ((k @ axis) * (1 - squash))[..., None]
    grid = np.asarray(at) + k2 * r
    m = part(grid, np.stack([a, b], -1) * 0.1, weigh, True, keep=k)
    m.normals[:] = rig_unit_rows(k + axis * ((k @ axis) * (1 / squash - 1))[..., None]).reshape(-1, 3)
    return m


def rig_unit_rows(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def silver():
    parts = []
    on = lambda name: (lambda p: bind.one(len(p), name))
    # The buckle is a little astrolabe.
    front = lie(np.array([0.0]), np.array([WAIST]))[0] + [0, -0.032, 0]
    for r, w in ((0.040, 0.0032), (0.031, 0.0016), (0.016, 0.0018)):
        parts.append(torus(front, (0, -1, 0), r, w, weigh=on("Hips")))
    parts.append(ball(front, 0.0085, on("Hips"), 0.7, (0, 1, 0)))
    for k in range(4):
        a = np.pi / 4 + k * np.pi / 2
        way = np.array([np.cos(a), 0, np.sin(a)])
        line, _ = path([front + way * 0.008, front + way * 0.022, front + way * 0.039], 6)
        grid, look = tube(line, lambda s, b: 0.0017 + 0 * b, 7)
        parts.append(part(grid, np.zeros((*grid.shape[:2], 2)), on("Hips"), True, keep=look))
    # Two rows of buttons on the lap.
    for z in (1.400, 1.335, 1.270, 1.205, 1.140, 1.085):
        for turn in (-17, 22):
            at = lie(np.array([turn]), np.array([z]))[0]
            out = np.array([np.sin(np.radians(turn)), -np.cos(np.radians(turn)), 0])
            parts.append(ball(at + out * 0.0180, 0.0088, lambda p: bind.spine(p[:, 2]), 0.45, out))
            parts.append(torus(at + out * 0.0175, out, 0.0088, 0.0012, 20, 7, lambda p: bind.spine(p[:, 2])))
    # Rims of the cuffs, discs in her ears, a clasp on the scarf.
    for sign in (1, -1):
        line = arm_line(sign, 74)
        for k, r in ((-13, 0.0550), (-4, 0.0555)):
            parts.append(torus(line[k], line[-1] - line[-6], r, 0.0022, 48, 8, weigh_arm(sign)))
    for sign in (1, -1):
        ear = np.array([sign * 0.0675, 0.010, 1.6235])
        parts.append(torus(ear + [0, 0, -0.010], (1, 0.2, 0), 0.0100, 0.0011, 32, 7, on("Head")))
        parts.append(torus(ear + [0, 0, -0.012], (1, -0.5, 0), 0.0065, 0.0009, 24, 7, on("Head")))
        parts.append(ball(ear + [0, 0, -0.025], 0.0030, on("Head")))
    clasp = np.array([0.045, -0.078, 1.462])
    for r in (0.0190, 0.0125):
        parts.append(torus(clasp, (0.35, -1, 0.1), r, 0.0020, 36, 8, on("Chest")))
    parts.append(ball(clasp, 0.0060, on("Chest")))
    # Silver piping down both edges of the skirt.
    s = np.linspace(0, 1, 60)
    for side in (1, -1):
        gap = SKIRT_FRONT + 15 * s**1.3
        turn = gap if side > 0 else 360 - gap
        line = base.coat_at(WAIST + (base.COAT_LOW - WAIST) * s, turn, -0.010 * step(0.04, 0.75, s) + 0.013 * step(0.10, 0, s))
        a = np.radians(turn)
        line[:, 2] += 0.018 * np.sin(a * 5 + 0.7) * s**3 + 0.030 * np.cos(a) * s**2
        grid, look = tube(line, lambda s, b: 0.0036 + 0 * b, 8)
        parts.append(part(grid, np.zeros((*grid.shape[:2], 2)), weigh_skirt, True, keep=look))
    parts += hat_silver()
    return glb.Mesh.join(parts)


# ---- the hat ------------------------------------------------------------------------------------------------------

HAT_AT = np.array([0.0, 0.030, 1.748])
HAT_LEAN = -0.20  # it sits back on her head, so the brim leaves her eyes free


def hat():
    """A wide brim that dips in front and behind, and a tall crown that has fallen over to her left. Felt, with a band."""
    a = np.linspace(0, 2 * np.pi, 97)
    head = np.stack([np.sin(a) * 0.104, -np.cos(a) * 0.124, 0 * a], -1)
    way = np.stack([np.sin(a), -np.cos(a), 0 * a], -1)
    on_head = lambda p: bind.one(len(p), "Head")
    lean = np.array([[1, 0, 0], [0, np.cos(HAT_LEAN), np.sin(HAT_LEAN)], [0, -np.sin(HAT_LEAN), np.cos(HAT_LEAN)]])
    put = lambda g: HAT_AT + g @ lean
    parts = []
    s = np.linspace(0, 1, 26)[:, None]
    wave = 0.016 * np.sin(a * 3 + 0.6) + 0.010 * np.sin(a * 5 + 2.0)
    drop = 0.012 * np.sin(s * np.pi) - (0.034 + 0.018 * np.cos(2 * a)[None]) * s**2 + wave[None] * s**2
    brim = head[None] + way[None] * ((0.172 + 0.016 * np.abs(np.sin(a))[None]) * s)[..., None] + np.array([0, 0, 1.0]) * drop[..., None]
    uv = np.stack(np.broadcast_arrays(a[None] * 0.15, s * 0.19), -1)
    for lift, up in ((0.0028, 1.0), (-0.0028, -1.0)):
        parts.append(part(put(brim + [0, 0, lift]), uv, on_head, True, keep=np.broadcast_to([0, 0, up], brim.shape)))
    edge = brim[-1]
    b = np.linspace(0, 2 * np.pi, 9)
    roll = edge[:, None] + way[:, None] * (np.cos(b)[None] * 0.0050)[..., None] + np.array([0, 0, 1.0]) * (np.sin(b)[None] * 0.0050)[..., None]
    parts.append(part(put(roll), np.zeros((97, 9, 2)), on_head, False, keep=roll - edge[:, None]))
    # The crown goes up, bends back and to her left, and its tip hangs.
    line, long = path([(0, 0, 0), (0, 0.004, 0.10), (0.012, 0.024, 0.20), (0.050, 0.070, 0.285), (0.110, 0.122, 0.315), (0.158, 0.160, 0.272)], 80)
    t = np.linspace(0, 1, 80)
    wide = np.interp(t, [0, 0.25, 0.5, 0.75, 0.93, 1], [1.0, 0.80, 0.56, 0.32, 0.12, 0.012])
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    side = np.cross(np.tile([0, 1.0, 0], (80, 1)), ahead)
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    fore = np.cross(ahead, side)
    dents = 1 + 0.07 * np.sin(t * 30 + 2 * np.sin(a[:, None] + 0.5)).T * step(0.18, 0.45, t)[:, None] * step(1.0, 0.7, t)[:, None] + 0.025 * np.sin(a[None] * 4 + t[:, None] * 6)
    crown = line[:, None] + side[:, None] * (np.sin(a)[None] * 0.104 * wide[:, None] * dents)[..., None] - fore[:, None] * (np.cos(a)[None] * 0.124 * wide[:, None] * dents)[..., None]
    crown[:, -1] = crown[:, 0]
    uv = np.stack(np.broadcast_arrays(a[None] * 0.15, t[:, None] * long), -1)
    parts.append(part(put(crown), uv, on_head, True, keep=crown - line[:, None]))
    # A dark lining closes the crown just over her hair.
    s = np.linspace(0.05, 1.02, 8)[:, None]
    lining = np.stack([np.sin(a)[None] * 0.104 * s, -np.cos(a)[None] * 0.124 * s, 0.020 + 0.030 * (1 - s**2) + 0 * a[None]], -1)
    parts.append(part(put(lining), np.zeros((8, 97, 2)), on_head, True, keep=np.broadcast_to([0, 0, -1.0], lining.shape)))
    return glb.Mesh.join(parts)


def hat_silver():
    """The band's two cords, a star on the band and one that hangs from the tip."""
    on_head = lambda p: bind.one(len(p), "Head")
    a = np.linspace(0, 2 * np.pi, 97)
    lean = np.array([[1, 0, 0], [0, np.cos(HAT_LEAN), np.sin(HAT_LEAN)], [0, -np.sin(HAT_LEAN), np.cos(HAT_LEAN)]])
    parts = []
    for z in (0.012, 0.040):
        k = 1.045 - z * 1.35
        ring = np.stack([np.sin(a) * 0.104 * k, -np.cos(a) * 0.124 * k + 0.0005, 0 * a + z], -1)
        grid, look = tube(ring, lambda s, b: 0.0026 + 0 * b, 8, (0, 0, 1.0))
        parts.append(part(HAT_AT + grid @ lean, np.zeros((97, 8, 2)), on_head, True, keep=look @ lean))
    star = lambda at, r: [torus(at, (0, -1, 0.1), r, r * 0.09, 36, 7, on_head)] + [spike(at, np.array([np.cos(k * np.pi / 4), -0.05, np.sin(k * np.pi / 4)]), r * (1.5 if k % 2 == 0 else 0.8), r * 0.16, on_head) for k in range(8)]
    parts += star(HAT_AT + np.array([0, -0.131, 0.026]) @ lean, 0.0150)
    tip = HAT_AT + np.array([0.158, 0.160, 0.272]) @ lean
    parts.append(torus(tip + [0, 0, -0.008], (0, 1, 0), 0.006, 0.0010, 20, 6, on_head))
    parts += star(tip + np.array([0, 0, -0.030]), 0.0110)
    return parts


def spike(at, way, long, thick, weigh):
    line = np.asarray(at) + np.linspace(0, 1, 6)[:, None] * rig.unit(way) * long
    grid, look = tube(line, lambda s, b: thick * (1 - s * 0.97) + 0 * b, 7)
    return part(grid, np.zeros((*grid.shape[:2], 2)), weigh, True, keep=look)
