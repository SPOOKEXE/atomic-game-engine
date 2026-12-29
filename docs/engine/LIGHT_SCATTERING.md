# Light scattering

Light that goes into a thing and comes out somewhere else: sand that glitters, wax and leaves that
let light through, clouds with glowing edges, and fog that a lamp lights from inside. The
`LightScattering` demo shows each, and X in it turns them all off and on.

Everything here is 0 by default, and 0 is the picture as it was.

## Materials

| `Material` property | Range | What it does |
|---|---|---|
| `Scattering` | 0 to 1 | Light bleeds past the edge of shade, redder on red things, and shines through thin parts. |
| `Sparkle` | 0 to 1 | Grains flash where they mirror a light to the eye, and the dust between them shines softly. |
| `SparkleGrains` | 1 to 8192 | Grains across one copy of the maps, 512 by default. |
| `ScatterMap` | a texture | Its red is multiplied into `Sparkle` and its green into `Scattering`. |

```lua
local snow = Instance.new("Material")
snow.Scattering = 0.6
snow.Sparkle = 0.8
snow.SparkleGrains = 700
snow.Parent = part
```

A flash is light, not paint: it needs a light, obeys that light's shadow, and moves with the eye.
Most grains lie nearly flat, so they crowd into a path under a low sun, as on water, and few flash
beside it. Between them lies dust too fine to see singly, which is the sheen of that path. Flashes
have the colour of the light and most of the surface's own. Many small lamps are many flashes.

**The map** is an ordinary numeric picture: a seamless one that repeats, one drawn for the whole
model, or an output of an Image Composer graph. Leave it out and the numbers count everywhere. In a
`.mat` file:

```
scatter = glitter.imagegraph#scatter
sparkle = 1
scattering = 0.5
sparkle_grains = 420
```

**On terrain** the material of a `TerrainLayer` brings its numbers with it, counted in the layer's
own repeats. The shipped `sand`, `ripples` and `beach` sparkle.

**In a shader of your own** set `Sparkle` and `Scattering` of `SurfaceOutput`, or the outputs of the
same names in a [material graph](MATERIAL_GRAPHS.md).

## Clouds and fog

`CloudCompute.Scattering` makes thin edges glow toward the sun and the thick middle go dark, for the
clouds of the sky and for those of a `WeatherCompute`. Lamps brighten the clouds of a `WeatherCompute`
round them.

`Volume.Scattering` does the same for a fog volume. A lamp inside then lights the whole bank and not
only a spot.

## An aurora

An `AuroraEffect` under `Lighting` hangs curtains of light far behind the clouds, over any
sky. The first one counts.

| Property | Range | What it does |
|---|---|---|
| `Brightness` | 0 to 20 | Light of the brightest curtains. |
| `Cover` | 0 to 1 | How much of the sky has curtains. |
| `Speed` | 0 to 100 | How fast they drift and flicker. 0 holds them still. |
| `Color`, `CrownColor` | a colour | The lower edge, and the top that only strong parts reach. |
| `Seed` | a whole number | Another layout. |

It gives no light of its own: the green on clouds and snow is `Lighting.OutdoorAmbient`. It does not
reach reflections, as the stars do not.

## Limits

- The full path tracer (`PathTraced`), impostors and geometry sent between servers for portals draw a
  material without scattering. A part you see through a portal in one world has it.
- Under an ocean grains do not flash. Under other water they still do.
- `ScatterMap` is not read on terrain, on materials with `TransmissionFactor` above 0, or by a shader
  of your own. There the numbers count alone.
- Thickness is measured with the sun's shadow map. Without shadows there is no light through thin
  parts from the sun.
- Clouds of the sky dome are infinitely far, so no lamp lights them.
