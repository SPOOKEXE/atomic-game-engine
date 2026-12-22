# One home per mesh, math and material function

Where every script global, service and C++ helper for geometry, meshes, skinning, deformation, detail levels and materials lives, what moves, and in which order. ROADMAP v0.27, ENGINE. Pre-1.0: a moved name is deleted, never aliased.

## 1. The rule for the next function

Ask these in order. The first yes decides.

1. Does it own world state, a device or a job queue? It is a **service** (`ContentService`, `InputService`).
2. Does it read or write one instance's data? It is a **method on that instance** (`EditableMesh:SetGeometryFromMesh`, `MeshPart:RaycastMesh`).
3. Does it compute an answer from its arguments alone, about numbers, points, shapes or packed mesh streams? It is in **`math`**, in the group named after what it is about. C++ home: `engine/core/math/`, L1.
4. Does it turn a file format into values or back? It is a **format global** (`Png`, `Gltf`). C++ home: the codec's own module.
5. Does it open, step or solve a simulation? C++ `physics` or `deform`, reached through instances.

Two more rules keep C++ tidy:

- A function that takes spans and values only may not live above L1 unless it needs a type from the higher module.
- A second copy is allowed only when it is measurably faster or has to return different bytes. Section 6 lists every one that is allowed and why.

## 2. What exists and where it goes

### Script surface

| Today | Problem | Target |
|---|---|---|
| `Triangle` global | One noun holding triangle helpers, ray casts and a tree | `math.triangles`, `math.raycast`, `math.mesh.buildTree` |
| `GeometryKernels` global | Same shapes as `GeometryService` under another name; also holds two triangle queries | `math.mesh.*Into`, `math.triangles.nearest`, `math.triangles.facing` |
| `MeshKernels` global | Half is generic stream arithmetic, half is mesh work | `math.streams`, `math.mesh` |
| `DeformKernels` global | Pure functions in a second place | `math.deform` |
| `RasterKernels` global | Pure function in a third place | `math.raster` |
| `GeometryService` | No state, so not a service | `math.mesh`; `ApplyTo` becomes `EditableMesh:SetGeometryFromMesh` |
| `KinematicsService` | No state, so not a service | `math.kinematics` |
| `GltfService` | No state; `Png`, the same job, is a global | `Gltf` global |
| `Png` global | Correct | stays |
| `Spline` datatype | Correct: a value with methods | stays |
| `ContentService` | Holds jobs and the catalogue | stays |
| `MeshTracker:RaycastMesh`, `GetVertexPosition(s)`, `GetTriangleVertices` | Answer about the mesh, not about a tracker | methods on `MeshPart` |
| `MeshTracker:Track*` | Correct | stays |
| `EditableMesh` | Correct: the owned mesh and its edits | stays, gains `SetGeometryFromMesh` |
| PBR maps and factors as `MeshPart` properties | A second place to author what a material holds | `Material` only; a part names a shared one through `MaterialInstance` |

### C++

| Today | Problem | Target |
|---|---|---|
| `core/Geometry` (`core::geometry`) | Triangles, rays and a tree in one file | `core/math/{Triangles,Raycast,TriangleTree}` |
| `core/MeshOps` (`core::mesh_ops`) | Named after nothing | `core/math/Mesh` (`core::math::mesh`) |
| `core/Kinematics` (`core::kinematics`) | Right layer, wrong folder | `core/math/Kinematics` (`core::math::kinematics`) |
| `core/Raster` (`core::raster`) | Right layer, wrong folder | `core/math/Raster` (`core::math::raster`) |
| `script/{Geometry,Kinematics,RasterKernels}.hpp` | Alias headers | deleted |
| `script/GeometryKernels`, `MeshKernels`, `DeformKernels` | Pure functions at L9 | `core/math/{MeshBuffers,Streams,Deform}` |
| `spatial/src/RayBox.hpp`, `spatial::RaycastBox` | The reciprocal slab test, private, and copied into five files | `core/math/Raycast` |
| `collision::Triangle`, `collision::ClosestPointOnTriangle` | A shape type in a module that stores meshes | `core/math/{Shapes,Triangles}` |
| `scene/deform/MeshTracker.hpp` posed mesh queries | Pose, ray and closest-point queries on any posed mesh, filed under one consumer | `scene/meshes/PosedMesh.hpp` |
| `scene/characters/Skinning.hpp` | Skinning is used by soft bodies, trackers and props | `scene/meshes/Skinning.hpp` |
| `scene/{LevelOfDetail,InheritedLod}.hpp` | One subject, two loose headers | `scene/lod/` |
| `scene/SurfaceAppearance.hpp`, `scene/content/{Materials,MaterialLayers,MaterialGraphs,MaterialLayout,SurfaceTable}.hpp`, `MaterialRef` in `Components.hpp` | Material state in three places | `scene/materials/` |
| `scene/deform/`, `deform` module | Looks like a duplicate, is not: components and the CPU reference, then the simulation at L9 | stay |
| `bake`, `assets/MeshDecimate` | Offline work over asset formats | stay |
| `procedural/Geometry.hpp` | Region content, not geometry helpers | stays |

## 3. The math library

C++: `engine/core/math/`, namespace `engine::core::math`, one header and one namespace per group.

| Header | Namespace | Holds |
|---|---|---|
| `Shapes.hpp` | `math` | `Triangle`, `Quad`, `Segment`, `Plane`, `Sphere`, `OrientedBox`, `Barycentric`: plain `float` values, fixed layout, checked by `static_assert` |
| `Raycast.hpp` | `math::raycast` | ray against box, oriented box, sphere, plane, triangle and quad; inline, for the physics and spatial loops |
| `Triangles.hpp`, `Quads.hpp`, `Segments.hpp`, `Boxes.hpp`, `Planes.hpp` | same names | closest point, area, normal, containment |
| `TriangleTree.hpp` | `math::tree` | the packed tree: build, nearest hit, all hits, closest point |
| `MeshView.hpp` | `math` | non-owning view over packed vertex and index bytes, `Validate` (says why) and `IsBufferCompatible` (yes or no) |
| `Mesh.hpp` | `math::mesh` | the owning `Mesh` and the operations that return one |
| `MeshBuffers.hpp` | `math::mesh` | the same shapes written into the caller's `f64` buffers, names ending in `Into` |
| `Streams.hpp` | `math::streams` | axpy, gather, scatter, interleave |
| `Deform.hpp`, `Raster.hpp`, `Kinematics.hpp` | same names | constraint solve and skinning, capsule splats, joint chains |

Scripts see the same groups in both languages under one lower-case `math` global. In Luau that is the built-in table with the groups added before the sandbox freezes it. In JavaScript it is a new frozen global next to the untouched `Math`. Functions are lower camel case, record fields are Pascal case like every engine datatype.

## 4. Who owns a material

Four owners, one direction, each fed by the one before.

1. **Asset**: `assets/Material.hpp`, the `.amat` file. The published set of maps and factors. Nothing at run time writes it.
2. **Authoring**: a `Material` instance. One that many parts share sits in `ReplicatedStorage`; one for a single part can be its child. There is no `MaterialService`. Every map (colour, normal, occlusion, roughness, metalness, emissive, height, specular, transmission, thickness), every packed channel choice and every factor is a property here and nowhere else.
3. **Choice**: `MaterialInstance` on the part (`MaterialBinding`). Which `Material`, nothing about it. A part that names none wears its `Material` child, else the default.
4. **Resolved row**: `SurfaceAppearance`. Resolution writes its maps, channels, factors and shader from the three above. The part writes only what is its own: `SurfaceColor`, `AlphaMode`, `AlphaCutoff`, `EmissiveTint`, `EmissiveStrength`, `ResampleMode`, and its shader overrides `MaterialTexture0`, `MaterialTexture1` and `MaterialParameters`. The renderer reads this and only this. What resolution writes is never saved or sent. A host that draws resolves once a frame; an export, a capture or a surface read works out one part with `ResolvedAppearance` and writes nothing.

An own map on the `Material` wins, else the asset's. An own factor that differs from the default wins, else the asset's. An empty `ColorMap` in both leaves the mesh's own textures.

So `MeshPart` keeps `Color`, `Material` (the physics surface), `Transparency` and the per-part values above, and loses `TextureID` (`ColorMap` on a `Material`), the other maps, `Packed*Channel`, `SpecularFactor`, `TransmissionFactor`, `IndexOfRefraction` and `Thickness`. `ClothLattice` loses its maps the same way. All of the C++ lives in `scene/materials/`. The graphics state (pipelines, descriptor rows) stays in `render`.

## 5. Steps

Each leaves the tree building and is one or two commits.

- [x] 1. `core/math/` with shape types, `MeshView`, the moved `Geometry`, `MeshOps`, `Kinematics`, `Raster` and the three script kernel files. One header batch, because every module rebuilds.
- [x] 2. Replace private copies in `spatial`, `collision`, `physics`, `deform`, `bake`, `scene`, `render`, script and studio.
- [x] 3. Script `math.*` in both languages, declarations, every caller ported, the seven old names removed. `docs/engine/MATH.md` is the reference and has the migration table.
- [x] 4. `EditableMesh:SetGeometryFromMesh` replaces `GeometryService:ApplyTo`.
- [x] 5. `GltfService` becomes the `Gltf` global.
- [x] 6. `scene/lod/`, `scene/meshes/Skinning.hpp`, `scene/materials/`: header moves only, with their sources and tests, and `MaterialRef` in a header of its own.
- [x] 7. Split `scene/meshes/PosedMesh.hpp` out of `MeshTracker`; move the mesh queries onto `MeshPart`.
- [x] 8. Move PBR maps and factors from `MeshPart` to `Material`. Changes the world format, the properties panel, the importers and every demo that sets a map. Last, alone, and the only large step.

## 6. Copies that stay

| Code | Why it is not the library's |
|---|---|
| `physics` GJK and EPA closest features | Work against the origin and return simplex weights |
| `physics` cylinder, capsule and hull rays | Simulation shapes with their own frames, one caller each |
| `deform` `Enter` and `EnterSphere` in the collider segment tests | Divide where the library multiplies by a reciprocal, and answer -1 for a segment that starts inside |
| `physics` `SolveKernel` | Batched contact solve, not geometry |
| `math::mesh` triangle march inside `Depth`, and `nearest` over `f64` triangle rows | `f64` in the Luau fallback's order, because the bytes have to agree |
| `render/raytrace/Bvh` | glm mirror of the shader, has to match GLSL term for term |
| `math::mesh::TubeInto` and its group next to `math::mesh::Tube` | `f64`, byte for byte the same as the Luau loops plugins fall back to; the value forms are `f32` and place rings differently |
| Four trees: packed `math::tree`, `collision::TriangleMesh`, `spatial::DynamicBvh`, `render/raytrace/Bvh` | A byte blob scripts can store, a baked collision asset, a moving broadphase, a GPU upload |
| client `tests/ImageChecks.hpp` | Pixel comparisons for tests, 2D |
