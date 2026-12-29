# Light through things

**Status: slices 1 and 2 are built, 3 to 6 are not.** Branch: modernise. Checked against `ababcbe36` on 2026-12-29.

## Goal

Whatever light goes through on its way to the eye, in whatever order and however often, the picture is
the mix of all of it: air, glass, water, fog, a doorway, a wormhole.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| traced frame, nothing clear in it | no more than the noise, 5 % | `Furnish`, 1280 by 720, dev build, shared card | 1.55 ms `Ray Traced Quality` [M] |
| traced frame, a tank over the whole picture | 9 ms | the same with two panes and water | 6.7 to 6.9 ms `Ray Traced Quality` and 9.8 to 9.9 ms `Path Traced` with slice 1, before it 6.4 to 6.5 and 9.1 to 9.3. Slice 2 adds 7 to 10 % where glass covers the picture [M] |
| raster frame, sun through glass and water | 0.5 ms more | the same room | not drawn today |

Times are the fastest tenth of 30 samples, four to six runs of each side in turn, on a card that did little else. Real uses: an aquarium, a wet window with rain behind it, a
wormhole that opens under a lake.

## Decisions for you

Taken as recommended on 2026-12-29.

| # | question | decided | the other way |
|---|---|---|---|
| D1 | does a raster frame bend light through every layer? | no: right colour and order, bend at the nearest layer as today | a picture of the scene for each layer, several ms |
| D2 | what does a traced ray see through a door into another world? | the picture the raster frame makes of it already | a second ray scene in memory for each world in view |
| D3 | raster order of fog, water and glass (S5): on in every frame? | on where a pixel has two such layers, off in the fast preset | always the fixed order of today |

Assumed, say if wrong: nothing changes in a scene without clear things. Scripts get no new property. Light patterns that
curved glass would focus stay out.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | the path a ray takes | `path-common.glsl`, `Follow` | what it still carries, through 16 surfaces and 10 turns | S1 gave it the pile of clear things it is inside |
| K2 | light toward a surface | `ray-scene.glsl`, `SurfaceCover` and `coverSums` | a product of colours, in any order | it takes a solid's colour once, whatever the distance |
| K3 | water | `water-surface.frag` | absorption, scattering, shade and caustics of one body, over the lit picture | S2 has rays meet bodies in `path-water.glsl`, packed by `RayWater.cpp`. The picture's own water is as it was |
| K4 | raster order | `PipelineLibrary.cpp`: water, then `engine.atmosphere`, then glass, then `water-underwater`, then `wormholes` | one fixed order for the frame | right only when things stand in that order |
| K5 | the sun's shadow map | `ShadowNodes.cpp` | solid things cast, glass casts nothing | no colour |
| K6 | fog volumes | `volume.frag` | front to back: what is added and what is kept | already in the form below |
| K7 | mouths | `wormhole.frag`, `WormholeLens.hpp` | where a ray leaves the other side, from a table or a march | the traced frames do not follow it |
| K8 | flat doors | `PortalTransform.hpp` | the rigid move from one side to the other | the same |
| K9 | one ray scene a world | `RayScene.cpp`, `RaySceneFor` | the geometry rays meet | see D2 |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what does a pile cost against one bool? | every traced frame pays | the same program with old and new shaders | over 15 %: two deep in place of three | measured again on a quiet card: 6 to 7 % where glass covers the picture, 2 to 3 % for one block, about 1 % without glass |
| U2 | does overlapping water give the right bend and colour? | authors never place sides exactly | the tank case | wrong: a priority for each part | right, within 1 pixel and 12 % |
| U3 | what do waves cost a ray? | a sum of 12 waves at each hit of a surface | S2 with and without waves over a lake seen in glass | over 0.5 ms: fewer waves for a ray | 0.35 to 0.39 ms, a pane over the whole picture, still water against a swell of 16 waves. 12 of the 16 cost the same, so rays keep them all |
| U4 | how many pixels have two clear layers in a raster frame? | S5 pays for those alone | count with `depth-peel` in Oasis, Island and LightScattering | under 1 %: drop S5 | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | `WaterBody` | ray scene | a closed body with an index and a colour a metre | the water sync | each frame its row changed | rays go to the bed, as today |
| join | ray hit on water | raster water | none: the eye's own water stays raster, rays see it only in glass and mirrors | the ray's mask | per ray | drawn twice, so a case checks it |
| link | ray at a door | ray on the other side | place, way, and an empty pile that is filled with the water the exit stands in | the door's row | per hit | the wall behind the door |
| join | light left after glass and water | caustics | the share of sun that reached the water | the coloured shadow | per light | the net at full strength, as today |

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

`RenderPassTimes` for the traced passes. `RayScene::WaterBodies` counts the water rays can meet. S5 adds the count of pixels it folded.

## Goes away

| old part | disposition | proof | in slice |
|---|---|---|---|
| `pathInside` (gone), `sideInside` (gone) and `Tinted` (gone) | replaced | the pane and tank cases | S1 |
| "water behind traced glass is not seen", in `RENDERING_PRESETS.md` (gone) | deleted | S2's case | S2 |
| the fixed order of K4 for fog, water and glass | replaced | S5's case, both ways round | S5 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | the pile of clear things on a path. **Built** | P1: behind pane, water, pane, twice, an edge is within 1 pixel and light within 12 % of the sum on paper, in both traced frames and the reference | `test_render "light keeps its way*"` | 10 % where glass covers the picture | over 15 % on a free card: two deep |
| S2 | rectangle, ellipse and ocean bodies in the ray scene, with waves, colour and scattering. A path ends when its share is under a thousandth. **Built** | P2: a `WaterBody` in a glass tank looks as the same body seen without glass, within 15 %. P3: water the eye sees itself is unchanged to the byte | `test_render "[raytrace][water]"` | 0.3 ms with a lake in view and no glass | U3 over 1 ms |
| S3 | doors and mouths in the path, inside one world | P4: a lit wall seen in a mirror through a door is where the raster door shows it, within 1 pixel. P5: a loop of two doors ends | a new `[raytrace][portal]` case | 0.3 ms with no door in view | P4 over 3 pixels at a sphere mouth: flat doors alone |
| S4 | sun and lamps through the stack: water takes its colour by depth, a coloured sun shadow in raster frames, caustics weighed by the sun that is left and by the normal map | P6: a red pane over a pool tints bed and net red in both kinds of frame. P7: no pane, no change | a new `[gpu][water]` case | 0.5 ms raster | over 1 ms: traced frames alone |
| S5 | raster: fog, water and glass folded by depth | P8: fog before glass and glass before fog differ, and each is within 10 % of the reference | a new `[gpu]` case | 0.5 ms where two layers meet | U4 under 1 % |
| S6 | grains go quiet under every body, a tank and a wormhole under water in the `LightScattering` demo, guide | P9: captures of both, and no sparkle under a lake | `test_examples "*scattering*"` | 0.1 ms | the demo under 60 frames a second: no tank |

### Found while building

| # | what | where | in slice |
|---|---|---|---|
| F1 | stray pixels along the thin edges of panes that touch. Two faults: a ray moved off one side was past a side at the same place and never met it, and one that total reflection kept within a pane ended black. Fixed with a short second ray at each border, `CrossTouching`: 377 pixels unlike panes that reach into each other are now 17. A thin broken line stays at the far corner: the pane's end seen through the glass, less than a pixel wide, with or without a gap | `path-common.glsl` | S2, done |
| F2 | the costs of S1 were taken on a shared card | budgets and U1 | S2, done |
| F3 | light aimed at under water loses its colour by half the depth, as `water-surface.frag` takes it, not by the way it went | `Follow` in `path-common.glsl` | S4 replaces it |
| F4 | the rasteriser draws no sides of a body and takes its colour along the straight way, so a grazing look is darker than the reference | `water-surface.frag` | none |
| F5 | an eye under water has the water laid over the picture as far as the drawn surface behind. Glass there starts its rays with those metres already paid, `pathDrawn` | `ray-lighting.glsl` | S5 must change both if it moves that pass |

### What slice 2 measured

1280 by 720, dev build, fastest tenth, six runs in turn.

| scene | `Ray Traced Quality` | `Path Traced` |
|---|---|---|
| a lake in view, no glass: rays that meet it against rays that go by | 1.28 against 1.27 ms | 1.68 against 1.68 ms |
| a lake behind a pane over the whole picture, still | 4.57 against 3.40 ms | 5.14 against 3.93 ms |
| the same with waves | 4.95 ms | 5.52 ms |
| a tank of glass over the picture, no `WaterBody`: with `CrossTouching` against without | 2.65 against 2.41 ms | 3.46 against 3.23 ms |

## Not doing

Light focused by curved glass. Two worlds in one ray scene. Rivers, foam and simulated cells
in the ray scene: a ray would search a grid at each step.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| fewer waves for a ray | 16 or 12 waves: the same time | the cost is that rays part, not the sum | a body with more than 16 waves |
| the higher index rules an overlap | none, by thought | ice, 1.31, would vanish in water, 1.33 | never |
