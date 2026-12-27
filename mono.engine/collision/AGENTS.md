# collision - module invariants

L5, `shared` tier. Convex hulls, compounds of hulls, triangle meshes, and the
questions a narrow phase asks them. A caller hands over points and gets a shape.

## Dependencies

`Engine::core` is the whole list. This module exists so that `physics` and
`assets`, which share L8 and may not link each other, both see one geometry type.
Moving it up to either brings that problem back. Nothing here knows an entity, a
component or a file.

Each shape has one immutable box tree, built with it. An index that moves, holds
several shapes or has a cell size to tune belongs in `spatial` (L6), where
`physics` can measure it.

## Convex hulls

- A support query needs only the points, so a coarse or face-less hull gives a
  worse manifold and never a missed contact. `Faces` is for wide manifolds and
  for drawing. Without it a box does not rest flat.
- `BuildConvexHull` never fails. Flat, thin and duplicate input is ordinary baked
  content, and a collider that refuses to build is a part with no collision.
  - Flat input keeps its points, has no `Faces`, and `Solid()` is false.
  - Past `MAXIMUM_HULL_POINTS` the build stops, and the hull may not contain the
    points left out. A caller that needs a bound checks the count.
  - A coordinate that is not finite is dropped first. One infinity would make a
    hull that swallows the world.
- Points are taken in input order, not furthest first, and ties go to the lower
  index. Client and server each build their own copy, so two builds of one cloud
  must be identical (`tests/ConvexHull.cpp`).
- A facet takes its winding from the edge it hangs on, never from a point inside.
  A hull is closed at every step and has at most `2 * corners - 4` triangles.
- A facet facing the inside, a horizon that is not one loop, or a point left
  outside that was looked at ends that build, and `ExactHull.cpp` builds the
  cloud again on `PointHull`'s integers, furthest first. Do not repair a sliver
  in place: its plane sees every later point. Spiked meshes make one often.

## Triangle meshes

A mesh is a surface with no inside, so a body that got through it is not pushed
back. It is for static geometry. Refuse a winding test, a closed flag or a parity
check; a solid is a different type.

## Compounds

`BuildCompoundHull` splits a mesh into at most `MAXIMUM_COMPOUND_HULLS` hulls, so
a concave prop can move.

- The same mesh gives the same bytes. Cuts and joins are compared as integers on
  a voxel grid, ties go to the first candidate, and nothing is threaded. A
  difference is a desync.
- Every count has a limit, because a mesh comes from a file or a script. Only
  reading its triangles may grow with it.
- The hull index is the contact key. Keep the order `AssembleCompoundHull` stores.
- `Error` is an upper bound. A measure that can come out low reports a hollow
  open that a ball cannot enter.
- The decomposition uses the private `PointHull`, which does not log or measure.
  Do not add a third builder.

## Not here

- No serialisation. A file could claim a bound and faces that disagree with its
  points. Shapes are rebuilt from points.
- No shape names or table. That is `scene::CollisionShapes`.
- No distance or penetration between two shapes. That is `physics`.

Suites are `engine.collision.*`. Measure with `just bench suite.engine.collision.bench.convexhull`,
`just bench suite.engine.collision.bench.compoundhull` and `just bench suite.engine.collision.bench.triangle-bvh`.
