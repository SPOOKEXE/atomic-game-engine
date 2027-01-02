# Makes everybody on and before the stage: `uv run --with numpy --with pillow --with scipy python people.py [name ...]`.
#
# Meshes go to assets/mesh/people, pictures to assets/image/people, and the joints and pieces of each to the module
# libraries/ConcertBand/People.luau (the band and the choir) and libraries/ConcertCrowd/Fans.luau (the crowd).
import json
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.ndimage import gaussian_filter
from scipy.spatial import cKDTree

import human

DEMO = Path(__file__).resolve().parents[2]
MESH, IMAGE = DEMO / "assets/mesh/people", DEMO / "assets/image/people"
KEPT = human.KIT / "people.json"  # what was measured, so that one person can be made alone
J = human.JOINTS

FACE = {  # shapes of the face a singer needs, from the face units pack
    "jawOpen": 1.0, "mouthFunnel": 1.0, "mouthPucker": 1.0, "eyeBlinkLeft": 1.0, "eyeBlinkRight": 1.0,
    "browDownLeft": 1.0, "browDownRight": 1.0, "browInnerUp": 1.0, "mouthStretchLeft": 1.0, "mouthStretchRight": 1.0,
}


def face_moves():
    pairs = {"blink": ("eyeBlinkLeft", "eyeBlinkRight"), "frown": ("browDownLeft", "browDownRight"),
             "wide": ("mouthStretchLeft", "mouthStretchRight"), "open": ("jawOpen",), "round": ("mouthFunnel", "mouthPucker"),
             "raise": ("browInnerUp",)}
    folder = human.DATA / "faceunits01/targets"
    find = lambda name: next(folder.rglob(f"{name}.target"))
    return {name: sum(human.target(find(unit)) for unit in units) * human.SCALE for name, units in pairs.items()}


def pressed(skin, garments, depth=0.012):
    """The body drawn in where clothes lie on it, so that it never shows through them. `covered` marks what is well under."""
    skin.covered = np.zeros(len(skin.places), bool)
    for garment in garments:
        tree = cKDTree(garment.places)
        far, near = tree.query(skin.places, distance_upper_bound=0.045)
        found = np.isfinite(far)
        out = np.zeros(len(far))
        out[found] = np.einsum("ij,ij->i", garment.places[near[found]] - skin.places[found], skin.normals[found])
        # Only what lies under the cloth, and less near its hem.
        sheet = found & (out > -0.012)
        share = np.clip((0.045 - np.where(found, far, 1)) / 0.02, 0, 1) * sheet
        skin.covered |= share > 0.9
        skin.places = skin.places - skin.normals * (depth * share)[:, None]
    return skin


def camo(size=1024, seed=3, tones=((74, 66, 46), (44, 46, 34), (112, 98, 70), (24, 25, 22))):
    """Cloth in four tones."""
    random = np.random.default_rng(seed)

    def cloud(cells):
        small = random.normal(0, 1, (cells, cells))
        small = np.pad(small, ((0, 1), (0, 1)), mode="wrap")
        image = Image.fromarray(small.astype(np.float32)).resize((size, size), Image.BICUBIC)
        return np.asarray(image)

    out = np.zeros((size, size, 3)) + tones[0]
    for tone, cells, edge in ((tones[1], 9, .35), (tones[2], 11, .55), (tones[3], 13, .8)):
        mask = cloud(cells) + 0.45 * cloud(cells * 3) > edge
        out[mask] = tone
    weave = 1 + 0.07 * random.normal(0, 1, (size, size, 1)) + 0.05 * np.sin(np.arange(size) * 1.6)[None, :, None]
    return Image.fromarray(np.clip(out * weave, 0, 255).astype(np.uint8))


def recoloured(path, tint, contrast=1.0, grey=1.0, size=1024):
    """A picture in another colour: `grey` 1 forgets its own."""
    image = Image.open(path).convert("RGBA").resize((size, size), Image.LANCZOS)
    data = np.asarray(image).astype(float)
    light = data[:, :, :3].mean(2, keepdims=True)
    middle = np.median(light[data[:, :, 3] > 128]) if (data[:, :, 3] > 128).any() else 128
    colour = data[:, :, :3] * (1 - grey) + light * grey
    colour = (colour / 255 - middle / 255) * contrast + middle / 255
    data[:, :, :3] = np.clip(colour * np.array(tint) / max(middle / 255, 0.05) * 255, 0, 255)
    return Image.fromarray(data.astype(np.uint8), "RGBA")


def emblem(size=512, ink=(214, 176, 92)):
    """The sign of the band: an atom of three rings with a sword through it."""
    image = Image.new("RGBA", (size * 2, size * 2), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    middle = size
    ring = np.linspace(0, 2 * np.pi, 160)
    for turn in (np.pi / 2, np.pi / 2 + np.pi / 3, np.pi / 2 - np.pi / 3):
        x, y = np.cos(ring) * size * .84, np.sin(ring) * size * .31
        line = np.stack([middle + x * np.cos(turn) - y * np.sin(turn), middle + x * np.sin(turn) + y * np.cos(turn)], 1)
        draw.line([tuple(point) for point in line], fill=ink, width=int(size * .075), joint="curve")
    blade = size * 0.07
    draw.polygon([(middle - blade, middle - size * .5), (middle, middle - size * .98), (middle + blade, middle - size * .5), (middle + blade * .8, middle + size * .42), (middle - blade * .8, middle + size * .42)], fill=ink)
    draw.rounded_rectangle([middle - size * .34, middle + size * .38, middle + size * .34, middle + size * .48], 18, fill=ink)
    draw.rectangle([middle - size * .05, middle + size * .46, middle + size * .05, middle + size * .74], fill=ink)
    draw.ellipse([middle - size * .1, middle + size * .7, middle + size * .1, middle + size * .9], fill=ink)
    return image.resize((size, size), Image.LANCZOS)


def printed(image, piece, sign, centre, width):
    """Prints the sign on the front of a shirt: finds where the cloth is before `centre` and paints there."""
    size = image.size[0]
    paint = np.asarray(image).astype(float).copy()
    ink = np.asarray(sign).astype(float)
    front = piece.normals[piece.triangles].mean(1)[:, 2] > 0.2
    for triangle in piece.triangles[front]:
        place = piece.places[triangle]
        flat = (place[:, :2] - centre) / width + 0.5
        if (flat.max(0) < 0).any() or (flat.min(0) > 1).any():
            continue
        mark = piece.uvs[triangle] * [1, -1] + [0, 1]
        corner = mark * size
        low, high = np.floor(corner.min(0)).astype(int), np.ceil(corner.max(0)).astype(int) + 1
        x, y = np.meshgrid(np.arange(low[0], high[0]), np.arange(low[1], high[1]))
        a, b, c = corner
        area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(area) < 1e-9:
            continue
        s = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / area
        t = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / area
        inside = (s > -0.02) & (t > -0.02) & (s + t < 1.02)
        spot = flat[0] * (1 - s - t)[..., None] + flat[1] * s[..., None] + flat[2] * t[..., None]
        inside &= (spot > 0).all(-1) & (spot < 1).all(-1)
        if not inside.any():
            continue
        px = np.clip((spot[inside][:, 0] * ink.shape[1]).astype(int), 0, ink.shape[1] - 1)
        py = np.clip(((1 - spot[inside][:, 1]) * ink.shape[0]).astype(int), 0, ink.shape[0] - 1)
        colour = ink[py, px]
        share = colour[:, 3:4] / 255 * 0.92
        rows, columns = y[inside] % size, x[inside] % size
        paint[rows, columns, :3] = paint[rows, columns, :3] * (1 - share) + colour[:, :3] * share
    return Image.fromarray(np.clip(paint, 0, 255).astype(np.uint8), image.mode)


def bearded(image, piece, points, tone, thick=0.85, stubble=False):
    """Paints a beard: along the jaw and round the mouth, by where the skin is on the head."""
    size = image.size[0]
    teeth = points[np.concatenate([human.GROUPS["helper-upper-teeth"], human.GROUPS["helper-lower-teeth"]])]
    ear = points[human.GROUPS["joint-jaw"]].mean(0)
    at = piece.places
    level, wide = teeth[:, 1].mean(), np.abs(at[:, 0])
    lip = at[(wide < 0.012) & (np.abs(at[:, 1] - level) < 0.012), 2].max()
    # Up to the corners of the mouth, higher towards the ear, and down to the neck.
    top = level + 0.004 + np.clip((lip - 0.03 - at[:, 2]) / 0.05, 0, 1) * 0.05
    below = np.clip((top - at[:, 1]) / 0.012, 0, 1)
    above = np.clip((at[:, 1] - (level - 0.075)) / 0.022, 0, 1)
    ahead = np.clip((at[:, 2] - (ear[2] - 0.006)) / 0.02, 0, 1)
    moustache = np.clip(1.3 - np.abs(at[:, 1] - level - 0.017) / 0.008, 0, 1) * np.clip((0.036 - wide) / 0.006, 0, 1) * (at[:, 2] > lip - 0.03)
    lips = np.exp(-(((at[:, 1] - level) / 0.0095) ** 4 + (wide / 0.027) ** 4)) * (at[:, 2] > lip - 0.03)
    share = np.clip(np.maximum(below * above * ahead, moustache) - lips * 1.5, 0, 1)
    mask = Image.new("F", (size, size), 0)
    draw = ImageDraw.Draw(mask)
    for triangle in piece.triangles:
        value = share[triangle].mean()
        if value > 0.02:
            corner = [tuple(p) for p in (piece.uvs[triangle] * [1, -1] + [0, 1]) * size]
            draw.polygon(corner, fill=float(value))
    soft = gaussian_filter(np.asarray(mask), size / 340)
    random = np.random.default_rng(4)
    hairs = gaussian_filter(random.random((size, size)), 0.7)
    hairs = np.clip((hairs - hairs.mean()) / hairs.std() * 0.35 + 0.75, 0, 1)
    cover = np.clip(soft * thick * (0.55 + 0.6 * hairs), 0, 1)[..., None]
    data = np.asarray(image).astype(float)
    shade = np.array(tone) * (0.6 + 0.8 * hairs[..., None])
    data[..., :3] = data[..., :3] * (1 - cover) + shade * cover
    return Image.fromarray(np.clip(data, 0, 255).astype(np.uint8), image.mode)


def region(piece, names, least=0.5):
    """Triangles that hang on these joints."""
    share = piece.table[:, [J.index(n) for n in names]].sum(1)
    return share[piece.triangles].min(1) >= least


FINGERS = [f"{f}_{k}_{s}" for f in ("index", "middle", "ring", "pinky", "thumb") for k in ("01", "02", "03") for s in "lr"]


def gloves(skin):
    """Leather on the hands, with the finger tips free."""
    names = ["hand_l", "hand_r"] + [f for f in FINGERS if "_01_" in f or "_02_" in f and "thumb" not in f]
    piece = skin.keep(region(skin, names, 0.8)).grown(0.0022)
    piece.uvs = piece.uvs * 0.5
    return piece


def vest(skin, points):
    """A plate carrier: the trunk moved out, with thickness at its edges, in a texture of its own."""
    torso = ["pelvis", "spine_01", "spine_02", "spine_03", "clavicle_l", "clavicle_r", "neck_01"]
    at = human.joints(points)
    low, high = at[J.index("spine_01")][1] - 0.03, at[J.index("neck_01")][1] - 0.015
    wide = abs(at[J.index("upperarm_l")][0]) - 0.012
    middle = skin.places[skin.triangles].mean(1)
    rise = np.abs(middle[:, 0]) / wide
    keep = region(skin, torso, 0.45) & (middle[:, 1] > low) & (middle[:, 1] < high + 0.012 * np.minimum(rise * 2, 1)) & (rise < 1)
    # The neck is open before and behind.
    keep &= ~((np.abs(middle[:, 0]) < 0.075) & (middle[:, 1] > high - np.where(middle[:, 2] > middle[:, 2].mean(), 0.085, 0.012)))
    shell = skin.keep(keep)
    # The plate is flatter than the chest: hollows are bridged by smoothing what is moved out.
    outer = shell.grown(0.028)
    for _ in range(14):
        total, count = np.zeros_like(outer.places), np.zeros(len(outer.places))
        for a, b in ((0, 1), (1, 2), (2, 0)):
            np.add.at(total, outer.triangles[:, a], outer.places[outer.triangles[:, b]])
            np.add.at(total, outer.triangles[:, b], outer.places[outer.triangles[:, a]])
            np.add.at(count, outer.triangles[:, a], 1)
            np.add.at(count, outer.triangles[:, b], 1)
        edge = _border(outer.triangles, len(outer.places))
        smoothed = total / np.maximum(count, 1)[:, None]
        outer.places = np.where(edge[:, None], outer.places, outer.places * 0.4 + smoothed * 0.6)
    # Its edges are cut from triangles: run them smooth, and the hem level.
    strip = np.sort(np.concatenate([outer.triangles[:, [0, 1]], outer.triangles[:, [1, 2]], outer.triangles[:, [2, 0]]]), 1)
    pair, times = np.unique(strip, axis=0, return_counts=True)
    pair = pair[times == 1]
    for surface in (outer, shell):
        for _ in range(5):
            total, count = np.zeros_like(surface.places), np.zeros(len(surface.places))
            for a, b in ((0, 1), (1, 0)):
                np.add.at(total, pair[:, a], surface.places[pair[:, b]])
                np.add.at(count, pair[:, a], 1)
            surface.places = np.where(count[:, None] >= 2, surface.places * 0.4 + total / np.maximum(count, 1)[:, None] * 0.6, surface.places)
        hem = _border(outer.triangles, len(outer.places)) & (surface.places[:, 1] < low + 0.05)
        surface.places[hem, 1] = low + 0.012
    outer.normals = human.smooth(outer.places, outer.triangles)
    # Laid out by hand: the front on the left half of the picture, the back on the right.
    x = (outer.places[:, 0] + wide) / (2 * wide)
    y = (outer.places[:, 1] - low) / (high - low)
    front = outer.places[:, 2] > np.median(outer.places[:, 2])
    outer.uvs = np.stack([np.where(front, x * 0.48 + 0.01, 0.99 - x * 0.48), np.clip(y, 0, 1) * 0.98 + 0.01], 1)
    rim = _rim(outer, shell)
    return human.join([outer, rim])


def _border(triangles, count):
    edges = np.sort(np.concatenate([triangles[:, [0, 1]], triangles[:, [1, 2]], triangles[:, [2, 0]]]), 1)
    pair, times = np.unique(edges, axis=0, return_counts=True)
    out = np.zeros(count, bool)
    out[pair[times == 1]] = True
    return out


def _rim(outer, inner):
    """The strip between two copies of a surface."""
    t = outer.triangles
    edges = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]])
    key = np.sort(edges, 1)
    _, back, times = np.unique(key, axis=0, return_inverse=True, return_counts=True)
    open_ = edges[times[back.reshape(-1)] == 1]
    count = len(outer.places)
    faces = np.concatenate([np.stack([open_[:, 1], open_[:, 0], open_[:, 0] + count], 1), np.stack([open_[:, 1], open_[:, 0] + count, open_[:, 1] + count], 1)])
    strip = human.Piece(np.concatenate([outer.places, inner.places]), np.tile(outer.uvs, (2, 1)) * 0 + [0.985, 0.02], faces, np.tile(outer.table, (2, 1)))
    return strip.keep(np.arange(len(faces)))


def vest_cloth(size=1024):
    """Black webbing with a steel plate, pouches and rivets."""
    random = np.random.default_rng(8)
    image = Image.new("RGB", (size, size), (26, 25, 23))
    draw = ImageDraw.Draw(image)
    half = size // 2
    for side in (0, half):
        for row in range(int(size * .52), size, 34):
            draw.rectangle([side, row, side + half, row + 20], fill=(34, 32, 28))
            for stitch in range(side + 14, side + half, 46):
                draw.rectangle([stitch, row, stitch + 3, row + 20], fill=(58, 53, 44))
        plate = [side + half * .17, size * .13, side + half * .83, size * .5]
        draw.rounded_rectangle(plate, 40, fill=(92, 88, 80), outline=(20, 19, 17), width=9)
        draw.rounded_rectangle([plate[0] + 18, plate[1] + 18, plate[2] - 18, plate[3] - 18], 28, outline=(126, 120, 106), width=4)
        for x in np.linspace(plate[0] + 40, plate[2] - 40, 6):
            for y in (plate[1] + 32, plate[3] - 32):
                draw.ellipse([x - 9, y - 9, x + 9, y + 9], fill=(150, 142, 122), outline=(30, 28, 26), width=2)
    for k in range(3):
        x = half * (.12 + k * .27)
        draw.rounded_rectangle([x, size * .6, x + half * .22, size * .8], 10, fill=(48, 44, 34), outline=(16, 15, 13), width=5)
        draw.rounded_rectangle([x, size * .6, x + half * .22, size * .66], 8, fill=(58, 53, 41), outline=(16, 15, 13), width=4)
        draw.ellipse([x + half * .095, size * .637, x + half * .125, size * .652], fill=(170, 150, 100))
    sign = emblem(int(half * .4), (196, 158, 74))
    image.paste(sign, (int(half * .3), int(size * .165)), sign)
    image.paste(sign, (int(half * 1.3), int(size * .165)), sign)
    data = np.asarray(image).astype(float)
    grime = np.asarray(Image.fromarray(random.normal(0, 1, (64, 64)).astype(np.float32)).resize((size, size), Image.BICUBIC))
    data *= (1 + 0.13 * grime[..., None] + 0.05 * random.normal(0, 1, (size, size, 1)))
    return Image.fromarray(np.clip(data, 0, 255).astype(np.uint8))


def save(image, name, size=1024):
    IMAGE.mkdir(parents=True, exist_ok=True)
    if image.size[0] != size:
        image = image.resize((size, size), Image.LANCZOS)
    if image.mode == "RGBA" and np.asarray(image)[..., 3].min() < 250:
        # Hair keeps its colour under what is clear, or its edges would be white.
        data = np.asarray(image).astype(float)
        cover = data[..., 3:4] / 255
        soft = Image.fromarray((data[..., :3] * cover).astype(np.uint8)).filter(ImageFilter.GaussianBlur(6))
        amount = np.asarray(Image.fromarray((cover[..., 0] * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(6)))[..., None] / 255
        filled = np.asarray(soft).astype(float) / np.maximum(amount, 0.02)
        data[..., :3] = np.where(cover > 0.6, data[..., :3], np.clip(filled, 0, 255))
        Image.fromarray(data.astype(np.uint8), "RGBA").save(IMAGE / f"{name}.png", optimize=True)
        (IMAGE / f"{name}.jpg").unlink(missing_ok=True)
    else:
        image.convert("RGB").save(IMAGE / f"{name}.jpg", quality=88, optimize=True)
        (IMAGE / f"{name}.png").unlink(missing_ok=True)


def skin_picture(name):
    return Image.open(next(human.DATA.glob(f"*/skins/{name}/*.png"))).convert("RGB").resize((2048, 2048), Image.LANCZOS)


# --- the band --------------------------------------------------------------------------------------------------------

def dress(who, points, clothes, skin_name, *, hair=None, hair_tint=None, beard=None, face=False, glove=False, armour=False, extras=()):
    """Writes one performer. `clothes` holds (name, garment, picture function or nothing, keep function or nothing)."""
    MESH.mkdir(parents=True, exist_ok=True)
    moves = face_moves() if face else {}
    at = human.joints(points)
    bare = human.skin(points, morphs=moves)
    worn, pieces = [], []
    for name, garment, paint, keep in clothes:
        piece = human.Garment(garment).fit(points)
        if keep is not None:
            piece = piece.keep(keep(piece))
        worn.append(piece)
        if name == "Boots":
            # The trousers end inside the boots.
            for spot, (other, legs) in enumerate(pieces):
                if other == "Trousers":
                    legs = pressed(legs, [piece], 0.022)
                    inside = legs.places[legs.triangles][:, :, 1].max(1) < piece.places[:, 1].max() - 0.05
                    pieces[spot] = (other, legs.keep(~inside))
        if paint is not None:
            save(paint(piece), f"{who}-{name}")
        pieces.append((name, piece.both_ways() if name in ("Shirt", "Hood") else piece))
    look = skin_picture(skin_name)
    if beard:
        look = bearded(look, bare, points, **beard)
    save(look, f"{who}-Skin", 2048 if face else 1024)
    body = pressed(human.skin(points, morphs=moves), worn)
    if armour:
        pieces.append(("Vest", vest(human.skin(points), points)))
        save(vest_cloth(), f"{who}-Vest")
    if glove:
        pieces.append(("Glove", gloves(human.skin(points))))
    body = body.keep(~body.covered[body.triangles].all(1))
    if any(name == "Robe" for name, _ in pieces):
        shown = ["head", "neck_01", "hand_l", "hand_r"] + FINGERS
        body = body.keep(region(body, shown, 0.4))
    if face:
        # Only the head has shapes of its own, which are most of the file.
        above = body.table[:, [J.index("head"), J.index("neck_01")]].sum(1)[body.triangles].max(1) > 0.5
        pieces.insert(0, ("Face", body.keep(above)))
        body.morphs = {}
        body = body.keep(~above)
    pieces.insert(0, ("Skin", body))
    eye = human.Garment("high-poly").fit(points, moves)
    pieces.append(("Eye", eye))
    if face:
        pieces.append(("Teeth", human.join([human.Garment("teeth_base").fit(points, moves)])))
        save(Image.open(human.Garment("teeth_base").picture()).convert("RGB"), "teeth", 512)
    if hair:
        lock = human.Garment(hair)
        pieces.append(("Hair", lock.fit(points).both_ways()))
        save(recoloured(lock.picture(), hair_tint, 1.2), f"{who}-Hair")
    out = []
    for name, piece in pieces:
        used = human.write(MESH / f"{who}-{name}.glb", piece, at, f"{who}-{name}")
        out.append({"Name": name, "Joints": used})
    return {"Joints": at.round(4).tolist(), "Pieces": out, "Head": points[human.GROUPS["body"], 1].max().round(4).item()}


def shirt(tint, sign=True):
    def paint(piece):
        image = recoloured(human.Garment("toigo_basic_tucked_t-shirt").picture(), tint, 1.3)
        if sign:
            top = piece.places[:, 1].max()
            image = printed(image.convert("RGB"), piece, emblem(), np.array([0, top - 0.2]), 0.27)
        return image
    return paint


def cloth(garment, tint, contrast=1.3, grey=1.0):
    return lambda piece: recoloured(human.Garment(garment).picture(), tint, contrast, grey)


def sleeveless(piece):
    arms = piece.table[:, [J.index("upperarm_l"), J.index("upperarm_r")]].sum(1)
    return arms[piece.triangles].max(1) < 0.55


def singer():
    points = human.body(muscle=0.86, weight=0.55, height=0.6, ideal=0.7, old=0.12)
    return dress("singer", points, [
        ("Shirt", "toigo_basic_tucked_t-shirt", shirt((.045, .043, .04), False), sleeveless),
        ("Trousers", "toigo_wool_pants", lambda piece: camo(), None),
        ("Boots", "rehmanpolanski_viking_boots", cloth("rehmanpolanski_viking_boots", (.05, .045, .04)), None),
    ], "young_caucasian_male", hair="cortu_short_messy_hair", hair_tint=(.10, .065, .04), beard=dict(tone=(44, 28, 18), thick=0.9),
        face=True, glove=True, armour=True)


def guitar_left():
    points = human.body(muscle=0.68, weight=0.42, height=0.66, ideal=0.6)
    return dress("axel", points, [
        ("Shirt", "toigo_basic_tucked_t-shirt", shirt((.03, .03, .032)), None),
        ("Trousers", "toigo_wool_pants", lambda piece: camo(seed=9, tones=((58, 58, 52), (30, 32, 32), (86, 86, 78), (18, 18, 20))), None),
        ("Boots", "rehmanpolanski_viking_boots", cloth("rehmanpolanski_viking_boots", (.045, .04, .04)), None),
    ], "young_caucasian_male", hair="long01", hair_tint=(.30, .17, .08), beard=dict(tone=(74, 46, 26), thick=0.75), glove=False)


def guitar_right():
    points = human.body(male=0.0, muscle=0.66, weight=0.42, height=0.62, ideal=0.75)
    return dress("vera", points, [
        ("Shirt", "toigo_basic_tucked_t-shirt", shirt((.05, .012, .012)), sleeveless),
        ("Trousers", "toigo_wool_pants", cloth("toigo_wool_pants", (.03, .03, .034)), None),
        ("Boots", "culturalibre_heroine_boots_3", cloth("culturalibre_heroine_boots_3", (.035, .032, .032)), None),
    ], "young_caucasian_female", hair="culturalibre_hair_01", hair_tint=(.42, .07, .03), glove=True)


def bassist():
    points = human.body(muscle=0.72, weight=0.78, height=0.72, old=0.25)
    return dress("tor", points, [
        ("Trousers", "rehmanpolanski_viking_pants", cloth("rehmanpolanski_viking_pants", (.05, .045, .04)), None),
        ("Shirt", "rehmanpolanski_viking_tunic", lambda piece: Image.open(human.Garment("rehmanpolanski_viking_tunic").picture()).convert("RGB"), None),
        ("Boots", "rehmanpolanski_viking_boots", cloth("rehmanpolanski_viking_boots", (.09, .06, .04)), None),
    ], "middleage_caucasian_male", hair="long01", hair_tint=(.62, .5, .33), beard=dict(tone=(150, 118, 78), thick=0.95))


def drummer():
    points = human.body(muscle=0.95, weight=0.45, height=0.5, ideal=0.7, race="african")
    return dress("dago", points, [
        ("Shirt", "toigo_basic_tucked_t-shirt", shirt((.035, .035, .035)), sleeveless),
        ("Trousers", "toigo_wool_pants", lambda piece: camo(seed=5), None),
        ("Boots", "toigo_ankle_boots_male", cloth("toigo_ankle_boots_male", (.05, .045, .04)), None),
    ], "young_african_male", hair="cortu_shaggy_green_hair", hair_tint=(.035, .03, .03), beard=dict(tone=(16, 12, 10), thick=0.6))


def _robed(who, points, skin_name):
    dark = lambda garment: cloth(garment, (.05, .042, .036), 1.6)
    return dress(who, points, [
        ("Robe", "donitz_monk_robe", dark("donitz_monk_robe"), None),
        ("Hood", "donitz_monk_robe_hood", dark("donitz_monk_robe_hood"), None),
    ], skin_name, face=False)


def monk():
    return _robed("monk", human.body(muscle=0.55, weight=0.55, height=0.55, old=0.3), "middleage_caucasian_male")


def nun():
    return _robed("nun", human.body(male=0.0, muscle=0.5, weight=0.45, height=0.62), "young_asian_female")


BAND = {"singer": singer, "axel": guitar_left, "vera": guitar_right, "tor": bassist, "dago": drummer, "monk": monk, "nun": nun}


# --- the crowd -------------------------------------------------------------------------------------------------------

TILES = 8  # the crowd's picture is this many tiles each way


def turned(points, table, at, turns):
    """The points after joints turn, as (joint, axis, degrees) in the space of the model."""
    frames = [np.eye(4) for _ in J]
    own = {name: np.eye(3) for name in J}
    for name, axis, angle in turns:
        axis = np.asarray(axis, float) / np.linalg.norm(axis)
        a = np.radians(angle)
        k = np.array([[0, -axis[2], axis[1]], [axis[2], 0, -axis[0]], [-axis[1], axis[0], 0]])
        own[name] = own[name] @ (np.eye(3) + np.sin(a) * k + (1 - np.cos(a)) * k @ k)
    for index, name in enumerate(J):
        move = np.eye(4)
        move[:3, :3] = own[name]
        move[:3, 3] = at[index] - own[name] @ at[index]
        frames[index] = move if human.PARENT[index] < 0 else frames[human.PARENT[index]] @ move
    whole = np.tensordot(table, np.array(frames), (1, 0))
    return np.einsum("nij,nj->ni", whole[:, :3, :3], points) + whole[:, :3, 3]


def hand(at, side, shape):
    """Turns of the fingers for horns, a fist or an open hand."""
    j = lambda name: at[J.index(f"{name}_{side}")]
    along = j("middle_01") - j("hand")
    across = j("pinky_01") - j("index_01")
    axis = across - along * (across @ along) / (along @ along)
    # Curls towards the palm: the thumb's side of the hand tells where that is.
    palm = np.cross(along, across)
    sign = 1 if side == "l" else -1
    if palm @ (j("thumb_03") - j("index_01")) < 0:
        sign = -sign
    curl = {"horns": {"middle": 82, "ring": 82, "index": 4, "pinky": 4, "thumb": 45},
            "fist": {"middle": 84, "ring": 84, "index": 82, "pinky": 86, "thumb": 40},
            "open": {"middle": 6, "ring": 9, "index": 3, "pinky": 10, "thumb": 0}}[shape]
    out = []
    probe = np.cross(axis, along) @ np.cross(along, across)
    turn = 1 if probe * sign > 0 else -1
    for finger, angle in curl.items():
        if finger == "thumb":
            continue
        for part, share in (("01", 1), ("02", 1.15), ("03", .7)):
            out.append((f"{finger}_{part}_{side}", axis, turn * angle * share))
    return out


FANS = [  # sex, garments with tints, hair and its tint, skin, left and right hand, build
    ("m", [("toigo_basic_tucked_t-shirt", (.03, .03, .032), "sign"), ("toigo_wool_pants", (.055, .065, .1), None)], "short04", (.1, .07, .05), "young_caucasian_male", "fist", "horns", (.6, .5)),
    ("m", [("male_casualsuit04", (.05, .05, .055), "sign")], "long01", (.2, .12, .06), "middleage_caucasian_male", "open", "horns", (.5, .65)),
    ("f", [("female_casualsuit01", (.045, .045, .05), "sign")], "ponytail01", (.28, .16, .07), "young_caucasian_female", "horns", "open", (.5, .45)),
    ("m", [("male_casualsuit06", (.09, .02, .018), None)], "short01", (.05, .04, .035), "young_asian_male", "fist", "fist", (.55, .45)),
    ("f", [("toigo_basic_tucked_t-shirt", (.03, .03, .03), "sign"), ("toigo_wool_pants", (.03, .03, .035), None)], "culturalibre_hair_01", (.04, .035, .035), "young_asian_female", "open", "horns", (.5, .4)),
    ("m", [("male_casualsuit05", (.035, .035, .026), None)], None, (.05, .04, .03), "middleage_african_male", "fist", "fist", (.7, .7)),
    ("m", [("toigo_basic_tucked_t-shirt", (.12, .11, .1), None), ("toigo_wool_pants", (.05, .05, .045), None)], "cortu_shaggy_green_hair", (.24, .13, .05), "young_caucasian_male", "horns", "horns", (.45, .4)),
    ("f", [("female_casualsuit02", (.06, .015, .02), None)], "bob02", (.4, .32, .2), "middleage_caucasian_female", "open", "open", (.5, .55)),
]


def fan(index):
    sex, clothes, hair, tint, skin_name, left, right, (muscle, weight) = FANS[index]
    points = human.body(male=1.0 if sex == "m" else 0.0, muscle=muscle, weight=weight, height=0.5 if sex == "m" else 0.56)
    at = human.joints(points)
    tiles, pieces, hidden = [], [], set()

    def tile(image, piece):
        spot = len(tiles)
        tiles.append(image.convert("RGB").resize((256, 256), Image.LANCZOS))
        row = index * 5 + spot
        u, v = row % TILES, row // TILES
        inside = np.clip(piece.uvs % 1.0001, 0.006, 0.994)
        piece.uvs = np.stack([(u + inside[:, 0]) / TILES, 1 - (v + 1 - inside[:, 1]) / TILES], 1)
        pieces.append(piece)

    for name, colour, sign in clothes:
        garment = human.Garment(name)
        piece = garment.fit(points)
        image = recoloured(garment.picture(), colour, 1.3).convert("RGB")
        if sign:
            top = piece.places[:, 1].max()
            image = printed(image, piece, emblem(256, (150, 140, 120)), np.array([0, top - 0.22]), 0.26)
        hidden.update(garment.hides)
        tile(image, piece)
    low = human.Garment("male1591" if sex == "m" else "female1605")
    skin = low.fit(points)
    skin = pressed(skin, pieces, 0.02)
    # What the clothes hide is left out.
    gone = np.isin(low.on, list(hidden)).all(1)[low.at]
    if hidden:
        skin = skin.keep(~gone[skin.triangles].all(1))
    # Feet take their colour from a black corner of the picture: shoes, from as far as anybody looks.
    feet = skin.table[:, [J.index(n) for n in ("foot_l", "foot_r", "ball_l", "ball_r")]].sum(1) > 0.5
    tile(skin_picture(skin_name), skin)
    skin.uvs[feet] = [0.999, 0.001]
    iris = Image.open(human.DATA / "makehuman_system_assets_cc0/eyes/materials/brown_eye.png").convert("RGBA")
    white = Image.new("RGB", iris.size, (190, 180, 170))
    white.paste(iris, (0, 0), iris)
    tile(white, human.Garment("low-poly").fit(points))
    if hair:
        lock = human.Garment(hair)
        piece = lock.fit(points)
        image = recoloured(lock.picture(), tint, 1.2)
        flat = Image.new("RGB", image.size, tuple(int(255 * c * .8) for c in tint))
        flat.paste(image, (0, 0), image)
        tile(flat, piece.both_ways() if len(piece.triangles) < 3000 else piece)
    whole = human.join(pieces)
    turns = hand(at, "l", left) + hand(at, "r", right)
    whole.places = turned(whole.places, whole.table, at, turns)
    whole.normals = human.smooth(whole.places, whole.triangles)
    MESH.mkdir(parents=True, exist_ok=True)
    human.write(MESH / f"fan-{index + 1}.glb", whole, at, f"fan-{index + 1}", boxed=False)
    for spot, image in enumerate(tiles):
        image.save(IMAGE.parent / f".tile-{index}-{spot}.png")
    low_, high_ = whole.places.min(0), whole.places.max(0)
    return {"Joints": at.round(4).tolist(), "Low": low_.round(5).tolist(), "High": high_.round(5).tolist(), "Woman": sex == "f"}


def atlas():
    sheet = Image.new("RGB", (TILES * 256, TILES * 256), (12, 12, 12))
    for file in IMAGE.parent.glob(".tile-*.png"):
        _, index, spot = file.stem.split("-")
        row = int(index) * 5 + int(spot)
        sheet.paste(Image.open(file), (row % TILES * 256, row // TILES * 256))
        file.unlink()
    sheet.save(IMAGE / "fans.jpg", quality=88, optimize=True)


# --- what the scripts read ----------------------------------------------------------------------------------------

def _vector(numbers):
    return f"Vector3.new({', '.join(f'{x:g}' for x in numbers)})"


def tell(kept):
    head = "--!strict\n-- Made by builtin_demos/Concert/source/people/people.py. Do not edit.\n"
    names = ", ".join(f'"{name}"' for name in J)
    parents = ", ".join(str(p + 1) for p in human.PARENT)
    lines = [head, "-- Joints in parent order, with the number of the parent, 0 for none. `Rest` is where each is on that body, in metres,", "-- feet at the origin and face to +Z. Joints stand unturned.",
             "", "local People = {}", "", f"People.Names = {{ {names} }}", f"People.Parents = {{ {parents} }}",
             "People.Low = " + _vector(human.LOW), "People.High = " + _vector(human.HIGH), "",
             "export type Piece = { Name: string, Joints: { string } }", "export type Person = { Rest: { Vector3 }, Pieces: { Piece }, Tall: number }", "",
             "People.List = {"]
    for who in BAND:
        if who not in kept:
            continue
        item = kept[who]
        lines.append(f"\t{who} = {{\n\t\tTall = {item['Head']:g},\n\t\tRest = {{ " + ", ".join(_vector(p) for p in item["Joints"]) + " },\n\t\tPieces = {")
        for piece in item["Pieces"]:
            lines.append(f"\t\t\t{{ Name = \"{piece['Name']}\", Joints = {{ " + ", ".join(f'"{n}"' for n in piece["Joints"]) + " } },")
        lines.append("\t\t},\n\t},")
    lines += ["} :: { [string]: Person }", "", "return People", ""]
    (DEMO / "libraries/ConcertBand").mkdir(parents=True, exist_ok=True)
    (DEMO / "libraries/ConcertBand/People.luau").write_text("\n".join(lines))
    pick = ("head", "neck_01", "spine_01", "clavicle_l", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_r", "lowerarm_r", "hand_r")
    lines = [head, "-- The bodies of the crowd: where the joints that move are, and the box of each mesh.", "",
             "export type Fan = { Low: Vector3, High: Vector3, Woman: boolean, At: { [string]: Vector3 } }", "", "return {"]
    for index in range(len(FANS)):
        item = kept.get(f"fan{index}")
        if item:
            at = ", ".join(f"{name} = {_vector(item['Joints'][J.index(name)])}" for name in pick)
            lines.append(f"\t{{ Low = {_vector(item['Low'])}, High = {_vector(item['High'])}, Woman = {str(item['Woman']).lower()}, At = {{ {at} }} }},")
    lines += ["} :: { Fan }", ""]
    (DEMO / "libraries/ConcertCrowd").mkdir(parents=True, exist_ok=True)
    (DEMO / "libraries/ConcertCrowd/Fans.luau").write_text("\n".join(lines))


def make(name):
    if name in BAND:
        return name, BAND[name]()
    return name, fan(int(name[3:]))


if __name__ == "__main__":
    everybody = list(BAND) + [f"fan{k}" for k in range(len(FANS))]
    wanted = sys.argv[1:] or everybody
    if "crowd" in wanted:
        wanted = [w for w in wanted if w != "crowd"] + [f"fan{k}" for k in range(len(FANS))]
    IMAGE.mkdir(parents=True, exist_ok=True)
    kept = json.loads(KEPT.read_text()) if KEPT.exists() else {}
    with ProcessPoolExecutor(5) as pool:
        kept.update(pool.map(make, wanted))
    if any(w.startswith("fan") for w in wanted):
        atlas()
    KEPT.write_text(json.dumps(kept))
    tell(kept)
