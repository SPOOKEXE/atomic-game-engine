# Rendering profiles, traced light and upscaling

## Choosing a frame

Four of the frames the engine ships draw their world small and build it back up, three
of them with traced light. A world names the one it is drawn with, and a universe's own
document of the same name takes its place. The frames for flat and orthographic games are
in [View modes](VIEW_MODES.md). `Lighting.BouncedLight` and boxes of baked probes give `DefaultPBR` and `RasterUpscaled`
light off the surroundings with no rays: see [Bounced light](BOUNCED_LIGHT.md).

| Profile | Drawn part of each side | Sun shadows | Light off the surroundings | Reflections | Bounces |
|---|---|---|---|---|---|
| `DefaultPBR` | 1 | maps | even ambient | screen space, if asked | |
| `RasterUpscaled` | 0.667 | maps | even ambient | screen space, if asked | |
| `RayTracedPerformance` | 0.5 | rays, every pixel | rays, one in sixteen | rays, one in four | 2 |
| `RayTracedQuality` | 0.75 | rays, every pixel | rays, one in four | rays, every pixel | 4 |
| `PathTraced` | 0.667 | rays, every pixel | one path a pixel | the same paths | 5 |

All four build the picture back up with `fsr2`. Ways to choose:

```lua
game:GetService("Lighting").RenderingProfile = Enum.RenderingProfile.RayTracedQuality
```

- `Lighting.RenderingProfile` is saved with the world and replicated. `WorldSetting` leaves the
  world its own setting. A frame of the game's own is a member of the enum too, from when the
  game loads: `(Enum.RenderingProfile :: any).MyFrame`. A script cannot set a frame that nobody
  has. One that a file names is warned about in the log, and the world is drawn with the game's own `DefaultPBR`, or without one the first of
  the game's frames by name, or without any the engine's `DefaultPBR`.
- A `LocalScript` sets it for its own player alone, as a graphics menu does. The choice
  stands whatever the server says later, until the script sets `WorldSetting`.
- The light is a player's own in the same way: a `LocalScript` that sets `Brightness`,
  `ClockTime`, `GeographicLatitude`, `Ambient` or `OutdoorAmbient` of `Lighting` changes it
  for its own player, until the server changes the same property.
- `client --rendering-profile PathTraced` draws every world that way on one machine. It takes
  a member of the enum, which `--help` lists. A name nobody has stops the client.
- Studio lists the shipped frames beside the universe's own in the viewport's pipeline
  picker and in the render pipeline panel, where one can be opened and copied.

They have the layers of the default frame, and `upscale` between `world-transparent` and
`post`. Each is a short main graph over subgraphs. `engine.lighting.rays` and
`engine.lighting.paths` take the place of `engine.lighting`, so a frame of your own can
hold either. A setting for a node inside a subgraph names the node last:

```
set "indirect" "off" "ray-trace"
```

A part that shows a camera's picture is a view of its own, so in `RayTracedQuality`
and `PathTraced` those are drawn with `RayTracedPerformance`. `camera-graph` on the
`geometry` node names another frame for them. Portals, doorways and mirrors that are
drawn as views of their own use the raster frame.

The `Lighting` demo is made to compare them in: its panel puts any of them on a sunlit
courtyard, a dark hall of mirrors, coloured glass and strips of light, and four more places.

What they cost on an RTX 4090, all passes at 1280 by 720, measured on the device:

| Profile | 4,001 parts, a quarter moving: median, 95th percentile | 131,072 things: fastest frame, medians |
|---|---|---|
| `RasterUpscaled` | 0.26 ms, 0.27 ms | 13.8 ms, 14.4 to 14.5 ms |
| `RayTracedPerformance` | 0.55 ms, 0.57 ms | 13.9 ms, 14.5 ms |
| `RayTracedQuality` | 0.89 ms, 0.92 ms | 14.9 ms, 15.4 to 15.5 ms |
| `PathTraced` | 1.17 ms, 1.20 ms | 16.9 ms, 17.6 to 17.8 ms |

These are from a machine that was also building for other programs, so a range is what
several runs gave, and the fastest frame is the better guide to what the card needs. `just bench suite.engine.render.bench.raylighting` has every pass.

How far each picture is from `reference-trace` at 1280 by 720, with the camera at rest
and sliding (root mean square of the displayed value, one is white):

| Profile | `MirrorRoom` of `Lighting` | `Courtyard` of `Lighting` |
|---|---|---|
| `RasterUpscaled` | 0.427, 0.428 | 0.075, 0.077 |
| `RayTracedPerformance` | 0.042, 0.041 | 0.019, 0.020 |
| `RayTracedQuality` | 0.039, 0.037 | 0.016, 0.017 |
| `PathTraced` | 0.044, 0.041 | 0.018, 0.017 |

Light off the surroundings is all that lights most of the room, so raster leaves it
nearly black. These pictures had four bounces in `RayTracedPerformance` too, and were 2 to
4 percent darker in the room than the reference, which follows light over more. A path now
takes the surface it ends at to be lit as the one before it was. In a model of a half open
white room two bounces with that find 0.89 of the whole light, four without it 0.87. The
pictures have not been measured again.

The card is done with a frame's bounced light when its longest path is, and among leaves a
few paths read many times more of the trees than the rest. `bounce-steps` ends those. One
that has met nothing yet is left out, and the frames before and the pixels around answer for
it; a later one takes what it did not reach to shine as its last surface did. On an RTX 4090 at
1920 by 1080, in the meadow of the Island demo:

| `bounce-steps` | tracing pass | mean light of the picture below the sky, of 255 |
|---|---|---|
| 0 | 1.9 ms | 79.0 |
| 384 | 1.2 ms | 79.3 |
| 256 | 1.0 ms | 78.0 |

Two pictures at 384 differ by 0.2 themselves. To let an ended path see the sky instead makes
the wood about 10 lighter at 256, which is far too much.

Fewer nodes are not less time by themselves. With the scene's own tree in rows of four boxes,
as the meshes' trees are, a path read a third fewer nodes and took no less time for the same
light, so that tree is read in pairs. Its nodes also say which kinds of ray see anything under
them, so the rays towards lights and those that look for glass leave out whole branches.

A sun without light, as at night or in a hall without one, sends no shadow rays.

The images kept for traced light, for each view that uses it:

| Profile | A pixel of the scene | Shown at 1920 by 1080 | Shown at 3840 by 2160 |
|---|---|---|---|
| `RayTracedPerformance` | 66.5 bytes | 34 MB | 138 MB |
| `RayTracedQuality` | 118 bytes | 138 MB | 551 MB |
| `PathTraced` | 148 bytes | 136 MB | 546 MB |

Glass in view adds 64 bytes for each pixel of the size it is traced at.
A view that changes to another profile gives them back.

## Ray tracing settings

`Lighting` can turn rays on for a world and set each part of them one by one, with no frame
of your own to write. Select it in Studio and open `Ray Tracing` in Properties, or set the
same properties from a script on the server:

```lua
local Lighting = game:GetService("Lighting")
Lighting.RaytraceProfile = Enum.RaytraceProfile.Balanced
Lighting.RaytraceBounces = 4
```

`RaytraceProfile` fills in all the settings at once. Every profile draws and traces every pixel
of the view, with no upscaler:

| `RaytraceProfile` | Shadows | Indirect light | Reflections | Glass | Bounces | `BounceSteps` |
|---|---|---|---|---|---|---|
| `Off` | the settings stay as they are, and `Lighting.RenderingProfile` draws the world | | | | | |
| `Performance` | `Full` | `Quarter` | `Half` | `Half` | 2 | 384 |
| `Balanced` | `Full` | `Quarter` | `Full` | `Full` | 3 | 384 |
| `Quality` | `Full` | `Half` | `Full` | `Full` | 4 | 0 |
| `PathTraced` | rays, every pixel | paths, `Full` | the same paths | `Full` | 4 | |
| `Custom` | whatever the settings say | | | | | |

`Performance`, `Quality` and `PathTraced` have the light of the frames `RayTracedPerformance`,
`RayTracedQuality` and `PathTraced`. Those draw fewer pixels and build the picture back up,
so they are faster and softer.

The profile is worked out from the settings and not stored. One setting that differs makes it
`Custom`, and putting it back names the profile again. Choosing `Off` or `Custom` only switches
the rays, as `RaytraceEnabled` does. `Custom` with the settings of a profile reads as that
profile.

| Property | What it does | Default |
|---|---|---|
| `RaytraceEnabled` | whether rays light the world | false |
| `RaytraceMode` | `Hybrid` rasterises surfaces and traces what the rows below name; `PathTraced` follows paths for all of the light | `Hybrid` |
| `RaytraceBounces` | surfaces after the first that light may come off, 1 to 8 | 4 |
| `RaytraceShadows`, `RaytraceGlobalIllumination`, `RaytraceReflections`, `RaytraceRefraction` | the size each is traced at: `Off`, `Quarter`, `Half`, `Full` | `Full`, `Half`, `Full`, `Full` |
| `RaytraceMaxDistance` | `distance` below: metres past which nothing is traced, 0 for no end | 0 |
| `RaytraceUpscaler` | what builds a smaller picture up: `None`, `Temporal`, `FSR1` or `FSR2` | `None` |
| `RaytraceResolutionScale`, `RaytraceSharpness` | how small the picture is drawn for the upscaler, and how much it is sharpened; not used with `None` | 0.75, 0.2 |
| `RaytraceShadowRays`, `RaytraceIndirectRays`, `RaytraceReflectionRays`, `RaytraceRefractionRays` | rays a traced pixel, 1 to 16 | 1 |
| `RaytraceSunSize` | degrees across the sun | 0.53 |
| `RaytraceBounceSteps` | tree nodes a bounced path may read, 0 for all | 0 |
| `RaytraceReflectionRoughness` | rougher surfaces send no ray for a reflection | 0.6 |
| `RaytraceOcclusionOnly`, `RaytraceOcclusionDistance` | only how open a surface is, within so many metres | false, 3 |
| `RaytraceLightCache` | `light-cache` below: paths end at [light kept by place](#light-kept-by-place) | true |
| `RaytraceRestDistance` | `rest-distance` below | 100 |
| `RaytraceDetail` | `far-detail` below | 1 |
| `RaytraceMaxTriangles`, `RaytraceBrightestRay` | `most-triangles` and `brightest-ray` below | 1,048,576, 32 |
| `RaytraceHistoryFrames` | frames a pixel averages, 1 to 256 | 32 |
| `RaytraceDenoisePasses` | times a pixel is blended with its neighbours, 1 to 6 | 5 |

Studio hides the settings that do nothing as the others are: all of them while the rays are
off, and the sharpness without an upscaler.

Without an upscaler edges are not smoothed. `Temporal` with a `RaytraceResolutionScale` of 1
draws every pixel too and smooths them.

A number out of its range is held to it. `PathTraced` has one size, rays and bounces for
all light but glass, those of the global illumination, and takes `Off` for `Quarter`.

Two of them trade a faster picture for one that settles over time. A lower size has rays
in fewer pixels and fills in the rest from the pixels around, and `RaytraceHistoryFrames` keeps
adding frames while the view rests. Both blur sharp mirrors first, so keep
`RaytraceReflections` at `Full` where a mirror fills the view.

What a world is drawn with, the first that applies:

1. `client --rendering-profile`, and the choice made in Studio's picker.
2. The player's own choice of ray tracing, `scene::PlayerGraphics`, which no script reads or writes.
3. A `Lighting.RenderingProfile` that a player's own script set.
4. The ray tracing settings of `Lighting`, when they are on.
5. `Lighting.RenderingProfile` as the world has it.
6. The world's own setting.

The player's choice is one of five:

| Choice | Draws with |
|---|---|
| Game's choice | what the rest of the list says |
| Off | a frame that traces no rays, by the next list |
| Performance, Quality, Path traced | `RayTracedPerformance`, `RayTracedQuality`, `PathTraced`. The game's ray tracing settings do not apply |

A player who turns rays off, and a machine that cannot trace them, get the first of these:

1. The frame the game asked for, when it traces none.
2. `Lighting.RenderingFallback`, which the author picks for this. It is saved and replicated, and a
   joined player's script cannot change it. Studio lists only frames without rays. One that
   traces is passed over, with one warning in the log.
3. The game's own frame behind its ray tracing settings, when it traces none.
4. `RasterUpscaled`, or `DefaultPBR` on a machine that cannot run it.

A frame traces when it has a `ray-trace` or `path-trace` node, in a subgraph too, or when the frame
it names for cameras or doorways does.

A game with a frame of its own keeps it: the three traced choices are refused, and Off still
applies. To keep your picture, give your frame a name of its own. One with the name of an
engine frame counts as the engine's. A refused choice that an old settings file holds draws
what the game asked for.

They are saved and replicated, and the server's word holds: a joined player's script cannot
change them, so a graphics menu sets `RenderingProfile`. The pictures of cameras in the world
stay on `RayTracedPerformance`.

The settings were a `RaytraceOptions` instance under `Lighting` before. Saved worlds and scripts
that have one work as they did. The first one under `Lighting` goes before the settings
`Lighting` has of its own, even while it is off, and the properties above read and write it.
Studio says so in Properties. To do without it, delete it and set the properties again.

## The `ray-trace` node

The rasteriser still draws every surface. From there, rays answer three questions for
the lighting: what of the sun is seen, what light comes off the surroundings, and what
a reflection shows. Lamps and local lights keep their raster shadows on the surface the
camera sees; bounced light counts them all.

| Setting | What it does | Default |
|---|---|---|
| `shadows`, `indirect`, `reflections` | `off`, or the size traced at: `full`, `half`, `quarter` | `full`, `half`, `half` |
| `shadow-rays`, `indirect-rays`, `reflection-rays` | rays a traced pixel | 1 |
| `indirect-kind` | `bounce` finds the light, `occlusion` only what blocks the ambient | `bounce` |
| `occlusion-distance` | how far away something still occludes, in metres | 3 |
| `bounces` | surfaces after the one seen that light may come off | 1 |
| `bounce-steps` | tree nodes one path of bounced light may read, 0 for all; `RayTracedPerformance` has 384 | 0 |
| `reflection-roughness` | rougher surfaces reflect their bounced light and send no ray | 0.6 |

## The `path-trace` node

It finds all of a surface's light by following paths, with the same shaders as
[`reference-trace`](../future-work/MISSING_ENGINE_FTRES.md): one path tracer, two
uses. The sun has a shadow ray of its own at full size, so its edge stays sharp.

| Setting | What it does | Default |
|---|---|---|
| `scale` | `full`, `half` or `quarter` of the scene's size | `full` |
| `rays` | paths a pixel | 1 |
| `bounces` | surfaces light may come off, counting the one seen | 3 |

## Settings both have

| Setting | What it does | Default |
|---|---|---|
| `sun-size` | degrees across the sun, which sets how soft shadows get | 0.53 |
| `distance` | metres past which the raster light stands, 0 for never; it is flat, so hills past it lose their shade; a camera with parallel rays has no such end | 0 |
| `rest-distance` | metres past which a rough pixel sends its rays every other frame, 0 for never | 100 |
| `far-detail` | 2 keeps things twice as detailed as they need to be far off, 0.5 half | 1 |
| `most-triangles` | triangles rays may meet at a time | 1,048,576 |
| `refraction` | the size of what is seen in and through glass, `off` to bend the picture behind it instead | `full` |
| `refraction-rays` | rays a pixel of glass | 1 |
| `brightest-ray` | the most light one ray may bring; lower has fewer specks and less light | 32 |
| `history` | frames averaged while things move, four times as many at rest | 32 |
| `blur` | passes of the blur, each twice as wide | 5 |
| `light-cache` | `on` lets paths end at [light kept by place](#light-kept-by-place), `off` follows each to its end | `on` |

A ray or two a pixel is mostly noise. Each answer is averaged with the frames before
and blurred along surfaces, the more the less is known of a pixel. This is
[SVGF](https://cg.ivd.kit.edu/publications/2017/svgf/svgf_preprint.pdf), with three
changes: a shadow is never blurred wider than its own soft edge, where a dozen frames
are known the history of a shadow or a mirror stays unblurred, and old light is scaled
when the light changes. The averages are
kept in few bits and rounded up or down by chance, so that a slow change is not lost.

What a mirror shows is followed by where on it the last camera saw the same thing, worked
out from how far off that is and from how the mirror bends, so the picture in a ball does
not trail when the camera moves. Only history of a thing as far off counts, and the blur
stops at the edges of things in the picture. The sun's shadows there take a ray of their own,
to the sun's middle, and no history at all: they are whole in the first frame, with a sharp
edge. A sun more than 1.1 degrees across has soft ones there, found by chance as before.

Light off the surroundings that changes by less than its own noise shows in the pixels
around as two averages, one of 8 frames and one of them all, that move apart. The old
light is then scaled to the new, so a view at rest follows a lamp in about 32 frames.
Changes under 4 percent of the light, and mirrors, take as long as `history` does.
[ReBLUR](https://developer.download.nvidia.com/video/gputechconf/gtc/2020/presentations/s22699-fast-denoising-with-self-stabilizing-recurrent-blurs.pdf)
and [ReSTIR GI](https://research.nvidia.com/publication/2021-06_restir-gi-path-resampling-real-time-path-tracing)
were read and not built.

A room whose light comes in at a mouth of a wormhole is lit from one small part of what is
round it, which rays sent by chance seldom find. Up to half of the rays off such a surface are
aimed at a place in an opening, more the wider it looks from there, and count for less in
turn, so the light is as bright as before with fewer blotches.

## Light kept by place

Most of a path's cost comes after the second surface it meets, for light too spread out to show
where it came from. So a view keeps the light that falls on small cubes of its world, and its
paths end at the first cube that is known:

- A cube is 25 centimetres wide up to 8 metres from the eye and twice as wide each time the
  distance doubles. It keeps the light of each of six ways to face apart.
- 36,864 paths a frame look for that light, whatever the size of the picture: three of four
  off the surfaces in view, the rest round the eye. They end in cubes too, so the light in
  them has come off any number of surfaces. One that finds no known cube goes on for up to four
  bounces more than the picture's own.
- A path of the picture ends at a cube only where it stands for more than the cube holds, and
  never at a mirror or a very smooth surface. The surface the camera sees has none of its own
  light from there.
- Where a wall goes through a cube, a short ray asks whether a place is on the same side of it
  as the light that was kept.
- While lights change or move, and for 16 frames after, cubes average 12 paths where they
  average 32 at rest. A cube that gets four paths in one frame then goes by those alone, so
  one near the eye follows a lamp at once and one in a wide hall stays free of blotches.
- A cube nothing came by for 60 frames is given up.

A table of 262,144 cubes takes 10.5 MB for each view and never grows. With no room left in it
paths go on as they would without. `reference-trace` has no code that reads it.

At 1280 by 720 with every pixel drawn and traced, on an RTX 4090 that other programs used too,
the fastest frame's rays, without the blur. Each row is one run that switched it on and off
every 32 frames:

| Demo | Frame | `off` | `on` |
|---|---|---|---|
| `PathTracedRoom` | `RayTracedQuality` | 1.5 ms | 0.7 ms |
| `RayTracedCourtyard` | `RayTracedQuality` | 1.7 ms | 1.0 ms |
| `RayTracedCourtyard` | `PathTraced` | 5.9 ms | 2.4 ms |
| `NeonMirrorHall` | `RayTracedQuality` | 9.8 ms | 9.6 ms |
| `MixedForest` | `RayTracedQuality` | 2.4 ms | 2.7 ms |

A hall of mirrors spends its time on the way to the first surface that is no mirror, so it wins
little. Foliage keeps no light of its own, as it has more cubes than there are paths for, and a
wood pays a little for what it does not use: switch it off for a world that is all wood.
`PathTracedRoom` is also nearer to `reference-trace`: off by 0.040 where it was 0.050, as light
went off four surfaces at most and its corners were too dark. A room lit through a door is
lighter for the same reason.

## Large views

What rays meet is thinned by how large it looks from the camera:

- a mesh is swapped for a coarser copy whose surface is off by less than a pixel
- a thing less than 24 pixels across wears the average colour of its textures, but for
  cutouts, tile sets and images drawn on the device
- a thing less than a pixel across is left out, unless it glows
- past `most-triangles`, everything gets coarser by steps until it fits. Skinned things
  cannot, so a crowd takes at most half of the budget from the rest
- each batch of foliage is a box of haze, as thick as its crowns on average, over a thinner
  one in the colour of its stems. A leaf in it is hidden by its own plant as much as the
  mesh hides itself, and lets light through as its species does. Within 512 metres, or
  a shorter `Lighting.ShadowDistance`, plants'
  shadows come from the sun's maps, leaf by leaf in the near one and from
  [impostors](IMPOSTORS.md#shade-alone) where a map is coarse
- a camera with parallel rays sees everything at one size, so there all of this goes by
  how much its picture holds
- where rays see the sun, the sun's middle and far maps hold plants alone. Glass,
  particles and mirrors past the near map, about 96 metres, get no shadow from parts there

Smooth ground has a copy of its own for rays, with half the detail of the drawn one or
less. Its cells get wider with their distance from the eye, so ground out to 120
kilometres takes the same order of triangles as a few. Rays meet 524,288 triangles of
it at most, beside `most-triangles`: past that it gets coarser, and then ends nearer. While
a new set is on its way in, both together may be twice that. Light that comes from below
the horizon past its end is that of level ground under the sun and the sky. In every profile but
`reference-trace` the ground the camera sees is the drawn one, and rays only light it, so
the coarse copy shows in shadows, bounced light and mirrors alone. A place of the drawn
ground that is under the copy starts its rays above it. `reference-trace` sees the ground
with rays, so its copy is finer and holds up to 2,097,152 triangles.

On an island 120 kilometres across, seen from eye height and from 1,500 metres up, rays
hold 436,356 and 260,152 triangles of ground in 48 megabytes, and up to 100 while it is
dug. The tracing pass takes 1.2, 2.3 and 6.6 ms there, on the card and at the size
of the table above, from `RayTracedPerformance` to
`PathTraced`, and 0.7, 0.9 and 1.7 ms from above. While the eye moves or somebody digs,
workers make the pieces of the copy, and the drawing thread only takes in a few finished
ones a frame: 0.1 ms in the middle frame and half a millisecond at worst, on a Ryzen 9
9900X. The
drawn ground goes first, and dug ground is in the rays at most a few frames after it.
What only the traced presets hold is let go 240 frames after the last of them was drawn.
From then on they cost nothing.

The wide scene above is 131,072 things on sixteen kilometres of ground. About a third of
them are left out, and rays meet 715,559 triangles for the rest. From `RayTracedPerformance` to `PathTraced` the tracing pass takes 1.0, 1.7 and 3.8 ms in its fastest
frame, and its blur 0.15 to 0.4 ms. Drawing the things takes 10 ms or more in every
profile, and `RasterUpscaled` also draws them into the three shadow maps of the sun. At 640 by 360 the picture of `RayTracedQuality` is about 0.08 from
the reference, still or moving: more than in the yard, as most things are a few pixels.

`just bench suite.engine.render.bench.rayarrival` measures a world that streams in, 1,024 things a frame. Bringing
the traced scene up to date then took 19 ms in the middle frame, 60 ms in one of fifty
and 177 ms at worst, in a development build on a busy machine. One thing that comes or
goes takes 30 ms there.

Things that come, go and jump change the rays' tree where it stands, up to 256 of them a
frame, those that rays do not meet yet first. An eye that walks, runs or flies over the
island demo changes up to 720 boxes of plants a frame, most of them only in size. That
takes 0.03 to 0.4 ms in the middle frame and 1.5 ms at worst, on one thread of a Ryzen 9
9900X. A cut to another place takes one frame of 5 ms.

A skinned thing takes a new pose for rays once the last one looks wrong: when a corner could
be more than half a pixel from where the picture has it, or more than an eighth of one after
four frames. One that only walks keeps its pose. Past 32,768 triangles a frame

- the nearest that move, as many as fit together in half of that and at least one, are never
  more than half a pixel behind their picture
- the largest errors come next
- nothing waits longer than four frames and then `4 * W / 32768` more, where W is the
  triangles of all that have been due as long as it has, its own among them. A crowd of 200
  with 2,592 triangles each takes its turn within 68 frames

## What a world, a camera or a part refuses

`Lighting`, a `Camera` and a part each have a `RenderFeatureEnableMask` and a
`RenderFeatureDisableMask`, sums of the bits below. Every feature starts on. The world's
word is taken first, then the camera's, then the part's, and a later one goes over an
earlier one: a camera that requests what the world refuses gets it. Within one object a
refusal beats a request.

| Bit | Feature | Read from | Without it |
|---|---|---|---|
| 1 | `Shadows` | world, camera | the sun, lamps, plants, terrain and clouds cast none, with maps and with rays |
| 2 | `AmbientOcclusion` | world, camera | corners are as bright as open ground |
| 4 | `Emission` | world, camera, part | the surface does not glow |
| 8 | `Reflections` | world, camera | no screen-space or traced reflections, and mirrors draw no picture; the sky still shines on smooth surfaces and water |
| 16 | `Refraction` | world, camera | glass and water are seen straight through, and what is behind them does not bend |
| 512 | `Displacement` | world, camera, part | height maps give the surface no depth |
| 1024 | `ComputeEffects` | world, camera, part | the node that `ComputeEffectNode` names does not run for it |
| 2048 | `PostProcessing` | world, camera, part | see below |

`MotionVectors` (32), `RayTracing` (64), `OcclusionCulling` (128) and `TwoSided` (256) are
not used. Saved worlds hold them, so the bits stay.

- `PostProcessing` refused by the world or the camera takes away bloom, depth of field,
  god rays, lenses, a script's `RenderPass`es and `Lighting.PostProcessShader`, in whose
  place the engine's own last step runs. Exposure, tone mapping, antialiasing and
  upscaling stay. A part's bit is about its `PostProcessEffectNode` alone.
- A mirror, a portal or a doorway shows its picture under the policy of the camera that
  looks and of the world it shows. The masks of a `SurfaceCamera` are not used.
- `CrownShade`, which darkens the inside of a tree's crown, is part of how a crown is
  shaded and stays without `Shadows`, as ambient occlusion does.
- `PathTraced` carries reflections and glass in its paths, so `Reflections` does not
  apply to its surfaces, nor `Refraction` to what its paths go through. `Shadows` does.

## Known limits

- How wrong a pose looks is taken straight from the eye. A mirror that enlarges, and the long
  shadow of a far crowd that ends close by, can show one that is a few frames old.
- A world too large for one map of the sun has a near map, 96 metres each way from the
  eye, and a far one over all of it. A world of more than 4 kilometres from corner to
  corner has a middle map between them, 1,000 metres each way. Each is 2,048 texels wide,
  so a texel of the middle map is about a metre, and one of the far map 11 metres in a
  world of 16 kilometres. A thing narrower than a texel of a map casts no shadow into it. Past the
  middle map a tree or a house has no shadow, and a hill has one.
- In the middle and the far map a heavy mesh a few texels wide casts a coarse copy of
  itself, of about the same outline.
- The middle and the far map are kept while nothing in them changes, each by itself. The
  middle one is drawn again when the eye has gone 8 metres. Either is when a part in it
  moves, when a plant or the ground does, and in every frame in which the sun turns. A part
  that bones, a deformer or a shader bends, or that has levels of detail, has the maps it
  is in drawn in every frame. One as large as a person, within some 65 metres of the eye, is
  in the near map alone, so the shadow it throws from a high cliff into the valley is
  missing. The near map is drawn in every frame.
- Plants stand still in the middle and the far map. They sway in the near one.
- Under a sun 5 to 15 degrees high, a strip of ground about two and a half texels of the
  middle or the far map wide stays lit behind a ball, between it and its shadow.
- `fsr2` loses posts and wires thinner than a pixel while the lens zooms, most of all with
  parallel rays. They come back when it holds still. `temporal` softens them and keeps them.
- Under `fsr2`, edges seen through a pane that rides with the camera, such as a car's window,
  have more steps at speed than at rest: the pane counts as smoke does, and old frames
  count for less there.
- Rays run as compute shaders on any device. SDL_GPU has no hardware tracing.
- Light kept by place is an average over a cube. A shadow or a colour smaller than that is
  missing from light that came off two surfaces or more, and from what a rough surface mirrors.
- When a lamp goes out its bounced light fades over about half a second, a little faster than
  without `light-cache`.
- When more things come than can be hung into the rays' tree one by one, a new tree is
  built beside it over some frames and then put on show in one. With 300 things jumping far
  away in every frame, that frame takes 17 ms among 21,000 things and 50 to 70 ms among
  100,000. With 100 a frame no new tree is built and the worst frame is 1 to 4 ms.
- A part with a shader or a ground material is one plain colour to a ray: the average of
  what it shows from its six sides. The light it throws on other things is right on the
  whole, but in a traced mirror and in the `reference-trace` frame its pattern is missing.
  Seen by the camera it looks as in the raster frame.
- That colour is found some frames after the part appears, and is middle grey until then.
  It is taken once, so a shader that changes with time keeps the colour it had. A new
  value of one of its parameters has it taken again, but at most every 30 frames while
  the value keeps changing.
- A shader that glows gives rays no light. One that cuts holes, or is a whole program of
  its own, leaves the part the colour it has without the shader.
- Smoke or a particle is drawn over the traced picture as in the raster frame, and is not
  lit by rays. So is glass where `refraction` is `off`.
- Glass bends light by its `Ior` where it has a `Thickness`. The sun and lamps are looked
  for straight through it: it throws a coloured shadow, and no bright patterns. The shadow is as dark
  as the light's way in the glass is long, with `Thickness` metres for the whole colour. An image on
  such a part counts by its mean. Without a `Thickness` each side takes the colour once.
- The raster frame draws the same coloured shadows of the sun, of glass and of blended parts, with
  these limits. They end with the near map, 96 metres from the eye in a large world. They fall on solid
  things and on water, not on other clear parts, on smoke, or in what mirrors, doorways and wormholes
  show. Parts that only the device moves, such as debris, throw none, and no lamp does.
- Glass with a colour gives it to what is seen through it in the raster frame too, by the same rule:
  once without a `Thickness`, else by the metres the look goes in it, and panes in a row multiply. A
  built-in block and a ball bend that way as rays do, and any other mesh counts the straight one, so
  its colour fades to its rims. Of panes in a row only the nearest shows its own light. Haze in front
  of coloured glass keeps its own. An eye within
  a solid pays for the metres to its far side. A view that refuses refraction shows no colour.
- Mirrors, doorways and wormholes show that colour as well. There a block takes light by all of its
  depth, also where something stands in it, and glass close beside the far mouth of a ball does not
  colour the world behind it.
- Clear parts with a `Thickness` may stand in one another: water in a glass, or a ball of ice in
  both. The one a ray came into last rules where they overlap, up to three deep. Where two only touch,
  light crosses both sides at once.
- Lights and exact mirrors seen in clear glass or in a smooth mirror are of one frame alone,
  so they are sharp and leave no trail as things turn. The light on the surfaces seen there is
  averaged and blurred, and follows a turning glass within 16 frames.
- Glass shows what rays find behind it, so smoke and particles behind traced glass are not seen
  through it.
- Water the camera sees itself is drawn over the traced picture as in the raster frame. It mirrors
  what is in the picture and the sky, not what rays would find.
- Behind traced glass, in a traced mirror and by bounced light, rays meet a `WaterBody` that is a
  rectangle, an ellipse or an ocean: its colour, its waves and its bed, as light bends to it. They
  meet the six bodies that look the largest from the camera, an ocean always among them. Waves tilt
  the light there and do not raise the surface. Rays go by a river, foam, wet ground and the net of
  light on the bed.
- Water that fills a glass tank is a body with the size of the inside. The raster frame draws only
  its top, so its sides show in traced glass alone.
- Rays also answer for a thin doorway the camera sees itself, at the size and with the rays of
  `refraction`. What stands past it then has the light it has when the camera is there. Smoke and
  particles past it are drawn over that as in the raster frame. The doorway is drawn as in the raster frame, lit without bounced
  light, where `refraction` is `off` or `distance` is not 0, past the four pairs that look the
  largest, and in a world with plants, with a river or with more than six bodies of water.
- A round mouth the camera sees itself is drawn as in the raster frame. What it shows is lit without
  bounced light, and so is a thin ring round a ball.
- Behind traced glass, in a traced mirror and by bounced light, rays go through a `Wormhole` whose
  mouths are thin doorways or balls and come out at the other mouth, in the water there if there is
  any. They know the four pairs that look the largest from the camera. A ball bends them as in the
  raster frame. A thin doorway with a deep throat takes them straight on, without its bent rim.
  Rays go by a torus, a cylinder, a thick box and a thick prism.
- A doorway to another world shows rays the picture the frame made of that world, one doorway at a
  time and only while the camera sees the doorway itself. Rays go by a ball to another world.
- The sun, lamps and the light of a sky picture are looked for straight on, as if no mouth were
  there: they reach the other side after a bounce alone, and a doorway throws no patch of sun.
- A pane before a mouth stays before it where rays answer for the glass. The raster frame draws the
  mouth over it.
- Clouds shadow the ground in the `ray-trace` frames, not in `PathTraced`.
- The camera sees every plant as the raster frame draws it. A traced mirror shows a wood
  as the boxes of haze rays meet: a band the colour of its leaves over one the colour of
  its trunks, about as light as the wood is, with no tree in it to be seen. All plants up to
  two metres high that stand over the same ground of a square of 64 metres are one such box,
  whatever their kinds, so a ray pays once for a verge of twenty species. Plants leaf by
  leaf cost too much there. In a mirror that fills a 2560x1440 view, five metres before a
  wood of 7,200 trees over 40,000 tufts of grass, haze takes the rays of
  `RayTracedQuality` from 0.7 to 5.1 ms and those of `RayTracedPerformance` from 0.2 to
  0.8 ms, on an RTX 4090 with no game running. Its clock was not read, so a card at
  full clock may be faster. Real trunks alone took `RayTracedQuality` 32 ms, and real
  plants over 50 ms.
- Under a closed wood haze lets in too much light: `RayTracedQuality` has the leaves there
  about four times as light as `reference-trace`, which is dark green for almost black.
- `reference-trace` has every plant itself, in the finest mesh of its species, as it stands
  without wind. Compare a profile with it in still air. It has no distance past which a
  species is hidden, and a leaf's light through is even on all sides, where the raster one is
  brighter against the sun.
- It holds up to 196,608 plants, in whole batches and the nearest first. The rest are boxes of haze
  there too, and the log says once how many. The plants are held only while such a frame is
  drawn, and for 240 frames after.
- Smooth ground shows a ray the average colour of each layer's images, with the layers in
  the same places as the drawn ground has them. Two views of one world share one copy,
  which is finest around the first of them.
- Far off, the copy may be a cell off the drawn ground, about a sixteenth of the way from
  the eye. A ridge or a pit smaller than that casts a rough shadow or none, and a lamp
  closer to a surface than that is not blocked by ground.
- `reference-trace` shows that copy itself, so far slopes that the sun only grazes have
  single dark triangles in it. The other profiles do not show them.
- Fast camera motion leaves mirrors a little grainy: they keep eight frames then. In
  `RayTracedPerformance` the edges in a curved mirror are also jagged, as reflections
  are traced at half size.
- An orthographic or oblique camera works in every profile. Its mirrors show one direction,
  as a real one seen from very far away would.
- `ray-trace` cannot feed the capture outputs of `deferred-lighting`; the frame is
  refused with that reason.

## Drawing small and building back up

A view can draw its scene smaller than it shows it. The interface, adornments and
everything after the `upscale` node are still drawn at the size of the view.

## Choosing an upscaler

The first of these that names an upscaler decides: the player's own settings in the
[client](../../mono.client/docs/Upscaling.md) or Studio, then `Lighting`, then the frame. A server's settings write
`Lighting`. Any built-in 3D frame can be upscaled, traced or not, and so can a frame of your own that ends in a tone
map.

| `Lighting` property | Meaning | Default |
|---|---|---|
| `Upscaler` | `Enum.Upscaler`: `Default` (the frame decides), `None`, `Temporal`, `FSR1`, `FSR2`, `Neural`, `DLSS` | `Default` |
| `UpscaleRenderScale` | the drawn part of each side of the target, or 0 for the usual one | 0 |
| `UpscaleTargetLines` | the lines the picture is built up to: 720, 1080, 1440, 2160, or 0 for the window's own | 0 |
| `UpscaleSharpness` | 0 to 1 | 0.2 |

The four are saved and sent to clients. A `LocalScript` that sets one changes it for its own player. With `Default` the
other three do nothing.

| Upscaler | Drawn sizes it takes |
|---|---|
| `Temporal` | 100, 77, 67, 58, 50, 33, 25 % |
| `FSR1` | 77, 67, 58, 50 % |
| `FSR2`, `DLSS` | 100, 67, 58, 50, 33 % |
| `Neural` | 50 % |

- Another size moves to the nearest in the list.
- A target keeps the window's shape. The picture is built up to it and then fitted to the window, and the interface
  stays at the window's size. `None` with a target above the window draws more pixels than are shown.
- An upscaler that cannot run gives way to the next best: `DLSS` to `FSR2`, the others to `Temporal`. The log and
  the settings say why.
- A frame that cannot be upscaled is drawn as it is, with a warning in the log.
- These go before `RaytraceUpscaler`.

## The `upscale` node

Every image a view node draws before `upscale` is held at `scale` times the view's
size. Every node after it works at the full size. A frame has at most one.

| Setting | Values | Default |
|---|---|---|
| `method` | `none`, `temporal`, `fsr1`, `fsr2`, `neural`, `dlss` | `temporal` |
| `scale` | the drawn part of each side, 0.25 to 1 | 0.667 |
| `sharpness` | 0 to 1 | 0.2 |

A scale of 0.5 draws a quarter of the pixels. A scale of 1 with `temporal` is
antialiasing.

| Method | What it is | Good for |
|---|---|---|
| `temporal` | The engine's own. It moves the camera inside a pixel each frame and adds the frames up. | Most games. It is the default. |
| `fsr2` | AMD FidelityFX Super Resolution 2.2.1. It works the same way with more passes. | Fine wires and patterns that hardly move. |
| `fsr1` | AMD FidelityFX Super Resolution 1. It enlarges one frame by its edges. | Where the picture may not lag at all. Thin things flicker. |
| `neural` | The engine's own network. It decides for each pixel how much of the history to keep and which new samples to take. It draws half of each side, whatever `scale` says. | The nearest picture of those that run on any card, moving or still. Fast small things leave faint trails. |
| `dlss` | NVIDIA Deep Learning Super Sampling, a network of theirs. | NVIDIA cards, in a build that has it. |
| `none` | Nothing. The scene is drawn at the view's size, whatever `scale` says. | Seeing and measuring a frame as it is. |

The subgraph `engine.upscale` holds the node with the motion it needs. Put it
between the finished scene and the post effects of a frame:

```
node "temporal" "composite" view
set "graph" "engine.upscale"
reads "wormholed" "colour"
reads "volume-lit" "opaque"
reads "depth"
reads "ordered-entities"
reads "lod-instances"
writes "upscaled" "result"
set "scale" "0.5" "upscale"
```

`opaque` is the scene before anything translucent. Where the two differ, such as
in smoke and particles, old frames count for less, because a particle has no
motion of its own to follow. A pixel that a spark has left forgets what it held of it.

`mark` is an optional image that says the same outright, for `temporal` and `fsr2`:
0 where old frames count as always, 1 where next to nothing is left of them. A pass
that draws something whose surface moves without motion vectors can write it.
`water-motion` writes it for [water](WATER.md).

A script's pass that draws on the screen and not in the world has neither a motion nor a
mark. With [`ScreenFixed`](RENDER_CAMERAS.md#what-stays-with-the-screen) it is drawn after
`temporal` and `fsr2` and never meets their history.

## The `velocity` node

`velocity` writes how far each pixel moved since the last frame, as a part of the
image. The camera's motion comes from the depth. Opaque parts that moved, posed
their joints or deformed are drawn over it with where they were. It does nothing
when no node reads its image.

The bodies of a `GpuBodyField` are drawn over it too, while any of them moves. The
field then keeps the places they were last drawn at, 80 bytes a body. A body in its
first frame has the camera's motion alone.

## Depth in a frame of your own

- Read `linear-depth`. It holds metres straight ahead of the camera, and is right to a centimetre tens of kilometres
  off. A `Pass` gets the same as `i.Depth` and `Depth(uv)`.
- A `raster` or `dispatch` node with a shader of its own may read `depth` too. It gets a copy that runs from 0 at the
  near plane to 1 at the far one, and matrices that agree with it. The copy costs an image and a pass, and it is
  coarse far off: with a near plane of 0.1 m a step of it is 0.6 m at 1 km and 190 m at 18 km.
- The engine itself keeps the depth of a scene the other way round, 1 at the near plane and 0 at the far one. The
  Studio's preview of `depth` turns that into a grey that gets lighter with distance, black at the near plane. No
  script meets the engine's way round: in a `ShaderScript`, `gl_FragCoord.z` and `gl_FragDepth` are 0 at the near
  plane and 1 at the far one, as they always were. A `layout(depth_less)` or `layout(depth_greater)` is about these
  values too.

## What each view remembers

Each view, portal, viewport and render camera keeps its own history. It starts over
after any of these:

- the camera jumps more than 10 metres or turns more than 45 degrees in one frame
- a script reports a camera cut
- the world, the pipeline, the size or the camera's kind of projection changes
- the picture grows or shrinks by more than 1.5 times in one frame, or its middle slides by more than half a picture.
  A smaller change, as in a zoom, keeps the history, and so do near and far planes that move
- the view was not drawn for 240 frames, which also frees its images

Inside a view, a pixel starts over when something else stood there last frame, or
when the thing it was following has gone by.

A still scene keeps drawing until its picture has settled, two rounds of the
camera's jitter, and then rests: 64 frames at a scale of 0.5. A traced frame draws
twice its `history` after the last change.

## What each costs

`just bench suite.engine.render.bench.upscale`, on an RTX 4090 and a Ryzen 9 9900X: 4,001 parts at 1280 by
720, a quarter of them moving, drawn at half of each side. Device time of the
fastest of 60 frames with the card at full clocks. The same passes take up to
fifteen times as long while the card saves power, so compare the rows, not a
row with another machine's.

| Frame | All its passes | `velocity` | `upscale` |
|---|---|---|---|
| Full size, no upscaling | 0.17 ms | | |
| `fsr1` | 0.18 ms | 0.015 ms | 0.030 ms |
| `temporal` | 0.19 ms | 0.015 ms | 0.042 ms |
| `fsr2` | 0.22 ms | 0.015 ms | 0.075 ms |

The `upscale` pass alone in the Workshop demo, from half of each side, median of 163 frames at 2550 to 2640 MHz:

| Target | `temporal` | `fsr2` | `neural` |
|---|---|---|---|
| 2560 by 1440 | 0.18 ms | 0.30 ms | 0.73 ms |
| 3840 by 2160 | | | 1.64 ms |

The scene in the first table is so cheap that drawing it small saves nothing. Upscaling
pays when a pixel costs more, as it does with traced light.

Finding the rows that moved takes the processor 0.5 ms for 100,000 rows that
stand still and 2.4 ms when all of them move.

The error against the same scene drawn at 16 samples a pixel, from half of each
side at 256 by 160 (root mean square of the displayed value, one is white):

| Picture | Still for 96 frames | While a part crosses it |
|---|---|---|
| Full size, no antialiasing | 0.022 | |
| `fsr1` | 0.035 | |
| `temporal` | 0.015 | 0.015 |
| `fsr2` | 0.010 | 0.018 |

Built up to twice the view's size and fitted to it, the still picture is nearer: `none` 0.014, `fsr1` 0.018, `temporal`
0.012, `fsr2` 0.009. A target of 1.5 times made `fsr2` worse, 0.012.

DLSS takes no picture that small. At 640 by 400 it has 0.008 where `temporal` has 0.012.

`UpscaleGpu.cpp` and `DlssGpu.cpp` hold these and the histories to limits.

## The network of `neural`

It was trained on the built-in demos against the same frames drawn at 16 samples a pixel. On eight demos it never saw, its
error is 27 % less than that of `temporal` settled and 26 % less moving, and 14 % and 13 % less than that of `fsr2`. The
weights are in the shaders and are ours, and
[scripts/neural-upscaler](../../scripts/neural-upscaler/README.md) trains it again. A browser gets `temporal`, because a
pass of the network writes seven images and [WebGPU](https://developer.mozilla.org/en-US/docs/Web/API/GPUSupportedLimits)
promises four.

It takes the place of the fixed rules by which `temporal` mixes a frame with the history, and carries a small state of
its own from frame to frame. **It never paints.** For each output pixel it answers how much of the history to keep and
which nearby samples of this frame to take, so a wrong answer is blurred or aliased and never a colour that was not
drawn.

`neural-gather.comp` tells it, for each drawn pixel:

| input | from |
|---|---|
| this frame's colour, and where in the pixel it was sampled | the scene and the camera's jitter |
| the history's colour here, and how many frames are in it | the last output, moved by the velocity |
| whether this place was hidden before | the last depth against this one |
| the darkest and lightest it was around here lately | a box of colours that closes bit by bit, for things thinner than a drawn pixel |
| how the thing moves by itself, and how that changed | the velocity less the camera's part |
| its own state | its last output, moved the same way |

Two layers of 24 channels at the drawn size and one that answers: 13,752 multiply-adds a drawn pixel. It learnt from
runs of frames, and from drawn fences, bars and discs, since most frames miss thin things. It takes 0.73 ms at 1440
lines and 1.6 at 2160 on an RTX 4090.

- Entity ids were left out: the depth already tells where one thing covered another.
- The inputs of a thing's own motion brought no gain that could be measured. They stay, as they cost next to nothing.
- `neural-gather.comp` also makes four numbers of the camera's motion. The network that ships does not read them. What
  is to come of them is in the [plan for the neural picture](../system-plans/neural-picture.md).
- `fsr2` is still better on two of the eight demos when settled, RainYard and Workshop.
- Fast small parts leave short faint trails, weaker than those of `temporal`. `fsr2` leaves none.

## DLSS

NVIDIA's files are not in this repository. To build with them:

1. Clone [NVIDIA/DLSS](https://github.com/NVIDIA/DLSS) and read its licence. Using it accepts it.
2. Configure with `-DMONO_DLSS_SDK=<the clone>`.
3. In a release, put `libnvidia-ngx-dlss.so.*` or `nvngx_dlss.dll` from the SDK's `rel` folder beside the program. The
   one in `dev` may not be passed on.

What the [licence](https://developer.download.nvidia.com/gameworks/NVIDIA-RTX-SDKs-License-23Jan2023.pdf) asks of who
releases a game with it (read it yourself, this is no legal advice): the library goes out only inside an application and
never under an open source licence, NVIDIA is told before a commercial release, and their marks are shown.

- It draws from 50 to 100 % of each side, or a third. Any other `scale` on a node is drawn with `temporal`.
- NVIDIA's runtime starts once in a process. A second graphics device gets another upscaler.
- On its start it runs the driver's own `nvidia-ngx-updater`.
- After a network failed to start, as on a card with no memory left, NVIDIA's library can crash when the program ends. The
  picture falls back before that.
- Only Linux was built and run.

## What cannot run here

`render::UpscalerCapabilityOf` answers for every method, with a reason for those
that cannot run, and a frame that names one is refused with the same reason. Studio
lists them under a selected `upscale` node.

| Upscaler | Why not |
|---|---|
| NVIDIA DLSS | Only a build with [NVIDIA's SDK](#dlss) has it, and only an NVIDIA card runs it. |
| Intel XeSS | Closed libraries for Windows that need the device itself. ([developer guide](https://www.intel.com/content/www/us/en/developer/articles/technical/xess-sr-developer-guide.html)) |
| AMD FSR 3 and later | The current [kit](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) ships its upscalers in binary form only. No FSR 3 code was ported. |
