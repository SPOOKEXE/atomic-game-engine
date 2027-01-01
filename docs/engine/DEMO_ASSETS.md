# Demo assets

The `assets/` folder of a built-in demo holds what the demo shows and the engine
itself does not need: meshes, pictures, sounds and videos. The build bakes it, every
program that runs demos finds the result, and nothing is read until a world names it.

Engine assets (shaders, fonts, built-in meshes) do not belong here. A game's own
assets go through [the asset pipeline](ASSET_PIPELINE.md) and a content store.

## Add an asset

A demo is one folder of `builtin_demos/`, and its assets are in it, by kind.

```
builtin_demos/
  IceThrone/
    IceThrone.luau
    assets/
      mesh/ice/throne.glb
      image/ice/tex-ice.png
      image/ice/tex-ice.mat
      audio/wind.wav
    source/        Blender files and scripts. Never shipped
  shared/
    assets/        what more than one demo shows
    tools/         what makes assets for more than one demo. Never shipped
```

Folders below `image`, `mesh`, `audio` and `video` are yours to choose. A `.mat` is
beside the pictures it names.

Build `client`, `studio` or `server`. There is nothing to register.

| kind | extensions |
|---|---|
| `mesh` | `glb` `gltf` `bin` `fbx` `obj` `mtl` |
| `image`, pictures | `png` `jpg` `jpeg` `bmp` `gif` `svg` `psd` |
| `image`, materials and graphs | `mat` `imagegraph` `glsl` |
| `light`, light that Studio baked into a `LightProbeVolume` or a `ReflectionProbe`, copied as it is | `atex` |
| `image`, sheets of frames | `flipbook` |
| `audio` | `wav` `ogg` `flac` `mp3` |
| `video` | `mpg` `mpeg` |
| `planet`, maps of planets from `just planet-bake`, copied as they are | `planet` |

Anything else in `assets/` is left out with a warning when CMake configures, except
`.md` and names that start with a dot, which are left out in silence.
The list is `MONO_DEMO_ASSET_EXTENSIONS` in `mono.build/DemoAssets.cmake`.

## Name an asset

The name is `demoassets/`, the demo, and the baked file as it lies in `assets/`. File
names are plain ASCII, and case counts.

```lua
local throne = Instance.new("MeshPart")
throne.MeshId = "demoassets/IceThrone/mesh/ice/throne.amesh"

local ice = Instance.new("Material")
ice.MaterialId = "demoassets/IceThrone/image/ice/tex-ice.amat"
ice.Parent = throne

local wind = Instance.new("Sound")
wind.SoundId = "demoassets/IceThrone/audio/wind.wav"
```

| source | name |
|---|---|
| `IceThrone/assets/mesh/ice/throne.glb` | `demoassets/IceThrone/mesh/ice/throne.amesh` |
| `IceThrone/assets/image/ice/tex-ice.png` | `demoassets/IceThrone/image/ice/tex-ice.atex` |
| `IceThrone/assets/image/ice/tex-ice.mat` | `demoassets/IceThrone/image/ice/tex-ice.amat` |
| `shared/assets/image/ground/stones.imagegraph` | `demoassets/shared/image/ground/stones.colour.atex` and one for each other output |
| `IceThrone/assets/audio/wind.wav` | `demoassets/IceThrone/audio/wind.wav`, and so for a video and a planet |

Models keep the size they were made at. A model with pictures inside gives those
and its materials too, as [ASSET_PIPELINE.md](ASSET_PIPELINE.md) lists.

A map in a `.mat` is a picture near it, such as `tex-ice.png`, or an output of an image graph,
such as `stones.imagegraph#colour`. It can also be a texture
of the content store, by its whole name there with folder and `.atex`:
`colour = materials/polyhaven/leafy_grass_Color.atex`. The build cannot check such a
name, and without the store the map draws as if absent.

## Sheets of frames

A still picture cannot say that it is a flipbook, so a file beside it does.
`fx/fire.flipbook` describes `fx/fire.png`:

```ini
side = 8      # cells along each side: 1, 2, 4, 8 or 16
frames = 64   # how many of them hold a frame
fps = 24
```

With `fps` alone it sets the speed of a picture that already moves, such as a GIF.

## How it is baked

One build step copies the assets of all demos into a mirror in the build tree and runs `assetc`
over it, into `<build>/assets/demoassets/`. The cook cache is `.cache/assetc` in
the checkout, shared by every preset, so:

- a changed file cooks itself and what reads it,
- a rebuilt `assetc` checks hashes and cooks nothing, unless its output changed,
- a removed file is taken out of the staged tree,
- a source that cannot be read fails the build and names itself.

The cache is safe to delete.

## Where a program looks

`engine::assets::PackagedRoot` picks the first folder that holds `demoassets/`:

1. the program's assets folder, or what `--override-assets-directory` names
2. `assets/` beside the program's folder, which is where a build puts it

With neither, a program that ships as one file reads the asset from inside itself, see
[RELEASING.md](../RELEASING.md#one-program-is-one-file).

The client and Studio read a file when a world first names it, at most 8 MiB in a
frame, and it then goes through the same intake as downloaded content. They need
no content source for that. A server reads meshes for their collision shapes,
clips for their root motion and sounds for their lengths, and no picture.

A name that is not there is logged once and draws the missing-content marker.

**No server and no content source can answer or replace a `demoassets/` name.** A
manifest entry that claims one is skipped. The files came with the program, like
its shaders, so they are trusted like its shaders and carry no signature. A demo
that is published for other builds to join needs those builds to ship the same
assets, or its assets must go into a store under another name.

## Limits

- The repository is public. Add only what we made or may give away, and say where
  it came from in the demo's `README.md`.
- Keep it small. Git keeps every version of every file, and a release carries the
  whole folder. A 2048 pixel picture is 22 MB once baked, a 1024 pixel one 5.6 MB.
- An image graph is some 20 KB in git, whatever the size it bakes to, but the build has to paint it.
  It takes about 2 seconds of one core for a 1024 pixel material of a hundred nodes, once for each
  change of the graph or of `assetc`.
- The normal, roughness, occlusion, height, metalness and packed maps that a `.mat` names are kept at half
  the side, a quarter of the bytes, and the card stretches them over the colour map. Colour, emissive and
  scatter maps keep their size, and so does a map that would fall under 256 a side. So does every
  map of a `.mat` that says `whole_maps = true`: the cracks on the ice of IceThrone and the coat of the
  rabbit in Fur, which hold numbers of their own. Make the sources at full size: `--shrink-maps` in
  `mono.build/DemoAssets.cmake` is the one place that decides.
- Only the plain copy of each picture is baked. There are no `@mobile` or
  `@desktop` copies and no levels of detail, which would triple the folder. A
  client makes the levels itself.
- Studio's asset picker and an export of a catalogue do not list these assets.
- Scripts are not baked. They lie beside `assets/`, see
  [builtin_demos](../../builtin_demos/README.md).
