"""Checks that the stones of the ledges and the lips lie on the rock: a stone in the air fails.

    uv run --with numpy --with trimesh --with rtree --with scipy builtin_demos/WildForest/source/fall/stones.py

Run it after the wall was made anew or a row of `STONES` was changed. It leaves out those of the pool, which lie on the
boulders of `BEARERS`, and those further off on the ground, which only the engine knows.
"""
import re
import sys
from pathlib import Path

import numpy as np
import trimesh

from make import radius

DEMO = Path(__file__).resolve().parents[2]
SOURCE = (DEMO / "libraries/ForestFall/init.luau").read_text()
# Above the water by this and no further than that behind the edge of the wall only rock can bear a stone.
LOW, BEHIND = 1.0, 1.0
# The share of its underside that has to be in the rock.
BORNE = 0.5


def mesh(name):
    scene = trimesh.load(DEMO / f"assets/mesh/fall/{name}__Rock.glb", process=False, force="mesh")
    whole = trimesh.Trimesh(scene.vertices, scene.faces)
    whole.merge_vertices(merge_tex=True, merge_norm=True)
    return whole


def buried(wall, points):
    """Whether each point is in the wall: a ray to the middle of the pool goes through its skin an odd number of times."""
    way = -points * [1, 0, 1]
    far = np.linalg.norm(way, axis=1)
    # A hair aside, or a ray runs along an edge.
    start = points + [1e-4, 1.3e-4, 0.7e-4]
    places, rays, _ = wall.ray.intersects_location(start, way / far[:, None], multiple_hits=True)
    places, rays = np.reshape(places, (-1, 3)), np.asarray(rays, int)
    passed = np.linalg.norm(places - points[rays], axis=1) < far[rays]
    return np.bincount(rays[passed], minlength=len(points)) % 2 == 1


def main():
    wall = trimesh.util.concatenate([mesh(f"wall_{k}") for k in range(1, 8)])
    block = SOURCE[SOURCE.index("local STONES"):]
    rows = re.findall(r'\{ "(\w+)", ([^}]*) \}', block[: block.index("\n}\n")])
    turn = trimesh.transformations.rotation_matrix
    checked = bad = 0
    for name, numbers in rows:
        x, y, z, yaw, size, lean = map(float, numbers.split(","))
        if y < LOW or np.hypot(x, z) > radius(np.degrees(np.arctan2(x, -z))) + BEHIND:
            continue
        stone = mesh(name)
        stone.apply_scale(size)
        stone.apply_transform(trimesh.transformations.translation_matrix((x, y, z)) @ turn(np.radians(lean), (1, 0, 0)) @ turn(np.radians(yaw), (0, 1, 0)))
        under = stone.face_normals[:, 1] < -0.25
        areas = stone.area_faces[under]
        share = areas[buried(wall, stone.triangles_center[under])].sum() / areas.sum()
        checked += 1
        bad += share < BORNE
        print(f"{'floats' if share < BORNE else 'lies  '} {name} at {x:g}, {y:g}, {z:g}: {share:.0%} of its underside in the rock")
    print(f"{checked} stones, {bad} not borne")
    sys.exit(int(bad > 0))


if __name__ == "__main__":
    main()
