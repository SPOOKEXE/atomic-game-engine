# Asset pipelines plan

Goal: an author points the engine at source files from any common tool and gets optimised, checked, deliverable
assets, with only the changed ones cooked again, while Studio keeps drawing frames.

**The rule that settles new cases:** a cook is a pure function of named inputs. Everything that reaches an output byte
(source bytes, dependency bytes, settings, cooker version) is in its key, and nothing else is.

**The second rule:** a variant changes only what is seen. Geometry that collision reads is the same bytes on every
machine, so variants hold textures and generated LOD meshes, never a changed base mesh.

## What exists

| id | part | where | what changes |
|---|---|---|---|
| K1 | glTF, OBJ, PMX readers and image decoders, each picked by a `switch` | `mono.engine/bake/src/Model.cpp`, `Image.cpp` | one registry replaces both switches |
| K2 | `ImportedModel`: mesh, embedded images, texture names, one OBJ library name | `bake/Model.hpp` | becomes the intermediate form: adds materials and notes |
| K3 | the baker: walk, decode, rewrite names, write | `mono.tools/assetc/src/Bake.cpp` | adds keys, cache, extra outputs, variants |
| K4 | embedded images never reach an output, so a textured `.glb` bakes with dangling names | no `Embedded` in `Bake.cpp` | they become outputs of the model |
| K5 | `DecimateMesh`, `ReduceMesh` and LOD ladders | `assets/MeshDecimate.hpp` | reused by the cook |
| K6 | LOD meshes built on the client when a mesh arrives, named by `scene::AutoMeshLodArtifactName` | `render/src/resources/AutomaticMeshLod.cpp` | a cooked mesh of that name is fetched instead |
| K7 | texture formats are per pixel, `BytesPerPixel` sizes everything | `assets/Texture.hpp` | block formats and one level-size function |
| K8 | manifest, chunk store, publisher, `AssetClient::Request(name)` | `assets`, `mono.cdn`, `delivery` | variants resolve inside `Request` |
| K9 | Studio bakes on the UI thread, one file per call | `mono.studio/src/Assets.cpp` | a background import job |
| K10 | `contentimport` imports, bakes and publishes a store; `assetc` bakes a tree | `mono.tools` | same split, both gain the new flags |
| K11 | prefab and package plan | `prefab-package-system.md` | not built (no `PrefabInstance` in the tree). It names exports by asset name, and cooked outputs are ordinary named manifest assets, so nothing here needs to change when it lands |

## Decisions

- **Registry.** `bake::ImporterRegistry` holds rows: name, extensions, a byte sniffer and an import function to
  `ImportedModel` or `TextureData`. The built-in set is one immutable registry, and a tool can copy it and add its own.
  Importers still take bytes and return bytes, with no file access.
- **`.blend` is read from its own SDNA.** Fields are found by name and type in the file's `DNA1` block, never by offset.
  Pointers resolve inside the datablock that wrote them, because `DATA` addresses are unique only there. Three mesh
  layouts: `MVert`/`MLoop`/`MPoly` (2.63 and later), named `CustomData` layers (3.x and 4.x), `AttributeStorage` (5.x).
  Both headers, both pointer sizes, both byte orders, gzip and Zstandard. Modifiers are not evaluated, because their
  result is not in the file: each one is a warning that names the object. Files before 2.63 are refused by name.
- **FBX** 7.x, binary (32 and 64-bit records, deflated arrays) and ASCII, through one node tree. Skins become the joint
  palette. Older majors are refused by name.
- **PSD and PSB**: the flattened composite. Layers are not composited here: a file saved without the composite is refused
  with the setting to turn on.
- **Block formats:** BC1 for opaque colour, BC4 for one channel, BC7 for the rest on desktop and VR, ASTC 4x4 on mobile.
  SDL_GPU samples BC and ASTC and has no ETC2. The encoders are ours, small and deterministic: BC7 mode 6 only, ASTC one
  partition only. The base asset stays uncompressed, so a device with neither still draws. A device that is handed a block format
  it cannot sample decodes it on the CPU at upload.
- **Variants** are ordinary manifest assets named `@desktop/NAME`, `@mobile/NAME`, `@vr/NAME`. `DeliverySettings` holds
  the profile, `AssetClient::Request` prefers the variant and answers with the plain name. The manifest format does not
  change. Groups never mix profiles, so a phone does not download desktop textures. An asset with a copy is also grouped
  apart from one without, or everybody would still download the plain one. VR gets the desktop's bytes under its own
  name, so a later rule for headsets changes no reader.
- **Levels of detail** are cooked for the ratios `LODAuto` starts with and no others, under the renderer's own names. A
  part that asks for other ratios gets them built as before. A phone's are half as dense.
- **A model's parts** are named after it: `fox.Fur.amat`, `fox.Fur-surface.atex`. A mesh carries its colour maps itself. A
  part has one `Material`, so the other maps of a model with several materials need one mesh for each.
- **Mesh order**: the optimiser keeps the author's order where its own is no better, so it never makes a mesh worse.
- **Mesh storage** is quantised: 16-bit positions in the box, octahedral normals, 16-bit texture coordinates, delta coded
  index and vertex streams that Zstandard then packs in transit. `Mesh::Read` gives back the same `MeshData`. A mesh whose
  step would be over a millimetre stays in whole floats.
- **Cache.** `ChunkStore` keeps the payloads. An action key is the hash of cooker version, settings, name, role and
  source hash. It leads to the list of files that cook read; their hashes complete the result key. A record is trusted
  only when every payload it names verifies. A file that was looked for and missing is in the list too, and so is an
  answer from the store's log.
- **Old outputs.** The cache lists what it wrote into each output directory. A whole run removes an output no source
  gives any more, unless the source failed, or the file was edited since.
- **Reports** have a severity, the file, the node inside it and the reason, in source order, as text or JSON.
- **Background import** runs the same `assetc::Bake` as one task on the background lane, with a cancel flag and a progress
  counter. The worker also decodes and builds collision shapes. Studio registers a bounded number of bytes each frame.

## Slices

| id | what | done when |
|---|---|---|
| P1 | `.blend` reader | `engine.bake.blend`: a Blender 5.3 file, and built 2.79, 2.93, 3.6 and 4.5 layouts, big-endian and 32-bit, give one mesh; every truncation and 20,000 corruptions return without a fault |
| P2 | registry with all readers behind it | `engine.bake.importer`: each form resolves by name and bytes, a plugged-in importer bakes |
| P3 | FBX | `engine.bake.fbx`: a Blender-written binary file and an ASCII file give the same mesh; same hostile sweep |
| P4 | PSD | `engine.bake.psd`: raw and PackBits, 8 and 16 bit, RGB, grey, CMYK and indexed; same hostile sweep |
| P5 | block textures | encoder error bounds in `engine.assets.texture-block`, and a `[gpu]` case that draws a BC7 and a BC1 texture through the renderer and reads the colour back |
| P6 | materials, embedded images, checks | glTF, FBX and Blender materials write `.amat`; a map the shader cannot use is named with file and node |
| P7 | mesh optimisation and storage | ACMR falls and the triangle set is unchanged; read back within half a quantisation step |
| P8 | cache, dependencies, variants, LODs | counts of cooked and reused sources after touching one file; two cold cooks are byte-equal |
| P9 | delivery | a client asking for `a.atex` on each profile gets that profile's bytes under the plain name |
| P10 | command line, `just`, Studio panel, control tools, guide, bench | the panel and the tool drive one job object, tested without a window |

## Joins

| where | owner | rule |
|---|---|---|
| mesh format version | characters agent first (morph targets), then this work | quantised storage is the next version after theirs, and it carries their data unchanged |
| texture residency | rendering session | a cooked texture carries its whole mip chain. Nothing here decides which level is resident |
| LOD names | `scene::AutoMeshLodArtifactName` | the cook writes the same name, and the client builds a level only when the manifest has none |
| tier | `client`, `server` and `cdn` never link `bake` | encoders and importers stay in `bake`; formats and mesh ordering live in `assets` |

## Costs to measure

Cook time cold and warm for a generated tree, stored bytes of each variant, and encoder megapixels a second:
`just bench suite.tool.assetc.bench.asset-cook`. Numbers are printed, not kept here.

## Limits

One texture is at most 16384 a side and one mesh 4,194,304 vertices, as the formats already say. Every importer checks a
count against the bytes that are left before it allocates. Inflated FBX arrays and `.blend` files have a stated ceiling.

## Not in this work

Animation clips from FBX or `.blend`, Blender modifiers and geometry nodes, PSD layers as separate textures, ETC2,
Basis transcoding, and runtime mip residency.
