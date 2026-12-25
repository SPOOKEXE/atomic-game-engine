"""Clay: distance fields in numpy, a mesh of their surface by surface nets, and thinning in Blender. Blender axes, metres."""
import numpy as np

F32 = np.float32


def smin(a, b, k):
    """Union that melts over `k` metres."""
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.minimum(a, b) - h * h * k * 0.25


def smax(a, b, k):
    return -smin(-a, -b, k)


def sphere(p, at, r):
    return np.sqrt(((p - np.asarray(at, F32)) ** 2).sum(1)) - r


def ellipsoid(p, at, radii, turn=None):
    q = p - np.asarray(at, F32)
    if turn is not None:
        q = q @ np.asarray(turn, F32)
    r = np.asarray(radii, F32)
    k0 = np.sqrt(((q / r) ** 2).sum(1))
    k1 = np.sqrt(((q / (r * r)) ** 2).sum(1))
    return np.where(k1 > 1e-6, k0 * (k0 - 1) / np.maximum(k1, 1e-6), -r.min())


def cone(p, a, b, ra, rb):
    """A capsule whose radius runs from `ra` at `a` to `rb` at `b`."""
    a, b = np.asarray(a, F32), np.asarray(b, F32)
    way = b - a
    t = np.clip(((p - a) @ way) / (way @ way), 0, 1)
    return np.sqrt(((p - a - t[:, None] * way) ** 2).sum(1)) - (ra + (rb - ra) * t)


def flat_cone(p, a, b, ra, rb, thin, across):
    """`cone`, but its section is `thin` times as deep along the axis `across`."""
    a, b = np.asarray(a, F32), np.asarray(b, F32)
    n = np.asarray(across, F32)
    n = n / np.linalg.norm(n)
    way = b - a
    t = np.clip(((p - a) @ way) / (way @ way), 0, 1)
    q = p - a - t[:, None] * way
    d = q @ n
    side = np.sqrt(np.maximum((q * q).sum(1) - d * d, 0))
    r = ra + (rb - ra) * t
    k0 = np.sqrt((side / r) ** 2 + (d / (r * thin)) ** 2)
    k1 = np.sqrt((side / r**2) ** 2 + (d / (r * thin) ** 2) ** 2)
    return k0 * (k0 - 1) / np.maximum(k1, 1e-6)


def bump(p, at, reach, turn=None):
    """A soft brush of height 1: a Gaussian with its own reach along each axis."""
    q = p - np.asarray(at, F32)
    if turn is not None:
        q = q @ np.asarray(turn, F32)
    return np.exp(-((q / np.asarray(reach, F32)) ** 2).sum(1))


class Curve:
    """A smooth line through (key, value...) rows: a monotone cubic, so it never swings past its points."""

    def __init__(self, rows):
        rows = np.array(rows, float)
        rows = rows[np.argsort(rows[:, 0], kind="stable")]
        self.x, self.y = rows[:, 0], rows[:, 1:]
        h = np.diff(self.x)[:, None]
        slope = np.diff(self.y, axis=0) / h
        m = np.zeros_like(self.y)
        a, b = slope[:-1], slope[1:]
        w1, w2 = 2 * h[1:] + h[:-1], h[1:] + 2 * h[:-1]
        with np.errstate(divide="ignore", invalid="ignore"):
            inner = (w1 + w2) / (w1 / a + w2 / b)
        m[1:-1] = np.where(a * b > 0, inner, 0)
        m[0], m[-1] = slope[0], slope[-1]
        self.m = m

    def __call__(self, at):
        at = np.clip(np.asarray(at, float), self.x[0], self.x[-1])
        k = np.clip(np.searchsorted(self.x, at, "right") - 1, 0, len(self.x) - 2)
        h = self.x[k + 1] - self.x[k]
        t = ((at - self.x[k]) / h)[..., None]
        h = h[..., None]
        y0, y1, m0, m1 = self.y[k], self.y[k + 1], self.m[k] * h, self.m[k + 1] * h
        return y0 + t * (m0 + t * (3 * (y1 - y0) - 2 * m0 - m1 + t * (2 * (y0 - y1) + m0 + m1)))


class Loft:
    """A body of level sections. Rows: height, half width, front y, back y, y of the widest place, squareness (2 is an ellipse)."""

    def __init__(self, rows):
        self.curve = Curve(rows)

    def section(self, z):
        return self.curve(z)

    def reach(self, z, away):
        """How far the skin is from the middle of the section, in the direction `away` (x, y unit)."""
        w, f, b, c, n = np.moveaxis(self.curve(z), -1, 0)
        depth = np.where(away[..., 1] < 0, c - f, b - c)
        rho = (np.abs(away[..., 0] / w) ** n + np.abs(away[..., 1] / depth) ** n) ** (1 / n)
        return 1 / rho, c

    def __call__(self, p):
        c = self.curve(p[:, 2])[:, 3]
        q = np.stack([p[:, 0], p[:, 1] - c], 1)
        r = np.sqrt((q * q).sum(1))
        away = q / np.maximum(r, 1e-6)[:, None]
        away[r < 1e-6] = (1, 0)
        skin, _ = self.reach(p[:, 2], away)
        return (r - skin).astype(F32)


def gradient(field, p, eps=3e-4):
    g = np.empty_like(p)
    for k in range(3):
        step = np.zeros(3, p.dtype)
        step[k] = eps
        g[:, k] = (chunked(field, p + step) - chunked(field, p - step)) / (2 * eps)
    return g


def chunked(field, p, size=400_000):
    if len(p) <= size:
        return field(p)
    return np.concatenate([field(p[k : k + size]) for k in range(0, len(p), size)])


def settle(field, p, rounds=3):
    """Moves points onto the surface along the gradient and answers them with their normals."""
    p = p.astype(np.float64)
    for _ in range(rounds):
        g = gradient(field, p)
        p = p - g * (chunked(field, p) / np.maximum((g * g).sum(1), 0.05))[:, None]
    g = gradient(field, p)
    return p, g / np.maximum(np.linalg.norm(g, axis=1, keepdims=True), 1e-9)


def mesh(field, low, high, step, block=16):
    """Quads of the surface inside the box, with places settled on it. Only the blocks near the surface are looked at."""
    low, high = np.asarray(low, float), np.asarray(high, float)
    count = np.maximum(np.ceil((high - low) / (step * block)).astype(int), 1)
    grid = np.stack(np.meshgrid(*[np.arange(n) for n in count], indexing="ij"), -1).reshape(-1, 3)
    middle = low + (grid + 0.5) * block * step
    near = np.abs(chunked(field, middle.astype(F32))) < block * step * 1.9
    grid = grid[near]
    n = block + 1
    corner = np.stack(np.meshgrid(*[np.arange(n)] * 3, indexing="ij"), -1).reshape(-1, 3)
    total = count * block + 2
    cells, places, quads = [], [], []
    identity = lambda c: (c[..., 0].astype(np.int64) * total[1] + c[..., 1]) * total[2] + c[..., 2]
    around = {0: [(0, 0, 0), (0, -1, 0), (0, -1, -1), (0, 0, -1)], 1: [(0, 0, 0), (0, 0, -1), (-1, 0, -1), (-1, 0, 0)], 2: [(0, 0, 0), (-1, 0, 0), (-1, -1, 0), (0, -1, 0)]}
    steps = [np.array(s) for s in np.ndindex(2, 2, 2)]
    for first in range(0, len(grid), 64):
        part = grid[first : first + 64]
        whole = part[:, None] * block + corner[None]
        p = (low + whole.reshape(-1, 3) * step).astype(F32)
        d = field(p).reshape(len(part), n, n, n)
        inside = d < 0
        cube = np.stack([inside[:, s[0] : n - 1 + s[0], s[1] : n - 1 + s[1], s[2] : n - 1 + s[2]] for s in steps], -1)
        some = cube.any(-1) & ~cube.all(-1)
        b, i, j, k = np.nonzero(some)
        if len(b) == 0:
            continue
        base = np.stack([i, j, k], 1)
        values = np.stack([d[b, i + s[0], j + s[1], k + s[2]] for s in steps], -1)
        # The mean of the crossings on the cell's edges.
        total_at, hits = np.zeros((len(b), 3)), np.zeros(len(b))
        for u in range(8):
            for axis in range(3):
                if steps[u][axis]:
                    continue
                v = u + (4, 2, 1)[axis]
                cut = (values[:, u] < 0) != (values[:, v] < 0)
                t = np.where(cut, values[:, u] / np.where(cut, values[:, u] - values[:, v], 1), 0)
                spot = np.repeat(steps[u][None].astype(float), len(b), 0)
                spot[:, axis] += t
                total_at += spot * cut[:, None]
                hits += cut
        glob = part[b] * block + base
        cells.append(identity(glob))
        places.append(low + (glob + total_at / hits[:, None]) * step)
        for axis in range(3):
            cutto = [slice(None), slice(0, block), slice(0, block), slice(0, block)]
            shifted = list(cutto)
            shifted[axis + 1] = slice(1, block + 1)
            a, c = inside[tuple(cutto)], inside[tuple(shifted)]
            b2, i2, j2, k2 = np.nonzero(a != c)
            at = part[b2] * block + np.stack([i2, j2, k2], 1)
            ids = np.stack([identity(at + np.array(o)) for o in around[axis]], 1)
            flip = a[b2, i2, j2, k2]
            quads.append(np.where(flip[:, None], ids, ids[:, ::-1]))
    cells, places, quads = np.concatenate(cells), np.concatenate(places), np.concatenate(quads)
    order = np.argsort(cells)
    cells, places = cells[order], places[order]
    slot = np.searchsorted(cells, quads)
    slot = np.minimum(slot, len(cells) - 1)
    good = (cells[slot] == quads).all(1)
    return places, slot[good]


def thin(places, faces, target, keep=None, hold=1.0):
    """Blender's quadric thinning to about `target` triangles. `keep` (0 to 1 for each vertex) holds detail where it is
    high, and `hold` is how strongly."""
    import bpy

    data = bpy.data.meshes.new("thin")
    data.from_pydata(places.tolist(), [], faces.tolist())
    obj = bpy.data.objects.new("thin", data)
    bpy.context.scene.collection.objects.link(obj)
    triangles = sum(len(f) - 2 for f in faces)
    change = obj.modifiers.new("thin", "DECIMATE")
    change.ratio = min(1.0, target / triangles)
    change.use_collapse_triangulate = True
    if keep is not None:
        group = obj.vertex_groups.new(name="keep")
        level = np.clip(np.round((1 - keep) * 20), 0, 20).astype(int)
        for value in range(21):
            index = np.nonzero(level == value)[0]
            if len(index):
                group.add(index.tolist(), value / 20, "REPLACE")
        change.vertex_group = "keep"
        change.vertex_group_factor = hold
    graph = bpy.context.evaluated_depsgraph_get()
    done = bpy.data.meshes.new_from_object(obj.evaluated_get(graph))
    done.calc_loop_triangles()
    p = np.empty(len(done.vertices) * 3)
    done.vertices.foreach_get("co", p)
    t = np.empty(len(done.loop_triangles) * 3, np.int32)
    done.loop_triangles.foreach_get("vertices", t)
    bpy.data.objects.remove(obj)
    bpy.data.meshes.remove(done)
    return p.reshape(-1, 3), t.reshape(-1, 3)
