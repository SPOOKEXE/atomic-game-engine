# Asset pipeline

How source files become assets a client downloads, and how to read what went
wrong. The plan behind it is `docs/system-plans/archive/asset-pipelines.md`.

```sh
just cook ~/art baked --cache .cache/cook --profiles all --mesh-lods
just content-cook ~/art --profiles all --mesh-lods   # import, cook and publish
```

`just cook` turns a folder into a folder. `just content-cook` brings files into
the local store, cooks what changed, and signs a manifest, which is what Studio
and a client read. The store keeps each file under the hash of its bytes, so look
assets up by the names in the manifest and not by the files in the folder. Studio does the same in the background from its Assets panel.

## What it reads

| source | what comes through |
|---|---|
| `.glb`, `.gltf` with its `.bin` files | meshes, skins, morph targets, materials, pictures |
| `.fbx` 7.0 and later, binary or text | meshes, skins, morph targets, materials, embedded pictures |
| `.blend` 2.63 and later | meshes, armature weights, Principled materials, packed pictures. Blender is not needed |
| `.obj` with `.mtl`, `.pmx` | meshes, colour maps |
| `.png` `.jpg` `.bmp` `.gif` `.svg` `.psd` `.psb` | pictures. Photoshop files give their saved composite |
| `.mat`, `.imagegraph`, `.rga` | materials, image graphs, procedural scenes |
| `.flipbook` | how the picture of the same name is cut into frames. See [demo assets](DEMO_ASSETS.md#sheets-of-frames) |

A `.blend` holds the mesh before its modifiers. Each modifier that would change
it is a warning that names the object, so apply it or export glTF. Animation
clips are not read from any of these.

## What comes out

`fox.glb` gives:

| name | what |
|---|---|
| `fox.amesh` | the mesh, in an order the GPU reads fast and packed to about a third of the bytes |
| `fox.Fur.amat` | one material for each one the mesh uses |
| `fox.fur.atex` | each picture that was inside the file |
| `fox.Fur-surface.atex` | roughness, metalness, occlusion and height in one texture |
| `fox.amesh.auto-lod-...` | levels of detail, with `--mesh-lods` |
| `@mobile/fox.fur.atex` | the same picture for one kind of machine, with `--profiles` |

`stones.imagegraph` gives `stones.atex` when it has one output. With several it gives one
texture for each, `stones.colour.atex` and `stones.normal.atex`, and what they share is worked
out once. A `.mat` names an output after a `#`:

```ini
colour = stones.imagegraph#colour
normal = stones.imagegraph#normal
```

In a `.mat` a `#` starts a remark only at the start of a line or after a blank. The colour
output has to be sRGB and the others linear, or the bake refuses the material. It needs no GPU.

A mesh carries each part's colour map itself, so a `MeshPart` is textured as
soon as it names the mesh. To get the normal and surface maps too, give the part
a `Material` child and name the file on it: `material.MaterialId = "fox.Fur.amat"`.
A part wears one, so a model with several is best split into one mesh for each.
`Part.Material` is another thing: an `Enum.Material`, the surface physics uses.

## Copies for each machine

`--profiles desktop,mobile,vr` writes extra copies of every texture. Desktop and
VR get BC1, BC4 or BC7. Mobile gets ASTC 4x4, and no side over
`--mobile-texture`. The plain asset is always written too, so a machine that can
read neither still draws.

Nothing in a game names a copy. A client asks for `fox.fur.atex`, and delivery
answers with the best copy for its `client.content-profile`: `auto` (mobile on
phones, desktop elsewhere), `base`, `desktop`, `mobile` or `vr`. Physics reads
meshes, and a mesh is the same on every machine.

## Smaller number maps

`--shrink-maps 2` keeps the normal, roughness, occlusion, height, metalness and packed maps of every
`.mat` at half the side, `4` at a quarter. The card stretches them over the colour map while it
draws, so materials and scripts stay as they are. Roughness and occlusion lose almost nothing. A
normal map loses its finest grain, which shows only where the camera is near enough to see
single texels. Colour, emissive and scatter maps are never touched, nor are maps inside a model,
nor one that would fall under 256 a side. Without the option nothing shrinks.

A packed map may hold something else, which a shader or a system of its own reads: slopes, the depth
of cracks, the length of fur. Its steps show when it shrinks. Say so in its `.mat`, and every number
map of that material stays whole:

```
packed_pbr = tex-ice-surface.png
whole_maps = true
```

## Only what changed

With a cache, a source is cooked again only when its bytes, a file it read, or a
setting that reaches its output changed. The run says so:

```
bake: 1 source(s) cooked, 214 reused; 4 file(s) written, 611 already right, 0 removed; 0 failed, 0 refused
```

A model that names a missing picture remembers that too, so adding the picture
later cooks the model again. When a source is deleted, a whole run removes what
it gave. It never removes a file it did not write, a file that was edited since,
or the last good output of a source that is broken now.

The cache is safe to delete. Damaged entries are cooked again. `content-cook`
keeps it in the store's `cook/` folder; `--cache none` turns it off.

The same input, settings and build of the tools give the same bytes, so two
people who cook one tree publish one manifest. A build for another processor may
round the last digit of a float differently.

## When something is wrong

Every finding names the file, the thing inside it and the reason:

```
error: props/crate.fbx: Lid: face 12 names corners that are not there
warning: fox.blend: Body: modifier 'Subdivision' is not applied; apply it in Blender to keep its shape
error: walls/lava.mat: parameter.Speed: lava.glsl wants 1 numbers, not 'fast'
```

An error fails the command, and every other source is still cooked. `--report
FILE` writes the counts, assets and findings as JSON for a build machine.

A `.mat` can name a surface shader and set what it declares. The names and sizes
are checked against the shader at cook time:

```ini
color = lava.png
shader = shaders/lava.glsl
texture.Flow = flow.png
parameter.Speed = 0.4
```

## A format of your own

`engine::bake::ImporterRegistry` holds one row for each format: a name, the
extensions, a check of the first bytes, and a function from bytes to a mesh or a
picture. Copy the built-in table, add a row, and point
`assetc::Settings::Importers` at it. An importer gets bytes and never a path. Raise the row's
`Version` when it gives other output, and the cache cooks its sources again.

## Cost

### What it cost over time

Studio's Profilers > Content Processing panel graphs what content work cost, here
or at an origin that shares its own
([mono.cdn](../../mono.cdn/docs/index.md#what-the-work-cost)).

- Point at the graph: a line marks that moment, and the table lists what each asset
  cost in it, by stage. With the pointer elsewhere the table is the whole graph.
- Left click on the graph pins the moment. New work scrolls in, and neither the
  pointer nor that work changes the table. Left click on the graph again to free it.

| Line | Measures | Does not |
|---|---|---|
| CPU busy | processor time of the threads that did the work, for each second; 1.00 is one core | time spent waiting, or by a driver's own threads |
| GPU busy | time between two GPU timestamps around an image graph's passes, for each second | cooking, which uses no GPU, and surface and impostor bakes, which are timed by pass and not by asset |
| Process memory | what the whole process has resident, on Linux | what one asset holds |

There is no line for FLOPS. Nothing in the engine counts them, and a processor's
own counters usually need a permission, so a number would be a guess.

A piece of work is recorded when it ends, and its cost counts as spread evenly from
its start to its end. The graph shades time it has no whole record of: older than
what is kept, or later than the start of work that is still running.

`just cook` is a process of its own, so Studio cannot graph it. It logs the five
sources that took the most processor time.

### Benchmarks

`just bench suite.engine.assets.bench.work-log` prints what recording one piece costs.

`just bench suite.tool.assetc.bench.asset-cook` prints the time of a cold cook, of a cook with nothing to
do, and of each texture encoder by pixel, and the bytes each machine is given.
