"""Makes her skin and her eyes: thinned clay, UVs, weights, and their painted pictures."""
import numpy as np

import queen_bind as bind
import queen_glb as glb
import queen_rig as rig
from queen_bind import step
from queen_body import EYE, INNER, LOWER_LID, OUTER, R, UPPER_LID, body, eye_angles, lip_lines, shorten
from queen_dress import top_edge
from queen_paint import bake, noise, rgb, save, spread
from queen_sculpt import chunked, mesh, settle, thin

F32 = np.float32
SIZE = 2048
SEAM = 1.493  # the head and the trunk meet under the collar


def tri(q):
    return np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]])


def used_only(p, t, *more):
    keep, back = np.unique(t, return_inverse=True)
    return (p[keep], back.reshape(-1, 3), *[m[keep] for m in more])


def covered(p):
    """How far below the gown's upper edge a point is, on the trunk."""
    turn = np.degrees(np.arctan2(p[:, 0], -(p[:, 1] - 0.018)))
    trunk = np.abs(p[:, 0]) < 0.15 + 0.0 * p[:, 0]
    return np.where(trunk, top_edge(turn) - p[:, 2], -1.0)


def shapes(fine=1.0, head_count=17000, body_count=24000):
    """The two halves of the skin: places and triangles, lying exactly on the clay."""
    p, q = mesh(body, (-0.10, -0.13, 1.480), (0.10, 0.13, 1.80), 0.00085 * fine)
    q = q[(p[:, 2][q] > SEAM - 0.006).all(1)]
    p, t = used_only(p, tri(q))
    x, y, z = np.abs(p[:, 0]), p[:, 1], p[:, 2]
    turn, height, r = eye_angles(np.stack([x, y, z], 1).astype(F32))
    eyes = np.exp(-((r / 0.030) ** 4)) * (y < -0.04)
    mouth = np.exp(-(((x / 0.028) ** 2 + ((z - 1.593) / 0.015) ** 2) ** 2)) * (y < -0.04)
    nose = np.exp(-(((x / 0.018) ** 2 + ((z - 1.615) / 0.014) ** 2) ** 2)) * (y < -0.04)
    ear = np.exp(-(((y - 0.024) / 0.026) ** 4 + ((z - 1.645) / 0.034) ** 4)) * (x > 0.055)
    face = 0.45 * step(0.03, -0.03, y) * step(1.74, 1.71, z)
    keep = np.clip(np.max([eyes, mouth, nose, 0.75 * ear, face], 0), 0.04, 1)
    p, t = thin(p, t, head_count, keep)
    head = settle(body, p, 2) + (t,)

    p, q = mesh(body, (-0.72, -0.16, 0.80), (0.72, 0.16, 1.512), 0.0014 * fine)
    under = covered(p)
    q = q[(p[:, 2][q] < SEAM + 0.006).all(1) & (under[q] < 0.022).any(1) & ((p[:, 2][q] > 1.20) | (np.abs(p[:, 0][q]) > 0.17)).all(1)]
    p, t = used_only(p, tri(q))
    # No weights here: the hands curve the most, so the plain measure spends most on them already.
    p, t = thin(p, t, body_count)
    return head, settle(body, p, 2) + (t,)


def islands(p, n, t, part):
    """UVs for a half. Triangles go to islands; a vertex on a border is doubled. Answers corners' UVs by triangle."""
    corner = p[t]
    middle, look = corner.mean(1), n[t].mean(1)
    uv = np.zeros((*t.shape, 2))
    if part == "head":
        # Unrolled round the skull, seam behind; the face gets most of the width.
        turn = np.arctan2(corner[..., 0], -(corner[..., 1] + 0.004))
        side = np.sign(turn.mean(1))[:, None]
        turn = np.where((np.abs(turn) > 2.6) & (np.sign(turn) != side), turn + side * 2 * np.pi, turn)
        squeeze = lambda a: np.sign(a) * np.where(np.abs(a) < 1.2, np.abs(a), 1.2 + (np.abs(a) - 1.2) * 0.45)
        uv[..., 0] = 0.32 + squeeze(turn) * 0.145
        uv[..., 1] = 0.42 + (corner[..., 2] - 1.485) * (0.565 / 0.30)
        return uv
    x = np.abs(corner)
    x[..., 1:] = corner[..., 1:]
    wrist = rig.AT[rig.SLOT["LeftHand"]]
    along, thumb, back = rig.hand_axes()
    mirror = np.where(middle[:, :1] < 0, -1.0, 1.0)
    facing = look * np.concatenate([mirror, np.ones((len(t), 2))], 1)
    reach = (x.mean(1) - wrist) @ along
    s = x - wrist
    hand = reach > 0.0
    limb = ~hand & (np.abs(middle[:, 0]) > 0.165)
    trunk = ~hand & ~limb
    top = facing @ back > 0
    # The thumb stands across the palm, so it is laid flat by itself.
    t1, t2, t3 = (rig.AT[rig.SLOT[f"LeftThumb{k}"]] for k in (1, 2, 3))
    m = x.mean(1)
    aim = rig.unit(t3 - t1)
    down = np.clip((m - t1) @ aim, 0.004, 0.12)
    own = hand & (np.linalg.norm(m - t1 - down[:, None] * aim, axis=1) < 0.0150) & ((m - wrist) @ thumb > 0.018)
    nail = rig.TO_ENGINE.T @ rig.JOINTS[rig.SLOT["LeftThumb3"]].turn
    hand = hand & ~own
    # Hands: the back and the palm, laid flat.
    for pick, shift in ((hand & top, 0.0), (hand & ~top, 0.165)):
        uv[pick, :, 0] = 0.695 + shift + (s[pick] @ thumb) * 1.35
        uv[pick, :, 1] = 0.985 - (s[pick] @ along) * 1.35
    for pick, shift in ((own & (facing @ nail[:, 2] > 0), 0.0), (own & (facing @ nail[:, 2] <= 0), 0.075)):
        uv[pick, :, 0] = 0.640 + shift + ((x[pick] - t1) @ nail[:, 0]) * 1.35
        uv[pick, :, 1] = 0.50 - ((x[pick] - t1) @ aim) * 1.35
    # Arms: unrolled along their length, seam under them.
    a, c = rig.AT[rig.SLOT["LeftUpperArm"]], rig.AT[rig.SLOT["LeftLowerArm"]]
    way = rig.unit(wrist - a)
    q = x - a
    axis = a + (q @ way)[..., None] * way + np.exp(-(((q @ way) - 0.27) / 0.12) ** 2)[..., None] * (c - a - way * ((c - a) @ way))
    off = x - axis
    turn = np.arctan2(off @ np.array([0, 1.0, 0]), off @ rig.unit([0.71, 0, 0.70]))
    side = np.sign(turn.mean(1))[:, None]
    turn = np.where((np.abs(turn) > 2.4) & (np.sign(turn) != side), turn + side * 2 * np.pi, turn)
    uv[limb, :, 0] = 0.10 + (q[limb] @ way) * 0.80
    uv[limb, :, 1] = 0.30 + turn[limb] * 0.022
    # The trunk, unrolled from the neck out.
    turn = np.arctan2(corner[..., 0], -(corner[..., 1] - 0.03))
    side = np.sign(turn.mean(1))[:, None]
    turn = np.where((np.abs(turn) > 2.4) & (np.sign(turn) != side), turn + side * 2 * np.pi, turn)
    uv[trunk, :, 0] = 0.32 + turn[trunk] * 0.090
    uv[trunk, :, 1] = 0.02 + (corner[trunk][..., 2] - 1.19) * 0.55
    return uv


def split(p, n, t, uv):
    """One vertex for each place and UV that is used."""
    key = np.concatenate([t[..., None].astype(float), np.round(uv, 5)], -1).reshape(-1, 3)
    unique, back = np.unique(key, axis=0, return_inverse=True)
    index = unique[:, 0].astype(int)
    return p[index], n[index], unique[:, 1:], back.reshape(-1, 3)


def nails():
    """Ten long pointed nails: places, normals, triangles, joint names. Tones run from 0 at the root to 1 at the tip."""
    parts = []
    for side, sign in (("Left", 1), ("Right", -1)):
        for finger in (*rig.FINGERS, "Thumb"):
            joint = rig.JOINTS[rig.SLOT[f"{side}{finger}3"]]
            axes = rig.TO_ENGINE.T @ joint.turn  # columns in Blender axes: across, up the finger, out of the back
            wide = {"Thumb": 0.0056, "Index": 0.0047, "Middle": 0.0048, "Ring": 0.0046, "Little": 0.0039}[finger]
            bone = {"Thumb": 0.0185}.get(finger) or rig.FINGERS[finger][1][2]
            u, v = np.meshgrid(np.linspace(0, 1, 11), np.linspace(-1, 1, 9), indexing="ij")
            width = wide * np.where(u < 0.5, 0.86 + 0.14 * np.sin(np.pi * u), 1 - ((np.maximum(u, 0.5) - 0.5) / 0.5) ** 1.9 * 0.97)
            width = width * np.minimum(1, 0.55 + u * 6)
            along = bone * 0.38 + u * (bone * 0.62 + 0.0105)
            radius = {"Thumb": 0.0060, "Index": 0.0053, "Middle": 0.0054, "Ring": 0.0051, "Little": 0.0046}[finger]
            bend = v * width / radius * 0.72
            lift = radius * np.cos(bend) + 0.0006 - 0.0012 * u**2
            grid = joint.at + axes[:, 0] * (radius * np.sin(bend) / 0.72 * 0.9)[..., None] - axes[:, 1] * along[..., None] + axes[:, 2] * lift[..., None]
            below = grid - axes[:, 2] * 0.0007
            for sheet, up in ((grid, 1), (below, -1)):
                from queen_dress import sheet as cells, smooth_normals

                n = smooth_normals(sheet)
                n = n * np.sign((n.reshape(-1, 3) @ axes[:, 2]).mean()) * up
                uv = np.stack([0.955 + 0.03 * v, 0.03 + 0.20 * u], -1)
                parts.append((sheet.reshape(-1, 3), n.reshape(-1, 3), uv.reshape(-1, 2), cells(11, 9), f"{side}{finger}3"))
    return parts


# Her colours, as the painter sees them.
FAIR, ROSE, DEEP = rgb(247, 232, 228), rgb(238, 158, 158), rgb(176, 84, 92)
LIP, LIP_DEEP, SHADE, BROW = rgb(214, 128, 144), rgb(146, 66, 92), rgb(126, 116, 178), rgb(104, 104, 138)


def over(base, colour, amount):
    return base * (1 - amount[:, None]) + colour * amount[:, None]


def paint(p, n):
    """Colour and roughness of the skin at places on it."""
    true = p.copy().astype(F32)
    true[:, 0] = np.abs(true[:, 0])
    q = np.where(p[:, 2:3] > 1.50, shorten(true), true)
    x, y, z = q[:, 0].astype(float), p[:, 1], q[:, 2].astype(float)
    spot = lambda at, reach: np.exp(-((((q - np.asarray(at, F32)) / np.asarray(reach, F32)) ** 2).sum(1)))
    colour = np.tile(FAIR, (len(p), 1))
    rough = np.full(len(p), 0.47)
    # Hollows are warm and dark: how soon the clay comes back above the skin.
    near = np.clip(chunked(body, (p + n * 0.0040).astype(F32)) / 0.0040, 0, 1)
    wide = np.clip(chunked(body, (p + n * 0.0160).astype(F32)) / 0.0160, 0, 1)
    colour = over(colour, rgb(214, 160, 162), 0.30 * (1 - wide))
    socket = np.exp(-(((x - 0.0170) / 0.0085) ** 2 + ((z - 1.6630) / 0.0110) ** 2)) * (y < -0.03)
    colour = over(colour, DEEP, 0.62 * (1 - near) ** 1.4 * (1 - 0.8 * socket))

    head = z > 1.50
    front = head & (y < 0.0)
    # Blush: cheeks, nose, chin, ears; on the body the shoulders, elbows, knuckles and fingertips.
    warm = 0.40 * spot((0.0400, -0.066, 1.6290), (0.0200, 0.05, 0.0135)) + 0.14 * spot((0.0560, -0.040, 1.6420), (0.018, 0.04, 0.018))
    warm += 0.22 * spot((0, -0.100, 1.6170), (0.0085, 0.02, 0.0075)) + 0.12 * spot((0, -0.083, 1.5620), (0.012, 0.02, 0.008))
    warm += 0.38 * spot((0.074, 0.022, 1.645), (0.014, 0.024, 0.034))
    elbow, wrist = rig.AT[rig.SLOT["LeftLowerArm"]], rig.AT[rig.SLOT["LeftHand"]]
    along, thumb, back = rig.hand_axes()
    warm += 0.42 * spot(elbow + np.array([0.004, 0.024, 0]), (0.026, 0.022, 0.030)) + 0.16 * spot(rig.SHOULDER + np.array([0.03, 0, 0.025]), (0.040, 0.05, 0.030))
    warm += 0.10 * spot((0.075, -0.030, 1.455), (0.05, 0.03, 0.012))
    reach = (q - wrist) @ along
    for finger in rig.FINGERS:
        for k, amount in ((1, 0.30), (2, 0.24)):
            warm += amount * spot(rig.AT[rig.SLOT[f"Left{finger}{k}"]] + back * 0.006, (0.0075,) * 3)
        tip = rig.AT[rig.SLOT[f"Left{finger}3"]] + along * 0.012
        warm += 0.46 * spot(tip, (0.0135,) * 3)
    warm += 0.42 * spot(rig.AT[rig.SLOT["LeftThumb3"]] + along * 0.012, (0.015,) * 3)
    colour = over(colour, ROSE, np.clip(warm, 0, 0.75))

    # The eyes: a cool shade over the lid, rose at the outer corner, a dark line at the lashes.
    turn, height, r = eye_angles(true)
    lids = (front & (np.abs(turn) < 105)) * step(R + 0.022, R + 0.004, r)
    turned = np.clip(turn, INNER, OUTER)
    up, down = UPPER_LID(turned)[:, 0], LOWER_LID(turned)[:, 0]
    ends = step(INNER - 4, INNER + 16, turn) * step(OUTER + 24, OUTER - 2, turn)
    above, below = height - up, down - height
    soft = lids * ends
    outer = 0.30 + 0.70 * step(-46, -14, turn)  # next to the nose the lid stays light
    colour = over(colour, SHADE, soft * outer * 0.62 * step(36, 4, above) * (above > -3) * (0.55 + 0.45 * step(-30, 45, turn)))
    colour = over(colour, ROSE, soft * 0.40 * step(-5, 50, turn) * (step(26, 2, above) * (above > -3) + step(16, 1, below) * (below > -3)))
    colour = over(colour, rgb(38, 36, 64), soft * outer * 0.92 * step(6.4, 2.0, above) * (above > -6))
    colour = over(colour, rgb(120, 92, 118), soft * 0.42 * step(3.2, 0.6, below) * (below > -6) * step(-40, 30, turn))
    inner = lids * (r < R + 0.0012) * (np.abs(turn - INNER - 5) < 12)
    colour = over(colour, rgb(226, 140, 142), inner * 0.7)
    rough = rough - 0.10 * soft * step(30, 2, above) * (above > -3)

    # The lips: rose, deeper in the seam, melting out at the rim as a stain does.
    line, top, low = lip_lines(x)
    mouth = front & (x < 0.024) & (np.abs(z - line) < 0.013) & (y < -0.055)
    ends = step(0.0202, 0.0165, x)
    red = np.where(z > line, step(top + 0.0008, top - 0.0024, z), step(low - 0.0006, low + 0.0034, z)) * mouth * ends
    colour = over(colour, LIP, 0.68 * red)
    colour = over(colour, LIP_DEEP, 0.46 * red * np.exp(-(((z - line) / 0.0014) ** 2)))
    colour = over(colour, rgb(246, 196, 208), 0.40 * red * np.exp(-(((z - (line + low) / 2) / 0.0016) ** 2) - (x / 0.0075) ** 2))
    rough = rough - 0.20 * red

    # Frost: a cold light on the cheekbone and the inner lid, and a dust of ice over the outer cheek.
    ice = rgb(226, 242, 255)
    colour = over(colour, ice, np.clip(0.42 * spot((0.0500, -0.062, 1.6415), (0.0120, 0.04, 0.0055)) + 0.55 * spot((0.0135, -0.072, 1.6640), (0.0050, 0.03, 0.0045)), 0, 1))
    rng = np.random.default_rng(17)
    dust = np.zeros(len(p))
    for _ in range(46):
        at = np.array([0.0555 + rng.normal(0, 0.0055), 1.6430 + rng.normal(0, 0.0085)])
        dust = np.maximum(dust, front * np.exp(-(((x - at[0]) ** 2 + (z - at[1]) ** 2) / rng.uniform(0.00022, 0.00055) ** 2)))
    colour = over(colour, rgb(250, 254, 255), 0.85 * dust)
    rough = rough - 0.14 * dust - 0.08 * spot((0.0500, -0.062, 1.6415), (0.0140, 0.04, 0.0075))

    # Brows: single hairs, drawn along an arch.
    rng = np.random.default_rng(11)
    brow = front & (x > 0.006) & (x < 0.062) & (z > 1.672) & (z < 1.700)
    if brow.any():
        bx, bz = x[brow], z[brow]
        ink = np.zeros(len(bx))
        arch = lambda t: (0.0125 + 0.0405 * t, 1.6812 + 0.0078 * np.sin(np.pi * np.clip(t * 0.86 + 0.06, 0, 1)) - 0.0046 * t)
        for _ in range(230):
            t = rng.uniform(0, 1) ** 0.9
            ax, az = arch(t)
            thick = 0.0024 * (1 - t) ** 0.7 + 0.0006
            az += rng.uniform(-1, 1) * thick
            lean = np.radians(np.interp(t, [0, 0.25, 0.7, 1], [68, 32, 8, -22]) + rng.normal(0, 7))
            long = 0.0062 * (1 - 0.35 * t) * rng.uniform(0.8, 1.2)
            dx, dz = np.cos(lean), np.sin(lean)
            s = np.clip(((bx - ax) * dx + (bz - az) * dz) / long, 0, 1)
            off = np.hypot(bx - ax - s * long * dx, bz - az - s * long * dz + 0.0008 * s * s)
            ink = 1 - (1 - ink) * (1 - 0.50 * np.exp(-((off / (0.00028 * (1.15 - 0.7 * s))) ** 2)))
        t = np.clip((bx - 0.0125) / 0.0405, 0, 1)
        _, az = arch(t)
        haze = np.exp(-(((bz - az) / (0.0030 * (1 - t) ** 0.6 + 0.0009)) ** 2)) * step(0.009, 0.017, bx) * step(0.0545, 0.047, bx)
        part = over(colour[brow], BROW, np.clip(0.36 * haze + 0.80 * ink * step(0.0085, 0.012, bx), 0, 0.92))
        colour[brow] = part
    rough = rough - 0.05 * spot((0, -0.09, 1.700), (0.03, 0.03, 0.03)) - 0.06 * spot((0, -0.10, 1.625), (0.010, 0.02, 0.02))
    # Roots of the hair: the scalp is shaded where only gaps show it.
    colour = over(colour, rgb(176, 178, 206), 0.75 * step(1.705, 1.730, z + 0.35 * np.maximum(y + 0.02, 0)) * head)
    return np.clip(colour, 0, 1), np.clip(rough, 0.15, 1)


def make(fine=1.0):
    parts, texels = [], []
    for name, (p, n, t) in zip(("head", "trunk"), shapes(fine)):
        uv = islands(p, n, t, name)
        q, m, uv, t = split(p, n, t, uv)
        joints, weights = glb.top_four(bind.skin(q))
        parts.append(glb.Mesh(q, m, uv, t, joints, weights))
        print("SKIN", name, len(t), "triangles")
    whole = glb.Mesh.join(parts)
    mask, (at, look) = bake(SIZE, whole.uvs, whole.triangles, whole.places, whole.normals)
    colour, rough = np.zeros((SIZE, SIZE, 3)), np.zeros((SIZE, SIZE, 1))
    n = look[mask] / np.maximum(np.linalg.norm(look[mask], axis=1, keepdims=True), 1e-6)
    c, r = paint(at[mask].astype(float), n)
    colour[mask], rough[mask] = c, r[:, None]
    colour, rough = spread(colour, mask), spread(rough, mask)
    # The nails' patch: rose at the root, frost at the point.
    rows = slice(int(SIZE * 0.765), int(SIZE * 0.975))
    v = np.linspace(1, 0, rows.stop - rows.start)[:, None, None]
    nail = rgb(240, 178, 184) * (1 - v) + rgb(216, 226, 250) * v
    colour[rows, int(SIZE * 0.915):] = nail
    rough[rows, int(SIZE * 0.915):] = 0.18
    for q, m, uv, t, joint in nails():
        joints, weights = glb.top_four(bind.one(len(q), joint))
        parts.append(glb.Mesh(q, m, uv, t, joints, weights))
    save("skin-color.png", colour)
    save("skin-rough.png", rough[::2, ::2], "roughness")
    return glb.Mesh.join(parts)


# ---- eyes ---------------------------------------------------------------------------------------------------------


def ball():
    """An eyeball round its own middle, front to -Y, with a clear cornea's swell; UVs look at it from the front."""
    from queen_dress import sheet

    a, o = np.meshgrid(np.radians([0, 5, 10, 15, 19, 23, 27, 34, 44, 58, 76, 100]), np.linspace(0, 2 * np.pi, 41), indexing="ij")
    n = np.stack([np.sin(a) * np.cos(o), -np.cos(a), np.sin(a) * np.sin(o)], -1)
    swell = R + 0.0007 * step(np.radians(27), 0, a)
    uv = np.stack([0.25 + np.cos(o) * a / np.radians(100) * 0.245, 0.75 + np.sin(o) * a / np.radians(100) * 0.245], -1)
    return (n * swell[..., None]).reshape(-1, 3), n.reshape(-1, 3), uv.reshape(-1, 2), sheet(*a.shape)


def lash(root, way, up, long, wide, curl, rows=6):
    """One hair as a three sided thorn that curls up."""
    from queen_dress import sheet

    s = np.linspace(0, 1, rows)
    line = root + way * (long * np.sin(s * 1.2) / np.sin(1.2))[:, None] + up * (long * curl * s**2)[:, None]
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    side = np.cross(ahead, up)
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    top = np.cross(side, ahead)
    turn = np.linspace(0, 2 * np.pi, 4)
    around = np.cos(turn)[None, :, None] * side[:, None] + 0.6 * np.sin(turn)[None, :, None] * top[:, None]
    grid = line[:, None] + around * (wide * (1 - s**1.6 * 0.95))[:, None, None]
    n = around / np.linalg.norm(around, axis=-1, keepdims=True)
    return grid.reshape(-1, 3), n.reshape(-1, 3), sheet(rows, 4)


def on_eye(turn, height, r):
    a, b = np.radians(turn), np.radians(height)
    return EYE + r * np.stack([np.sin(a) * np.cos(b), -np.cos(a) * np.cos(b), np.sin(b)], -1)


def make_eyes():
    from queen_dress import sheet, smooth_normals

    rng = np.random.default_rng(5)
    parts = []
    ink = np.array([0.75, 0.75])
    for side, sign in (("Left", 1), ("Right", -1)):
        m = np.array([sign, 1, 1])
        p, n, uv, t = ball()
        joints, weights = glb.top_four(bind.one(len(p), "Eye" + side))
        parts.append(glb.Mesh(p + EYE * m, n, uv, t, joints, weights))

        def add(p, n, t, joint, tone, turn):
            uv = np.stack([np.full(len(p), 0.55 + 0.4 * tone), np.full(len(p), 0.75)], 1)
            share = np.broadcast_to(bind.lid_share(turn), len(p))
            joints, weights = glb.top_four(bind.mix(bind.one(len(p), "Head"), bind.one(len(p), joint + side), share))
            parts.append(glb.Mesh(p * m, n * m, uv, t if sign > 0 else t[:, ::-1], joints, weights))

        # The dark rim the lashes grow from, broadest at the outer corner where it draws out to a point.
        turn = np.linspace(INNER + 5, OUTER + 5, 34)
        up = UPPER_LID(np.clip(turn, INNER, OUTER))[:, 0] + np.maximum(turn - OUTER, 0) * 0.5
        thick = 5.6 * np.sin(np.pi * np.clip((turn - INNER - 4) / (OUTER - INNER + 8), 0, 1)) ** 0.6 * (0.55 + 0.45 * step(-40, 50, turn)) + 0.15
        grid = np.stack([on_eye(turn, up - 1.4, R + 0.0009), on_eye(turn, up - 0.6, R + 0.0022), on_eye(turn, up + thick, R + 0.0024), on_eye(turn, up + thick + 0.7, R + 0.0010)])
        n = smooth_normals(grid)
        n *= np.sign((n * (grid - EYE)).sum(-1, keepdims=True))
        add(grid.reshape(-1, 3), n.reshape(-1, 3), sheet(4, len(turn)), "LidUpper", 0.0, np.tile(turn, 4))
        for k in range(46):
            t = (k + rng.uniform(0.2, 0.8)) / 46
            a = INNER + 10 + (OUTER - INNER - 8) * t
            h = float(UPPER_LID(np.clip(a, INNER, OUTER))[0]) + 0.6
            root = on_eye(a, h, R + 0.0016)
            fan = (t - 0.42) * 1.25 + rng.normal(0, 0.07)
            way = rig.unit([np.sin(np.radians(a)) * 0.35 + fan, -1.0, -0.28 + rng.normal(0, 0.05)])
            long = (0.0062 + 0.0070 * np.sin(np.pi * (0.10 + 0.78 * t)) ** 1.2 * (0.55 + 0.6 * t)) * rng.uniform(0.85, 1.1)
            p, n, tt = lash(root, way, np.array([0, 0, 1.0]), long, 0.00044, 0.50)
            add(p, n, tt, "LidUpper", 0.14 * rng.uniform(), a)
        for k in range(24):
            t = (k + rng.uniform(0.2, 0.8)) / 24
            a = INNER + 26 + (OUTER - INNER - 32) * t
            h = float(LOWER_LID(np.clip(a, INNER, OUTER))[0]) - 0.6
            root = on_eye(a, h, R + 0.0016)
            way = rig.unit([np.sin(np.radians(a)) * 0.6 + (t - 0.4) * 0.7 + rng.normal(0, 0.08), -0.8, -0.75])
            p, n, tt = lash(root, way, np.array([0, -0.3, 1.0]), (0.0026 + 0.0020 * t) * rng.uniform(0.8, 1.1), 0.00022, 0.18, 4)
            add(p, n, tt, "LidLower", 0.5 + 0.3 * rng.uniform(), a)
    paint_eyes()
    return glb.Mesh.join(parts)


def paint_eyes(size=1024):
    """The iris seen from the front in the upper left, the lashes' tones on the right."""
    v, u = np.meshgrid((np.arange(size) + 0.5) / size, (np.arange(size) + 0.5) / size, indexing="ij")
    x, y = (u - 0.25) / 0.245, ((1 - v) - 0.75) / 0.245
    r = np.hypot(x, y) * 100  # degrees from the front
    a = np.arctan2(y, x)
    ring = np.linspace(0, 1, 2048, endpoint=False)
    rng = np.random.default_rng(3)
    lines = sum(np.sin(2 * np.pi * (ring * k + rng.uniform())) * g for k, g in ((37, 0.5), (61, 0.6), (97, 0.7), (151, 0.6), (23, 0.4)))
    spoke = np.interp((a / (2 * np.pi)) % 1, ring, lines, period=1) / 1.4
    iris, pupil = 22.5, 8.2
    c = np.full((size, size, 3), 1.0) * rgb(236, 240, 250)
    mix = lambda c, colour, t: c * (1 - t[..., None]) + colour * t[..., None]
    c = mix(c, rgb(222, 176, 186), 0.35 * step(34, 70, r))
    f = np.clip((r - pupil) / (iris - pupil), 0, 1)
    blue = mix(np.full_like(c, 1.0) * rgb(196, 240, 255), rgb(92, 172, 240), step(0.05, 0.55, f + 0.10 * spoke))
    blue = mix(blue, rgb(36, 84, 190), step(0.50, 0.98, f + 0.12 * spoke))
    blue = blue * (1 + 0.20 * spoke * np.sin(np.pi * np.clip(f, 0, 1)))[..., None]
    blue = mix(blue, rgb(16, 34, 92), step(0.80, 1.0, f) * 0.85)
    # Light falls through the iris to its lower half.
    blue = mix(blue, rgb(190, 244, 255), 0.45 * np.exp(-(((x * 100 + 1) / 11) ** 2 + ((y * 100 + 11) / 6.5) ** 2)) * step(0.1, 0.4, f) * step(1, 0.8, f))
    blue = mix(blue, rgb(8, 12, 32), step(1.8, 0.6, r - pupil + 0.8) )
    c = mix(c, blue, step(iris + 0.8, iris - 0.8, r))
    # The upper lid's shadow lies on the eye.
    c = c * (1 - 0.42 * step(2, 17, y * 100))[..., None]
    c = mix(c, rgb(255, 255, 255), step(3.1, 2.1, np.hypot(x * 100 + 9.0, (y * 100 - 7.5))))
    lash = rgb(22, 24, 48) + (rgb(128, 146, 190) - rgb(22, 24, 48)) * np.clip((u[..., None] - 0.55) / 0.4, 0, 1)
    c = np.where((u > 0.52)[..., None], lash, c)
    # The left column of rows below v 0.5 is unused: fill it with the white of the eye.
    save("eyes-color.png", c)
