# Light scattering

Light that goes into a thing and comes out somewhere else: sand that glitters and glows at its
crests, clouds with bright rims, smoke that a lamp lights up from inside.

## Goal

- A beach at low sun glitters grain by grain, and its dune crests glow. Any `Material` can do it.
- A cloud before the sun has bright thin edges and a darker middle. Lamps brighten the clouds they
  are near. A `FogVolume` does the same.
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

`CloudCompute.Scattering` and `FogVolume.Scattering` are the same number for clouds and media.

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
| K8 | `Ambient + Direct * sunHeld` | `volume.glsl` | sunlight in a `FogVolume` has no direction and no bounces |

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
| terrain layer to material | `TerrainColoursFor` | zero, and a `ScatterMap` that is not here yet counts as white. It gets an array of its own, two channels a layer, made only while a layer has one |
| impostors and the full path tracer | not touched | they draw the material without it |

## Slices

| id | what | done when |
|---|---|---|
| S1 | grains and bleed on parts, sun and lamps | `[gpu]` case: 0 equals the old picture, sparkle adds bright pixels in light and none in shade, bleed lights the dark side of the edge |
| S2 | properties, bytes, `.mat`, `.amat`, Studio slots, Image Composer, graph outputs | suites of `scene`, `assets`, `assetc`, `studio` |
| S3 | terrain, and the shared sand | Oasis and Island captures |
| S4 | clouds and `FogVolume` | `[gpu]` case: rim brighter than core, a lamp inside brightens more with `Scattering` |
| S5 | demo `LightScattering`, guide, bindings | headless captures of every view |

## Wet surfaces

A mask of water, or of another fluid, that lies on a surface, mirrors more of the light while it is
fresh and fades as it dries or ages.

| what there is | what is missing |
|---|---|
| `water-shore-memory.comp` keeps how wet each place of a shore is and lets it dry | wet sand is darker and hardly shines. How long it takes is a constant |
| a `SurfaceWetness` under a part keeps film, soak, drops and the seconds since they came. `Splash` and `Wipe` change it | nothing shows until a `MaterialLayer` named `Wet` stands beside it. It is always water |

**Sand.** `water-shore-ground.frag` gives freshly wet sand a share of the mirror and of the sun of
a sheet of water. Both get duller and wider as it dries. The mirror follows the ground's own
relief, so the shine is a sheen along its ripples that breaks up into glints: the pass reads the
`normal` plane, a new optional input of `water-surface`. Where water still stands it is level and
hides the relief. `WaterBody.ShoreShine` scales it and `WaterBody.ShoreDryTime` is the time to dry.

**Parts.** A `SurfaceWetness` that no layer and no shader of its part reads puts the stock `Wet`
layer on it. So `Instance.new`, `Parent` and `Splash` are all of the simple case.

**A fluid that ages.** Five properties on `SurfaceWetness`: `Color` and `Gloss` of the fresh fluid,
`AgedColor` and `AgedGloss` of the old one, and `AgeTime`, the seconds between the two by the dry
clock the state has already. White, 1 and no age are water, to the bit. A splash of fresh fluid
starts the clock again where it lands.

| rejected | why |
|---|---|
| a relief of noise for the sand | it lies across the ripples one can see |
| a class for oil | it would repeat the state, the strokes, the drying and the reading |
| an age per fluid, so that two mix | a second state image for each part. Two fluids are two parts, or one after the other |

| join | when one side is missing |
|---|---|
| a frame saved without the `normal` wire | the sheen follows the shape of the ground without its fine relief |
| saved rows of `SurfaceWetness` and `WaterAppearance` | a mark in front of the new rows. The old ones load as water, and as a shore that shines |

| id | what | done when |
|---|---|---|
| W1 | wet sand | pictures of one shore before and after under a low sun, and a `[gpu]` case: wet sand toward the sun is brighter than dry sand, and is not when `ShoreShine` is 0 |
| W2 | the layer by itself, and the fluid | `scene` cases for the rows, the layer and the CPU twin. A `[gpu]` case: a splash brightens a dull plate, `Wipe` takes it away, an old fluid is darker than a fresh one |
| W3 | guide, bindings, samples in the `LightScattering` demo | its e2e case, and captures |

All three are built.

## Light under water

The engine's net of light on the bed is a Voronoi-like tile from waves of its own. A long swell over
sand throws lines, and a stylised game wants its own drawing.

- `scene.WaterCaustics` holds `CausticsMap`, `CausticsSize`, `CausticsSpeed` and `CausticsLines`. `Caustics` stays the
  strength and the switch, for all of them.
- A picture takes the place of the tile in the same sampler, so no water costs a texture read more. It is
  divided by its mean, which the residency knows, so it adds no light.
- Lines lie where the sum of the body's own waves is at a crest, weighed by how much each bends the surface: one more sum of
  the waves for a pixel under water, and only where `CausticsLines` is above 0. Over a shore each incoming crest adds a band.

| rejected | why |
|---|---|
| drawing the tile from the body's waves | one tile a body, and a sum of waves does not repeat over a tile |
| the true depth of focus | long waves focus tens of metres down, so a shallow bed would show nothing |

| join | when one side is missing |
|---|---|
| the picture is not here yet, or its name is wrong | the net |
| a body without the component, from an older world | the net |
| mirrors, portals, wormholes, traced rays | none of it, as before |

Done when a `[gpu]` case shows, from above and from below: a picture of stripes shows as stripes, keeps the mean light, moves
and turns with the swell, lines lie across the way of one wave, calm water has none, and `Caustics` at 0 is the old
picture.
