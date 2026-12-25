"""Weights: how much each point follows each joint."""
import numpy as np

import queen_rig as rig


def step(a, b, x):
    t = np.clip((np.asarray(x, float) - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def bones(places, names, soft, tail=None):
    """Weights by the distance to each named bone, a line from its joint to its child, melting over `soft` metres."""
    table = np.zeros((len(places), len(rig.JOINTS)))
    gaps = []
    for name in names:
        k = rig.SLOT[name]
        after = [j for j in range(len(rig.JOINTS)) if rig.PARENT[j] == k and rig.NAMES[j] in names]
        a = rig.AT[k]
        b = rig.AT[after[0]] if after else a - rig.TO_ENGINE.T @ rig.JOINTS[k].turn[:, 1] * (tail or 0.02)
        way = b - a
        t = np.clip(((places - a) @ way) / max(way @ way, 1e-9), 0, 1)
        gaps.append(np.linalg.norm(places - a - t[:, None] * way, axis=1))
    gaps = np.stack(gaps, 1)
    share = np.exp(-(gaps - gaps.min(1, keepdims=True)) / soft)
    share[share < 0.02] = 0
    share /= share.sum(1, keepdims=True)
    for k, name in enumerate(names):
        table[:, rig.SLOT[name]] = share[:, k]
    return table


def along(places_at, names, knots, blend=1.0):
    """Weights along a chain: `places_at` is each point's place on it, `knots` where each joint sits."""
    table = np.zeros((len(places_at), len(rig.JOINTS)))
    knots = np.asarray(knots, float)
    middles = np.concatenate([(knots[:-1] + knots[1:]) / 2, [knots[-1] + (knots[-1] - knots[-2]) / 2]])
    at = np.clip(np.asarray(places_at, float), middles[0], middles[-1])
    k = np.clip(np.searchsorted(middles, at, "right") - 1, 0, len(middles) - 2)
    t = step(0, 1, (at - middles[k]) / (middles[k + 1] - middles[k]))
    slots = np.array([rig.SLOT[n] for n in names])
    rows = np.arange(len(at))
    table[rows, slots[k]] += 1 - t
    table[rows, slots[k + 1]] += t
    return table


def mix(a, b, t):
    t = np.asarray(t)[:, None]
    return a * (1 - t) + b * t


def one(count, name):
    table = np.zeros((count, len(rig.JOINTS)))
    table[:, rig.SLOT[name]] = 1
    return table


def spine(z):
    return along(np.asarray(z), ["Hips", "Spine", "Chest", "Neck", "Head"], [0.96, 1.075, 1.215, 1.470, 1.552])


def skin(p):
    """Weights of her skin."""
    from queen_body import shorten

    z = p[:, 2]
    x = np.abs(p[:, 0])
    table = spine(z)
    # Under the jaw the skin goes with the head, behind it with the neck.
    face = step(1.515, 1.560, z + 0.35 * np.maximum(-p[:, 1] - 0.02, 0))
    table = mix(table, one(len(p), "Head"), face * (z > 1.49))
    for side, sign in (("Left", 1), ("Right", -1)):
        mine = p[:, 0] * sign > 0
        q = p[mine]
        ax, az = x[mine], z[mine]
        # The shoulder blade and collar bone follow the shoulder, then the arm takes over round its ball.
        ball = rig.SHOULDER
        shoulder = step(0.035, 0.115, ax) * step(1.36, 1.43, az) * (az < 1.52)
        t = table[mine]
        t = mix(t, one(len(q), side + "Shoulder"), 0.85 * shoulder)
        way = (q * [sign, 1, 1] - ball) @ rig.ARM_WAY
        reach = step(-0.030, 0.050, way) * step(0.100, 0.150, ax)
        names = [side + n for n in ("UpperArm", "LowerArm", "ForearmTwist", "Hand")]
        lengths = [0, rig.UPPER, rig.UPPER + rig.LOWER * 0.55, rig.UPPER + rig.LOWER]
        elbow = rig.SHOULDER + rig.ARM_WAY * rig.UPPER
        # Ways along the arm, with bends that melt over a few centimetres.
        s = q * [sign, 1, 1]
        far = np.where((s - elbow) @ (rig.ARM_WAY + rig.FOREARM_WAY) > 0, rig.UPPER + (s - elbow) @ rig.FOREARM_WAY, (s - ball) @ rig.ARM_WAY)
        limb = np.zeros_like(t)
        cut = [0] + [step(m - w, m + w, far) for m, w in zip(lengths[1:], (0.030, 0.060, 0.016))] + [0]
        for k, name in enumerate(names):
            limb[:, rig.SLOT[name]] = (1 if k == 0 else cut[k]) * (1 - cut[k + 1])
        t = mix(t, limb, reach)
        hand = far > lengths[3] + 0.012
        if hand.any():
            fingers = [f"{side}{f}{k}" for f in (*rig.FINGERS, "Thumb") for k in (1, 2, 3)]
            grip = bones(q[hand], [side + "Hand"] + fingers, 0.0028, 0.018)
            # The palm's bone is a line, the palm is broad: hold it by its own size.
            along_hand = far[hand] - lengths[3]
            thumbward = (s[hand] - rig.AT[rig.SLOT["LeftHand"]]) @ rig.hand_axes()[1]
            palm = 1 - step(0.068, 0.086, along_hand + 0.25 * np.minimum(thumbward + 0.01, 0) * 0)
            thumb = np.zeros(len(grip), bool)
            slots = [rig.SLOT[f"{side}Thumb{k}"] for k in (1, 2, 3)]
            thumb = grip[:, slots].sum(1) > 0.5
            palm = np.where(thumb, 1 - step(0.022, 0.050, along_hand + np.maximum(thumbward - 0.012, 0)), palm)
            grip = mix(grip, one(len(grip), side + "Hand"), palm)
            t[hand] = mix(limb[hand], grip, step(0.012, 0.03, along_hand))
        table[mine] = t
    # The jaw, only the chin and lower lip: it opens a little.
    told = shorten(p)[:, 2]
    low = step(1.5925, 1.5905, told) * step(0.060, 0.030, x) * step(-0.030, -0.055, p[:, 1]) * (told > 1.545)
    table = mix(table, one(len(p), "Jaw"), low * 0.9)
    # The brows, a soft patch each that can rise, sink and tilt.
    for side, sign in (("Left", 1), ("Right", -1)):
        at = p[:, 0] * sign
        patch = step(0.002, 0.016, at) * step(0.066, 0.052, at) * step(1.6690, 1.6800, z) * step(1.7080, 1.6900, z) * step(-0.030, -0.050, p[:, 1])
        table = mix(table, one(len(p), "Brow" + side), 0.95 * patch)
    return lids(p, table)


def lid_share(turn):
    """How much of its joint's turn a lid takes at a place along it: as much as the eye is open there, so the corners stay
    where they are and nothing folds beside the nose."""
    from queen_body import INNER, LOWER_LID, OUTER, UPPER_LID

    turned = np.clip(np.atleast_1d(turn), INNER, OUTER)
    return np.clip((UPPER_LID(turned)[:, 0] - LOWER_LID(turned)[:, 0]) / 33.0, 0, 1)


def lids(p, table):
    from queen_body import INNER, LOWER_LID, OUTER, UPPER_LID, eye_angles

    q = p.copy()
    q[:, 0] = np.abs(q[:, 0])
    turn, height, r = eye_angles(q)
    turned = np.clip(turn, INNER, OUTER)
    up, down = UPPER_LID(turned)[:, 0], LOWER_LID(turned)[:, 0]
    across = 1 - np.clip((np.abs(turn - 2) - 54) / 22, 0, 1)
    near = (np.abs(r - rig.EYE_RADIUS) < 0.0065) & (np.abs(turn) < 90) & (p[:, 1] < 0)
    across = across * lid_share(turn)
    middle = (up + down) / 2
    upper = np.where(height > middle, 1 - step(up + 8, up + 22, height), 0) * across * near
    lower = np.where(height <= middle, 1 - step(down - 6, down - 18, height), 0) * across * near
    for side, sign in (("Left", 1), ("Right", -1)):
        mine = p[:, 0] * sign > 0
        table = mix(table, one(len(p), "LidUpper" + side), upper * mine)
        table = mix(table, one(len(p), "LidLower" + side), lower * mine)
    return table


def gown(p, tail):
    """Weights of the gown; `tail` is how far a point is down the skirt, 0 at the knee and 1 at the hem."""
    z, x = p[:, 2], p[:, 0]
    table = spine(np.maximum(z, 0.0))
    left = step(-0.030, 0.030, x)
    thigh = step(1.01, 0.78, z)
    legs = one(len(p), "LeftUpperLeg") * left[:, None] + one(len(p), "RightUpperLeg") * (1 - left)[:, None]
    shins = one(len(p), "LeftLowerLeg") * left[:, None] + one(len(p), "RightLowerLeg") * (1 - left)[:, None]
    table = mix(table, legs, thigh)
    # A long bend: a short one draws a hard line over her knees when she sits.
    table = mix(table, shins, step(0.66, 0.33, z))
    # Behind, the train's three chains take over from the knee down.
    back = step(0.00, 0.22, p[:, 1])
    # By where a point lies, not by its row: the hem beside her feet goes with her feet, not with the far end of the train.
    tail = np.minimum(tail, np.interp(p[:, 1], [0.0, 0.20, 0.42, 0.90, 1.45, 2.00, 2.45], [0.0, 0.04, 0.18, 0.42, 0.66, 0.88, 1.0]))
    names = ("Left", "Middle", "Right")
    share = np.stack([step(0.0, 0.9, x / (0.16 + 0.28 * np.maximum(p[:, 1], 0))), np.zeros(len(p)), step(0.0, 0.9, -x / (0.16 + 0.28 * np.maximum(p[:, 1], 0)))], 1)
    share[:, 1] = 1 - share[:, 0] - share[:, 2]
    train = np.zeros_like(table)
    knots = [-0.55, -0.15, 0.18, 0.42, 0.66, 0.88]
    for k, name in enumerate(names):
        train += along(tail, [f"Train{name}{j}" for j in range(1, 7)], knots) * share[:, k : k + 1]
    return mix(table, train, back * step(0.70, 0.35, z))
