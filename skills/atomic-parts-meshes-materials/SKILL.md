---
name: atomic-parts-meshes-materials
description: Parts, models, meshes and surfaces in the Atomic engine - shapes, pivots, EditableMesh and EditableImage, glTF and PNG, Material maps, layers, graphs, shaders, decals, surface masks. Use when building or dressing geometry.
---

# Parts, meshes and materials

Components and the class tree are in `mono.engine/scene`, the renderer's shaders in
`mono.engine/resources`. A part is geometry. A `Material` instance is its surface.

## Capabilities

### Parts and models

| You want | Use | Facts |
|---|---|---|
| A simple solid | `Part` with `Shape` | `Enum.PartType`: `Block`, `Ball`, `Cylinder`, `Wedge`, `CornerWedge`. Lengths are metres. |
| A character start | `SpawnLocation` | A `Part` with `Enabled`, `Neutral`, `TeamColor`, `Forced`. |
| A mesh in the world | `MeshPart` with `MeshId` | Built in: `engine.Cube`, `engine.Sphere`, `engine.Cylinder`, `engine.Wedge`, `engine.CornerWedge`, `engine.Plane`. |
| Move anything with a place | `PVInstance` (base of `BasePart` and `Model`) | `CFrame`, `PivotOffset`, `GetPivot`, `PivotTo`. `workspace:BulkPivotTo` and `BulkMoveTo` move many at once. |
| Group things | `Model` | Also holds LOD settings. `WorldRoot` is the abstract base of `Workspace` and `WorldModel`. |
| One look, or a mix, at thousands of places | `InstanceGroup` with `InstanceMesh` children | `SetFrames`, or `SetPoints` with a buffer. A few draws for up to 1,048,576 points on the GPU, each lit, shadowed and picking its LOD as a part does. No collision. See [InstanceGroup.md](../../mono.engine/scene/docs/InstanceGroup.md). |
| A small world inside the interface | `WorldModel` in a `ViewportFrame` | With `PhysicsEnabled` on the frame it simulates apart from `Workspace`. Decals are left out. |
| A point on a part | `Attachment` | `CFrame` is local, `WorldCFrame` is resolved once a frame. |
| Looks common to all parts | `BasePart` | `Color`, `Transparency`, `AlphaMode`, `AlphaCutoff`, `EmissiveTint`, `EmissiveStrength`, `CastShadow`, `ResampleMode` (`Pixelated`). |

### Meshes and pictures made in code

| You want | Use | Facts |
|---|---|---|
| Build a mesh | `EditableMesh`: `AddVertex`, `AddTriangle` | Show it with `part.MeshId = mesh.ContentId`. |
| Replace it in one step | `SetGeometry`, `SetGeometryFromBuffer` | The buffer form takes a layout table. Limits: 4,194,304 vertices, 16,777,216 indices. |
| Deform it cheaply | `SetVertexStreamFromBuffer`, `RecalculateNormals` | Position, normal, UV and attribute writes patch the GPU copy. |
| Skin, morphs, extra data | `SetVertexSkin`, `SetBones`, `SetMorphTarget`, `SetVertexAttribute` | Four attribute channels of four floats. Animation is `atomic-characters-animation`. |
| Ask a mesh | `RaycastMesh`, `GetSurfaceAt`, `GetVolume`, `TrackSurface` | |
| Paint a picture | `EditableImage`: `Resize`, `DrawRectangle`, `DrawCircle`, `DrawLine`, `FromBuffer` | 256x256 at first, at most 4096 a side, RGBA8. Use `ContentId` as any map. `ColorSpace` is linear or sRGB. |
| Import an encoded picture | `FromEncodedBuffer`, `FromBase64` | PNG, JPEG or raw, at most 1920x1080. |
| PNG bytes | `Png.Encode`, `Decode`, `FromArray`, `ToArray`, `FromArray2D`, `ToArray2D` | Failure returns nil and a reason. |
| glTF at run time | `Gltf.Encode`, `Decode`, `ReadDocument`, `ReadAccessor`; `EditableMesh:ToGltf`, `FromGltf` | Binary `.glb` only. Indices count from 0. |
| Ask about content | `ContentService`: `GetMeshes`, `GetPublishedMeshes`, `GetMeshSize`, `GetMeshTextures`, `GetTextures`, `GetTriangleCount`, `ReadMesh` | `ReadMesh` gives buffers that feed `SetGeometryFromBuffer`. On a server these answer nothing. |

### Surfaces

| You want | Use | Facts |
|---|---|---|
| Wear a material | `Material` as a child, or `part.MaterialInstance` | One kept in `ReplicatedStorage` can dress thousands of parts. |
| PBR maps | `ColorMap`, `NormalMap`, `RoughnessMap`, `MetalnessMap`, `OcclusionMap`, `HeightMap`, `EmissiveMap` | Or one `PackedPbrMap` with `Packed...Channel` numbers. |
| A cooked material | `Material.MaterialId` = a `.amat` name | Properties set on the instance win over the asset. |
| Glass, subsurface, glitter | `TransmissionFactor`, `IndexOfRefraction`, `Thickness`, `ScatterMap`, `Scattering`, `Sparkle` | |
| A whole-view effect look | `Material.Effect` | `Enum.SurfaceEffect`: `NightVision`, `Thermal`, `Cctv`, `Swirl`. |
| A built-in shader look | `Material.Shader` = `engine.<Name>` | No instance needed. Set values with `SetMaterialParameter`. List below. |
| Your own shader | `ShaderScript` (GLSL), named in `Material.Shader` | `Surface(SurfaceInput i, inout SurfaceOutput o)`, `#pragma parameter`, `#pragma texture`. Read `CompileError`. |
| A shader without GLSL | `MaterialGraph.Source` | Text or the Studio canvas. 4 keywords, 2 textures, 512 nodes. Keywords select shaders, parameters do not. |
| Grime, wetness, stripes over a material | `MaterialLayer` inside the part, naming a `ShaderModule` | `Order`, `Opacity`, `Blend` (`Over`, `Multiply`, `Add`, `Screen`, `Height`), `Mask`, `Channels`. 8 live, lower ones are baked. |
| A picture on one face | `Decal`; `Texture` tiles it (`StudsPerTileU`, `OffsetStudsU`) | Both are a `FaceInstance` with `Face`, `Color3`, `Transparency`, `ZIndex`. |
| Marks that wrap any shape | `ProjectedDecal` | `Size` box, `Stamp`, `Clear`, `MaxStamps` 64, 1024 a world. |
| Soil, snow or leaves over ground and rock together | `ProjectedDecal` with `TileSize` (m) and `HeightMix` 1 | Repeats unstretched on every side and thins out clod by clod, by the alpha of `ColorMap`. Spares plant leaves. Demo library `GroundCover`. |
| Paint an area of a surface | `MaskService`: `Paint`, `PaintStroke`, `Fill`, `Erase`, `Sample`, `GetArea` | Server paints. 0.5 m cells (`MaskCellSize`). |
| Points over painted areas | `MaskService:Scatter`, `ScatterBuffer` | Same seed, same points on every machine. |
| A picture laid over a mesh's UVs | Image graph nodes `image.mesh_map`, `image.project` | `planar`, `box`, `cylinder`, `sphere`, `camera`. |
| Block-game texture packs | `contentimport --resource-pack PACK` | LabPBR maps become `.amat` materials such as `packs/mosque/stone.amat`. |
| Texture memory | client `--texture-streaming-mib` (384), `--texture-anisotropy` (4) | Mips stream by distance. `image.reduce` makes correct mips for normal, roughness, cutout. |

Built-in looks, each taking `size` (metres, about the radius): `Outline`, `Burn`, `Tree`, `Grass`,
`Rock`, `Icicles`, `Cloud`, `Droplets`, `LiquidLevel`, `Blob`, `Bubblegum`, `Sunrise`, `Pearl`,
`Spectrum`, `KismetX`, `KismetY`, `Wireframe`, `Hologram`, `NeonGrid`, `NeonOutline`, `Charge`,
`Smoke2D`, `Smoke3D`, `Fireflies`, `Shimmer`, `Rain`, `SurfaceScatter`, `VolumeScatter`, `Molly`,
`Patchwork`, `MosaicDissolve`, `StainedGlass`, `FlowLines`, `PanelScan`, `Starfield`. Also `Fur` and
`Hedge` (layered coats), `Scatter` and `Vegetation`, see `atomic-vegetation-scatter`.

## Rules that catch mistakes

- `Part.Material` is `Enum.Material`, a surface name for physics. It draws nothing. For a look use a
  `Material` instance. `SurfaceName` writes the same field.
- A `MeshPart` stretches its mesh bounds to `Size` and centres them on `Position`, whatever height the
  vertices were made at. Its triangles collide in the same place. For a mesh that moves, add unused vertices at
  the extremes so the bounds stay still.
- Triangles face the side from which they wind counter-clockwise.
- An edit made on the server reaches a client only for content parented where it is sent, such as
  `ReplicatedStorage`. For live animation, build the editable on each client.
- An opaque mesh is one draw however many vertex colours it has, and they blend across a triangle. With any vertex
  `Alpha`, or with `Packing`, each triangle has one colour and each colour is a draw.
- `MaterialParameter` values are data. A new value compiles nothing, a new keyword set does.
- `Model` has no `PrimaryPart`, `GetBoundingBox` or `ScaleTo`. Use `GetPivot`, `PivotTo`, `PivotOffset`.
- Stamps are local to the machine that made them. Send the hit and stamp on each client.
- `AlphaMode` `Overlay`, `Transparency`, `TintMask`, `Opaque` says what texture alpha means.

## Examples

- [PartsAndPivots.luau](examples/PartsAndPivots.luau): shapes, a model moved by its pivot, an attachment.
- [BuildMesh.luau](examples/BuildMesh.luau): a mesh from buffers, deformed, round-tripped through glTF.
- [PaintedMaterial.luau](examples/PaintedMaterial.luau): painted image, PNG bytes, shared material, graph.
- [MasksAndDecals.luau](examples/MasksAndDecals.luau): paint a hill, scatter on it, stamp a decal.
- [Looks.luau](examples/Looks.luau): built-in looks and a material layer.
- [Shoal.luau](examples/Shoal.luau): 20,000 moving fish of three looks in one instance group.

## Read next

- Guides: [MATERIAL_GRAPHS.md](../../docs/engine/MATERIAL_GRAPHS.md),
  [PROJECTED_DECALS.md](../../docs/engine/PROJECTED_DECALS.md),
  [SURFACE_MASKS.md](../../docs/engine/SURFACE_MASKS.md),
  [MESH_PROJECTION.md](../../docs/engine/MESH_PROJECTION.md),
  [TEXTURE_PACKS.md](../../docs/engine/TEXTURE_PACKS.md),
  [TEXTURE_LOD.md](../../docs/engine/TEXTURE_LOD.md), also
  [SKINNED_EDITABLE_MESH.md](../../docs/engine/SKINNED_EDITABLE_MESH.md) and
  [SHELLS.md](../../docs/engine/SHELLS.md).
- Demos: `Rings` (scripted parts), `Cube` and `SkyGrid` (many parts), `Workshop` (editable mesh and
  image), `Materials` (maps, graph, shaders), `ShaderGallery` (all looks), `Decals`, `SurfaceMasks`,
  `MeshGrid` (every mesh), `BlockValley` (texture packs), `PbrTextureInstanceStress` and
  `PbrTextureUniqueStress` (texture load), `Hallway` (doorways into other spaces).
- Source: `mono.engine/scene/include/engine/scene/materials`, `.../editable`,
  `mono.engine/scene/shaders` (the `engine.*` looks).
- Related: `atomic-assets-pipeline` (getting files in), `atomic-physics` (collision shapes).
