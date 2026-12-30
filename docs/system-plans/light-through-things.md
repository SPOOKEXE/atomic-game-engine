# Light through things

**Status: all six slices are built. The general fold of slice 5 is dropped (U4): F12 and F13 put the pairs right that it was for.** Branch: v0.28.0. Checked on 2026-12-30.

## Goal

Whatever light goes through on its way to the eye, in whatever order and however often, the picture is
the mix of all of it: air, glass, water, fog, a doorway, a wormhole.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| traced frame, nothing clear in it | no more than the noise, 5 % | `Furnish`, 1280 by 720, dev build, shared card | 1.55 ms `Ray Traced Quality` [M] |
| traced frame, a tank over the whole picture | 9 ms | the same with two panes and water | 6.7 to 6.9 ms `Ray Traced Quality` and 9.8 to 9.9 ms `Path Traced` with slice 1, before it 6.4 to 6.5 and 9.1 to 9.3. Slice 2 adds 7 to 10 % where glass covers the picture [M] |
| traced frame, no door in view | 0.3 ms more | two rooms and a pane | 0.03 to 0.05 ms with none in the world, 0.10 to 0.13 with eight mouths out of sight [M] |
| raster frame, sun through glass and water | 0.5 ms more | a pool over the whole picture | 0.02 ms with nothing clear, 0.08 with a pane, 0.25 with forty large ones [M] |

Times are the fastest tenth of 30 samples, four to six runs of each side in turn, on a card that did little else. Real uses: an aquarium, a wet window with rain behind it, a
wormhole that opens under a lake.

## Decisions for you

Taken as recommended on 2026-12-29.

| # | question | decided | the other way |
|---|---|---|---|
| D1 | does a raster frame bend light through every layer? | no: right colour and order, bend at the nearest layer as today | a picture of the scene for each layer, several ms |
| D2 | what does a traced ray see through a door into another world? | the picture the raster frame makes of it already | a second ray scene in memory for each world in view |
| D3 | raster order of fog, water and glass (S5): on in every frame? | on where a pixel has two such layers. It costs little enough to stay on in the fast preset | always the fixed order of before |

Assumed, say if wrong: nothing changes in a scene without clear things. Scripts get no new property. Light patterns that
curved glass would focus stay out.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | the path a ray takes | `path-common.glsl`, `Follow` | what it still carries, through 16 surfaces and 10 turns | S1 gave it the pile of clear things it is inside |
| K2 | light toward a surface | `ray-scene.glsl`, `SumCover` and `coverSums` | a product of what each surface takes, and for solids a sum of metres, both in any order | S4 did it: `SumCover`, `CoverLeaves`, and `WaterLeaves` in `path-common.glsl` |
| K3 | water | `water-surface.frag` | absorption, scattering, shade and caustics of one body, over the lit picture | S2 has rays meet bodies in `path-water.glsl`, packed by `RayWater.cpp`. The picture's own water is as it was |
| K4 | raster order | `PipelineLibrary.cpp`: water, then `engine.atmosphere`, then glass, then `water-underwater`, then `wormholes` | one fixed order for the frame | S5 and S6 did it: glass behind water is drawn before that water, and haze before glass is marched again up to it |
| K5 | the sun's shadow map | `ShadowNodes.cpp` | solid things cast. Clear ones go into a map of their own beside the near one | S4 did it: `SunTint.cpp`, `sun-tint.frag`, `sun-tint.glsl` |
| K6 | fog volumes | `volume.frag` | front to back: what is added and what is kept | already in the form below |
| K7 | mouths | `wormhole.frag`, `WormholeLens.hpp` | where a ray leaves the other side, from a table or a march | S3 has rays go through thin mouths and balls in `path-doors.glsl`, packed by `RayDoors.cpp` |
| K8 | flat doors | `WormholeLens.hpp`, `ThroughDoorway` | the rigid move from one side to the other | the same |
| K9 | one ray scene a world | `RayScene.cpp`, `RaySceneFor` | the geometry rays meet | see D2 |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what does a pile cost against one bool? | every traced frame pays | the same program with old and new shaders | over 15 %: two deep in place of three | measured again on a quiet card: 6 to 7 % where glass covers the picture, 2 to 3 % for one block, about 1 % without glass |
| U2 | does overlapping water give the right bend and colour? | authors never place sides exactly | the tank case | wrong: a priority for each part | right, within 1 pixel and 12 % |
| U3 | what do waves cost a ray? | a sum of 12 waves at each hit of a surface | S2 with and without waves over a lake seen in glass | over 0.5 ms: fewer waves for a ray | 0.35 to 0.39 ms, a pane over the whole picture, still water against a swell of 16 waves. 12 of the 16 cost the same, so rays keep them all |
| U4 | how many pixels have two clear layers in a raster frame? | S5 pays for those alone | count with `depth-peel` in Oasis, Island and LightScattering | under 1 %: drop S5 | in 2 of 25 views, 6.1 and 28.4 %, and in both today's order is the order of depth. The fold would change no pixel, so it is dropped [M] |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | `WaterBody` | ray scene | a closed body with an index and a colour a metre | the water sync | each frame its row changed | rays go to the bed, as today |
| join | ray hit on water | raster water | none: the eye's own water stays raster, rays see it only in glass and mirrors | the ray's mask | per ray | drawn twice, so a case checks it |
| link | ray at a door | ray on the other side | place, way, and an empty pile that is filled with the water the exit stands in. Glass the exit stands in is not known | the door's row | per hit | the wall behind the door |
| join | the frame's picture of another world | ray at the door to it | the light where the ray meets the door | `View::DoorwayPictures` | per frame, one door | the wall behind the door |
| join | light bounced through a mouth | the mouth's own light in `wormhole-ambient.frag` | which pairs rays lit, `TemporalViews::DoorsLit` | the traced pass | per frame | the light counts twice |
| join | light left after glass and water | caustics | the sun's part of the light of the bed, from its colour, relief and shade | `water-surface.frag`, `SunShareOf` | per pixel | an estimate from the slope of the ground and the ambient light |

Not touched: physics, sound, replication, the server.

## Model

**Rule:** whatever a ray meets answers three things and nothing else: what it keeps of the light behind it, what it adds
of its own, and where the ray goes on.

Two crossings make one: keep `k1 k2`, add `a1 + k1 a2`. So any stack is one crossing, and one that repeats is the same
fold again. A ray whose share falls under a thousandth ends. A way through clear things also ends at
16 surfaces.

| crossing | keeps | adds | goes on |
|---|---|---|---|
| border of two clear things | what is not reflected | the reflection, as a ray of its own | bent by both indices |
| a way through glass | its colour to the power of the metres | nothing | straight |
| a way through water, fog or cloud | what is not absorbed or scattered | the light scattered to the eye | straight |
| smoke, a pane without thickness | one less its cover, times its colour | its own light | straight |
| a flat door | all | nothing | moved by the door |
| a wormhole mouth | all | nothing | where the march lets it out |

Frames that trace ask one crossing after another. Frames that draw pictures sort the crossings of a pixel by depth and
fold them, and do not turn the ray.

| rival | why it loses |
|---|---|
| one rule per pair, such as fog over glass | six kinds are 36 pairs |
| a priority on each part | a property authors must learn. The last one entered rules, and it needs none |
| trace every frame | a phone and an old card cannot |

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| [nested dielectrics](https://escholarship.org/uc/item/9h83s3m0), Schmidt and Budge 2002 [W] | clear things overlap | a ray moved off one side before it looks for the next | it is past a second side at the same place, see F1 |
| the exit table of `WormholeLens.hpp` for a ray | a sphere mouth | a march for each ray at each mouth | 43.6 ms for a picture full of it, 3.2 to 3.8 with fewer rays, in `wormholes.md` |

## Placement

All of it is on the device, inside passes that exist. A pile is 64 bytes a ray, in registers. Nothing decides: it is only
shown, so server and clients need not agree.

## Instruments

`RenderPassTimes` for the traced passes. `RayScene::WaterBodies` counts the water rays can meet and
`RayScene::Doors` the mouths. The test hooks `test.ray-water-off` and `test.ray-doors-off` have rays go by them, and
`test.sun-tint-off` leaves the raster sun white. `test.eye-tint-off` has each drawn pane colour what is behind it alone and once, haze before it too.

## Goes away

| old part | disposition | proof | in slice |
|---|---|---|---|
| `pathInside` (gone), `sideInside` (gone) and `Tinted` (gone) | replaced | the pane and tank cases | S1 |
| "water behind traced glass is not seen", in `RENDERING_PRESETS.md` (gone) | deleted | S2's case | S2 |
| the fixed order of K4 for fog, water and glass | kept for the frame. Glass has two places in it, before its water and after | the cases of `HazeBeforeGlass.cpp` and `GlassInWater.cpp` | S6 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | the pile of clear things on a path. **Built** | P1: behind pane, water, pane, twice, an edge is within 1 pixel and light within 12 % of the sum on paper, in both traced frames and the reference | `test_render "light keeps its way*"` | 10 % where glass covers the picture | over 15 % on a free card: two deep |
| S2 | rectangle, ellipse and ocean bodies in the ray scene, with waves, colour and scattering. A path ends when its share is under a thousandth. **Built** | P2: a `WaterBody` in a glass tank looks as the same body seen without glass, within 15 %. P3: water the eye sees itself is unchanged to the byte | `test_render "[raytrace][water]"` | 0.3 ms with a lake in view and no glass | U3 over 1 ms |
| S3 | doors and mouths in the path, inside one world. **Built** for thin doorways and balls | P4: a lit wall seen in a mirror through a door is where the raster door shows it, within 1 pixel. P5: a loop of two doors ends | `test_render "[raytrace][portal]"` | 0.3 ms with no door in view | P4 over 3 pixels at a sphere mouth: flat doors alone |
| S4 | sun and lamps through the stack: water takes its colour by depth, a coloured sun shadow in raster frames, caustics weighed by the sun that is left and by the normal map. **Built** | P6: a red pane over a pool tints bed and net red in both kinds of frame. P7: no pane, no change | `test_render "[gpu][water]"`, `WaterThroughGlass.cpp` | 0.5 ms raster | over 1 ms: traced frames alone |
| S5 | raster: glass has its colour, F11, haze before it keeps its own, F12, and glass under water is seen, F13. **Built**. Fog, water and glass folded by depth: **dropped** | drawn glass has the colour of the rays within 2 %, and white glass is unchanged to the byte. P8: fog before glass and glass before fog are each within 10 % of paper. Met within 0.2 % | `test_render "*glass*"`, `GlassColourGpu.cpp`, `HazeBeforeGlass.cpp`, `GlassInWater.cpp` | 0.5 ms where two layers meet | U4 under 1 % |
| S6 | grains go quiet under every body, a tank and a wormhole under water in the `LightScattering` demo, guide. **Built** | P9: captures of both, and no sparkle under a lake, a pond or in a tank. Met: no pixel flashes | `test_examples "*scattering*"` | 0.1 ms | the demo under 60 frames a second: no tank |

### Found while building

| # | what | where | in slice |
|---|---|---|---|
| F1 | stray pixels along the thin edges of panes that touch. Two faults: a ray moved off one side was past a side at the same place and never met it, and one that total reflection kept within a pane ended black. Fixed with a short second ray at each border, `CrossTouching`: 377 pixels unlike panes that reach into each other are now 17. A thin broken line stays at the far corner: the pane's end seen through the glass, less than a pixel wide, with or without a gap | `path-common.glsl` | S2, done |
| F2 | the costs of S1 were taken on a shared card | budgets and U1 | S2, done |
| F3 | light aimed at under water loses its colour by half the depth, as `water-surface.frag` takes it, not by the way it went | `Follow` in `path-common.glsl` | S4, done |
| F4 | the rasteriser takes the colour of a body along the straight way, so a grazing look is darker than the reference. A box of water has sides and a bottom since `dd639a570`, other bodies have none | `water-surface.frag` | none |
| F5 | an eye under water has the water laid over the picture as far as the drawn surface behind. Glass there starts its rays with those metres already paid, `pathDrawn` | `ray-lighting.glsl` | none, that pass stays |
| F6 | what stood near the far mouth of a ball was shown mirrored to the wrong side of the middle | `wormhole.frag` | S3, done |
| F7 | glass anywhere near a mouth's partner left most of that mouth's cube without solid things | `WormholeNodes.cpp` | S3, done |
| F8 | the rasteriser ends a near thing seen in a ball up to four pixels early at its outline, and has what is behind it there. Past three radii of the lens its place is a guess, by one or two pixels at 8 to 14 metres. Nearer things agree with the rays | `wormhole.frag` | none |
| F9 | the last free uniform block of the path programs, set 2 binding 3, holds the doors. A block may have 4096 bytes and this one uses 3024. No later slice needed one | `path-doors.glsl`, `RayDoors.hpp` | none |
| F10 | what the camera sees in a mouth itself has no bounced light, as the cube and the second draw have none. Traced frames, thin doorways: done, the eye's own ray goes through the doorway as through glass that lets all by. Left: round mouths and the thin ring round a ball, and raster frames, whose pictures have no G-buffer for `bounced-light` to read and need light probes in the forward shader | `Glass` in `ray-lighting.glsl`, `wormhole-doorway.frag`, `WormholeNodes.cpp` | after S6, done for traced doorways; the rest belongs to `BOUNCED_LIGHT.md` |
| F11 | glass with a colour is drawn without it: what is behind it is mixed in untinted. Its shadow and all traced frames have the colour | `surface-shading.glsl`, `transmitted` | S5, done |
| F12 | haze in front of coloured drawn glass takes the glass's colour too. White glass, and haze behind any glass, are right. Fixed with a second march that ends at the nearest coloured glass, for fog and weather, at half the size and with steps twice as long as the first one's. It runs only where such glass is. The reference has no haze, so only paper can judge it | `RecordHazeBefore`, `glass-near.frag`, `volume.frag` | S5, done |
| F13 | glass under water was not drawn for an eye above it: the water's surface is in the depth image first. Such glass is drawn into the picture the water bends, before the water | `GeometryNodes.cpp`, `WaterNodes.cpp` | S5, done |
| F14 | an eye within a solid of clear glass: the reference showed no colour at all and `Ray Traced Quality` the colour once. A path that leaves a solid it never came into now began in there, if the solid's box holds its start, and pays for the metres. Drawn, real time and reference agree within 2 % | `Follow` in `path-common.glsl`, `Glass` in `ray-lighting.glsl` | after S6, done |
| F15 | a thin pane moved the picture behind it by up to 130 pixels when it was turned: its normal in the world was taken for a way on the screen | `surface-shading.glsl` | S6, done |
| F16 | the side of a box of water mirrored the pane next to it in place of the one across | `water-surface.frag` | S6, done |
| F17 | haze behind water is not drawn: the march of the frame ends at the depth of the water. Haze between two coloured panes takes the colour of both. The first needs the depth of the water before the water is drawn, so a pass of its own and a second march, for a view in which haze stands behind water one looks through | `volume.frag` | none, costs more than it shows |
| F18 | coloured glass seen in a mouth, a mirror or a capture was drawn without its colour, as those pictures have no `EyeTint`. Now each such thing multiplies what is behind it right before it is drawn, sky too. Within 0.02 of paper for a sheet, a block and both in a row, in a mirror, a doorway and a ball, before a wall and the sky. Left: glass close beside the far mouth of a ball, which is drawn in a picture of its own, does not colour the world behind it | `EyeTint::Behind`, `glass-behind.frag` | after S6, done |
| F19 | an eye under the sea saw thin broken lines at the horizon that changed from frame to frame. Two faults: waves far off hide each other, so some pixels have no surface drawn and let the sky in, and the blended normal of a wave the sight only grazes called it seen from above. Now no sky comes in flatter than the angle at which the surface mirrors all, and the slope of the triangle says which side is seen. In the picture of the mouth 190 pixels lay on such lines, and now none | `water-underwater.frag`, `WaterSeenBelow` in `water-lighting.glsl` | after S6, done |
| F20 | a room lit through a mouth was full of blotches in traced frames, most of all while a lamp moved. Three faults: chance rays seldom met the mouth; cells of the light cache kept two paths while lights changed and need four to be used, so large rooms went without; paths that fill cells were cut at the bounce limit, so closed rooms were a tenth too dark. Blotches of closed rooms 0.049 to 0.043 of the light for a box, 0.056 to 0.046 for a disc, and the light 0.96 to 0.99 of the reference | `DoorsAround` in `path-doors.glsl`, `RayCache.cpp`, `ray-cache-settle.comp`, `FILL_BEYOND` in `path-common.glsl` | after S6, done |

### What slice 3 measured

1280 by 720, dev build, a card another program kept busy. Each pass at its fastest in three or four runs in turn, then the
sum. Against the same program with the doors left out of its shaders.

| scene | `Ray Traced Quality` | `Path Traced` |
|---|---|---|
| no mouth in the world, a pane | 2.46 against 2.43 ms | 3.02 against 2.98 ms |
| eight mouths in the world, none in sight | 2.53 against 2.43 ms | 3.10 against 2.98 ms |
| a doorway in a mirror over most of the picture | 2.05 against 1.62 ms | 2.31 against 1.92 ms |
| a ball behind a pane | 3.06 against 2.61 ms | 3.78 against 3.14 ms |

How far the edges between patches of a wall lie from where the rasteriser has them, 480 by 300: the middle one of a few
hundred, and how many lie within a pixel. The rasteriser's own edges run in whole pixels. Last, how far the light
is off the reference.

| mouth | in a mirror | through a pane | light through a pane, and before |
|---|---|---|---|
| box | 0.43 pixels, 99 % | 0.21, all | 0.009, was 0.41 |
| disc | 0.39, 99 % | 0.21, all | 0.009, was 0.45 |
| prism | 0.39, 99 % | 0.20, all | 0.011, was 0.46 |
| ball | 0.51, 96 % | 0.18, 98 % | 0.012, was 0.36 |

The edges at a ball that lie further off, up to 3.2 pixels, do so in the reference too, see F8. From the reference the rays
are 0.07 pixels off through a pane and 0.4 in a mirror.

Light that comes through a mouth into a dark room was 10 to 14 % under the reference at a doorway. The rays were right:
the filter after them cut off single bright pixels to calm the noise, and in a room lit through a small opening those are
17 % of the light. What it cuts off now goes to the pixels around, `ray-accumulate.glsl`. The wall has 0.0640 0.0400 0.0228
of 0.0671 0.0414 0.0234, 4.6 % under, and the wall at a ball is 3.8 % under. The case allows 6 %.

### What slice 5 measured

What is left of the light of a wall behind coloured glass, against white glass of the same form, red, green and blue, 480
by 270. `Ray Traced Quality` lies within 0.001 of the reference in every row.

| before the wall | drawn | reference |
|---|---|---|
| a red sheet, straight on or turned 0.8 | 0.900 0.200 0.120 | 0.900 0.200 0.120 |
| a green block a metre thick, 0.6 for its colour | 0.174 0.763 0.264 | 0.174 0.762 0.264 |
| a block of 0.8 metres turned 0.5 | 0.228 0.795 0.325 | 0.228 0.795 0.325 |
| a green ball 1.6 across, seen beside its middle, 0.8 for its colour | 0.147 0.743 0.233 | 0.147 0.743 0.232 |
| a block half in the wall | 0.350 0.850 0.450 | 0.350 0.850 0.450 |
| a green pane and a blue one behind it | 0.101 0.458 0.427 | 0.100 0.457 0.426 |
| a blue block and a green sheet behind it | 0.105 0.468 0.428 | 0.105 0.467 0.427 |
| a pane with a picture of black and white squares | 0.500 | 0.499 |

The time of the `transparent` pass, 1920 by 1080, dev build, middle of 17 samples, four runs in turn: with coloured glass over
the whole picture 0.40 against 0.36 ms for one pane and 1.15 against 1.04 for four. No glass and white glass cost the same as before.

U4, share of a 640 by 360 picture with two of haze, water and glass: `Oasis` 7 views and `Island` 9, none. `LightScattering`
9 views: `Lamps` 6.1 %, puffs before the sea, and `Under` 28.4 %, the surface seen from below through its own water. No view
of the three has glass in it. Counted is haze that takes more than a hundredth. `FogEffect` is no layer: each surface has its own.

A green sheet and fog that lets half through, on a wall that shines 0.504: fog behind it is drawn as 0.193 0.469 0.248, as on
paper. Fog in front was drawn the same, until F12.

### What F12, F13 and slice 6 measured

A green sheet on a wall that shines 0.504. Haze lets half through. All nine set-ups of haze, water and glass, in either
order, with haze on both sides and with two panes, are within 0.2 % of paper, and so is weather at 60, 200 and 600 metres.
For haze in front paper has 0.389 0.514 0.414. A view without the case is the same to the byte.

1920 by 1080, dev build, middle of 40 samples, best of three runs beside other programs. Coloured glass covers a quarter of the picture.

| the case | the new work | which is |
|---|---|---|
| three fog volumes with noise, 48 steps each, all before the glass | 0.26 ms | a march of a quarter of the picture |
| weather, 60 metres before the glass | 0.07 ms | the same for its own march |
| glass in a tank against glass before it | none, 0.02 ms less | the glass is drawn once, in another place |

All stay under the limit of 0.3 ms, so nothing is off in the fast preset.

Sand under a lake, a pond and in a tank, drawn and in `Ray Traced Quality`: not one pixel differs with grains and without. Dry, over a thousand do.

The demo in the dev client, 1920 by 1080, drawn: 75 to 86 frames a second in the `Tank` view, 86 in `Mouth` and 54 to 84 in
the older `Samples`, beside other builds.

### What slice 4 measured

How much of the sun is left on the bed of a pool a metre deep under panes, red, green and blue, 480 by 270. On paper it
is the colour to the power of the metres the light goes in the pane.

| over the pool | on paper | drawn | `Ray Traced Quality` | reference |
|---|---|---|---|---|
| a red pane | 0.879 0.139 0.074 | 0.879 0.139 0.074 | 0.875 0.117 0.048 | 0.878 0.125 0.056 |
| that and a blue one | 0.375 0.122 0.065 | 0.375 0.122 0.065 | 0.353 0.099 0.037 | 0.368 0.107 0.045 |
| a red one three times as thick | 0.678 0.003 0.000 | 0.679 0.003 0.001 | 0.676 -0.018 -0.025 | 0.680 -0.010 -0.017 |

The rays are a little under because the sun's part is told by a second picture with a board in place of the pane, and that
board throws some light back. The net has the same share of each colour. Without a clear thing the raster frame is the same
to the byte with the pass and without it.

The water changed too. Rays took half of the depth from the light on its way down, as the raster water did. Now light
aimed at goes all of its way, bent once at a flat surface, and light from all round still half the depth. The bed of a lake
1.5 metres deep has 0.131 0.473 0.412 drawn and 0.142 0.470 0.409 in rays, so red differs by 8 % where P2 allows 15.
Before it was 0.195 0.503 0.428, so a sunlit bed has a third less red at that depth and looks bluer.

1280 by 720, dev build, milliseconds, fastest tenth, best of six runs in turn. A pool with its net fills the picture.
Before is the same program with the shaders of slice 3 for the rays and without the reads of slice 4 for the water.

| over the pool | raster | `Ray Traced Quality` | `Path Traced` |
|---|---|---|---|
| nothing | 0.42 against 0.40 | 1.47 against 1.45 | 2.17 against 2.11 |
| a pane | 0.48 against 0.40 | 1.78 against 1.70 | 2.65 against 2.51 |
| forty panes of 8 by 8 metres | 0.71 against 0.46 | 5.25 against 5.13 | 8.57 against 8.14 |

The raster figures before are without the pass.

### What slice 2 measured

1280 by 720, dev build, fastest tenth, six runs in turn.

| scene | `Ray Traced Quality` | `Path Traced` |
|---|---|---|
| a lake in view, no glass: rays that meet it against rays that go by | 1.28 against 1.27 ms | 1.68 against 1.68 ms |
| a lake behind a pane over the whole picture, still | 4.57 against 3.40 ms | 5.14 against 3.93 ms |
| the same with waves | 4.95 ms | 5.52 ms |
| a tank of glass over the picture, no `WaterBody`: with `CrossTouching` against without | 2.65 against 2.41 ms | 3.46 against 3.23 ms |

## Not doing

Light focused by curved glass. Two worlds in one ray scene. Sun and lamps aimed at through a mouth: a flat
door moves the way to them but each lamp would be asked for once a door, and a ball bends it so that no straight way is
right. Rays through a torus, a cylinder and thick shapes, which only a long march knows. Rivers, foam and simulated cells
in the ray scene: a ray would search a grid at each step.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| fewer waves for a ray | 16 or 12 waves: the same time | the cost is that rays part, not the sum | a body with more than 16 waves |
| the higher index rules an overlap | none, by thought | ice, 1.31, would vanish in water, 1.33 | never |
