# Shadows of the sun

One shadow map cannot hold both a blade of grass and a mountain. The sun's shade is made of
levels, each for things of one size, and each pixel takes the finest level that knows the thing.

| Level | What it holds | Where | A texel |
|---|---|---|---|
| Micro shadows | hollows that only a material's occlusion map knows: joints between cobbles, bark, folds of a leaf | every pixel | of the material |
| Contact shadows | what stands close by in the picture: blades, leaves, pebbles, crevices | every pixel, while the length is more than a pixel or two on the screen | a pixel |
| Fine map | everything | `FineShadowDistance` round the camera, where a world asks for it | that distance by 1024: 1 cm at 12 m |
| Near map | everything | 96 m round the camera | 9 cm |
| Middle map | everything | 1000 m round the camera, in a world wider than 2 km | 1 m |
| Outer map | everything that stands past the middle map, for far woods | `ShadowDistance`, in a world much wider than that | 2 m at 2000 m |
| Far map | parts and ground, and the plants if there is no outer map | the whole world, smooth ground up to 8 km | the world's width by 2048 |

The maps hold the side of each part that looks at the sun, so a wall and the roof on it shade the room up to their
joint. A wall or a roof of one slab is enough, down to about 20 cm thick for the near map. A lit surface is kept out of
its own shade by a margin of about two texels, which is as far as a thinner part may let light in behind it. The maps of lamps are drawn and read in the same way.

Properties of `Lighting`:

| Property | Range | Default | |
|---|---|---|---|
| `ContactShadowLength` | 0 to 8 m | 0 | How far the picture is searched towards the sun. 0 is off. |
| `MicroShadows` | 0 to 1 | 0 | How much of the sun the hollows lose. |
| `ShadowDistance` | 64 to 4096 m | 512 | How far from the camera plants cast. |
| `FineShadowDistance` | 4 to 64 m, or 0 | 0 | How far from the camera edges are fine. 0 is off. |
| `SunColor` | colour | white | What the sun's light is multiplied by. |

```luau
local Lighting = game:GetService("Lighting")
Lighting.ContactShadowLength = 0.4
Lighting.MicroShadows = 0.8
Lighting.ShadowDistance = 2500
Lighting.SunColor = Color3.new(1, 0.82, 0.6)
```

They are saved with the world and sent to every client. A world, a camera or a player that
refuses the `Shadows` render feature gets none of the levels.

## Fine edges close by

An edge of the near map is made of steps, which a low sun draws out to 15 cm and more on a floor. They show in a
room, in a street and at the feet of people. `FineShadowDistance` gives the surroundings of the camera a map of their
own. Take the distance from which such edges are looked at: 10 to 20 m. Half the distance is half the texel, and past
it the near map goes on. It is drawn again in every frame, with the things that fall in it.

Rays need no such map, so a frame whose sunlight is traced draws none.

## Contact shadows

For each lit pixel the picture's depth is looked at in 12 places on the way to the sun. If
something lies just before that way, the pixel is in its shade. Shade fades towards the end of
the length and at the edge of the picture.

Take the height of what should shade: 0.3 to 0.6 m for a meadow, 0.1 m for gravel. A longer
way spreads the 12 places out, and thin blades fall between them. On the screen a step is at
most 7 pixels, so right before the lens the way is shorter than asked.

It knows only what the picture shows:

- What is hidden behind something, or outside the picture, throws no contact shade.
- Nobody sees how thick a thing is. It counts as a tenth of the length thick, and a step
  more, so a post before a far wall throws nothing on the wall.
- It takes light from the sun alone, also from the sun that shines through a leaf. Light of
  the sky, lamps and fog keep theirs.
- Water, glass and other things that are drawn after the light of the picture get none.

Each pixel begins at another share of a step, and four neighbours are averaged. A frame with an
`upscale` node averages several frames as well, which leaves no grain.

## Micro shadows

A place whose occlusion says that it sees a share of the sky sees it through a cone round its
normal. The sun fades where it stands outside that cone. A high sun is not touched, and a
material without an occlusion map neither. This is the micro shadowing of Danny Chan,
[Material Advances in Call of Duty: WWII](https://www.advances.realtimerendering.com/s2018/MaterialAdvancesInWWII.pdf),
SIGGRAPH 2018.

## Plants without shade

Trees, bushes and trunks cast into the maps of the sun. Grass, flowers and herbs of a
`VegetationLayer` do not: contact shadows are the only shade they throw. If a wood looks as though
nothing in it cast any, look at these in turn:

1. **The light of the sky.** Shade is only the place the sun does not reach, so it is as bright as
   `OutdoorAmbient` and `Ambient` make it. Colours are turned into linear light: a sky of
   (172, 184, 198) and an `Ambient` of (84, 88, 78) are together 1.05. A sun of `Brightness` 1.4
   is 1.0 or less behind haze, so a shadow keeps more than half the light of open ground. Keep the
   sun at 2.5 times the two or more. The plant demos have 2.5 to 3.6 for the sun against
   (84, 98, 124) and (42, 46, 40), which are 0.56.
2. **Contact and micro shadows.** They are off until a world asks: 0.5 and 1 suit plants.
3. **`CrownShade`** of the layer or species, which darkens a crown inside and what grows under it:
   0.3 to 0.6.
4. **`FineShadowDistance`**, if the shade of twigs and thin trunks close by is too soft.

Contact shadows follow plants that sway, as they come from the picture itself. A picture that is
lit without stored surfaces, such as a mirror's, has none and keeps the shade of the maps.

## Far woods

`ShadowDistance` says how far off plants of a `FoliageField` still cast shade: they thin out
over the last fifth of it. Parts and smooth ground cast at any distance and do not heed it.
Past `CullDistance` a species has no plants, so it has no shade there either.

The wide maps are kept from frame to frame and drawn again only when something in them changes
or the camera has gone a step: 8 metres for the middle map, and for the outer map 8 for every
512 metres of `ShadowDistance`. Plants cast from their impostor or their simplest mesh, and
those smaller than a texel are left out of the outer map.

A part that moves or bends has a map drawn again in every frame. One close to the camera is in
the near map alone, and one well inside the middle map is not in the outer one, so only what
moves far off costs the outer map anything.

The points of an `InstanceGroup` that change again and again, as those of a herd do, are left out
of a wide map where the box of the mesh is under 16 of its texels, which is 15.6 metres in the
middle map.
So an animal has its shade in the near map, some 96 metres each way of the camera, and costs the
wide maps nothing. 30 frames after the group's last change its points are in the wide maps again. Points that
only a `Vertex` bends stay in them as they stood when the map was drawn. A longer mover, such as
a ship, has the map drawn again each time it has gone or turned an eighth of a texel of the middle map, 12 centimetres,
since it was last drawn anew for that. One that rocks at its quay costs nothing.

A `ShaderScript` with a `Vertex` counts as one that bends if that gives `Position` another value or names `MoveLocal`,
`Inflate` or `Blow`. If it names `UV` it counts for parts whose picture cuts holes. One that only hands values on, such as a
tone for each board, keeps the maps, and so does one that grows a coat (`GrowShell`), which casts no shadow. The engine's own
`engine.Vegetation` sways by less than a texel, so its plants stand still in the wide maps.

Where rays light the picture, plants cast into the maps within 512 metres at most, and rays
shade what is further.

## What it costs

Milliseconds of the device at 1920 by 1080 on a GeForce RTX 4090, the lowest tenth of a run
while other work ran on it. Take them against each other, not as promises.

| What | Time | How often |
|---|---|---|
| Lighting of the picture, none of this on | 0.05 | every frame |
| `ContactShadowLength` 0.4 | 0.03 to 0.04 more | every frame |
| `MicroShadows` | under 0.01 more | every frame |
| Outer map of the Island demo at 2500 and at 4096 m | 0.4 | when it is drawn again |
| The same of a mixed wood of 131 thousand trees at 1500 and at 2500 m | 2.0 and 3.8 | when it is drawn again |
| Middle map of the Island demo at 512 and at 2500 m | 0.1 and 0.5 | when it is drawn again |

A camera that stands still draws none of the wide maps once the plants round it have arrived,
unless a part moves in them.
On a flight over the island the outer map was drawn in one frame of six. The outer map takes
16 MB more of the device.

They are off, the fine map as well, and `ShadowDistance` is 512, unless a world sets them, because they change how a
world looks that was lit without them.
