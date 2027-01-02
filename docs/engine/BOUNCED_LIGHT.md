# Bounced light

Light that comes off one surface and falls on another: a red wall tints the floor beside it, a room is bright near its
door and dark at its back. Without it every place gets the same flat `Lighting.Ambient`, indoors and out.

There are two ways to have it in the ordinary frame, and they work together:

| | `Lighting.BouncedLight` | `LightProbeVolume` |
|---|---|---|
| Where the light comes from | the surfaces in the picture, each frame | rays through the whole scene, traced once in Studio |
| Things out of view | give nothing | count |
| Things that move, lamps that switch | count at once | light nothing until the next bake, and are lit |
| Bounces | one more each surface it finds lit | six |
| Costs | a trace a frame, at half or full size | reading a picture, and its bytes |

What shines has its own baked picture, the `ReflectionProbe`: see [What shines, baked too](#what-shines-baked-too).

The traced presets in [RENDERING_PRESETS.md](RENDERING_PRESETS.md) follow all light with rays and need neither. They ask
for more graphics card.

## Off the surfaces in the picture

```lua
game.Lighting.BouncedLight = Enum.BouncedLightQuality.Half -- Off, Half or Full
```

Every pixel looks along lines through the picture for what is round it, up to 90 % of the picture's height away. What it
finds gives its light, as far as nothing nearer hides it. From everywhere it finds nothing the pixel keeps the light of
the probes there, or the flat `Ambient`. Corners therefore darken by themselves.

It knows only the picture. A wall that leaves the view takes its light along, and a thing is taken to be 40 cm thick.
Where that shows, put probes there.

At 1920x1080 on an RTX 4090 `Half` takes 1.1 ms of the graphics card and `Full` 3.3 ms. Start with `Half`: the light
is soft, and the two differ little.

`Off` is the default, and a frame with it off is the frame of before. A client's script may set it for its own player, as
a graphics menu does. That holds until the server changes its own.

## Baked into probes

A `LightProbeVolume` is a box. In it stand places at even distances, the probes, and each knows the light that comes to
it from all sides. Everything drawn in the box is lit by the eight probes round it, parts, meshes, smooth ground and
characters that walk through. Nothing needs a second set of texture coordinates.

1. In Studio, insert a `LightProbeVolume` and set `Position`, `Size` and `Spacing`. Make it as big as the room, from wall
   to wall. A whole house or street works too.
2. Press `Bake light` in its Properties. `Bake all` does every volume of the world. It takes from a second to some
   minutes, a little each frame, and needs a viewport that shows the world. An edit meanwhile starts it again.
3. Save. The picture goes to the content store as `light/<world>/<number>.atex` and is published with the place. `Baked`
   names it, and undo brings the picture of before back.

```lua
local probes = Instance.new("LightProbeVolume")
probes.Position = Vector3.new(0, 4, 0)
probes.Size = Vector3.new(20, 8, 14)
probes.Spacing = 1.5
probes.Parent = workspace
```

| Property | |
|---|---|
| `Size` | metres of the box, round its `Position` and turned with it. Each probe stands in the middle of its own cell, so none is in the walls of a room of that size |
| `Spacing` | metres between two probes, 0.25 to 100. A box holds at most 16384 and spreads them further apart for that |
| `Intensity` | multiplies the light, 0 to 16 |
| `Fade` | metres inside the sides over which the light comes in, so that the edge of a box in the open does not show. 0 for a room |
| `Baked` | the picture. A script may set another one of the same `Size` and `Spacing`: bake by day and by night and change over |
| `Enabled` | off, the flat `Ambient` lights the box. The server's to set, like the rest of a volume it made |

A bake sees what stands still: anchored parts, meshes, smooth ground, plants and water. Simulated bodies and characters are
left out. It is lit by the sun, the lamps, everything with an `EmissiveStrength` and, as its sky, by `Ambient` and
`OutdoorAmbient`. An open field therefore comes out as bright as it is without probes, and the box has no edge there. The
sun and the lamps themselves are not in the picture. They light and shade things each frame as ever, so turn the sun a
little and only the bounced part is out of date.

Where boxes overlap the one with the finest `Spacing` counts first. A view is lit by the four nearest that have arrived, and a
world may have 16.

A probe knows how far it sees each way, so one outside a wall does not light the room behind it. Walls thinner than about a
tenth of `Spacing` may still let some through: use a finer `Spacing`, or a box that ends at the wall. A probe that sees the
backs of things all round stands inside of something. It is left out, and the bake says how many are.

## What shines, baked too

Polished metal, lacquer and wet floors show what is round them. `Lighting.ScreenSpaceReflections` finds it in the picture,
and a ray that leaves the picture gets the sky, indoors as well. A `ReflectionProbe` gives it the room: a picture of all
that is to be seen from one place, baked once.

1. Insert one `ReflectionProbe` a room and make its `Size` the room, from wall to wall. A reflection is taken to lie on the
   sides of the box, so a box much bigger than the room puts the walls in the wrong place.
2. If something stands in its middle, move `Offset` to a clear place at the height of the eyes.
3. Press `Bake reflections` in its Properties, or `Bake all`.

```lua
local probe = Instance.new("ReflectionProbe")
probe.Position = Vector3.new(0, 2, 0)
probe.Size = Vector3.new(12, 4, 8)
probe.Offset = Vector3.new(0, -0.4, 1)
probe.Parent = workspace
```

| Property | |
|---|---|
| `Size` | metres of the box, round its `Position` and turned with it. What stands in it shows the picture |
| `Offset` | where the picture is taken from, in metres from the middle along the sides of the box |
| `Resolution` | texels along a side of the picture: 64, 128, 256 or 512. 256 is sharp enough for lacquer, 512 for a mirror |
| `Intensity` | multiplies the light, 0 to 16 |
| `Fade` | metres inside the sides over which it comes in. A floor that lies in the lower side fades too, so with a `Fade` let the box reach that far under the floor |
| `Baked` | the picture. A script may set another one, also of another `Resolution` |
| `Enabled` | off, what shines gets the sky again |

It works with `ScreenSpaceReflections` and without. With it the screen counts first, since it is sharp and moves, and the
probe fills in what the screen lacks. Without it the probe alone reflects, only in its box.

A metal shows what is round it and has no colour of its own light. So smooth metal in the box gives up its flat and
bounced light for the picture and looks darker, but right. Metal rougher than 0.6 reflects nothing and keeps it.

The sky is not in the picture. Where a ray of the bake met nothing, the frame puts in its own sky, so a window shows the
clouds and the hour of now. The light the room had when it was baked is in the picture: bake again when a lamp or the sun
changes much.

Where boxes overlap the smallest counts first. A view uses the four nearest that have arrived, and a world may have 16.

At 1920x1080 on an RTX 4090 a probe takes 0.07 ms of the graphics card, and 0.02 to 0.03 ms beside
`ScreenSpaceReflections`. A picture at 256 takes 0.8 MB and 3 to 4 seconds to bake.

## See what is baked

Select a volume in Studio, and in the viewport a ball stands where each of its probes does, with the box round them. The
ball of a light probe is white and matt and lit by what that probe knows of each side. That of a reflection probe is a
mirror. A red one stands inside of something and gives nothing: move the box, or change `Spacing`. A grey one has no
picture yet. `View > Viewport Diagnostics > Baked Probes`, or `Show all` in the Properties, shows those of every volume.

A plugin turns them on with `plugin.SetViewportOption("Baked Probes", true)`. In C++ a view takes them in
`View::LightProbeOrbs` and `View::ReflectionProbeOrbs`.

## From a program

Programs can bake too. The `bake_light_probes` tool of Studio's control server starts it for both kinds, tells how far it is
and stops it, with or without a window. In C++ it is `render::ProbeBake` (`mono.engine/render/include/engine/render/raytrace/ProbeBake.hpp`).

## In a frame of your own

Both are the node `bounced-light`, right after `deferred-lighting`. It reads the lit image with `depth`, `normal`, `material`,
`albedo` and `occlusion` and draws over the image. Nothing runs while `BouncedLight` is `Off` and no box with a picture is
in the world. The counters `render.bounced-light.traces` and `render.bounced-light.probe-volumes` say what ran.

It lights what the G-buffer holds. Glass, particles and other things drawn over the frame keep the flat light.

Reflection probes are part of the node `screen-space-reflections`, which runs when `ScreenSpaceReflections` is on or a probe
with a picture is in the world. The counters are `render.reflections.traces` and `render.reflections.probes`.

## Limits

- The picture of light probes holds 1600 bytes a probe: 1000 probes are 1.6 MB. That of a reflection probe takes 0.8 MB at a
  `Resolution` of 256 and four times as much at each step up.
- Things that move are not in a reflection probe's picture. The screen shows those it can.
- A surface rougher than 0.6 shows no reflection, with a probe as without.
- What stands in the middle of the room is reflected as if it were on the wall behind it, so it lies a little beside its
  true place.
- Glass, water and particles do not read reflection probes, and traced frames need none.
- Changing the smooth ground does not change the number in the picture's name, so bake again after digging.

## How reflection probes are made, and why

**A probe says what stands round it, and never what the sky is.** Where a ray of the bake met nothing the picture is
empty, and the frame puts in the sky of that moment. So a window keeps the day or night of the clock without a new
bake.

The picture is one octahedron with its blurred copies side by side, each for a roughness, in half floats. The colour
is light and the alpha is how much of that way met something. A read mixes two copies. `FoldReflectionProbes` copies
the probes into each view, `ReflectionBoxesFor` keeps four of them, and `ssr-trace.comp` asks in this order: what the
march met, the smallest box round the place, the sky. A picture that is missing, late or of another shape counts as no
probe.

Rules a change must keep:

- What is lit is asked for a hand's width in front of the surface. Else the outside of a wall takes the room behind
  it.
- Metal in a box gives up its flat and bounced light, in the last pass of `bounced-light`. Without that a mirror gave
  1.49 where rays say 1.20; with it, 1.22. Metal rougher than 0.6 keeps it, since it reflects nothing.
- Both kinds of probe share one queue, `LightProbeBaking.cpp`. Each picture sees the light the others held before.
- A world without a baked probe makes no pass and no bytes.

Error against the traced room, as displayed, in a mirror room:

| surface | without a probe | with |
|---|---|---|
| mirror | 0.253 | 0.083 |
| brushed metal | 0.253 | 0.087 |
| lacquer | 0.129 | 0.039 |
| satin | 0.101 | 0.029 |

Cost at 1920 by 1080 on an RTX 4090: 0.07 ms for a probe alone, 0.10 for four in one another, and 0.02 to 0.03 beside
`Half` or `Full`. `just bench suite.engine.render.bench.reflections` repeats it.

| refused | why |
|---|---|
| light probes as mirrors | 64 ways a probe are 25 degrees apart |
| a cube drawn by the rasteriser | it knows no bounced light and needs six views |
| distances in the picture in place of a box | they follow any room but tear at the edges of furniture. Look again if boxes look wrong in rooms that are no boxes |
| pictures made anew in a running game, or blended from two times of day | not done; the sky is already that of the moment |
