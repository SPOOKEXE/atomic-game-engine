"""The gown: a halter front, a bare diagonal back, slim to the knee, then a wide pleated train. Blender axes."""
import numpy as np

import queen_rig as rig
from queen_bind import step
from queen_body import TORSO, trunk
from queen_sculpt import Curve, ellipsoid, smin

F32 = np.float32
KNEE = 0.52
UP = 104  # rows of cloth above the knee


def form(p):
    """The dressed figure the cloth lies on: her trunk and the shape of the bodice."""
    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    d = trunk(q)
    d = smin(d, ellipsoid(q, (0.0560, -0.0620, 1.2900), (0.0560, 0.0520, 0.0600)), 0.055)
    # Cloth spans the hollow between and falls straight from there to the waist.
    return smin(d, ellipsoid(q, (0.0, -0.0560, 1.2780), (0.0680, 0.0500, 0.0900)), 0.045)


def top_edge(turn):
    """Height of the gown's upper edge at `turn` degrees from the front, positive to her left."""
    return EDGE(np.asarray(turn))[..., 0]


EDGE = Curve([(-180, 1.300), (-150, 1.345), (-120, 1.372), (-95, 1.362), (-75, 1.368), (-55, 1.410), (-38, 1.468), (-28, 1.487), (0, 1.487),
              (28, 1.487), (38, 1.468), (55, 1.410), (75, 1.368), (95, 1.345), (120, 1.290), (150, 1.262), (180, 1.300)])


def lie(turn, z):
    """The form's surface at a turn from the front and a height, looked for along a level ray from the middle."""
    turn, z = np.broadcast_arrays(np.radians(turn), z)
    shape = z.shape
    away = np.stack([np.sin(turn), -np.cos(turn), np.zeros(shape)], -1).reshape(-1, 3)
    c = TORSO.section(z.reshape(-1))[:, 3]
    middle = np.stack([np.zeros(len(c)), c, z.reshape(-1)], 1)
    low, high = np.full(len(c), 0.01), np.full(len(c), 0.26)
    for _ in range(18):
        mid = (low + high) / 2
        out = form((middle + away * mid[:, None]).astype(F32)) > 0
        high = np.where(out, mid, high)
        low = np.where(out, low, mid)
    return (middle + away * high[:, None]).reshape(*shape, 3)


def hem(turn):
    """Where the hem lies on the floor: round her feet in front, a long fan behind."""
    t = (turn + 180) % 360 - 180
    behind = 180 - np.abs(t)  # 0 at the back
    side = np.sign(t)
    fan = 1 - step(18, 96, behind)
    reach = 0.33 + (2.45 - 0.33) * fan ** 1.4 - 0.10 * fan * (behind / 40) ** 2 * (behind < 40)
    way = np.radians(180 - behind * (0.52 + 0.48 * step(20, 110, behind)))
    return np.stack([side * np.sin(way) * reach, -np.cos(way) * reach + 0.02, np.zeros_like(reach)], -1)


def fold(phase, sharp=0.0):
    """One round fold for each turn of `phase`, 0 in the valley to 1 on the ridge; `sharp` leans it over like a knife pleat."""
    phase = phase + sharp * np.sin(phase)
    return (0.5 + 0.5 * np.cos(phase)) ** 0.75


GATHER = (-52.0, 1.045)  # where the hip's drapes are drawn together: degrees from the front, and height


# The drapes, each a line over the unrolled figure: how high it stands, how wide it is, then its points in degrees from the
# front (her left is above 0) and heights. The cloth crosses over from under her left arm, and all of the skirt hangs from the gather.
DRAPES = (
    (0.0060, 0.013, (-150, 1.155), (-95, 1.125), (-40, 1.135), (10, 1.170), (55, 1.225), (95, 1.290)),
    (0.0062, 0.013, (-140, 1.172), (-90, 1.146), (-40, 1.160), (8, 1.198), (48, 1.255), (85, 1.318)),
    (0.0058, 0.013, (-120, 1.190), (-85, 1.170), (-42, 1.187), (2, 1.228), (38, 1.285), (72, 1.345)),
    (0.0048, 0.013, (-105, 1.212), (-78, 1.198), (-44, 1.216), (-6, 1.258), (26, 1.312)),
    (0.0060, 0.013, (-170, 1.135), (-95, 1.106), (-20, 1.120), (35, 1.158), (85, 1.215), (130, 1.255)),
    (0.0080, 0.020, (95, 1.260), (140, 1.200), (190, 1.160), (235, 1.135)),
    (0.0070, 0.018, (105, 1.215), (150, 1.155), (200, 1.115), (245, 1.095)),
    (0.0115, 0.020, (-52, 1.062), (-20, 1.042), (20, 1.042), (70, 1.065), (125, 1.090)),
    (0.0140, 0.025, (-52, 1.048), (-22, 1.000), (15, 0.972), (65, 0.975), (130, 1.010)),
    (0.0160, 0.030, (-50, 1.034), (-25, 0.950), (10, 0.890), (60, 0.862), (125, 0.885)),
    (0.0175, 0.034, (-49, 1.020), (-30, 0.895), (0, 0.800), (45, 0.735), (100, 0.715)),
    (0.0175, 0.036, (-48, 1.005), (-35, 0.850), (-12, 0.725), (22, 0.620), (55, 0.550)),
    (0.0165, 0.032, (-50, 0.995), (-43, 0.820), (-32, 0.680), (-18, 0.540)),
    (0.0150, 0.028, (-54, 0.995), (-60, 0.820), (-64, 0.680), (-66, 0.530)),
    (0.0120, 0.022, (-54, 1.056), (-90, 1.030), (-140, 1.030), (-190, 1.060), (-235, 1.090)),
    (0.0150, 0.028, (-54, 1.040), (-90, 0.965), (-140, 0.925), (-190, 0.940), (-240, 0.990)),
    (0.0170, 0.033, (-55, 1.022), (-85, 0.890), (-125, 0.805), (-175, 0.785), (-225, 0.815)),
    (0.0170, 0.035, (-55, 1.005), (-78, 0.830), (-105, 0.700), (-140, 0.610), (-170, 0.570)),
)


def drapes(turn, z):
    """How far the cloth stands off the form above the knee, in metres, at a turn and a height."""
    turn, z = np.broadcast_arrays(np.asarray(turn, float), z)
    a = np.radians(turn)
    front = step(-0.25, 0.35, np.cos(a))
    # Fine pleats fan down from the collar over the bust and are gone below it.
    fan = np.arctan2(np.sin(a) * 0.125, np.maximum(1.545 - z, 0.02))
    out = 0.0028 * step(1.250, 1.360, z) * front * fold(fan * 46) * (0.55 + 0.45 * step(1.48, 1.36, z))
    stand = np.zeros(z.shape)
    for high, wide, *points in DRAPES:
        points = np.array(points, float)
        far = np.concatenate([[0], np.cumsum(np.hypot(np.diff(points[:, 0]) * 0.0027, np.diff(points[:, 1])))])
        t = np.linspace(0, 1, 90)
        line = Curve(np.column_stack([far, points]))(t * far[-1])
        lx, lz = np.radians(line[:, 0]) * 0.155, line[:, 1]
        wx, wz = np.gradient(lx), np.gradient(lz)
        long = np.hypot(wx, wz)
        for round_ in (-360, 0, 360):
            x = np.radians(turn + round_) * 0.155
            close = (x > lx.min() - 0.12) & (x < lx.max() + 0.12) & (z > lz.min() - 0.12) & (z < lz.max() + 0.12)
            if not close.any():
                continue
            dx, dz = x[close][:, None] - lx, z[close][:, None] - lz
            k = np.argmin(dx**2 + dz**2, 1)
            rows = np.arange(len(k))
            dx, dz = dx[rows, k], dz[rows, k]
            off = np.hypot(dx, dz) * np.sign(dz * np.abs(wx[k]) - dx * wz[k] * np.sign(wx[k] + 1e-12) + 1e-12)
            # Soft above, and it tucks under itself below. Narrow where it starts, dying out at its end.
            w = wide * (0.42 + 0.58 * step(0.0, 0.35, t[k]))
            rise = np.where(off > 0, np.exp(-((off / w) ** 2)), np.exp(-((off / (w * 0.42)) ** 2)))
            rise *= step(0.0, 0.06, t[k]) * step(1.0, 0.62, t[k])
            stand[close] = np.maximum(stand[close], high * rise)
    out += stand
    out += 0.0100 * np.exp(-(((np.radians((turn - GATHER[0] + 180) % 360 - 180) * 0.155 / 0.030) ** 2 + ((z - GATHER[1]) / 0.028) ** 2)))
    # Long soft lines down the thighs run into the flutes below the knee.
    out += 0.0050 * step(0.74, 0.56, z) * fold(flutes(a), 0.2)
    return out


def flutes(a):
    """The phase of the folds that open below the knee: fifteen round her, no two of one width."""
    return a * 15 + 0.95 * np.sin(a * 4 + 0.7) + 0.6 * np.sin(a * 7 + 2.1)


def build(rows_up=UP, rows_down=52, columns=240):
    # More columns behind, where the train spreads.
    u = np.linspace(0, 1, columns + 1)
    raw = np.linspace(-180, 180, 4001)
    dense = 1 + 1.7 * (1 - step(30, 110, 180 - np.abs(raw)))
    grown = np.concatenate([[0], np.cumsum((dense[1:] + dense[:-1]) / 2)])
    turn = np.interp(u, grown / grown[-1], raw)
    top = top_edge(turn)
    s = np.linspace(0, 1, rows_up)[:, None]
    z = top[None] * (1 - s) + KNEE * s
    upper = lie(turn[None], z)
    n = smooth_normals(upper, True)
    lift = 0.0035 + drapes(turn[None], z) * (step(0.0, 0.05, s) * 0.85 + 0.15)
    upper = upper + n * lift[..., None]
    # Below the knee: a curve that falls, meets the floor and runs out to the hem.
    start, end = upper[-1], hem(turn)
    flat = end - start
    flat[:, 2] = 0
    length = np.linalg.norm(flat, axis=1, keepdims=True)
    t = np.linspace(0, 1, rows_down + 1)[1:, None, None] ** 1.12
    fall = step(0.25, 1.6, length)
    slope = (upper[-1] - upper[-3])
    p1 = start + slope * (0.17 + 0.03 * fall) / np.maximum(-slope[:, 2:3], 1e-3)
    p2 = start + flat * (0.42 - 0.14 * fall) + np.array([0, 0, -1]) * start[:, 2:3] * (0.88 + 0.12 * fall)
    lower = (1 - t) ** 3 * start + 3 * (1 - t) ** 2 * t * p1 + 3 * (1 - t) * t**2 * p2 + t**3 * end
    grid = np.concatenate([upper, lower])
    n = smooth_normals(grid, True)[rows_up:]
    n[..., 2] = np.maximum(n[..., 2], 0)
    n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)
    # Soft flutes in front, knife pleats behind that widen as the train opens and roll at its edge.
    a, w = np.radians(turn)[None], t[:, :, 0]
    behind = 1 - step(35, 105, 180 - np.abs(turn))[None]
    ruffle = 1 + 0.42 * np.sin(a * 4 + 1.0) + 0.30 * np.sin(a * 9 + 2.0)
    flute = 0.030 * step(0.0, 0.95, w) * ruffle * fold(flutes(a) + 0.7 * np.sin(w * 4 + a * 3) * w, 0.35)
    pleat = (0.013 + 0.040 * step(0.10, 0.85, w)) * fold(a * 25 + 0.9 * np.sin(w * 3.2 + a * 2), 0.55) * step(0, 0.10, w) * (0.75 + 0.25 * np.sin(a * 9 + 1.3))
    lift = flute * (1 - behind) + pleat * behind
    lower = lower + n * lift[..., None]
    # Long slow waves where the train lies, and a curled hem.
    far = behind * step(0.35, 0.8, w)
    lower[..., 2] += far * 0.020 * (0.5 + 0.5 * np.sin(w * 13 + a * 6)) + behind * 0.030 * step(0.93, 1.0, w) * (0.5 + 0.5 * np.sin(a * 25 * 0.5 + 0.4)) ** 2
    lower[..., 2] += (1 - behind) * 0.022 * step(0.86, 1.0, w) * (0.5 + 0.5 * np.sin(flutes(a) + 2.6)) ** 1.5
    lower[..., 2] = np.maximum(lower[..., 2], 0.004)
    grid = np.concatenate([upper, lower])
    grid[:, -1] = grid[:, 0]
    tail = np.concatenate([np.minimum((KNEE - z) * 0.8, 0), np.broadcast_to(w, (rows_down, columns + 1))])
    return grid, tail, turn


def sheet(rows, columns, flip=False):
    """Triangles of a grid of points, rows by columns."""
    a = (np.arange(rows - 1)[:, None] * columns + np.arange(columns - 1)[None]).ravel()
    b, c, d = a + 1, a + columns, a + columns + 1
    t = np.concatenate([np.stack([a, c, b], 1), np.stack([b, c, d], 1)])
    return t[:, ::-1] if flip else t


def smooth_normals(grid, wrap=False):
    """Normals of a grid from its own tangents."""
    down = np.gradient(grid, axis=0)
    if wrap:
        wide = np.concatenate([grid[:, -2:-1], grid, grid[:, 1:2]], 1)
        across = (wide[:, 2:] - wide[:, :-2]) / 2
    else:
        across = np.gradient(grid, axis=1)
    n = np.cross(down, across)
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-12)


def ribbon(line, out, wide, thick, closed, rows=7):
    """A soft band round `line`: `wide` along its height, `thick` off the skin. Answers a grid and its normals."""
    up = np.array([0, 0, 1.0])
    turn = np.linspace(0, 2 * np.pi, rows + 1)
    grid = line[None] + up * (np.sin(turn) * wide)[:, None, None] + out[None] * (np.cos(turn) * thick)[:, None, None]
    return grid, smooth_normals(grid, closed)


def make():
    from queen_bind import gown
    import queen_glb as glb

    grid, tail, turn = build()
    n = smooth_normals(grid, True)
    rows, columns = tail.shape
    v = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(grid, axis=0), axis=2).mean(1))])
    # The bodice keeps the upper half of the picture, the train the lower.
    v = np.interp(v, [0, v[UP - 1], v[-1]], [0.985, 0.50, 0.03])
    u = np.broadcast_to(np.linspace(0.005, 0.995, columns), tail.shape)
    uv = np.stack([u, np.broadcast_to(v[:, None], tail.shape)], -1)
    p = grid.reshape(-1, 3)
    joints, weights = glb.top_four(gown(p, tail.ravel()))
    parts = [glb.Mesh(p, n.reshape(-1, 3), uv.reshape(-1, 2), sheet(rows, columns), joints, weights)]
    # A lining below the knee, for where a step or the seat lifts the hem and shows its inside.
    q = (grid[UP - 6:] - n[UP - 6:] * 0.004).reshape(-1, 3)
    joints, weights = glb.top_four(gown(grid[UP - 6:].reshape(-1, 3), tail[UP - 6:].ravel()))
    cells = sheet(rows - UP + 6, columns)
    parts.append(glb.Mesh(q, -n[UP - 6:].reshape(-1, 3), np.tile([0.5, 0.012], (len(q), 1)), cells, joints, weights))
    away = np.stack([np.sin(np.radians(turn)), -np.cos(np.radians(turn)), 0 * turn], -1)

    def band(line, out, wide, thick):
        g, m = ribbon(line, out, wide, thick, True)
        m = m * np.sign((m * (g - line[None])).sum())
        q = g.reshape(-1, 3)
        joints, weights = glb.top_four(gown(q, np.full(len(q), -1.0)))
        spot = np.stack([np.broadcast_to(np.linspace(0, 1, g.shape[1]), g.shape[:2]), np.full(g.shape[:2], 0.012)], -1)
        parts.append(glb.Mesh(q, m.reshape(-1, 3), spot.reshape(-1, 2), sheet(*g.shape[:2]), joints, weights))

    # A rolled edge along the neckline and the collar the halter hangs from.
    band(grid[0] - away * 0.0005, away, 0.0032, 0.0030)
    ring = np.linspace(-180, 180, 73)
    around = np.stack([np.sin(np.radians(ring)), -np.cos(np.radians(ring)), 0 * ring], -1)
    band(lie(ring, np.full(73, 1.4935)) + around * 0.0012, around, 0.0085, 0.0034)
    paint_gown(parts[0], tail, turn, grid)
    return glb.Mesh.join(parts)


def paint_gown(cloth, tail, turn, grid, size=2048):
    """Ice white silk, blue in the folds, with frost ferns and stars along the hem; and its fine creases as a normal map."""
    from queen_paint import bake, noise, rgb, save, spread

    n = smooth_normals(grid, True)
    # How deep a point lies between its neighbours, for the blue in the folds.
    wide = np.concatenate([grid[:, -9:-1], grid, grid[:, 1:9]], 1)
    around = sum(np.roll(wide, k, 1) for k in (-6, -4, -2, 2, 4, 6))[:, 8:-8] / 6
    deep = ((around - grid) * n).sum(-1)
    scale = np.linalg.norm(np.diff(wide, axis=1), axis=2)[:, 8:8 + grid.shape[1]] * 4 + 0.004
    hollow = np.clip(deep / scale * 2.4, -1, 1)
    # Over the bust only the pleats are shaded, never the figure.
    hollow = hollow * (1 - 0.75 * step(1.20, 1.27, grid[..., 2]))
    # Metres along the hem and up from it.
    edge = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(grid[-1], axis=0), axis=1))])
    long = np.concatenate([np.cumsum(np.linalg.norm(np.diff(grid, axis=0), axis=2)[::-1], axis=0)[::-1], np.zeros((1, grid.shape[1]))])
    fields = np.stack([hollow, np.broadcast_to(edge / edge[-1], hollow.shape), long, grid[..., 2], np.broadcast_to(np.radians(turn), hollow.shape)], -1).reshape(-1, 5)
    mask, (got,) = bake(size, cloth.uvs, cloth.triangles, fields)
    h, along, up, z, a = np.moveaxis(got.astype(float), -1, 0)
    silk, blue, dark = rgb(236, 243, 254), rgb(116, 170, 234), rgb(52, 92, 172)
    mix = lambda c, k, t: c * (1 - t[..., None]) + k * t[..., None]
    colour = np.ones((size, size, 3)) * silk
    # Cooler from the waist to the knee, white again in the train, as in the painting.
    colour = mix(colour, blue, 0.62 * np.exp(-(((z - 0.55) / 0.30) ** 2)) * step(2.6, 0.7, up))
    colour = mix(colour, rgb(168, 194, 232), 0.45 * np.exp(-(((z - 1.17) / 0.10) ** 2)))
    colour = mix(colour, blue, np.clip(h, 0, 1) * 0.90)
    colour = mix(colour, dark, np.clip(h - 0.25, 0, 1) * 0.80)
    colour = mix(colour, rgb(255, 255, 255), np.clip(-h, 0, 1) * 0.6)
    frost = np.zeros((size, size))
    whole = edge[-1]
    s = along * whole
    # Two fine cords that follow the hem, and between them stars with frost ferns.
    for at, thick in ((0.045, 0.0040), (0.060, 0.0016), (0.262, 0.0026), (0.272, 0.0012)):
        frost = np.maximum(frost, np.exp(-(((up - at) / thick) ** 4)))
    pitch = whole / round(whole / 0.235)
    cell = (s / pitch) % 1 - 0.5
    cx, cy = cell * pitch, up - 0.160
    frost = np.maximum(frost, star(cx, cy, 0.078))
    frost = np.maximum(frost, star((((s / pitch) + 0.5) % 1 - 0.5) * pitch, up - 0.115, 0.034) * 0.9)
    frost = np.maximum(frost, star((((s / pitch) + 0.5) % 1 - 0.5) * pitch, up - 0.345, 0.030) * 0.8)
    frost *= (z < 0.6)
    colour = mix(colour, rgb(96, 158, 232), frost * 0.80)
    weave = noise((size, size), (size // 4, size // 4), 4)
    colour *= (1 + 0.012 * weave)[..., None]
    colour[int(size * 0.980):] = rgb(226, 238, 255)
    mask[int(size * 0.980):] = True
    colour = spread(colour, mask)
    save("dress-color.png", np.clip(colour, 0, 1))
    # Creases run down the skirt; the bodice has them across.
    v = np.linspace(1, 0, size)[:, None]
    crease = 0.7 * noise((size, size), (5, 90), 1) + 0.5 * noise((size, size), (9, 210), 2)
    slant = 0.6 * noise((size, size), (60, 26), 3) + 0.4 * noise((size, size), (120, 50), 6)
    height = (crease * step(0.62, 0.48, v) + slant * 0.7 * step(0.48, 0.62, v)) * 3.0 + frost * 1.6
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / 2
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / 2
    m = np.stack([-dx, dy, np.ones_like(dx)], -1)
    m /= np.linalg.norm(m, axis=-1, keepdims=True)
    half = (m[::2, ::2] + m[1::2, ::2] + m[::2, 1::2] + m[1::2, 1::2]) / 4
    save("dress-normal.png", half * 0.5 + 0.5, "normal")


def star(x, y, r):
    """A six armed frost star of radius `r` round the origin: 1 on its lines."""
    a = np.arctan2(y, x)
    far = np.hypot(x, y) / r
    a = np.abs((a + np.pi / 6 + np.pi / 2) % (np.pi / 3) - np.pi / 6)
    u, v = far * np.cos(a), far * np.sin(a)
    ink = np.exp(-((v / 0.030) ** 4)) * (u < 1)
    for at, long in ((0.34, 0.20), (0.56, 0.24), (0.76, 0.15)):
        # Side twigs at sixty degrees.
        off = (u - at) * 0.866 - v * 0.5
        run = (u - at) * 0.5 + v * 0.866
        ink = np.maximum(ink, np.exp(-((off / 0.026) ** 4)) * (run > 0) * (run < long))
    ink = np.maximum(ink, np.exp(-(((u - 0.20) / 0.030) ** 4)))
    return ink * (far < 1.02)
