# bake - module invariants

L9, `shared`. Turns somebody else's file into an `assets` type: the importer registry and its readers, texture block
encoders, and the bake node graph. PNG and JPEG decoding is `imagecodec`'s, and the graph's document format is
`bakegraph`'s.

## Who may link it

`client`, `server` and `cdn` must not link `bake`, directly or through another module. A parser for a foreign format
is the largest attack surface in the content pipeline. The tier check allows it, so this is a convention: look at
`mono.tools/architecture/expected_graph.json`. `assetc`, the content tools and Studio do link it.

## One registry

- `Importer.cpp` has the only list of formats. A row is a name, extensions, a signature and one reader. Add a row, not a
  `switch`, and add no second enum of formats.
- Bytes are asked before the name. OBJ, SVG and a compressed `.blend` have no signature of their own, so only a name
  finds them.
- Raise a row's `Version` when its reader gives other output for the same bytes, or a build cache keeps the old one.
- A reader fills `ImportedModel` and nothing else. What it leaves out is an `ImportNote` that names the object, not
  a log line.

## No filesystem

`Graph` and the importers take bytes and return bytes. No node opens a file and no importer follows a path. OBJ records
its `mtllib` without opening it. `ReadGltf` refuses a buffer that is a file: the caller joins those with `PackGltf`,
which asks it for each one. Studio and `assetc` run identical code because of this, and the suites need no files.

## Every count is hostile

Check a stated length against the bytes present before you allocate. Check every index after decoding. Do not relax:

- glTF: an accessor's last element, from its stride, must fit its buffer view.
- `.blend`: no offset is known in advance. A field is found by name and type in the file's own `DNA1` table, and a
  pointer resolves only inside the datablock that wrote it. Bound the inflated size.
- FBX: an array states its inflated size, so check it against the count before inflating. The node depth is bounded.
- PSD: each PackBits row must give exactly its width.
- PMX and `.rbxm`: every read goes through a cursor that cannot pass the end.
- BMP: the height is signed, and negative means top-down.
- `.rbxm`: bound a chunk's declared inflated size before allocating, the instance count by `MAXIMUM_ROBLOX_INSTANCES`,
  and the parent depth by `MAXIMUM_ROBLOX_DEPTH`. The depth bound is also the cycle check.
- `.rbxmx`: states no lengths, so bound the nesting and count instances as they are read.
- Roblox `.mesh` and CSGMDL unions: check each count against the bytes left, each array against the position count, and
  each index against the vertex count. Delta-coded indices must consume exactly their stated length.
- SVG: bound the markup, elements, depth, path commands, points and canvas area. `MAXIMUM_FILL_WORK` charges each fill
  before it runs, because a few points can cost billions of pixels that no count sees.
- PNG, in `imagecodec`: the inflated size must match the header exactly. Compare CRCs as numbers: Crypto++ writes the
  digest in host order and the file is big-endian.

## Refuse by name

A half-read file that looks almost right is worse than a refusal, so these fail with a message:

- Interlaced PNG, progressive or arithmetic JPEG, RLE BMP, sparse glTF accessors (but a
  morph target may be sparse: a missing displacement is zero).
- SVG text, images, `use`, gradients, filters, masks, CSS, `rotate` and `matrix`, arcs and quadratics, and any unit but
  `px`. `<title>`, `<desc>` and `<metadata>` carry no marks and are skipped.
- `.blend` before 2.63, FBX before 7.0, and a PSD saved without its composite.
- Roblox property types outside the list in `RobloxModel.hpp`. A refused type costs its property, not the file.
- A Roblox enum number in a model: this engine does not adopt another table's numbers. `RobloxEnums.hpp` hands a place
  file's known enums up as member names.

When you add a type, read real files. `ProtectedString` (binary) and CDATA (XML) hold script sources, and a reader
that misses them imports scripts with no text.

## XML

- `core::xml` is the only scanner. `Svg.cpp` and `RobloxModelXml.cpp` each bind their own `xml::Options`.
- `<!DOCTYPE` and `<!ENTITY` are refused, not bounded. Nothing recurses.
- The document-wide entity sweep is for SVG only. In an `.rbxmx`, CDATA holds Luau that may contain `&` and `;`.
- Do not call `game::ParseXml`. `game` is a layer above.

## Roblox containers

- Binary and XML give one `RobloxModel`. `tests/RobloxModel.cpp` checks one model written both ways, field by field.
  Keep the two subsets the same.
- `RobloxValue` is not `game::PropertyValue`, which is a layer above. The caller converts, keyed on the type its own
  class table declares.
- A Roblox colour is sRGB, in bytes or in numbers from 0 to 1. Pass numbers through `RobloxColour`, since
  `core::Color3` is linear.
- A referent never leaves as identity. It becomes the shape of the tree. In `ReadRobloxFile` only, a `Ref` becomes a
  position in the returned tree.
- `ReadRobloxFile` takes each instance's row from `rbxl::ColumnDom` once, while it converts that instance. A `rbxl::Dom`
  of a large place is gigabytes, so do not load one here.
- Nothing here writes a Roblox format.

## Conversions

- `SceneBuilder` joins polygons for FBX and Blender: triangles, creased normals, material runs, the palette and morph
  targets. `PackJointWeights` is the one place weights are quantised.
- A `.blend` holds the mesh before its modifiers. Say so for each one, and never guess the result.
- PMX is left-handed. Mirror Z and reverse the winding, both. One alone renders inside-out.
- OBJ's `v` runs up the image. Flip it once, at import, never in the renderer.
- JPEG chroma upsampling, in `imagecodec`, uses libjpeg's triangle filter. Nearest sampling shows on saturated edges.
- A skinned glTF node contributes the identity, because its vertices are already in skin space. Two distinct skins in
  one mesh are refused: the format names one palette.
- glTF morph targets of the same name in several primitives become one `MorphTarget`. A step that moves or scales
  vertices does the same to `MeshData::Morphs`, or the face opens the wrong way.
- OBJ polygons are fan-triangulated, which is wrong for a concave face. The file does not say which it is.

## Graph

- `Mipmap` goes last. `Resize` drops the chain, and `Opaque` leaves old alpha in the levels. A node cannot see what
  follows it, so nothing checks this.
- `Resize` and `Mipmap` call `assets::ResizeImage` and `assets::BuildMipChain`. Add no second filter here.
- An SVG has no size of its own, so use a `Rasterize` node, not `Import` and `Resize`. A zero target means the size the
  document declares.
- `Import` and `Rasterize` ask the built-in registry. A `.svg` that holds a PNG is a PNG.

## Block encoders

`TextureEncode.cpp` gives the same bytes on every run: no threads, no library function that rounds its own way, no
search that stops on a clock. BC7 is mode 6 only and ASTC one partition only. `assets::DecodeBlocks` reads exactly
those, so a new mode needs both.

## Not read

Animation and rigid bodies in any model, PMX bones and morphs, and vertex colours. `Submesh::Material` names an entry of
`ImportedModel::Materials`, or is only the source's name for a run where the reader fills none (OBJ, PMX).
`MONO_FUZZ_BAKE` builds the SVG fuzzer and the one for FBX, Blender and Photoshop files, whose seeds come from
`tests/*Bytes.hpp`. A layout or branch a reader gains goes into those builders, so the suite and the fuzzer both meet it.
