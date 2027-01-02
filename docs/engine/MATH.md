# The math library

`math` holds the engine's geometry in one place, beside the language's own
math: rays, triangles, quads, segments, boxes, planes, meshes, streams,
deformation, rasterising and bone chains. Every function is pure. It reads its
arguments, returns its answer and keeps no state, so `math` works in game,
server, client, plugin, worker and node graph scripts.

In Luau the groups sit on the built-in `math` (`math.floor` and the rest are
still there). In JavaScript `math` is the engine's object and `Math` is the
language's. The tables are frozen.

The same functions are in C++ as `engine::core::math`, in
`mono.engine/core/include/engine/core/math/`. The script side is
`mono.engine/script/include/engine/script/MathLibrary.hpp`.

- [Conventions](#conventions)
- [Meshes](#meshes)
- [Functions](#functions)
- [Buffer layouts](#buffer-layouts)
- [Cost](#cost)
- [Moving from the old globals](#moving-from-the-old-globals)

## Conventions

- A ray is an origin and a direction. Distances are in multiples of the
  direction, so a direction that spans a segment with a limit of 1 tests the
  segment.
- A miss is `nil` in Luau and `null` in JavaScript.
- Several results are several values in Luau and one array in JavaScript.
- Triangles and vertices count from 0, because indices do. Luau lists count
  from 1 as usual.
- Normals follow the right-hand rule on a, b, c.
- A buffer is a Luau `buffer`, or in JavaScript an `ArrayBuffer` or a typed
  array over the bytes it covers. All buffers are little-endian. A buffer the
  engine returns is an `ArrayBuffer`.
- An argument of the wrong type raises, and the message names what was
  expected.

```luau
--!strict
local distance, position, normal = math.raycast.sphere(origin, direction, centre, 2, 100)
if distance then
	print(position, normal)
end
```

```ts
const hit = math.raycast.sphere(origin, direction, centre, 2, 100);
if (hit !== null) {
	const [distance, position, normal] = hit;
}
```

## Meshes

A mesh is a record of positions and indices, as lists or as buffers:

```luau
local lists: MathMesh = { Positions = { a, b, c }, Indices = { 0, 1, 2 } }
local buffers: MathBufferMesh = { Positions = positionBuffer, Indices = indexBuffer }
```

Every function that takes a mesh takes both. A function that answers with a
mesh answers in the kind it was given. Buffers are read where they are, with
no copy, so use them for large meshes. The fields of a buffer mesh:

| Field | Default | Meaning |
| --- | --- | --- |
| `Positions` | | Buffer holding x, y, z per vertex |
| `Indices` | | Buffer holding three vertex numbers per triangle |
| `PositionType` | `"f32"` | `"f32"` or `"f64"` |
| `PositionOffset` | 0 | Byte offset of the first vertex |
| `PositionStride` | 0 | Bytes from one vertex to the next; 0 is tightly packed |
| `VertexCount` | what fits | Vertices to read |
| `IndexType` | `"u32"` | `"u16"` or `"u32"` |
| `IndexOffset` | 0 | Byte offset of the first index |
| `IndexCount` | what fits | Indices to read, a multiple of 3 |

`Positions` and `Indices` can be the same buffer at different offsets. So the
vertex buffer you give `EditableMesh:SetGeometryFromBuffer` works as it is:

```luau
local mesh = {
	Positions = vertices, PositionOffset = layout.Position.Offset, PositionStride = layout.Position.Stride,
	Indices = indices,
}
if math.mesh.isBufferCompatible(mesh) then
	local tree = math.mesh.buildTree(mesh)
end
```

`isBufferCompatible(mesh)` is true when the record is buffers and its layout
fits them. It never raises, reads no vertex and takes constant time.
`validate(mesh)` also reads every index and returns the first thing wrong as a
sentence, or nil. Every other function refuses a mesh that `validate` refuses.

To draw a mesh of lists, call `editableMesh:SetGeometryFromMesh(mesh)`: it
computes the normals and leaves UVs at zero and vertices white. To draw a mesh
of buffers, or one with UVs and colours, call `SetGeometryFromBuffer`.

## Functions

### math.raycast

`limit` is how far the ray reaches, and has no end when left out. `twoSided`
defaults to true; false skips a triangle seen from behind.

| Call | Returns |
| --- | --- |
| `triangle(origin, direction, a, b, c, limit?, twoSided?)` | distance and the weights of a, b and c at the hit |
| `quad(origin, direction, a, b, c, d, limit?, twoSided?)` | distance, u, v |
| `box(origin, direction, frame, size, limit?)` | distance, position, normal on a turned box of a full size |
| `bounds(origin, direction, minimum, maximum, limit?)` | distance, position, normal on an axis-aligned box |
| `sphere(origin, direction, centre, radius, limit?)` | distance, position, normal |
| `plane(origin, direction, point, normal, limit?)` | distance, position; hits from either side |
| `nearest(triangles, origin, direction, limit?, twoSided?)` | the nearest `TriangleHit` |
| `all(triangles, origin, direction, limit?, twoSided?)` | a list of every `TriangleHit`, nearest first |

`triangles` is a tree from `math.mesh.buildTree`, or a mesh. A mesh tries every
triangle, which is cheaper for one question. Build a tree for many.

A `TriangleHit` is `{ Triangle, Distance, Position, A, B, C }`: the triangle's
number from 0 and the weights of the hit on its corners. Use the weights to
blend anything the corners carry, such as UVs.

### math.triangles

| Call | Returns |
| --- | --- |
| `closestTo(p, a, b, c)` | the closest point, its three weights, its squared distance from p |
| `barycentric(p, a, b, c)` | the weights of p moved straight onto the plane; negative outside |
| `evaluate(a, b, c, wa, wb, wc)` | the point those weights name |
| `normal(a, b, c)` | the unit normal, zero when there is no area |
| `area(a, b, c)` | the area |
| `nearest(rows, count, stride, x, y, z, reach)` | x, y, z and the value of the nearest point on [triangle rows](#triangle-rows) |
| `facing(mesh, streams, selected, values, ox, oy, oz, threshold)` | the triangles that lean toward (ox, oy, oz), as [triangle rows](#triangle-rows) |

### math.quads

Corners go round the quad: a is (u, v) = (0, 0), b (1, 0), c (1, 1), d (0, 1).

| Call | Returns |
| --- | --- |
| `closestTo(p, a, b, c, d)` | the closest point, its u and v, its squared distance from p |
| `evaluate(a, b, c, d, u, v)` | the point at u, v |
| `normal(a, b, c, d)` | the unit normal |
| `area(a, b, c, d)` | the area |

### math.segments, math.boxes, math.planes

| Call | Returns |
| --- | --- |
| `segments.closestTo(p, a, b)` | the closest point and how far along it is, 0 to 1 |
| `segments.closestBetween(a1, b1, a2, b2)` | the closest point on each segment, and how far along each |
| `boxes.closestTo(p, frame, size)` | the closest point, p itself when inside |
| `boxes.contains(p, frame, size)` | whether p is inside |
| `boxes.distance(p, frame, size)` | how far p is from the box, 0 inside |
| `boxes.bounds(frame, size)` | the two corners of the world-aligned box around a turned one |
| `planes.closestTo(p, point, normal)` | p moved onto the plane |
| `planes.distance(p, point, normal)` | signed distance, positive on the normal's side |

### math.mesh

These return a new mesh. Where a list of `Vector3` is expected, a buffer of
packed f32 x, y, z works too, and the mesh comes back as buffers.

| Call | Builds |
| --- | --- |
| `tube(path, radius, sides?, closed?)` | a circle swept along a path; sides default to 16 |
| `lathe(profile, sides?)` | a profile (X radius, Y height) turned about +Y |
| `cap(loop, dome?)` | a loop closed by a fan, its centre raised by `dome` |
| `stitch(a, b)` | a band between two loops |
| `merge(a, b)` | both meshes in one |
| `subdivide(mesh)` | every triangle split into four, flat |
| `mirror(mesh, axis?)` | the mesh and its reflection across `"X"`, `"Y"` or `"Z"` |
| `weld(mesh, tolerance?)` | vertices within `tolerance` (1e-4) become one |

And these ask about one:

| Call | Returns |
| --- | --- |
| `normals(mesh)` | one unit normal per vertex, larger faces weighing more |
| `scatter(mesh, count, seed?)` | points spread by area, the same for the same seed |
| `buildTree(mesh)` | a tree for `raycast.nearest`, `raycast.all` and `closestTo`; nil when refused |
| `treeTriangleCount(tree)` | how many triangles are in it |
| `closestTo(triangles, p, limit?)` | the closest surface point as a `TriangleHit`; `triangles` is a tree or a mesh |
| `isBufferCompatible(mesh)`, `validate(mesh)` | see [Meshes](#meshes) |

A tree is one buffer. It copies the corners, so build it again after they
move. You can store it or send it to a worker.

The functions that end in `Into` write to buffers you own, so a loop that runs
every frame allocates nothing. Each returns true, or false with nothing written
when a buffer is too short or an index is out of range. It also refuses work far
past any real mesh: a `cell` so small that the shapes touch millions of cubes, a
`limit` more than 65536 cells away, or a tube or lathe over 4194304 vertices.

| Call | Does |
| --- | --- |
| `skinInto(out, input, matrices, indices, weights, count)` | Linear blend skinning, up to 4 matrices per vertex. A zero weight skips its slot. Weights are not normalised |
| `normalsInto(out, positions, triangles, weld?, count)` | Area-weighted normals. `weld[v]` names the vertex whose normal `v` shares, so a seam gets one normal. An unused vertex gets (0, 0, 0) |
| `smoothInto(out, positions, offsets, neighbours, mask?, iterations, amount)` | Moves each vertex `amount * mask[v]` toward the mean of its neighbours, up to 256 times |
| `depthInto(out, positions, normals, triangles, triangleCount, vertexCount, starts, limit, cell, inset)` | Depth of the mesh under each vertex, along its inward normal |
| `bandsInto(indices, rings, sides, closed)` | The quads between rings of vertices |
| `tubeInto(positions, points, count, radius, taper, sides, closed)` | A tube; `taper` scales the radius at the last point |
| `latheInto(positions, profile, rows, sides, ox, oy, oz)` | A lathe about a vertical axis through (ox, oy, oz) |
| `capInto(positions, indices, points, count, height, rings, flip)` | A domed cap |
| `stitchInto(positions, a, aCount, b, bCount, count)` | Two loops resampled to `count` points and aligned |
| `mirrorInto(positions, indices, source, vertices, sourceIndices, indexCount)` | A mesh and its reflection across x = 0 |
| `subdivideInto(positions, indices, source, vertices, sourceIndices, indexCount)` | One level of splitting. Returns the vertex count |
| `mergeInto(positions, indices, a, aVertices, aIndices, aIndexCount, b, bVertices, bIndices, bIndexCount)` | Both meshes in one |

`out` can be the input for `skinInto` and `smoothInto`. The shape builders
(`tubeInto` to `mergeInto`) use f64 positions and place rings the way a plain
Luau loop does, bit for bit, so a script can keep such a loop as a fallback.
They do not place vertices where `tube`, `lathe` and `cap` do.

### math.streams

Arithmetic over packed f32 values and u32 indices. Each returns true, or false
with nothing written. `out` can be the input in all but `interleave`.

| Call | Does |
| --- | --- |
| `axpy(out, a, x, count)` | `out[i] += a * x[i]` over `count` values |
| `weightedAxpy(out, weights, x, count, stride)` | `out[v*stride+k] += weights[v] * x[v*stride+k]` over `count` vertices |
| `gather(out, input, indices, width)` | `out[i] = input[indices[i]]`, each element `width` 4-byte words |
| `scatter(out, input, indices, width)` | `out[indices[i]] = input[i]`; a later entry wins a shared slot |
| `interleave(out, to, input, from, components, count, indices?, indexOffset?, multiply?, divide?)` | Copies `components` values per row between two layouts, converting type |

`to` and `from` are `{ Offset, Stride, Type }` in bytes, with type `"u8"`,
`"u16"`, `"u32"` or `"f32"`. A value becomes `value * multiply / divide`. With
`indices`, row r comes from row `indices[indexOffset / 4 + r]`.

```luau
-- A blend shape at 40 percent, then new normals.
math.streams.axpy(positions, 0.4, smileDelta, vertexCount * 3)
math.mesh.normalsInto(normals, positions, triangles, weld, vertexCount)
mesh:SetGeometryFromBuffer(layout, vertices, indices)
```

### math.deform

The inner loops of a script's own cloth, soft tissue and soft bones. Your
script steps them. For the engine's own simulation use `SoftBody` and
`ClothLattice`.

| Call | Does |
| --- | --- |
| `solveLinks(positions, weights, links, count, iterations)` | XPBD distance links, in order, up to 1024 times |
| `shapeMatch(positions, pinned, offsets, members, rest, clusters, share)` | Pulls each cluster's free members toward its centre plus their rest offset |
| `dualQuaternionSkin(out, rest, bones, boneCount, offsets, influences, vertices, girth)` | Skins to a bone chain with stretch and girth |

### math.raster

`capsules(pixels, width, height, tile, mesh, streams, values, capsules, count, kinds, cell, channels?)`
paints capsules near a mesh's surface into one UDIM tile of RGBA8 pixels, such
as veins or wrinkles. It returns whether it wrote a texel, or nil when refused.

Plain mode writes red `128 + 127 * height`, green `255 * pigment`, blue
`128 + 127 * tint` and alpha `255 * value`. Channel mode reads a capsule's kind
as a channel, 0 to 3, and raises that channel to `255 * reach`.

### math.kinematics

Bone chains, root first. `locals[1]` is the root bone in `base`, and each later
one is in the bone before it.

| Call | Returns |
| --- | --- |
| `forward(base, locals)` | the world frame of every bone |
| `toLocal(base, worlds)` | the reverse |
| `twoBone(root, mid, tip, target, pole?)` | `{ Mid, Tip, Reached }`; the middle joint bends toward `pole` |
| `fabrik(joints, target, options?)` | `{ Joints, Error, Iterations }` |
| `ccd(base, locals, target, options?)` | `{ Locals, Error, Iterations }`; turns local rotations only, so bone twist is kept |
| `aim(worlds, joints)` | world frames moved onto solved joints, each turned the least way |

Options are `{ Iterations, Tolerance, Pole, MaxBend }`. `MaxBend` is a list of
radians per joint; a negative entry has no limit. The type check catches a
misspelt option.

## Buffer layouts

Packed, little-endian, with no gaps. A buffer can be longer than the call
needs; the extra bytes are left alone.

| Buffer | Element |
| --- | --- |
| positions and normals of `skinInto`, `normalsInto`, `smoothInto`, `depthInto` | 3 f32 per vertex |
| positions of the shape builders and of `math.deform` | 3 f64 per vertex |
| `profile` of `latheInto` | 2 f64 per row: radius, height |
| indices, `triangles`, `weld`, `offsets`, `neighbours`, `members` | u32 |
| `matrices` | 12 f32 each, 3x4 row-major (`m0 m1 m2 t` per row) |
| `indices` and `weights` of `skinInto` | 4 u16 and 4 f32 per vertex |
| `mask`, and `weights` of `weightedAxpy` | 1 f32 per vertex |
| `starts` and `out` of `depthInto` | 1 f32 per vertex |
| `weights` of `solveLinks` | 1 f64 inverse mass per particle; 0 is pinned |
| `links` | 32 bytes: u32 a, u32 b, f64 rest, f64 compliance, f64 squash compliance, both already divided by the substep squared |
| `pinned` | 1 u8 per particle |
| `rest` of `shapeMatch` | 3 f64 per member, from the cluster's rest centre |
| `bones` | 16 f64: head, unit direction, length, stretch, dual quaternion w x y z then dw dx dy dz |
| `influences` | 12 bytes: u32 bone, f64 weight |
| `capsules` | 9 f32: a, b, radius, strength, kind |
| `kinds` | 3 f64 per kind from 0: height, pigment, tint |
| `values` of `capsules` | 1 f32 per vertex |

`offsets` holds one more entry than there are rows. Row v owns the entries from
`offsets[v]` up to `offsets[v + 1]`.

Sizes to allocate for the shape builders, in vertices and in indices. `bands`
is `6 * sides * (rings - 1)`, or `6 * sides * rings` when closed.

| Call | Positions | Indices |
| --- | --- | --- |
| `tubeInto` | `count * sides` | `bands` from `bandsInto` |
| `latheInto` | `rows * sides` | `bands` from `bandsInto` |
| `capInto` | `rings * count + 1` | `6 * count * (rings - 1) + 3 * count` |
| `stitchInto` | `2 * count` | `bandsInto(indices, 2, count, false)` |
| `mirrorInto` | `2 * vertices` | `2 * indexCount` |
| `mergeInto` | `aVertices + bVertices` | `aIndexCount + bIndexCount` |
| `subdivideInto` | `vertices + indexCount` | `4 * indexCount` |

### Triangle rows

`triangles.facing` returns rows of 11 f64: corners a, b, c, the value of
corner a, and the area. `triangles.nearest` reads rows of `stride` f64, at
least 10, with the value at index 9. It skips a row whose first corner is
`reach` farther than the best so far, so every triangle must fit within `reach`
of its first corner. Ties keep the earlier row.

`facing` reads a mesh that is one buffer. `streams` names the byte offset of
each part: `Positions` (3 f32), `Triangles` (3 u32), `Groups` (1 u8 per vertex),
and `TriangleCount`. `selected` is one u8 per group and `values` one f64 per
vertex. A triangle is kept when the cosine between its normal and (ox, oy, oz)
is over `threshold`.

`raster.capsules` reads its mesh the same way: `Triangles` (3 u32 corner
numbers), `TriangleCount`, `CornerVertex` (u32), `CornerUV` (2 f32) and
`Positions` (3 f32).

## Cost

The `bench` build on a desktop, for 25,600 vertices in one call:

| Call | Time |
| --- | --- |
| `streams.axpy` over 76,800 values | 0.004 ms |
| `streams.weightedAxpy` | 0.02 ms |
| `streams.gather`, `streams.scatter` | 0.04 ms |
| `mesh.smoothInto`, one iteration | 0.14 ms |
| `mesh.normalsInto` | 0.23 ms |
| `mesh.skinInto`, 4 matrices | 0.27 ms |

A call from Luau costs about 30 ns plus its work, for single values and for
buffers. The functions that take buffers allocate nothing but the result they
return. Lists are copied on the way in and out, so for more than a few hundred
vertices, or for work done every frame, use buffers.

Measure with `engine.core.bench.math` and `engine.scriptluau.bench.bindings`.

## Moving from the old globals

`Triangle`, `MeshKernels`, `GeometryKernels`, `DeformKernels`, `RasterKernels`,
`GeometryService` and `KinematicsService` are gone. The answers are the same
unless the last column says otherwise. The services took a colon; `math` takes
a dot.

| Old | New | Changed |
| --- | --- | --- |
| `Triangle.Closest` | `math.triangles.closestTo` | |
| `Triangle.ClosestBarycentric` | `math.triangles.closestTo` | the weights are results 2 to 4 |
| `Triangle.Evaluate` | `math.triangles.evaluate` | |
| `Triangle.Normal`, `Triangle.Area` | `math.triangles.normal`, `area` | |
| `Triangle.Raycast` | `math.raycast.triangle` | |
| `Triangle.BuildTree(positions, triangles, count)` | `math.mesh.buildTree({ Positions = positions, Indices = triangles })` | takes a mesh; give `IndexCount = count * 3` when the buffer is longer |
| `Triangle.CastTree` | `math.raycast.nearest` | |
| `Triangle.CastTreeAll` | `math.raycast.all` | |
| `Triangle.NearestInTree` | `math.mesh.closestTo` | |
| `Triangle.TreeTriangleCount` | `math.mesh.treeTriangleCount` | |
| `MeshKernels.Axpy`, `WeightedAxpy`, `Gather`, `Scatter` | `math.streams.axpy`, `weightedAxpy`, `gather`, `scatter` | |
| `MeshKernels.Interleave` | `math.streams.interleave` | `{ Offset, Stride, Type }` |
| `MeshKernels.Transform` | `math.mesh.skinInto` | |
| `MeshKernels.Normals` | `math.mesh.normalsInto` | |
| `MeshKernels.Laplacian(out, positions, adjacency, mask, ...)` | `math.mesh.smoothInto(out, positions, offsets, neighbours, mask, ...)` | the adjacency pair is two arguments |
| `MeshKernels.InnerDepth` | `math.mesh.depthInto` | |
| `GeometryKernels.Tube`, `Lathe`, `Cap`, `Stitch`, `Mirror`, `Merge`, `Subdivide`, `Bands` | `math.mesh.tubeInto`, `latheInto`, `capInto`, `stitchInto`, `mirrorInto`, `mergeInto`, `subdivideInto`, `bandsInto` | |
| `GeometryKernels.NearestOnTriangles` | `math.triangles.nearest` | |
| `GeometryKernels.FacingTriangles` | `math.triangles.facing` | `{ Positions, Triangles, TriangleCount, Groups }` |
| `DeformKernels.SolveLinks`, `ShapeMatch`, `DualQuaternionSkin` | `math.deform.solveLinks`, `shapeMatch`, `dualQuaternionSkin` | |
| `RasterKernels.Capsules` | `math.raster.capsules` | `{ Triangles, TriangleCount, CornerVertex, CornerUV, Positions }` |
| `GeometryService:Tube`, `Lathe`, `Cap`, `Stitch`, `Merge`, `Subdivide`, `Mirror`, `Weld`, `Scatter` | `math.mesh.tube`, `lathe`, `cap`, `stitch`, `merge`, `subdivide`, `mirror`, `weld`, `scatter` | |
| `GeometryService:ApplyTo(mesh, editableMesh)` | `editableMesh:SetGeometryFromMesh(mesh)` | |
| `KinematicsService:Forward`, `ToLocal`, `TwoBone`, `Fabrik`, `Ccd`, `Aim` | `math.kinematics.forward`, `toLocal`, `twoBone`, `fabrik`, `ccd`, `aim` | an unknown option is a type error, not a raise |

A plugin that must run on both an older and this engine can pick once:

```luau
local axpy = if (math :: any).streams then (math :: any).streams.axpy else (MeshKernels :: any).Axpy
```
