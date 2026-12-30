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

Programs can bake too. The `bake_light_probes` tool of Studio's control server starts it, tells how far it is and stops
it, with or without a window. In C++ it is `render::ProbeBake` (`mono.engine/render/include/engine/render/raytrace/ProbeBake.hpp`).

## In a frame of your own

Both are the node `bounced-light`, right after `deferred-lighting`. It reads the lit image with `depth`, `normal`, `material`,
`albedo` and `occlusion` and draws over the image. Nothing runs while `BouncedLight` is `Off` and no box with a picture is
in the world. The counters `render.bounced-light.traces` and `render.bounced-light.probe-volumes` say what ran.

It lights what the G-buffer holds. Glass, particles and other things drawn over the frame keep the flat light.

## Limits

- A picture holds diffuse light. Reflections come from `ScreenSpaceReflections`, the sky and mirrors.
- A picture holds 1600 bytes a probe: 1000 probes are 1.6 MB.
- Changing the smooth ground does not change the number in the picture's name, so bake again after digging.
