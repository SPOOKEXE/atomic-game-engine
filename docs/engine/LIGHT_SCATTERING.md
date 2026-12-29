# Light scattering

Light that goes into a thing and comes out somewhere else: sand that glitters, wax and leaves that
let light through, clouds with glowing edges, and fog that a lamp lights from inside. And things that
shine while they are wet. The `LightScattering` demo shows each, and X in it turns all scattering off
and on.

Everything that scatters is 0 by default, and 0 is the picture as it was.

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

**With the other maps of a PBR material** it works as one more of the set, on the same UVs:

| Map | What it does to scattered light |
|---|---|
| `NormalMap` | Grains and the edge of shade follow the bumps: a dent has its own path of glints and its own soft edge. |
| `RoughnessMap` | How far grains lean. On smooth places the path is narrow and on rough ones it is wide. Flakes, from a `Sparkle` near 1, lie any way on both. |
| `MetalnessMap` | Flakes on a metal shine in the metal's colour. No light bleeds through a metal. |
| `ColorMap` | The hue of the flashes and of what bleeds. |
| `HeightMap` | Moves the `ScatterMap` with the others. |

A map called subsurface, SSS, translucency or thickness goes into the green of the `ScatterMap`, white
where light passes. In the Image Composer a `Channels` node puts it there, with white in red. Two
importers do it by themselves: a glTF file's `KHR_materials_diffuse_transmission`, factor and texture, and the
subsurface values of a [LabPBR pack](TEXTURE_PACKS.md).

**On terrain** the material of a `TerrainLayer` brings its numbers and its map with it, counted in the
layer's own repeats. The shipped `sand`, `ripples` and `beach` sparkle.

**In a shader of your own** set `Sparkle` and `Scattering` of `SurfaceOutput`, or the outputs of the
same names in a [material graph](MATERIAL_GRAPHS.md).

## Light under water

Waves gather sunlight on the bed. `WaterBody.Caustics` is how much, `CausticsMap` takes a picture of your own for the
pattern and `CausticsLines` draws it under the crests of the real waves: see [Water](WATER.md#caustics).

## Wet parts and oil

Ground that waves run over mirrors the sun until it is dry: see `ShoreShine` in [Water](WATER.md#how-it-looks). For a part,
put a `SurfaceWetness` in it. Then `Splash` wets it, `Wipe` cleans it, rain wets it too, and it shines until it is dry.
It needs no material:

```lua
-- in a client script
local wet = Instance.new("SurfaceWetness")
wet.DryTime = 30
wet.Parent = part

wet:Splash(point, 0.8) -- a place in the world and metres round it; a third number under 1 is less water
wet:Wipe(point, 0.3)
print(wet:GetWetness(point).Film) -- 0 dry to 1, a moment later than the splash
```

What is wet is a picture that each machine keeps for itself, so splash and wipe in a **client** script. The
`SurfaceWetness` itself is sent to everyone as other instances are.

The fluid is water unless you say otherwise, and it may change with age:

```lua
local oil = Instance.new("SurfaceWetness")
oil.Color = Color3.fromRGB(168, 116, 48)
oil.AgedColor = Color3.fromRGB(46, 36, 28)
oil.AgedGloss = 0.25
oil.AgeTime = 600
oil.DryTime = 86400
oil.Porosity = 0
oil.Parent = floor
```

| `SurfaceWetness` property | Range | What it does |
|---|---|---|
| `Color`, `Gloss` | a colour, 0 to 1 | Fresh fluid: what the part's own colour is multiplied by, and how smooth the film is. White and 1 are water. |
| `AgedColor`, `AgedGloss` | the same | The same of old fluid. |
| `AgeTime` | 0 to 3600 | Seconds from fresh to old since fluid last came to a place. 0 never ages. |
| `DryTime`, `SoakTime` | seconds | Until the film, and what the part drank, are all but gone. The mirror goes first, after about a sixth of `DryTime`, and then the part is only darker. |
| `Porosity` | 0 to 1 | How much it darkens the part. Below 0 it goes by the roughness of the part. |

One `SurfaceWetness` has one fluid: more oil makes the old oil at that place fresh again, and mud and oil on one part do
not mix. The wetness lies over the UV map of the part's mesh. A box has one square for its six faces, so a splash on
its top shows on its sides: use a `MeshPart` with `engine.Plane`, or a mesh with a map of its own.

A part whose material or layers read its wetness already, with the `Wet` layer or `engine/wet` in a shader, is drawn by
those. Any other gets the `Wet` layer on top by itself.

## Glass, water and fog in one look

What you see through several clear things is the mix of all of them, in the order they stand: a coloured pane, the
water behind it and fog between you and both. Put them where they belong and it works, there is nothing to switch on.

- Glass has a `Material` with `TransmissionFactor` 1. Its part's `Color` is the colour it gives over `Thickness` metres.
- A `WaterVolume` is a box of water for a tank. Glass in it and behind it is seen through its water.
- Fog and weather before a coloured pane keep their own colour. Behind it they take the colour of the pane.
- A [`Wormhole`](../system-plans/wormholes.md) may stand under water, and sun comes through panes and water in their colours.

The `Tank` and `Mouth` views of the `LightScattering` demo, keys T and M, show it. A drawn frame bends the picture once, at
the nearest thing. The ray traced ones bend it at each.

## Clouds and fog

`CloudCompute.Scattering` makes thin edges glow toward the sun and the thick middle go dark, for the
clouds of the sky and for those of a `WeatherCompute`. Lamps brighten the clouds of a `WeatherCompute`
round them.

`FogVolume.Scattering` does the same for a fog volume. A lamp inside then lights the whole bank and not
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

- A `SurfaceWetness` does nothing on `Terrain`, which gets wet at a shore with `ShoreWaves` and nowhere else.
- The full path tracer (`PathTraced`), impostors and geometry sent between servers for portals draw a
  material without scattering. A part you see through a portal in one world has it.
- Under water grains do not flash, because water bends light almost as much as they do. That holds for an ocean
  and the eight other bodies that look largest from the eye, and for every river and `Simulated` box.
- A drawn frame has no fog between a body of water and what is behind it. Fog between two coloured panes takes the
  colour of both.
- `ScatterMap` is not read on materials with `TransmissionFactor` above 0, or by a shader of your own.
  There the numbers count alone.
- Thickness is measured with the sun's shadow map. Without shadows there is no light through thin
  parts from the sun.
- Clouds of the sky dome are infinitely far, so no lamp lights them.
