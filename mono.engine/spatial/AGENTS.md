# spatial - module invariants

L6, `shared` tier. Indexes over `{id, AABB, layers}` and the queries that read
them. It is apart from `physics` so that culling can use one without a solver.

## It does not know what an entity is

`Proxy::Id` is whatever number the caller put in. `Engine::core` is the whole
dependency list. An edge to `ecs` would pass every check the build has, so this
is a convention: no `ecs::Entity` in a signature, even converted at the edge, and
nothing on a `Proxy` that only an ECS could fill.

## Which index

- `HashGrid` is rebuilt whole. It has no `Insert`, `Move` or `Remove`, and adding
  one makes a different structure with holes, allocation and an order that
  depends on history.
- `ProxyTree` and `DynamicBvh` are the ones you can edit. `physics` keeps its
  still bulk in a grid and what moved since in a `ProxyTree`.
- `ChunkMap` is a partition: each proxy is in exactly one chunk, by its centre,
  so groups can go to threads. Do not bin by bounds, hash the chunk order or put
  an index in a chunk. A proxy can stick out of its chunk. It has no caller
  outside this module today.
- Swapping or replacing an index is an algorithmic change. It needs a `release`
  measurement (`just spatial-hashgrid-bench`, `just dynamic-bvh-bench`) and the
  number in a comment.

## Rules of the grid

- **Report a proxy once, with a comparison and not a visited stamp.** A stamp
  turns a query into a write and ends parallel queries. The box walk reports from
  the first cell shared by the proxy's range and the query's. The ray walk
  reports where the previous cell was outside the proxy's range, and the first
  cell counts as having none, or the proxy the ray starts in is lost.
- Two cells can share a bucket. An entry carries its cell, and each candidate is
  tested again against its own box. Keep both: without the cell a proxy is
  reported twice, without the box test it is reported for a miss.
- `CellCoordinateOf` in `src/GridInternals.hpp` is the only place a coordinate
  becomes a cell, and it uses `std::floor`. A cast doubles the cell at the
  origin, with no wrong answer to notice.
- A rebuild depends on its input only: no seed, no grown bucket count, no state
  from last time. Another visit order gives another solver result, and
  `just determinism` fails far from here.
- `MAXIMUM_CELLS_PER_PROXY` sends a huge or NaN box to a short list. Every query
  must read that list, or it misses the floor of the world.
- `WALK_CELL_ALLOWANCE` switches a large query to a scan. It changes the route
  and never the answer.
- Queries are reads and start no jobs. The caller knows its grain.

## Layers

- A layer index is session-local. Save files, wires and scripts carry the group's
  name; `CollisionGroups` maps it to a bit in one world.
- `LayerMask` is a type, because a collider's own layers and the layers it meets
  are easy to swap. `Overlaps` means a shared bit, and an empty mask matches
  nothing.

## Queries answer against boxes

A hit is a candidate, and its normal is a box face. `physics::Raycast` is the
exact one. `ShapeCast` sweeps an axis-aligned box only and walks the union of its
ends, so a long sweep is loose. A test with a rotated box belongs in `physics`,
because nothing here holds a rotation.
