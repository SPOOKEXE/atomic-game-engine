# Asset pipeline

How source files become assets a client downloads, and how to read what went
wrong. The plan behind it is `docs/system-plans/asset-pipelines.md`.

```sh
just cook ~/art baked --cache .cache/cook --profiles all --mesh-lods
just content-cook ~/art --profiles all --mesh-lods   # import, cook and publish
```

`just cook` turns a folder into a folder. `just content-cook` brings files into
the local store, cooks what changed, and signs a manifest, which is what Studio
and a client read. Studio does the same in the background from its Assets panel.

## What it reads

| source | what comes through |
|---|---|
| `.glb`, `.gltf` with its `.bin` files | meshes, skins, morph targets, materials, pictures |
| `.fbx` 7.0 and later, binary or text | meshes, skins, morph targets, materials, embedded pictures |
| `.blend` 2.63 and later | meshes, armature weights, Principled materials, packed pictures. Blender is not needed |
| `.obj` with `.mtl`, `.pmx` | meshes, colour maps |
| `.png` `.jpg` `.bmp` `.gif` `.svg` `.psd` `.psb` | pictures. Photoshop files give their saved composite |
| `.mat`, `.imagegraph`, `.rga` | materials, image graphs, procedural scenes |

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

A mesh carries each part's colour map itself, so a `MeshPart` is textured as
soon as it names the mesh. To get the normal and surface maps too, give the part
the material: `Part.Material = "fox.Fur.amat"`. A part has one `Material`, so a
model with several is best split into one mesh for each.

## Copies for each machine

`--profiles desktop,mobile,vr` writes extra copies of every texture. Desktop and
VR get BC1, BC4 or BC7. Mobile gets ASTC 4x4, and no side over
`--mobile-texture`. The plain asset is always written too, so a machine that can
read neither still draws.

Nothing in a game names a copy. A client asks for `fox.fur.atex`, and delivery
answers with the best copy for its `client.content-profile`: `auto` (mobile on
phones, desktop elsewhere), `base`, `desktop`, `mobile` or `vr`. Physics reads
meshes, and a mesh is the same on every machine.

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

`just bench-asset-cook` prints the time of a cold cook, of a cook with nothing to
do, and of each texture encoder by pixel, and the bytes each machine is given.
