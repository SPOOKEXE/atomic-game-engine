# Plugin engine instances

Built-in engine instances for what the character creator plugin computes through native kernels, so a game gets the same behaviour from properties instead of a script loop. ROADMAP v0.26.3, "PLUGIN ENGINE INSTANCES". Each item below is planned here before it is built, and marked done here as it lands.

The kernels stay. An instance is the per-item engine feature; the kernels are what a script uses when it owns the loop (the plugin's own character build does, and keeps a Luau path for Lune).

## 1. In-place soft bodies

A `SoftBody` today draws its own copy of its Mesh and hides the Mesh. That loses everything the Mesh draws with beyond positions, normals, UVs and colour: custom materials, extra vertex streams, UDIM tile textures. A character body needs all of those.

- `SoftBody.DeformInPlace` (bool). The body writes into its Mesh's own EditableMesh instead of drawing a copy, and never hides the Mesh. PreviewMode `Rest` writes the rest shape back; `Deformed` and `Both` write the deformed shape.
- The Mesh's rest shape (local positions, centre, scale) is captured when the body builds. Every step poses that captured shape with the Mesh's current transform and bones, so writing the Mesh never feeds back into the targets.
- On a skinned Mesh the write is a rest-space offset: each vertex's world displacement is taken back through the inverse of its blended skin matrix (linear blend skinning's own matrix), so GPU skinning still poses it.
- `SoftBody.KeepVolume` (bool, default true). False drops the centre tetrahedra: an open mesh (a garment) or a whole body, where one centre is wrong.
- Removing the body, disabling it or turning DeformInPlace off writes the captured rest shape back.
- Only a presenting side writes, as now.
- `MeshSoftBody`, parented under any part (MeshPart, SkinnedMeshPart, plain Part, studio primitives), makes that part soft with Stiffness, Rigidity (bending), Recovery (the memory foam pull back to shape), Pressure, Damping, collision and tearing. A parent drawing an EditableMesh is deformed in place; any other mesh, built-in primitives and the default cube included, is drawn as a copy split Resolution times in the parent's look, the parent hidden for this viewer only, so nothing authored changes.

Tests: a skinned mesh in place keeps its EditableMesh streams and tiles; a pressed part dents it in its own mesh; a bone moving carries the deformed shape; removing the body restores the rest positions byte for byte.

## 2. Mesh cloth

A `ClothLattice` is a grid. Garments are arbitrary meshes.

- `MeshCloth`, parented under any part: that part's mesh as cloth, welded by position like a soft body, links along edges (Elasticity) and across triangle pairs (Rigidity), no volume, Gravity, Wind and WindDrag, self collision, tearing that drops faces.
- `ClothPin` children: spheres in the part's frame; the vertices inside follow the part (its transform, pose and skinning) at the pin's Strength. Runtime grabs through `PinVertex` and `PlaceVertex`.
- Drawn in place on an EditableMesh (a garment keeps its fabric material), otherwise as a split copy in the part's look, like `MeshSoftBody`.
- `MeshCloth.Body`: a part whose posed, skinned mesh surface the cloth stays outside of by Thickness, with Friction, checked after every substep through `MeshTracker`'s posed-surface tree (`ClosestOnMeshMany`): the body under a garment.

## 3. Soft tissue

- `SoftTissue` on a part (a skinned body most often): the surface follows the part's pose by Recovery; `SoftTissueRegion` children (a sphere in the part's frame) loosen it by Softness, fading to the edge, and make the region a lump that keeps its own shape by Jiggle: translational shape matching in `ParticleSystem` clusters, the shape taken from the posed rest each step so it turns with the bones.
- Deforms an EditableMesh in place; any other mesh as a copy in the part's look.

## 4. Soft bones

- `SpringBoneController` beside the IK controllers: the bone chain its RootBone and ChainLength name swings after its animated pose, with Gravity, Stiffness back to the pose, Damping, an AngleLimit per joint and a blend Weight. It remembers the animated pose it started from, so a bone nothing animates does not drift.
- `SkinMesh` names a MeshPart drawing an EditableMesh whose Joints are the chain's bone slots. Each step rewrites its positions by dual-quaternion skinning (Kavan et al. 2007) from the shape captured when it was set, fitted by that rest box, so a folded soft part keeps its volume instead of pinching; clearing it, disabling or destroying the controller writes the rest shape back.

## 5. Skin detail painting

- The ImageGraph node `image.mesh_capsules` rasterises capsules (a, b, radius, strength, kind) placed on an editable mesh's surface into one UDIM tile with the same bytes as `RasterKernels.Capsules` (the algorithm now lives in `core::raster`, shared by both), so a skin bake graph paints veins and wrinkles without a script. Properties: `width`, `height`, `mesh`, `tile`, `value_attribute` (-1 for none), `capsules`, `kinds`, `cell`, `channels`.

## 6. Display geometry

- `EditableMesh:SetGeometryFromFields(layout, fields, indices, ...sources)`: `SetGeometryFromBuffer`'s layout record, with the vertex buffer packed in C++ from fields read out of the trailing source buffers (typed, strided, row-indexed, scaled), so a script hands its separate streams or blob sections over in one call instead of interleaving them itself.

## 7. Mesh raycasts and surface points

- `MeshTracker` keeps a triangle tree of each mesh's posed surface, per world and mesh, and `RaycastMesh`, `TrackClosest` and every nearest-point query go through it. Each query still poses the mesh; the tree is rebuilt only when the posed positions or the triangles hash differently, so a still mesh (or several queries in one frame) shares one tree and scripts stop building and holding `Triangle` trees of their own.

## 8. Geometry nodes

- `NodeGraph` registries gain `AddGeometryNodes()`: built-in `geometry.tube`, `lathe`, `cap`, `stitch`, `merge`, `subdivide`, `mirror` and `weld` nodes over `GeometryService`, so a geometry graph runs as a built-in graph in either language.
- Service methods carry a `ReadsOnly` flag, set on every `GeometryService` method but `ApplyTo` and on all of `KinematicsService`, so pure nodes and `World:ForEachParallel` bodies may call them.

## 9. Codecs

- `EditableImage:ToEncodedBuffer("png")` writes its pixels as PNG; `FromEncodedBuffer(bytes, "png" | "jpeg")` already reads them.
- `EditableMesh:ToGltf()` writes a one-mesh `.glb` (positions, normals, UVs, triangles); `FromGltf(bytes, mesh?)` reads one mesh of a `.glb` back in.

## Status

- [x] 1. In-place soft bodies: `SoftBody.DeformInPlace` and `KeepVolume`, `scene::EditableMeshFit`, `MeshTracker` rest poses, and `MeshSoftBody` for any part
- [x] 2. Mesh cloth: `MeshCloth`, `ClothPin` and `MeshCloth.Body` surface contact
- [x] 3. Soft tissue: `SoftTissue` and `SoftTissueRegion`, `ParticleSystem` clusters
- [x] 4. Soft bones: `SpringBoneController` with dual-quaternion `SkinMesh` skinning
- [x] 5. Skin detail painting: the `image.mesh_capsules` ImageGraph node
- [x] 6. Display geometry: `EditableMesh:SetGeometryFromFields`
- [x] 7. Mesh raycasts and surface points: `MeshTracker`'s posed-surface tree
- [x] 8. Geometry nodes: `Registry:AddGeometryNodes()`, read-only service methods
- [x] 9. Codecs: `EditableImage:ToEncodedBuffer`, `EditableMesh:ToGltf` and `FromGltf`

## Plugin to studio native checklist

The original request, item by item, with where each one landed. "Plugin" names what the character creator plugin now calls; items the plugin never computed are engine features with nothing to port.

- [x] Cloth lattices: `ClothLattice`, `ClothGroup` (shared settings), `ClothSeam` (joins one lattice's edge to another's), `ClothAnchor` (holds a row, column, edge or region to a target), `ClothPin` (holds a garment's vertices to its part), Elasticity and Rigidity. Plugin: cloth links step through `DeformKernels.SolveLinks`, garments shown on `MeshCloth`.
- [x] Soft bodies: `SoftBody` with soft and crease layers and Rest/Deformed/Both preview, `MeshSoftBody` for any part, `SoftTissue`. Plugin: shown bodies jiggle on `SoftTissue`, shape matching through `DeformKernels.ShapeMatch`.
- [x] Demos: Cloth (lattices, seams, mesh cloth, the stress bench, twisting and tearing) and SoftBodies (soft bodies, mesh soft bodies, soft tissue, spring bones, IK, splines, mesh trackers and a skeletal clip), each with a camera, loaded and stepped in `examples/tests/e2e/DeformDemos.cpp`. The plugin keeps only the character creator.
- [x] MeshTracker: `MeshTracker`, `TrackedVertex`, `TrackedTriangle` (Position, Normal, Color, UV, Metalness, Roughness, Transparency, Valid), `MeshAlive`, `TrackNormals`, `TrackColors`.
- [x] Raycast: `MeshTracker:RaycastMesh`, `Triangle.Raycast`, `CastTree`, `CastTreeAll`. Plugin: `body/Raycast.luau` casts through `Triangle.CastTree`.
- [x] SurfacePoint: `TrackedTriangle` (triangle, weights, normal offset), `TrackClosest`, `ClosestOnMeshMany`. Plugin: `body/SurfacePoint.luau` finds points through the native triangle tree.
- [x] Triangle: `Closest`, `ClosestBarycentric`, `Evaluate`, `Normal`, `Area`, trees. The plugin keeps its Luau `Triangle` for Lune.
- [x] Splines: the `Spline` value type (sampling, arc length, frames, closest parameter).
- [x] IK/FK: `KinematicsService` (`TwoBone`, `Fabrik`, `Ccd`, `Forward`, `Aim`, `ToLocal`).
- [x] Bone graphs: `IKHierarchyBoneController`, `IKCustomBoneController`, AutoTick or `Solve`, `BoneInterpolations`; `SpringBoneController`. Plugin: soft bones on `SpringBoneController`.
- [x] PNG: `Png.Encode`, `Decode`, `FromArray`, `FromArray2D`, `ToArray`, `ToArray2D`, `EditableImage:ToEncodedBuffer`. Plugin: `export/Png.luau`.
- [x] glTF: `GltfService` (`Encode`, `Decode`, `ReadDocument`, `ReadAccessor`), `EditableMesh:ToGltf`, `FromGltf`. Plugin: `export/Gltf.luau`.
- [x] Geometry nodes: `Registry:AddGeometryNodes()`, `GeometryKernels`, tracked surface points that follow a deforming mesh. Plugin: tube, lathe, cap, stitch, mirror, merge and subdivide through `GeometryKernels`.
