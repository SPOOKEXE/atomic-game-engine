# Light scattering

Light that goes into a thing and comes out somewhere else: sand that glitters and glows at its
crests, clouds with bright rims, smoke that a lamp lights up from inside.

## Goal

- A beach at low sun glitters grain by grain, and its dune crests glow. Any `Material` can do it.
- A cloud before the sun has bright thin edges and a darker middle. Lamps brighten the clouds they
  are near. A `Volume` does the same.
- The amounts can come from a picture: a seamless texture or an Image Composer graph.

One word and one range everywhere: `Scattering`, 0 to 1. **Zero is the picture as it was, to the
bit, at no cost but one branch.** That is the rule that settles what is not listed here.

## Surface

| property of `Material` | meaning |
|---|---|
| `Scattering` | how far light bleeds past the edge of its shade, and shines through thin parts |
| `Sparkle` | how many grains flash, and how bright |
| `SparkleGrains` | grains across one copy of the maps, 512 by default |
| `ScatterMap` | red times `Sparkle`, green times `Scattering`. A numeric picture |

`CloudCompute.Scattering` and `Volume.Scattering` are the same number for clouds and media.

## Known

| # | part | where | what it gives |
|---|---|---|---|
| K1 | alpha of the `emissive` plane | `gbuffer.frag`, `RGBA16F` in every pipeline | written, read by nothing where the normal's alpha is 1. Decals keep it (blend `ZERO`, `ONE`) |
| K2 | `ShadeDeferred`, `LampOnto` | `deferred-lighting.glsl` | the one place the sun and each lamp are shaded, with all their shadows |
| K3 | `LightingUniforms` | `RenderTypes.hpp` | per draw values. New ones go at the end |
| K4 | sampler 11 | `surface-shading.glsl` | the refraction picture, read only with `TransmissionFactor` above 0 |
| K5 | `TerrainColours` | `terrain-cover.glsl` | per layer values from the layer's material: beaches are terrain |
| K6 | the four root term | `weather-clouds.glsl` | what many bounces leave of sunlight in a cloud, at a fixed quarter |
| K7 | `cloudColour` | `environment-clouds.glsl` | one flat colour: clouds of the sky dome have no light at all |
| K8 | `Ambient + Direct * sunHeld` | `volume.glsl` | sunlight in a `Volume` has no direction and no bounces |

## Design

- **Which grain, not how bright.** The G-buffer pass says which facet a pixel's grain has and how
  strong it is, packed with `Scattering` into K1. The lighting pass asks for every light whether
  that facet mirrors it to the eye. So glints obey sun, lamp, weather and traced shadows, and each
  lamp has its own.
- Grains are cells of the UV, or of the ground's repeats. A cell is never smaller than a pixel: the
  size doubles with distance, so far sand glitters softly in place of shimmering.
- Bleed is a wrapped cosine, wider in the channels the surface reflects most. Behind the edge of
  shade it fades with the thickness that the sun's shadow map measures.
- Forward pictures (mirrors, doorways, glass) shade in place and use the same functions.
- Clouds and media get a lobe toward the eye that faces the light, and more of K6.

| rejected | why |
|---|---|
| a new G-buffer plane | 8 bytes a pixel in every frame, for a few materials |
| glints in the G-buffer pass as emission | they would shine in shade, and see no lamp |
| screen space blur for the bleed | two more passes, and it does nothing for a thin crest |

## Joins

| join | owner | when one side is missing |
|---|---|---|
| material to draw | `SurfaceAppearance`, as `SpecularFactor` goes | zero |
| old `.amat` files and saved rows | the reader | the old version loads with zeros |
| `ScatterMap` before it arrives | the draw | counts as white, so the numbers rule |
| terrain layer to material | `TerrainColoursFor` | zero. Numbers only: ground reads no `ScatterMap`, as it reads no metalness map |
| impostors and the full path tracer | not touched | they draw the material without it |

## Slices

| id | what | done when |
|---|---|---|
| S1 | grains and bleed on parts, sun and lamps | `[gpu]` case: 0 equals the old picture, sparkle adds bright pixels in light and none in shade, bleed lights the dark side of the edge |
| S2 | properties, bytes, `.mat`, `.amat`, Studio slots, Image Composer, graph outputs | suites of `scene`, `assets`, `assetc`, `studio` |
| S3 | terrain, and the shared sand | Oasis and Island captures |
| S4 | clouds and `Volume` | `[gpu]` case: rim brighter than core, a lamp inside brightens more with `Scattering` |
| S5 | demo `LightScattering`, guide, bindings | headless captures of every view |
