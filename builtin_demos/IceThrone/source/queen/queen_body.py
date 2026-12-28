"""Her skin: head, neck, shoulders, arms and hands as one field of clay. Blender axes, metres, her left is +X."""
import numpy as np

import queen_rig as rig
from queen_sculpt import Curve, Loft, bump, cone, ellipsoid, flat_cone, smax, smin, sphere

F32 = np.float32
EYE, R = rig.EYE, rig.EYE_RADIUS
LID = 0.0015  # how thick a lid stands off the eyeball

# The trunk. The gown is laid on the same form, so it is told down to the knee.
TORSO = Loft([
    (0.40, 0.098, -0.060, 0.075, 0.010, 2.1), (0.50, 0.104, -0.066, 0.074, 0.006, 2.1), (0.62, 0.122, -0.072, 0.080, 0.004, 2.1),
    (0.75, 0.143, -0.077, 0.094, 0.004, 2.1), (0.86, 0.160, -0.081, 0.112, 0.008, 2.15), (0.93, 0.163, -0.081, 0.116, 0.012, 2.15),
    (0.99, 0.152, -0.079, 0.106, 0.012, 2.15), (1.06, 0.124, -0.073, 0.084, 0.010, 2.1), (1.125, 0.106, -0.070, 0.072, 0.008, 2.1),
    (1.20, 0.112, -0.076, 0.078, 0.010, 2.15), (1.28, 0.127, -0.080, 0.094, 0.014, 2.2), (1.36, 0.134, -0.070, 0.101, 0.018, 2.25),
    (1.42, 0.112, -0.046, 0.092, 0.022, 2.2), (1.465, 0.062, -0.022, 0.078, 0.026, 2.0), (1.49, 0.045, -0.014, 0.070, 0.028, 2.0),
])

# The face from under the chin to the brow, seen from the front (half width) and the side (front y).
FACE = Loft([
    (1.546, 0.0130, -0.0665, 0.040, -0.040, 2.0), (1.553, 0.0205, -0.0735, 0.050, -0.036, 2.0), (1.562, 0.0280, -0.0772, 0.060, -0.030, 2.0),
    (1.575, 0.0378, -0.0782, 0.066, -0.020, 2.05), (1.590, 0.0468, -0.0815, 0.070, -0.010, 2.1), (1.608, 0.0546, -0.0835, 0.074, -0.002, 2.15),
    (1.630, 0.0595, -0.0830, 0.078, 0.004, 2.2), (1.650, 0.0632, -0.0820, 0.082, 0.008, 2.25), (1.672, 0.0642, -0.0845, 0.086, 0.012, 2.3),
    (1.695, 0.0665, -0.0850, 0.090, 0.014, 2.25), (1.715, 0.0675, -0.0820, 0.092, 0.014, 2.2), (1.735, 0.0650, -0.0745, 0.092, 0.014, 2.1),
])

# The rim of the eye as seen from the eyeball's middle: turn outward (degrees) to height (degrees), upper and lower.
INNER, OUTER = -53, 63
UPPER_LID = Curve([(INNER, -9), (-48, -2), (-36, 6), (-18, 13), (0, 16), (18, 15.5), (34, 12), (48, 6.5), (OUTER, 0.5)])
LOWER_LID = Curve([(INNER, -9), (-48, -13), (-36, -16), (-18, -19.5), (0, -21.5), (18, -21.5), (34, -18), (48, -10.5), (OUTER, 0.5)])


# How far the nose stands off the face at a height, and how broad it is there.
NOSE = Curve([(1.6030, 0, 0.0050), (1.6066, 0.0022, 0.0056), (1.6096, 0.0076, 0.0060), (1.6135, 0.0112, 0.0068), (1.6178, 0.0130, 0.0071), (1.6222, 0.0126, 0.0066),
              (1.6295, 0.0108, 0.0058), (1.6400, 0.0078, 0.0055), (1.6520, 0.0068, 0.0060), (1.6640, 0.0040, 0.0066), (1.6780, 0.0010, 0.0080), (1.6880, 0, 0.0090)])
NOSTRIL = np.array([[0.95, 0.31, 0], [-0.31, 0.95, 0], [0, 0, 1]])


def _mirrored(p):
    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    return q


def lip_lines(x):
    """Heights of the seam, the upper lip's bow and the lower lip's rim at a distance from the middle."""
    x = np.abs(x)
    end = np.clip(x / 0.0200, 0, 1)
    line = 1.5920 - 0.0007 * np.exp(-((x / 0.0040) ** 2)) - 0.0006 * end**2
    top = line + 0.0066 * (1 - end**1.7) + 0.0010 * np.exp(-(((x - 0.0048) / 0.0028) ** 2)) - 0.0003 * np.exp(-((x / 0.0020) ** 2))
    low = line - 0.0084 * (1 - end**2.4) ** 0.9
    return line, top, low


def eye_angles(q):
    """Turn outward and height of points as seen from the middle of her left eye, degrees, and the distance."""
    d = q - EYE.astype(F32)
    r = np.sqrt((d * d).sum(1))
    turn = np.degrees(np.arctan2(d[:, 0], -d[:, 1]))
    height = np.degrees(np.arctan2(d[:, 2], np.hypot(d[:, 0], d[:, 1])))
    return turn, height, r


def shorten(p):
    """The lower face is told a little longer than it is: this answers where a point of hers lies in that telling."""
    q = p.copy()
    low = np.maximum(1.655 - q[:, 2], 0)
    q[:, 2] -= 0.060 * low / (1 + np.exp(np.clip((q[:, 1] - 0.020) / 0.012, -30, 30)))
    return q


def head(p):
    q = shorten(_mirrored(p))
    x, y, z = q[:, 0], q[:, 1], q[:, 2]
    d = ellipsoid(q, (0, 0.016, 1.692), (0.0770, 0.0960, 0.0870))
    face = FACE(q)
    # The jaw's lower edge climbs to the ear.
    floor = (1.5500 + 0.30 * np.maximum(y + 0.078, 0) + 1.2 * x * x) - z
    face = smax(face, floor * 0.95, 0.020)
    face = smax(face, z - 1.728, 0.03)
    d = smin(d, face, 0.022)

    # Broad clay: temples, sockets, cheeks, brow, the hollow beside the mouth, the chin.
    d += 0.0020 * bump(q, (0.0665, -0.040, 1.692), (0.016, 0.030, 0.020))
    d += 0.0060 * bump(q, (0.0320, -0.0800, 1.6600), (0.0210, 0.022, 0.0125))
    d += 0.0035 * bump(q, (0.0135, -0.0850, 1.6620), (0.0060, 0.020, 0.0090))
    d -= 0.0034 * bump(q, (0.0400, -0.0680, 1.6300), (0.0170, 0.026, 0.0120))
    d -= 0.0018 * bump(q, (0.0300, -0.0840, 1.6850), (0.0220, 0.020, 0.0060))
    d -= 0.0022 * bump(q, (0.0330, -0.0680, 1.6080), (0.0150, 0.026, 0.0150))
    d -= 0.0030 * bump(q, (0.0000, -0.0820, 1.5930), (0.0210, 0.018, 0.0130))
    d += 0.0020 * bump(q, (0.0000, -0.0800, 1.5775), (0.0170, 0.018, 0.0052))
    d -= 0.0014 * bump(q, (0.0000, -0.0800, 1.5660), (0.0160, 0.020, 0.0100))

    near = (np.abs(x) < 0.07) & (y < 0.0) & (z > 1.54) & (z < 1.72)
    if near.any():
        d[near] = _features(q[near], d[near])
    beside = (x > 0.045) & (np.abs(y - 0.02) < 0.06) & (np.abs(z - 1.645) < 0.06)
    if beside.any():
        d[beside] = _ear(q[beside], d[beside])
    return d


def _features(q, d):
    x, y, z = q[:, 0], q[:, 1], q[:, 2]
    # The nose swells out of the face: a slim bridge from between the eyes, a small lifted tip, then wings and nostrils.
    rise, wide = np.moveaxis(NOSE(z), -1, 0)
    fore = 1 / (1 + np.exp(np.clip((y + 0.062) / 0.004, -30, 30)))
    d = d - rise * np.exp(-(np.abs(x / wide) ** 2.0)) * fore
    d = smin(d, ellipsoid(q, (0.0, -0.0893, 1.6170), (0.0064, 0.0066, 0.0060)), 0.0070)
    d = smin(d, ellipsoid(q, (0.0072, -0.0852, 1.6140), (0.0040, 0.0084, 0.0046)), 0.0070)
    d = smax(d, -ellipsoid(q, (0.0040, -0.0895, 1.6090), (0.0018, 0.0042, 0.0028), NOSTRIL), 0.0020)
    d += 0.0008 * bump(q, (0.0000, -0.0880, 1.6035), (0.0022, 0.012, 0.0034))
    d += 0.0010 * bump(q, (0.0145, -0.0820, 1.6150), (0.0030, 0.010, 0.0060))

    # The lips swell out of the face between three lines: the bow, the seam and the lower rim.
    line, top, low = lip_lines(x)
    fore = (y < -0.050) & (x < 0.026)
    t = np.clip((z - line) / np.maximum(top - line, 1e-4), 0, 1)
    u = np.clip((line - z) / np.maximum(line - low, 1e-4), 0, 1)
    full = np.clip(1 - (x / 0.0200) ** 2, 0, 1) ** 0.55
    swell = 0.0027 * full * np.sin(np.pi * np.clip(t, 0, 1) ** 0.62) * (z > line) * (1 + 0.18 * np.exp(-((x / 0.0035) ** 2)))
    swell = swell + 0.0032 * full * np.sin(np.pi * np.clip(u, 0, 1) ** 0.66) * (z <= line)
    # The sharp little edge round the red of the upper lip.
    swell = swell + 0.0002 * full * np.exp(-(((z - top) / 0.0008) ** 2))
    d = d - swell * fore
    seam = np.exp(-(((z - line) / 0.0009) ** 2)) * np.clip(1.25 - (x / 0.0200) ** 2, 0, 1)
    d = d + 0.0012 * seam * fore
    d += 0.0007 * bump(q, (0.0207, -0.0740, 1.5912), (0.0030, 0.016, 0.0030))

    # The lids: a shell over the eyeball that melts into the socket, a crease, and the opening cut through it.
    turn, height, r = eye_angles(q)
    front = np.abs(turn) < 100
    shell = r - (R + LID)
    d = smin(d, shell, 0.0070)
    turned = np.clip(turn, INNER, OUTER)
    up, down = UPPER_LID(turned)[:, 0], LOWER_LID(turned)[:, 0]
    ends = np.clip((turn - INNER + 6) / 22, 0, 1) * np.clip((OUTER + 10 - turn) / 18, 0, 1)
    d += 0.0014 * np.exp(-(((height - up - 17) / 3.6) ** 2)) * ends * np.exp(-((r - R) / 0.008) ** 4)
    d += 0.0004 * np.exp(-(((height - down + 13) / 4.5) ** 2)) * ends * np.exp(-((r - R) / 0.008) ** 4)
    gate = np.minimum(up - height, height - down)
    beyond = np.maximum(np.maximum(INNER - turn, turn - OUTER), 0)
    gate = (gate - beyond) * (np.pi / 180) * R - np.maximum(r - R - 0.0075, 0)
    hollow = np.maximum(-gate, (R - 0.0035) - r)
    hollow = np.where(front & (r < R + 0.02), hollow, 0.02)
    d = smax(d, -hollow, 0.0010)
    # The little pink flesh in the inner corner.
    way = np.radians([INNER + 6.5, -7.0])
    corner = EYE + (R - 0.0004) * np.array([np.sin(way[0]) * np.cos(way[1]), -np.cos(way[0]) * np.cos(way[1]), np.sin(way[1])])
    return smin(d, ellipsoid(q, corner, (0.0030, 0.0030, 0.0022)), 0.0012)


def _ear(q, d):
    # An ear lies on a plane that leans back and out: `u` runs back, `v` up, `w` away from the head.
    at = np.array([0.0655, 0.0200, 1.6430], F32)
    back = rig.unit([0.42, 0.90, 0.10]).astype(F32)
    up = rig.unit(np.array([0.10, 0.14, 1.0]) - back * float(np.dot([0.10, 0.14, 1.0], back))).astype(F32)
    out = np.cross(up, back).astype(F32)
    out = out if out[0] > 0 else -out
    s = (q - at) / 0.88
    u, v, w = s @ back, s @ up, s @ out
    local = np.stack([u, v, w], 1)
    shape = ellipsoid(local, (0.0060, 0.0050, 0.0), (0.0165, 0.0255, 0.0060))
    shape = smin(shape, ellipsoid(local, (-0.0010, -0.0215, 0.0), (0.0068, 0.0080, 0.0036)), 0.008)
    # The bowl, the groove inside the rim and the little flap in front.
    shape = smax(shape, -ellipsoid(local, (0.0025, -0.0040, 0.0060), (0.0075, 0.0105, 0.0072)), 0.003)
    ring = np.hypot((u - 0.0065) / 0.0118, (v - 0.0065) / 0.0195)
    shape += 0.0022 * np.exp(-(((ring - 1.0) / 0.16) ** 2)) * (w > 0) * (v > -0.014)
    shape = smin(shape, ellipsoid(local, (-0.0085, -0.0050, 0.0020), (0.0030, 0.0055, 0.0035)), 0.003)
    return smin(d, shape * 0.88, 0.0045)


def _line(q, a, b):
    return cone(q, a, b, 0, 0)


def trunk(q):
    """Neck, shoulders, chest and back; `q` has x made positive."""
    d = TORSO(q)
    d = smin(d, flat_cone(q, (0, 0.036, 1.440), (0, 0.020, 1.600), 0.0470, 0.0430, 1.06, (0, 1, 0)), 0.034)
    d = smin(d, cone(q, (0.030, 0.040, 1.478), (0.128, 0.026, 1.436), 0.0290, 0.0320), 0.030)
    s = rig.SHOULDER
    d = smin(d, ellipsoid(q, s + (0.002, 0.0, -0.008), (0.0390, 0.0410, 0.0440)), 0.040)
    # Collar bones, the notch between them, the two cords of the neck, the shoulder blades and the spine's groove.
    collar = np.minimum(_line(q, (0.0100, -0.0300, 1.4480), (0.0620, -0.0350, 1.4580)), _line(q, (0.0620, -0.0350, 1.4580), (0.1350, -0.0080, 1.4640)))
    d -= 0.0042 * np.exp(-((collar / 0.0085) ** 2))
    d += 0.0040 * bump(q, (0, -0.0300, 1.4560), (0.0085, 0.024, 0.0110))
    d += 0.0040 * bump(q, (0.0700, -0.0150, 1.4780), (0.0300, 0.022, 0.0100))
    cord = _line(q, (0.0110, -0.0240, 1.4640), (0.0440, 0.0060, 1.5700))
    d -= 0.0030 * np.exp(-((cord / 0.0095) ** 2))
    d -= 0.0055 * bump(q, (0.0760, 0.1050, 1.3700), (0.0240, 0.040, 0.0480))
    d += 0.0050 * bump(q, (0.0000, 0.1100, 1.3400), (0.0110, 0.040, 0.1100))
    return d


def arm(q):
    joint = lambda name: rig.AT[rig.SLOT[name]].astype(F32)
    s, e, w = joint("LeftUpperArm"), joint("LeftLowerArm"), joint("LeftHand")
    up, fore = e - s, w - e
    d = cone(q, s, s + up * 0.45, 0.0345, 0.0300)
    d = smin(d, cone(q, s + up * 0.45, e, 0.0300, 0.0252), 0.036)
    d = smin(d, cone(q, e, e + fore * 0.28, 0.0252, 0.0258), 0.036)
    d = smin(d, flat_cone(q, e + fore * 0.28, w, 0.0258, 0.0184, 0.84, rig.PALM), 0.030)
    # The elbow's point behind and the wrist's knob.
    d = smin(d, sphere(q, e + np.array([0.004, 0.0130, 0.0], F32), 0.0115), 0.026)
    along, thumb, back = [v.astype(F32) for v in rig.hand_axes()]
    d = smin(d, sphere(q, w - along * 0.012 - thumb * 0.0125 + back * 0.0075, 0.0072), 0.010)
    return d


def hand(q):
    joint = lambda name: rig.AT[rig.SLOT[name]].astype(F32)
    w = joint("LeftHand")
    along, thumb, back = [v.astype(F32) for v in rig.hand_axes()]
    turn = np.stack([along, thumb, back], 1)
    at = lambda a, t, b: w + along * a + thumb * t + back * b
    # The palm: a slim wrist that spreads to four knuckles, a pad under the thumb and one under the little finger.
    d = flat_cone(q, at(0, 0, 0), at(0.022, 0, 0), 0.0200, 0.0235, 0.74, back)
    for name, wide in (("Index", 0.0105), ("Middle", 0.0108), ("Ring", 0.0102), ("Little", 0.0092)):
        root = joint(f"Left{name}1")
        d = smin(d, flat_cone(q, at(0.020, 0.45 * ((root - w) @ thumb), 0.001), root, 0.0125, wide, 0.86, back), 0.012)
    d = smin(d, ellipsoid(q, at(0.036, 0.0200, -0.0085), (0.0260, 0.0115, 0.0105), turn), 0.010)
    d = smin(d, ellipsoid(q, at(0.036, -0.0175, -0.0075), (0.0290, 0.0090, 0.0085), turn), 0.010)
    d += 0.0030 * bump((q - at(0.052, 0.002, -0.016)) @ turn, (0, 0, 0), (0.022, 0.012, 0.010))
    fingers = None
    radii = {"Index": (0.0080, 0.0068, 0.0060, 0.0044), "Middle": (0.0082, 0.0070, 0.0061, 0.0045), "Ring": (0.0078, 0.0066, 0.0058, 0.0042), "Little": (0.0068, 0.0058, 0.0051, 0.0038)}
    for name, r in radii.items():
        a, b, c = (joint(f"Left{name}{k}") for k in (1, 2, 3))
        tip = c + rig.unit(-rig.TO_ENGINE.T @ rig.JOINTS[rig.SLOT[f"Left{name}3"]].turn[:, 1]).astype(F32) * (rig.FINGERS[name][1][2] - r[3] * 0.6)
        finger = cone(q, a - along * 0.004, b, r[0], r[1])
        finger = np.minimum(finger, cone(q, b, c, r[1], r[2]))
        finger = np.minimum(finger, cone(q, c, tip, r[2], r[3]))
        d = smin(d, finger, 0.0055)
        # A knuckle under the skin and the hollow beside it.
        d -= 0.0011 * bump(q, a + back * 0.0085 - along * 0.002, (0.007, 0.007, 0.007))
    a, b, c = (joint(f"LeftThumb{k}") for k in (1, 2, 3))
    way = rig.unit(-rig.TO_ENGINE.T @ rig.JOINTS[rig.SLOT["LeftThumb3"]].turn[:, 1]).astype(F32)
    d = smin(d, cone(q, a, b, 0.0125, 0.0092), 0.012)
    d = smin(d, cone(q, b, c, 0.0086, 0.0075), 0.0015)
    d = smin(d, cone(q, c, c + way * 0.0185, 0.0075, 0.0050), 0.0015)
    return d


def body(p):
    """Everything of her that is skin, as one field."""
    q = _mirrored(p)
    d = np.full(len(q), 1.0, F32)
    x, z = q[:, 0], q[:, 2]
    up = z > 1.46
    if up.any():
        d[up] = head(q[up])
    low = z < 1.66
    if low.any():
        part = trunk(q[low])
        # The jaw keeps its edge: the neck melts into it over a short way only.
        d[low] = smin(d[low], part, 0.010)
    side = (x > 0.08) & (z < 1.52)
    if side.any():
        d[side] = smin(d[side], arm(q[side]), 0.020)
    far = (x > 0.42) & (z < 1.12)
    if far.any():
        d[far] = smin(d[far], hand(q[far]), 0.010)
    return d
