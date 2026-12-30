"""Her skin and eyes: the shared clay with a face of her own, long ears, fair skin with freckles, and grey-blue eyes."""
import numpy as np

import mage_base as base
import queen_body as clay
import queen_skin as tools
from mage_base import glb, rig
from queen_bind import skin as weigh, step
from queen_paint import bake, noise, rgb, save, spread
from queen_sculpt import bump, chunked, ellipsoid, flat_cone, smax, smin

F32 = np.float32
SIZE = 2048
_plain = clay.body


def body(p):
    """The clay with rounder cheeks, a broader nose, fuller lips, a softer jaw and a firmer brow."""
    d = _plain(p)
    near = (p[:, 2] > 1.53) & (p[:, 2] < 1.74) & (p[:, 1] < 0.02) & (np.abs(p[:, 0]) < 0.09)
    if near.any():
        q = p[near].copy()
        q[:, 0] = np.abs(q[:, 0])
        q = clay.shorten(q)
        e = d[near]
        e = smin(e, ellipsoid(q, (0.0098, -0.0838, 1.6136), (0.0058, 0.0092, 0.0056)), 0.0060)
        e = smin(e, ellipsoid(q, (0.0, -0.0905, 1.6160), (0.0082, 0.0074, 0.0066)), 0.0070)
        e -= 0.0016 * bump(q, (0.0, -0.0850, 1.5965), (0.0165, 0.016, 0.0042))
        e -= 0.0019 * bump(q, (0.0, -0.0850, 1.5868), (0.0150, 0.016, 0.0046))
        e -= 0.0034 * bump(q, (0.0420, -0.0640, 1.6260), (0.0170, 0.026, 0.0150))
        e -= 0.0024 * bump(q, (0.0460, -0.0400, 1.5880), (0.0180, 0.030, 0.0160))
        e -= 0.0020 * bump(q, (0.0, -0.0780, 1.5640), (0.0140, 0.020, 0.0080))
        d[near] = e
    # Long ears that sweep back and a little up.
    side = (np.abs(p[:, 0]) > 0.055) & (p[:, 2] > 1.60) & (p[:, 2] < 1.76)
    if side.any():
        q = p[side].copy()
        q[:, 0] = np.abs(q[:, 0])
        root, tip = np.array([0.0690, 0.026, 1.6520], F32), np.array([0.1420, 0.082, 1.7060], F32)
        blade = flat_cone(q, root, tip, 0.0170, 0.0016, 0.30, (0.62, -0.78, 0.0))
        bowl = flat_cone(q, root + [0.006, -0.008, 0], root + (tip - root) * 0.72 + [0.004, -0.006, 0], 0.0095, 0.0020, 0.50, (0.62, -0.78, 0.0))
        d[side] = smin(d[side], smax(blade, -bowl, 0.003), 0.007)
    return d


def covered(p):
    """How far under her clothes a point is: only the head, the throat and the hands show."""
    far = (np.abs(p[:, 0]) - rig.SHOULDER[0]) * 1.0
    wrist = rig.AT[rig.SLOT["LeftHand"]]
    along = (np.stack([np.abs(p[:, 0]), p[:, 1], p[:, 2]], 1) - wrist) @ rig.FOREARM_WAY
    return np.where(far > 0.02, -along - 0.015, 1.425 - p[:, 2])


FAIR, WARM, DEEP = rgb(238, 206, 186), rgb(230, 146, 128), rgb(158, 86, 76)
LIP, LIP_DEEP, HAIR = rgb(204, 120, 116), rgb(136, 62, 66), rgb(168, 160, 160)
over = tools.over


def paint(p, n):
    """Colour and roughness of the skin at places on it."""
    true = p.copy().astype(F32)
    true[:, 0] = np.abs(true[:, 0])
    q = np.where(p[:, 2:3] > 1.50, clay.shorten(true), true)
    x, y, z = q[:, 0].astype(float), p[:, 1], q[:, 2].astype(float)
    spot = lambda at, reach: np.exp(-((((q - np.asarray(at, F32)) / np.asarray(reach, F32)) ** 2).sum(1)))
    colour = np.tile(FAIR, (len(p), 1))
    rough = np.full(len(p), 0.50)
    near = np.clip(chunked(body, (p + n * 0.0040).astype(F32)) / 0.0040, 0, 1)
    wide = np.clip(chunked(body, (p + n * 0.0160).astype(F32)) / 0.0160, 0, 1)
    colour = over(colour, rgb(206, 150, 134), 0.35 * (1 - wide))
    colour = over(colour, DEEP, 0.70 * (1 - near) ** 1.3)
    head = z > 1.50
    front = head & (y < 0)
    # Light catches the brow, the bridge and the cheekbones, warmth lies in the cheeks and the ears.
    colour = over(colour, rgb(250, 226, 210), 0.45 * spot((0, -0.085, 1.700), (0.034, 0.05, 0.020)) + 0.42 * spot((0.046, -0.064, 1.640), (0.017, 0.04, 0.010))
                  + 0.40 * spot((0, -0.095, 1.632), (0.006, 0.03, 0.022)) + 0.25 * spot((0, -0.083, 1.566), (0.014, 0.02, 0.009)))
    warm = 0.50 * spot((0.040, -0.066, 1.622), (0.021, 0.05, 0.015)) + 0.34 * spot((0, -0.100, 1.6150), (0.012, 0.02, 0.008)) + 0.45 * spot((0.074, 0.022, 1.645), (0.014, 0.024, 0.034))
    along, thumb, back = rig.hand_axes()
    for finger in rig.FINGERS:
        for k, amount in ((1, 0.30), (2, 0.24)):
            colour = over(colour, DEEP, amount * spot(rig.AT[rig.SLOT[f"Left{finger}{k}"]] + back * 0.006, (0.0070,) * 3))
    colour = over(colour, WARM, np.clip(warm, 0, 0.7))
    # The palms are lighter than the backs of the hands.
    wrist = rig.AT[rig.SLOT["LeftHand"]]
    turned = n * np.sign(np.where(p[:, :1] == 0, 1, p[:, :1])) ** [1, 0, 0]
    hand = step(0.0, 0.03, (true - wrist) @ along) * step(0.1, 0.6, -(turned @ back))
    colour = over(colour, rgb(240, 196, 178), 0.75 * hand)

    # Freckles over the nose and the cheeks, no two of one size.
    rng = np.random.default_rng(23)
    freckle = np.zeros(len(p))
    sx = p[:, 0]
    band = front & (z > 1.602) & (z < 1.652)
    for _ in range(210):
        fx = rng.normal(0, 0.030)
        fz = 1.628 + rng.normal(0, 0.0085) - 0.10 * abs(fx)
        size = rng.uniform(0.00035, 0.00095)
        freckle[band] = np.maximum(freckle[band], rng.uniform(0.35, 0.8) * np.exp(-(((sx[band] - fx) ** 2 + (z[band] - fz) ** 2) / size**2)))
    colour = over(colour, rgb(186, 118, 86), 0.55 * freckle)

    # The eyes: a cool shade over the lid and a dark line at the lashes that draws out at the corner.
    turn, height, r = clay.eye_angles(true)
    lids = (front & (np.abs(turn) < 105)) * step(clay.R + 0.022, clay.R + 0.004, r)
    turned = np.clip(turn, clay.INNER, clay.OUTER)
    up, down = clay.UPPER_LID(turned)[:, 0], clay.LOWER_LID(turned)[:, 0]
    ends = step(clay.INNER - 4, clay.INNER + 16, turn) * step(clay.OUTER + 24, clay.OUTER - 2, turn)
    above, below = height - up, down - height
    soft = lids * ends
    outer = 0.30 + 0.70 * step(-46, -14, turn)
    shine = soft * outer * step(34, 6, above) * (above > -3)
    colour = over(colour, rgb(128, 134, 176), 0.40 * shine)
    colour = over(colour, rgb(16, 10, 14), soft * outer * 0.96 * step(8.5, 2.6, above) * (above > -6))
    colour = over(colour, rgb(140, 92, 92), soft * 0.55 * step(4.0, 0.6, below) * (below > -6) * step(-40, 30, turn))
    rough = rough - 0.16 * shine

    line, top, low = clay.lip_lines(x)
    top, low = top + 0.0008, low - 0.0010
    mouth = front & (x < 0.024) & (np.abs(z - line) < 0.015) & (y < -0.055)
    ends = step(0.0206, 0.0165, x)
    red = np.where(z > line, step(top + 0.0008, top - 0.0020, z), step(low - 0.0006, low + 0.0030, z)) * mouth * ends
    colour = over(colour, LIP, 0.80 * red)
    colour = over(colour, LIP_DEEP, 0.70 * red * np.exp(-(((z - line) / 0.0016) ** 2)))
    colour = over(colour, rgb(240, 176, 170), 0.35 * red * np.exp(-(((z - (line + low) / 2) / 0.0018) ** 2) - (x / 0.0080) ** 2))
    rough = rough - 0.20 * red

    # Brows: full and dark, hair by hair.
    rng = np.random.default_rng(12)
    brow = front & (x > 0.006) & (x < 0.062) & (z > 1.670) & (z < 1.702)
    if brow.any():
        bx, bz = x[brow], z[brow]
        ink = np.zeros(len(bx))
        arch = lambda t: (0.0115 + 0.0420 * t, 1.6806 + 0.0068 * np.sin(np.pi * np.clip(t * 0.82 + 0.05, 0, 1)) - 0.0030 * t)
        for _ in range(330):
            t = rng.uniform(0, 1) ** 0.9
            ax, az = arch(t)
            az += rng.uniform(-1, 1) * (0.0036 * (1 - t) ** 0.6 + 0.0008)
            lean = np.radians(np.interp(t, [0, 0.25, 0.7, 1], [72, 30, 8, -20]) + rng.normal(0, 8))
            long = 0.0066 * (1 - 0.35 * t) * rng.uniform(0.8, 1.2)
            dx, dz = np.cos(lean), np.sin(lean)
            s = np.clip(((bx - ax) * dx + (bz - az) * dz) / long, 0, 1)
            off = np.hypot(bx - ax - s * long * dx, bz - az - s * long * dz)
            ink = 1 - (1 - ink) * (1 - 0.6 * np.exp(-((off / (0.00034 * (1.15 - 0.7 * s))) ** 2)))
        t = np.clip((bx - 0.0115) / 0.0420, 0, 1)
        haze = np.exp(-(((bz - arch(t)[1]) / (0.0038 * (1 - t) ** 0.6 + 0.0010)) ** 2)) * step(0.008, 0.015, bx) * step(0.0550, 0.048, bx)
        colour[brow] = over(colour[brow], HAIR, np.clip(0.5 * haze + 0.85 * ink, 0, 0.95))
    # The scalp under the cropped sides.
    colour = over(colour, rgb(196, 196, 206), 0.80 * step(1.712, 1.728, z + 0.42 * np.maximum(y + 0.03, 0)) * head)
    return np.clip(colour, 0, 1), np.clip(rough, 0.15, 1)


def make(fine=1.0):
    # The shared makers look these up when they run.
    tools.body, tools.covered = body, covered
    # The box her head is cut from has to hold the ears.
    cut = tools.mesh
    tools.mesh = lambda field, low, high, fine: cut(field, *((low, high) if high[0] > 0.5 else ((-0.16, *low[1:]), (0.16, *high[1:]))), fine)
    parts = []
    for name, (p, n, t) in zip(("head", "trunk"), tools.shapes(fine, 20000, 17000)):
        uv = tools.islands(p, n, t, name)
        q, m, uv, t = tools.split(p, n, t, uv)
        joints, weights = glb.top_four(weigh(q))
        parts.append(glb.Mesh(q, m, uv, t, joints, weights))
    whole = glb.Mesh.join(parts)
    mask, (at, look) = bake(SIZE, whole.uvs, whole.triangles, whole.places, whole.normals)
    colour, rough = np.zeros((SIZE, SIZE, 3)), np.zeros((SIZE, SIZE, 1))
    n = look[mask] / np.maximum(np.linalg.norm(look[mask], axis=1, keepdims=True), 1e-6)
    c, r = paint(at[mask].astype(float), n)
    # Pores, so the light breaks up when the camera is near.
    grain = noise((SIZE, SIZE), (900, 900), 4) * 0.6 + noise((SIZE, SIZE), (300, 300), 5) * 0.4
    colour[mask], rough[mask] = c * (1 + 0.05 * grain[mask])[:, None], (r + 0.05 * grain[mask])[:, None]
    save("skin-color.png", spread(colour, mask))
    save("skin-rough.png", spread(rough, mask)[::2, ::2], "roughness")
    height = grain * 0.30
    dx, dy = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) / 2, (np.roll(height, -1, 0) - np.roll(height, 1, 0)) / 2
    m = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save("skin-normal.png", (m / np.linalg.norm(m, axis=-1, keepdims=True))[::2, ::2] * 0.5 + 0.5, "normal")
    return glb.Mesh.join(parts)


def paint_eyes(size=1024):
    """Grey-blue irises, pale round the pupil; the right half holds the lashes' tones."""
    v, u = np.meshgrid((np.arange(size) + 0.5) / size, (np.arange(size) + 0.5) / size, indexing="ij")
    x, y = (u - 0.25) / 0.245, ((1 - v) - 0.75) / 0.245
    r, a = np.hypot(x, y) * 100, np.arctan2(y, x)
    ring = np.linspace(0, 1, 2048, endpoint=False)
    rng = np.random.default_rng(8)
    lines = sum(np.sin(2 * np.pi * (ring * k + rng.uniform())) * g for k, g in ((31, 0.5), (57, 0.6), (89, 0.7), (143, 0.6)))
    spoke = np.interp((a / (2 * np.pi)) % 1, ring, lines, period=1) / 1.4
    iris, pupil = 23.5, 8.8
    mix = lambda c, colour, t: c * (1 - t[..., None]) + colour * t[..., None]
    c = np.ones((size, size, 3)) * rgb(228, 224, 218)
    c = mix(c, rgb(176, 120, 104), 0.40 * step(34, 70, r))
    f = np.clip((r - pupil) / (iris - pupil), 0, 1)
    iris_colour = mix(np.ones_like(c) * rgb(196, 210, 224), rgb(116, 144, 182), step(0.08, 0.50, f + 0.14 * spoke))
    iris_colour = mix(iris_colour, rgb(58, 82, 128), step(0.55, 0.98, f + 0.10 * spoke))
    iris_colour = iris_colour * (1 + 0.24 * spoke * np.sin(np.pi * f))[..., None]
    iris_colour = mix(iris_colour, rgb(18, 24, 46), step(0.80, 1.0, f) * 0.9)
    iris_colour = mix(iris_colour, rgb(214, 232, 250), 0.45 * np.exp(-(((x * 100) / 11) ** 2 + ((y * 100 + 11) / 6.5) ** 2)) * step(0.1, 0.4, f) * step(1, 0.8, f))
    iris_colour = mix(iris_colour, rgb(8, 5, 6), step(1.8, 0.6, r - pupil + 0.8))
    c = mix(c, iris_colour, step(iris + 0.8, iris - 0.8, r))
    c = c * (1 - 0.45 * step(2, 17, y * 100))[..., None]
    c = mix(c, rgb(255, 255, 255), step(3.1, 2.1, np.hypot(x * 100 + 9.0, y * 100 - 7.5)))
    lash = rgb(8, 6, 8) + (rgb(120, 116, 128) - rgb(8, 6, 8)) * np.clip((u[..., None] - 0.55) / 0.4, 0, 1)
    save("eyes-color.png", np.where((u > 0.52)[..., None], lash, c))


def make_eyes():
    tools.paint_eyes = paint_eyes
    return tools.make_eyes()
