"""Things to hold and things to find, seen at an arm's length: finer pictures and rounder shapes than the houses need."""
import math

from kitlib import DARK, TAU, move, piece, turn, unit, vec

# The axe and the lantern hang from their origin, which is where the hand holds them. The others stand on it.


@piece("tool/axe")
def axe(b):
    """A felling axe: the haft along Y, the head at its top, the edge to -Z."""
    haft = [
        (-0.270, 0.014, 0.0105, 0.021), (-0.264, 0.014, 0.0145, 0.028), (-0.236, 0.011, 0.0155, 0.030), (-0.205, 0.003, 0.0130, 0.0235),
        (-0.150, -0.005, 0.0120, 0.0190), (-0.060, -0.007, 0.0118, 0.0182), (0.060, -0.003, 0.0120, 0.0188), (0.200, 0.003, 0.0125, 0.0200),
        (0.330, 0.004, 0.0125, 0.0212), (0.450, 0.001, 0.0122, 0.0225), (0.541, 0.0, 0.0118, 0.0225),
    ]
    sides = 12
    b.loft("Haft", [[vec(math.sin(TAU * k / sides) * w, y, z + math.cos(TAU * k / sides) * d) for k in range(sides)] for y, z, w, d in haft], cap_look="Endgrain", crease=60)
    # The iron wedge that keeps the head on.
    b.block("Iron", (0, 0.541, 0), (0.004, 0.005, 0.036), 0.0008)

    def section(z, thick, low, high, bow=0.0, round_=0.0):
        """One cut through the head: its right side downwards, then its left side upwards."""
        ring = []
        for way in (1, -1):
            for k in range(7):
                t = (1 - k / 3) * way
                y = (high if t > 0 else low) * t
                s = abs(t)
                ring.append(vec(way * thick * (1 - round_ * s**4), 0.497 + y, z + bow * s * s))
        return ring

    head = [
        section(0.058, 0.0125, 0.027, 0.027), section(0.055, 0.0165, 0.031, 0.031), section(0.022, 0.0185, 0.034, 0.034, 0, 0.12),
        section(-0.004, 0.0195, 0.035, 0.035, 0, 0.2), section(-0.030, 0.0165, 0.032, 0.031, 0, 0.2), section(-0.062, 0.0112, 0.036, 0.034, 0, 0.2),
        section(-0.094, 0.0072, 0.047, 0.041, 0.004, 0.2), section(-0.122, 0.0046, 0.060, 0.048, 0.013, 0.2),
    ]
    b.loft("Iron", head, crease=38, tone=3, caps=(True, False))
    # The ground edge is bright.
    b.loft("Steel", [head[-1], section(-0.140, 0.0022, 0.066, 0.052, 0.019, 0.1), section(-0.149, 0.0003, 0.069, 0.054, 0.022)], crease=25, tone=3)


def lantern(b):
    """A storm lantern on its foot: tank, burner, globe in its wires, the two air tubes, the hood and the bail, 0.36 m high."""
    b.lathe("Iron", [(0, 0), (0.076, 0), (0.081, 0.003), (0.081, 0.034), (0.077, 0.041), (0.052, 0.050), (0.031, 0.054), (0, 0.054)], 24, crease=40, tone=5)
    with b.at(move(0.052, 0.046, 0.022), turn("Z", -18)):
        b.lathe("Iron", [(0.013, -0.004), (0.013, 0.008), (0.011, 0.010), (0, 0.010)], 12, crease=40, tone=9)
    b.lathe("Iron", [(0.030, 0.052), (0.035, 0.058), (0.035, 0.074), (0.045, 0.079), (0.045, 0.087), (0.016, 0.089), (0.012, 0.096), (0, 0.096)], 20, crease=40, tone=2)
    b.lathe("Glass", [(0.037, 0.087), (0.050, 0.104), (0.0565, 0.126), (0.0565, 0.146), (0.049, 0.172), (0.040, 0.192), (0.038, 0.200)], 20)
    b.lathe("Iron", [(0.036, 0.196), (0.046, 0.197), (0.047, 0.204), (0.035, 0.211), (0.032, 0.232), (0.042, 0.237), (0.043, 0.246), (0.030, 0.258), (0.012, 0.263), (0, 0.263)], 20, crease=40, tone=5)
    for way in (-1, 1):
        tube = [(0.066, 0.040), (0.076, 0.052), (0.083, 0.075), (0.0845, 0.120), (0.0825, 0.180), (0.074, 0.212), (0.056, 0.227), (0.034, 0.229)]
        b.tube("Iron", [(way * x, y, 0) for x, y in tube], 0.0072, 8, tone=5)
        # The wires cross before and behind the globe.
        for low, high in ((0.105, 0.172), (0.172, 0.105)):
            wire = []
            for k in range(9):
                a = math.pi * k / 8
                wire.append((-math.cos(a) * 0.083, low + (high - low) * k / 8, way * math.sin(a) * 0.0625))
            b.tube("Iron", wire, 0.0013, 4, tone=11, caps=(False, False))
        b.tube("Iron", [(way * 0.082, 0.196, 0), (way * 0.092, 0.198, 0)], 0.0035, 6, tone=11)
    b.tube("Iron", [(0.03, 0.068, 0.018), (0.058, 0.066, 0.036), (0.066, 0.064, 0.041)], 0.0015, 4, tone=11)
    with b.at(move(0.066, 0.064, 0.041), turn("Y", 58), turn("X", 90)):
        b.lathe("Iron", [(0, -0.0015), (0.008, -0.0015), (0.008, 0.0015), (0, 0.0015)], 10, tone=11, crease=40)
    b.tube("Iron", [(math.cos(math.pi * k / 14) * 0.091, 0.198 + math.sin(math.pi * k / 14) ** 0.8 * 0.158, 0) for k in range(15)], 0.0021, 6, tone=11)
    b.block("Rope", (0, 0.099, 0), (0.014, 0.010, 0.003), 0.0008)
    flame = [(0.0015, 0.102), (0.0070, 0.108), (0.0085, 0.116), (0.0060, 0.129), (0.0025, 0.141), (0.0005, 0.150)]
    b.loft("Glow", [[vec(math.sin(TAU * k / 8) * r, y, math.cos(TAU * k / 8) * r * 0.55) for k in range(8)] for r, y in flame])


@piece("tool/lantern")
def lantern_held(b):
    with b.at(move(0, -0.355, 0)):
        lantern(b)


@piece("tool/tin")
def tin(b):
    """Preserved food, its label half gone."""
    ribs = [(0.0372, 0.0050 + 0.001 * k) for k in range(2)]
    for k in range(8):
        y = 0.014 + 0.0105 * k
        ribs += [(0.0372, y), (0.0363, y + 0.0035), (0.0363, y + 0.0055), (0.0372, y + 0.009)]
    b.lathe("Steel", [(0, 0.002), (0.0355, 0.002), (0.036, 0), (0.0388, 0), (0.0388, 0.0035), *ribs, (0.0372, 0.1045), (0.0388, 0.1055), (0.0388, 0.110), (0.0362, 0.110), (0.0355, 0.1065), (0.027, 0.1065), (0.026, 0.1057), (0, 0.1057)], 24, crease=40, tone=4)
    b.lathe("Label", [(0.0376, 0.012), (0.0379, 0.013), (0.0379, 0.097), (0.0376, 0.098)], 24, tone=7, arc=0.93)
    b.lathe("Paper", [(0.0380, 0.036), (0.0382, 0.0365), (0.0382, 0.0735), (0.0380, 0.074)], 24, tone=7, arc=0.93)


@piece("tool/bottle")
def bottle(b):
    b.lathe("Bottle", [(0, 0.010), (0.020, 0.006), (0.028, 0), (0.034, 0.001), (0.0375, 0.006), (0.0375, 0.165), (0.0355, 0.182), (0.028, 0.200), (0.0185, 0.216), (0.0145, 0.234), (0.0135, 0.270), (0.0165, 0.272), (0.0170, 0.283), (0.0150, 0.286), (0.0115, 0.286)], 24, crease=40)
    b.lathe("Haft", [(0.0112, 0.270), (0.0115, 0.296), (0.0100, 0.299), (0, 0.299)], 12, crease=40)
    b.lathe("Paper", [(0.0377, 0.052), (0.0379, 0.0525), (0.0379, 0.1295), (0.0377, 0.130)], 24, arc=0.46, tone=3)
    b.lathe("Label", [(0.0380, 0.078), (0.0381, 0.0785), (0.0381, 0.1035), (0.0380, 0.104)], 24, arc=0.46, tone=3)


@piece("tool/sack")
def sack(b):
    """A full sack of coarse cloth, tied at the neck, 0.62 m high."""
    sides, rings = 30, []
    fold = [b.r.uniform(0.6, 1.4) for _ in range(9)]
    #        height, half width, half depth, folds, lean
    for y, w, d, folds, lean in (
        (0.0, 0.0, 0.0, 0, 0), (0.0, 0.17, 0.12, 0, 0), (0.018, 0.205, 0.150, 0.01, 0), (0.07, 0.226, 0.168, 0.012, 0), (0.15, 0.232, 0.172, 0.014, 0.004), (0.24, 0.222, 0.166, 0.02, 0.010),
        (0.33, 0.196, 0.150, 0.045, 0.017), (0.40, 0.150, 0.120, 0.10, 0.023), (0.45, 0.092, 0.080, 0.17, 0.027), (0.485, 0.050, 0.046, 0.20, 0.028), (0.50, 0.040, 0.038, 0.18, 0.029),
        (0.52, 0.052, 0.046, 0.22, 0.031), (0.56, 0.088, 0.068, 0.27, 0.036), (0.60, 0.112, 0.074, 0.30, 0.041), (0.603, 0.106, 0.069, 0.30, 0.041), (0.55, 0.060, 0.040, 0.25, 0.035),
    ):
        ring = []
        for k in range(sides):
            a = TAU * k / sides
            wave = math.sin(a * 9 + 1.3 * math.sin(2 * a)) * fold[int(a / TAU * 9)]
            square = 1 + 0.10 * abs(math.sin(2 * a)) * (1 - min(1, y / 0.42))
            out = square * (1 + folds * wave) * (1 + b.r.uniform(-0.006, 0.006))
            sag = 0.012 * math.sin(3 * a + 1) * (1 if 0.1 < y < 0.58 else 0)
            ring.append(vec(math.sin(a) * w * out + lean, y + sag + (0.022 * wave if y > 0.58 else 0), math.cos(a) * d * out + lean * 0.5))
        rings.append(ring)
    b.loft("Sacking", rings, caps=(False, False), crease=80, tone=6)
    loop = lambda h, r, n: [vec(0.029 + math.sin(TAU * k / 12) * r, h + 0.004 * math.sin(TAU * k / 12 + n), 0.0145 + math.cos(TAU * k / 12) * r) for k in range(13)]
    for h, n in ((0.492, 0), (0.502, 2)):
        b.tube("Cord", loop(h, 0.0475, n), 0.0052, 6, closed=True, tone=8)
    b.tube("Cord", [(0.03, 0.497, 0.064), (0.045, 0.47, 0.085), (0.052, 0.41, 0.120), (0.056, 0.36, 0.146)], 0.0050, 6, tone=8)
    b.tube("Cord", [(0.03, 0.497, 0.064), (0.012, 0.475, 0.083), (0.004, 0.43, 0.108)], 0.0050, 6, tone=8)
    b.lump("Cord", (0.03, 0.497, 0.066), (0.024, 0.020, 0.018), rings=5, sides=8, tone=8)


@piece("tool/rope")
def rope(b):
    """A coil laid down flat and tied in two places, 0.4 m wide."""
    path, turns, steps = [], 9, 22
    for k in range(turns * steps):
        a, n = TAU * k / steps, k // steps
        layer, lane = divmod(n, 3)
        drift = k / steps - n
        r = 0.150 + 0.0215 * (lane + (drift if lane < 2 else 1 - drift) * 0.35) + 0.0045 * math.sin(a * 2 + n * 2.1)
        path.append(vec(math.sin(a) * r, 0.0115 + 0.0195 * layer + 0.0035 * math.sin(a * 3 + n * 1.7), math.cos(a) * r * 0.94))
    path += [vec(0.05, 0.060, 0.150), vec(0.105, 0.045, 0.190), vec(0.145, 0.012, 0.235), vec(0.215, 0.0105, 0.25)]
    b.tube("Cord", path, 0.0105, 7, tone=5, around=0.05)
    for a in (0.7, 3.6):
        for n in range(4):
            out = vec(math.sin(a + 0.115 * (n - 1.5)), 0, math.cos(a + 0.115 * (n - 1.5)) * 0.94)
            ring = [out * (0.176 + math.cos(TAU * k / 10) * 0.040) + vec(0, 0.032 + math.sin(TAU * k / 10) * 0.036, 0) for k in range(11)]
            b.tube("Cord", ring, 0.0055, 5, closed=True, tone=9)


@piece("tool/matches")
def matches(b):
    """A box of household matches, half open."""
    w, h, long, t = 0.066, 0.030, 0.110, 0.0011
    sleeve = [(-w / 2, 0), (w / 2, 0), (w / 2, h), (-w / 2, h)]
    inside = [(x * (1 - 2 * t / w), t if y == 0 else h - t) for x, y in sleeve]
    rings = lambda points: [[vec(x, y, z) for x, y in points] for z in (-long / 2, long / 2)]
    b.loft("Label", rings(sleeve), caps=(False, False), crease=20, tone=6)
    b.loft("Paper", [ring[::-1] for ring in rings(inside)], caps=(False, False), crease=20, tone=2)
    for z in (-long / 2, long / 2):
        for k in range(4):
            a, c, d, e = vec(*sleeve[k], z), vec(*sleeve[(k + 1) % 4], z), vec(*inside[(k + 1) % 4], z), vec(*inside[k], z)
            b.flat("Paper", [a, c, d, e] if z > 0 else [e, d, c, a], tone=2)
    for way in (-1, 1):
        side = [(way * (w / 2 + 0.0003), y, z) for y, z in ((0.004, 0.05), (0.004, -0.05), (h - 0.004, -0.05), (h - 0.004, 0.05))]
        b.flat("Paper", side if way > 0 else side[::-1], along=(0, 0, 1), tone=9, kind=DARK)
    # A printed panel on the lid.
    b.flat("Paper", [(-0.024, h + 0.0003, 0.040), (0.024, h + 0.0003, 0.040), (0.024, h + 0.0003, -0.040), (-0.024, h + 0.0003, -0.040)], tone=2)
    b.flat("Label", [(-0.014, h + 0.0006, 0.022), (0.014, h + 0.0006, 0.022), (0.014, h + 0.0006, -0.022), (-0.014, h + 0.0006, -0.022)], tone=12)
    with b.at(move(0, 0.0016, 0.046)):
        x, z, top = w / 2 - 0.0025, long / 2 - 0.001, h - 0.006
        b.block("Paper", (0, 0.0006, 0), (2 * x, 0.0012, 2 * z), 0.0002, tone=2)
        for way in (-1, 1):
            b.block("Paper", (way * x, top / 2, 0), (0.0012, top, 2 * z), 0.0002, tone=2)
            b.block("Paper", (0, top / 2, way * z), (2 * x, top, 0.0012), 0.0002, tone=2)
        for k in range(24):
            row, lane = divmod(k, 12)
            y, across = 0.005 + 0.0042 * row, -0.026 + 0.0047 * lane + b.r.uniform(-0.0005, 0.0005)
            slip, slant = b.r.uniform(-0.002, 0.002), b.r.uniform(-0.0012, 0.0012)
            b.beam("Haft", (across, y, -0.047 + slip), (across + slant, y, 0.041 + slip), 0.0026, 0.0026, chamfer=0.0003)
            b.lump("Label", (across + slant, y, 0.043 + slip), (0.0042, 0.0042, 0.0070), rings=4, sides=6, rough=0.05, tone=0)


@piece("tool/log")
def log(b):
    """A sawn length of trunk, 0.9 m, lying along X."""
    sides, steps, r = 18, 9, 0.125
    bump = [b.r.uniform(-1, 1) for _ in range(sides)]
    rings = []
    for n in range(steps + 1):
        t = n / steps
        middle = vec(-0.45 + 0.9 * t, r + 0.006 * math.sin(t * 5), 0.012 * math.sin(t * 3.2))
        rings.append([
            middle + vec(0, math.cos(a), math.sin(a)) * r * (1.04 - 0.09 * t) * (1 + 0.035 * bump[k] + 0.03 * math.sin(3 * a + 2 * t) + b.r.uniform(-0.012, 0.012))
            for k, a in enumerate(TAU * k / sides for k in range(sides))
        ])
    b.loft("Bark", rings, cap_look="Endgrain", crease=55, tone=4)
    for x, a, long, wide in ((-0.12, 0.9, 0.055, 0.022), (0.23, -1.1, 0.040, 0.017)):
        out = vec(0.35, math.cos(a), math.sin(a))
        foot = vec(x, r, 0)
        b.tube("Bark", [foot + unit(out) * r * 0.8, foot + unit(out) * (r + long * 0.4), foot + unit(out) * (r + long)], [wide * 1.5, wide * 1.05, wide], 9, cap_look="Endgrain", tone=4)


def apart(a, b):
    """Whether a straight line parts two round-turning convex rings of flat points."""
    for ring, other in ((a, b), (b, a)):
        for p, q in zip(ring, ring[1:] + ring[:1]):
            normal = (q[1] - p[1], p[0] - q[0])
            if all((x - p[0]) * normal[0] + (y - p[1]) * normal[1] >= 0 for x, y in other):
                return True
    return False


@piece("tool/firewood")
def firewood(b):
    """Split billets in a bundle that one arm carries, 0.42 m long, tied with cord."""
    laid = []
    # Where each is let fall, the size of the round it was split from, and which way its bark looks.
    for x, r, lean in ((-0.115, 0.105, 180), (0.0, 0.112, 4), (0.118, 0.100, 178), (-0.062, 0.100, 330), (0.066, 0.108, 40), (0.0, 0.092, 172)):
        first, last = math.radians(lean - 43 + b.r.uniform(-5, 5)), math.radians(lean + 43 + b.r.uniform(-5, 5))
        # The bark, then the heart: counter-clockwise seen from +Z.
        ring = [(math.sin(a) * r, math.cos(a) * r) for a in (last + (first - last) * k / 6 for k in range(7))] + [(0.0, 0.0)]
        middle, y = (min(p[0] for p in ring) + max(p[0] for p in ring)) / 2, 0.5
        fallen = lambda h: [(px - middle + x, py + h) for px, py in ring]
        while min(py for _, py in fallen(y)) > 0 and all(apart(fallen(y - 0.002), other) for other, _ in laid):
            y -= 0.002
        laid.append((fallen(y), r))
    for ring, r in laid:
        long, off, tone = b.r.uniform(0.40, 0.44), b.r.uniform(-0.015, 0.015), b.tone()
        heart = vec(*ring[-1], 0)
        # Split faces are never quite flat, and no billet is as thick at both ends.
        cuts = [(z, b.r.uniform(0.93, 1.0)) for z in (-long / 2 + off, off - 0.05, off + 0.08, long / 2 + off)]
        bark = [[heart + (vec(x, y, 0) - heart) * grow + vec(0, 0, z) for x, y in ring[:-1]] for z, grow in cuts]
        cores = [heart + vec(0, 0, z) for z, _ in cuts]
        bent = lambda p, q: (p + q) / 2 + vec(b.r.uniform(-0.003, 0.003), b.r.uniform(-0.003, 0.003), 0)
        b.loft("Bark", bark, closed=False, tone=tone, crease=60)
        b.loft("Haft", [[skin[-1], bent(skin[-1], core), core] for skin, core in zip(bark, cores)], closed=False, tone=tone, crease=30)
        b.loft("Haft", [[core, bent(skin[0], core), skin[0]] for skin, core in zip(bark, cores)], closed=False, tone=tone, crease=30)
        cell = ((b.r.randrange(4) + 0.5) / 4, (b.r.randrange(4) + 0.5) / 4)
        for way, skin, core in ((-1, bark[0], cores[0]), (1, bark[-1], cores[-1])):
            sawn = [*skin, core][::way]
            b.face("Endgrain", [b.point(p) for p in sawn], [(cell[0] + (p - core)[0] * way / r * 0.118, cell[1] + (p - core)[1] / r * 0.118) for p in sawn], tone)
    # The cord lies on the hull of them all.
    points = sorted({(round(x, 4), round(y, 4)) for ring, _ in laid for x, y in ring})
    hull = []
    for row in (points, points[::-1]):
        part = []
        for p in row:
            while len(part) > 1 and (part[-1][0] - part[-2][0]) * (p[1] - part[-2][1]) - (part[-1][1] - part[-2][1]) * (p[0] - part[-2][0]) <= 0:
                part.pop()
            part.append(p)
        hull += part[:-1]
    middle = (sum(p[0] for p in hull) / len(hull), sum(p[1] for p in hull) / len(hull))
    loop = [(middle[0] + (x - middle[0]) * 1.008, middle[1] + (y - middle[1]) * 1.008) for x, y in hull]
    for z in (-0.105, -0.093, 0.11):
        path = [(x, max(0.003, y), z + 0.006 * math.sin(9 * x)) for x, y in loop]
        b.tube("Cord", path + path[:1], 0.0042, 6, closed=True, tone=8)
