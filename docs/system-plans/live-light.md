# Live light plan

**Status: proposed.** Branch: new, over parts that exist. Checked against `a77806352` on 2026-12-31. Nothing here is built. v0.29.
Keeps E1 to E6 and the owners of [better light](light-features.md), and V1 to V10 of [the first video page](video-features.md).

`[C]` read in our code or docs, `[M]` measured for this plan, `[U]` asked for, `[W]` web or video, `[G]` target. Shaders are in `mono.engine/resources/shaders`, render files in `mono.engine/render/src`.

## Goal

In the ordinary drawn frame a room is lit by the sun on the floor behind you, an opened door lets light in, smoke in a dark hall is dark, and a dull metal floor
shows the lamp out of view `[U]`. No bake, one level to set.

| world | cubes that hold light, one eye `[M]` | Low, Medium, High `[G]` | sent a frame, still / busy |
|---|---|---|---|
| small: a house, 14 boxes | 11,169 | 0.4, 0.9, 1.7 ms | 0 / 0.8 KB |
| busy: a street, 22,401 boxes | 102,144; 110,356 at a run | 0.6, 1.4, 2.6 ms | 0 / 0.8 KB |
| huge: 131,072 things | 50,887; 60,446 at a run | 0.8, 1.8, 3.2 ms | 0 / 0.8 KB |

Times are what the level adds to `DefaultPBR` at 2560x1440, native, RTX 4090, `release`. Bytes come on top of the rows that move. Processor: 0.1 ms over the upkeep of the rays' scene.

| memory at 2560x1440 | Low | Medium | High |
|---|---|---|---|
| cubes, a world: 262,144 of 44 bytes | 11.5 MB | 11.5 | 11.5 |
| grid, a world | 10.5 | 10.5 | 10.5 |
| history of the picture, a view | 4.1 | 27.6 | 82.9 |
| together | 26.2 | 49.7 | 105.0 |

The scene for rays comes on top, and an ordinary frame has none today: U1.

**Error (E1)**, root mean square of the shown value, one is white. Today `[C]` from [the table of profiles](../engine/RENDERING_PRESETS.md#choosing-a-frame):

| view, still / sliding | `RasterUpscaled` | `RayTracedPerformance` | Medium wanted `[G]` |
|---|---|---|---|
| `Courtyard` | 0.075 / 0.077 | 0.019 / 0.020 | 0.030 |
| `MirrorRoom` | 0.427 / 0.428 | 0.042 / 0.041 | 0.060 |
| the six other views of E1 | L1 | L1 | half of today's in `BouncedLight` and `IceThrone`, nowhere over today's |

A still pixel changes under 1 of 255 from frame to frame at Medium. A switched lamp shows to nine tenths in 20 frames, an opened door in 15 `[G]`.

The films complain of leaks through walls under 20 to 25 cm, sparkle of small bright things, lag and the screen's edge `[W]`.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | What does a new world made in Studio start with? | Medium. Worlds that exist, demos and frames stay to the byte (E4) | Off as today, and an author has to find it |
| D2 | `BouncedLight` is Off, Half, Full. Add Low, Medium, High beside them? | yes. Half and Full stay as they are, and a device without rays falls back to Half | worlds that use Half and Full change |
| D3 | May a player choose Off where the author has a level? | only if the author allows it: flat light makes dark rooms bright, an advantage | always |
| D4 | Traced frames read the same cubes. May they change where they get nearer to the reference? | yes, when no E1 view gets worse | two tables |
| D5 | May a script ask how light a place is? | no. The answer is late, differs by card and is never on a server | a client function, only for what is shown |

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | light kept by place | `raytrace/RayCache.hpp:28`, `ray-cache.glsl` | 262,144 cubes, 6 ways to face, 36,864 paths a frame, 25 cm within 16 m | held **for one view**: in `RayLightingImages`, `raytrace/RayLighting.hpp` |
| K2 | names of cubes | `CellOf`, `path-common.glsl:697` | place measured from the drawing origin | **after a shift of `WorldOrigin` old names mean other places**, for up to 60 frames (deduced, not run) |
| K3 | reaction | `LightsChanged`, `raytrace/RayCache.cpp:43` | any lamp that changes shortens **every** average | one flickering torch keeps the whole table noisy |
| K4 | walls | `Anchored`, `path-common.glsl` | a short ray where a wall splits a cube | nothing |
| K5 | plants | `KeepsLight`, same file | keep none: a path ends in them | L6 |
| K6 | the scene | `RaySceneOf`, `raytrace/RayScene.cpp:1844` | one for each world, views share it, 4 worlds, let go after 240 frames | nothing: path light owns it |
| K7 | traced bounce over a drawn sun | `RaytraceDocument`, `presentation/WorldFrame.cpp:85` | `Lighting.Raytrace*` can say shadows Off, light Quarter, reflections Half **today** | becomes the levels |
| K8 | bindings of a ray program | `raytrace/RayLighting.cpp` | 8 of 8 read buffers and 4 of 4 uniforms used, 7 written buffers free | cubes stay in the written one |
| K9 | screen traced light | `nodes/BounceNodes.cpp`, `bounced-light-trace.comp` | 1.1 ms Half, 3.3 Full at 1080p; no history; blind outside the picture | stays for devices without rays |
| K10 | baked probes | `scene/environment/BouncedLight.hpp`, [guide](../engine/BOUNCED_LIGHT.md) | 1,600 bytes each, 16 boxes | also fill the grid |
| K11 | particles, fog, water | `RenderParticles.cpp:2313`, `volume.glsl`, `water-lighting.glsl:113` | flat `Ambient` | read the grid |
| K12 | glass, forward surfaces | `surface-shading.glsl:64` | flat too, all 16 samplers used | the grid is a buffer |
| K13 | missed reflections | `ssr-trace.comp` | a ray that leaves the picture takes the sky, indoors too | L5 |
| K14 | node `global-illumination` | `global-illumination.comp`, `PipelineCatalogue.cpp:313` | **noise times colour, no light** | goes |

### Probes for this plan

On the processor, made scenes, our rules copied. They settle order, not milliseconds.

**A shared field of distances: no.** `[M]`

| rays that get through a closed wall of | 5 cm | 10 cm | 20 cm |
|---|---|---|---|
| cells of 10 cm | 27.4 % | 0.17 % | 0.15 % |
| cells of 20 cm | 64.8 % | 26.9 % | 0.31 % |

Grown by half a cell's diagonal nothing gets through, but rays stop 14 and 28 cm early: dark corners. Nor is it cheaper. Mean reads of a bounced ray, top tree only:

| | house | street | indoors in town | 131,072 things |
|---|---|---|---|---|
| tree we have, nodes and boxes | 8.8 | 22.1 | 24.0 | 28.4 |
| perfect field, steps | 11.7 | 16.1 | 12.2 | 16.2 |

At best half the reads, for 15.7 MB of bricks, their upkeep and a second store of surfaces. [GI-1.0](https://arxiv.org/pdf/2310.19855) tried it too: the gain "was not big enough" `[W]`.

**How the drawn frame should read the cubes** (error of the bounced part, lit room and dark room behind a door) `[M]`:

| way | lit | dark | leak through 10 cm, mean and worst spot, of about 1.2 next door |
|---|---|---|---|
| one even light, the best there is | 0.041 | 0.041 | - |
| rays that end in cubes, many | 0.007 | 0.012 | **0 and 0**, also at 5 cm |
| probes every 0.5 m, 64 rays, 64 distances | 0.015 | 0.021 | 0.0006 and 0.273 |
| probes every 1 m | 0.021 | 0.048 | 0.0125 and 1.244 |

So surfaces send rays; probes serve what has none.

**How fast it shows**, frames to nine tenths, before the picture's own history `[M]`. Told: averages cut everywhere, as today for lamps. Own: a cube has a second, short average and jumps to it when the two part.

| paths a frame | lamp on: told, not told, own | lamp off | door, eye in the dark room |
|---|---|---|---|
| 36,864 | 20, 12, **9** | 2, 12, 10 | 39, 11, **10** |
| 9,216 | 26, 32, **25** | 2, 33, 17 | 67, 37, **20** |

In 60 still frames own jumps by mistake 1,275 times among 11,348 cubes; the mean light stays (0.9593, 0.9591).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | What do the rays' trees cost a frame that never had them? | first users of them outside traced frames | L1: memory and upkeep in 8 views, and `just bench suite.engine.render.bench.rayarrival` in `release` | over 1 ms in the middle or 8 at worst: levels wait for path light to count arrivals | development build, 1,024 new things a frame: 19 ms middle, 177 worst `[C]` |
| U2 | Is a sixteenth of a ray a pixel quiet enough? | the look of Medium | L1, still and sliding | over 1 of 255 still: 4 rays a tile before any other way | open |
| U3 | Do false jumps show? | own replaces told | L3, `IceThrone` with 40 flickering lamps | flicker higher than now: a jump needs two looks | open |
| U4 | How many cubes does a wood ask for at 1 m, no facing? | why plants keep none | L6, `MixedForest` | over 65,536: crowns alone | open |
| U5 | Is an eighth of each side enough for Low? | the cheapest level | L7 against Half | not nearer to the reference than Half in 6 of 8 views: Low goes | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [path light](path-light.md) | this | what a ray meets, `TraceScene` | they | in the shader | no rays: Half and baked probes |
| join | this | path light | light at a place, `CachedLight`; numbers of cubes for its guide, now one table a world | this | in the shader | the path goes on |
| join | path light | this | the filter: today's, then `RayClean` (new there) | they | each frame | today's |
| join | [many lights](many-lights.md) | this | `PickLamp` (new there) for lamps and glowing things a path sees | they | in the shader | `DirectLobes` as now |
| join | [shadow pages](shadow-pages.md) | this | `SunSeen` (new there) in view; a ray asks elsewhere | they | in the shader | today's maps |
| join | [look and light](look-and-light.md) L6 | this | sky for rays that meet nothing, by roughness | they | on change | sky as today |
| join | row changes | this | at most 16 boxes a frame: lamps switched, things over 1 m moved | `raytrace/RayScene.cpp` | same frame | cubes notice alone |
| map | `WorldOrigin` | this | whole cubes and rest for each size of cube | this | on a shift | must be there: K2 |
| map | baked probes | grid | light by direction to 4 numbers a colour, lossy | this | on load | the grid's own rays |
| join | this | fog, particles, [water](water-look.md), glass | `LightAround` (new): light at a place from a side | this | in the shader | flat `Ambient` |
| join | this | [frame budget](frame-budget.md), [escape menu](escape-menu.md) | levers, level | they | each frame | the author's |

Not touched: server, physics, sound, saved worlds, replication beyond two properties.

## Model

**Rule:** light is kept once for a world, by place. A picture only asks for it, no picture owns it, and nothing that decides ever reads it.

```text
9,216 or 36,864 paths a frame --> cubes of the world (surfaces, 6 ways to face) <-- traced frames, mirrors, cameras
                                    |                         |
      rays from pixels, 1/64 to 1/4 of a ray            grid round the eye, 64 rays a place
      -> filter -> surfaces in view                     -> fog, particles, water, glass, forward surfaces
```

**Cubes.** The table of K1, held beside the scene of K6 and not in the view. Size follows the nearest of at most 8 eyes: views, cameras, mirrors in use, far mouths of doorways. All of a world's eyes share one number
of paths, half for the main one. Two eyes over 32 m apart get 524,288 cubes, 23.1 MB: one eye fills up to 49 % `[M]`. A full row refuses, as now, and the path goes on.

**Origin and planets.** A name counts whole cubes from the true middle of the world, wrapped at 32 bits: the card adds an offset worked out in whole numbers for each size of cube, so a shift changes no name. On a planet the six
facings stay the world's, as on slopes today.

**A new cube** asks the one of twice its size at its place, and takes its light as 4 paths, so an eye that runs finds no black rim. **A changed one** jumps by itself (own). Boxes from the processor cut averages
only inside them, so a lamp that goes out is dark at once and a torch disturbs its own room alone. **A door** needs nothing: the ray goes through it.

**Surfaces.** One ray for each tile of pixels, turned by pixel and frame, ends in a cube at its first hit, or goes on once. The sun of the drawn frame stays a map. The filter is that of traced frames. The result replaces
the flat `Ambient`. Contact shadows stay `ssao`.

**Grid.** 4 levels of 32 x 16 x 32 places, 0.5, 1, 2 and 4 m apart, flat side to the axis nearest to up: 65,536 places of 160 bytes, 128 m across. A place holds 4 numbers a colour (24 bytes), 64 distances with their spread
(128) and its state (8). 512 places a frame, 256 at Low, 64 fixed rays each that end in cubes: fixed, so the grid does not flicker. First changed boxes, then new places (256 a frame at 8 m/s), then half to the finest level, which comes round in
64 frames. An eye that is too fast loses the finest level, not the frame. Other eyes over 16 m off get the two coarse levels, 5.2 MB, for at most 3. Past the grid the light is flat, as now.

**Rough reflections.** Screen first, as now. What leaves the picture or passes behind something asks the trees instead of the sky, and the hit reads its cube. Above a roughness of 0.6 the bounced light stands in. A flat true
mirror stays a drawn picture (`SurfaceCamera`). At Low no rays go, but the sky's share falls with what the grid sees that way, so a dark hall no longer mirrors the sky.

**Glowing things.** Their glow is added at the hit and never kept, so it comes and goes in one frame. Small ones sparkle, as rays hit them by luck: many lights picks them (its M6). Until then `brightest-ray` 32 bounds them.

| rival | why it loses |
|---|---|
| distance field with cards of kept surfaces, as [Lumen](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf) in software | the first two tables above. Its authors ask for walls of [10 cm or more](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine) `[W]` |
| probes on the screen, 1 in 16 x 16 pixels with 16 rays | the same 230,400 rays as ours at 2560x1440, and a second filter. Reopen if U2 fails twice |
| volumes of probes for all, as [DDGI](https://jcgt.org/published/0010/02/01/paper.pdf) | spots as bright as next door behind 10 cm at 1 m, third table |
| reading a cube at the pixel | a cube holds the sun and lamps too, and shows its edges; on smooth surfaces it had 2.5 times the error `[C]` |
| [patches grown on what is seen](https://advances.realtimerendering.com/s2021/SIGGRAPH%20Advances%202021%20-%20Surfel%20GI.pdf) | start from the picture alone |

For scale `[W]`: Lumen at 1080p on a PlayStation 5, one scene: 2.77 ms at a sixteenth of a ray a pixel, 4.63 at a quarter. GI-1.0: 1.9 to 3.4 ms on an RTX 3080.

### What an author touches

| thing | values |
|---|---|
| `Lighting.BouncedLight` | adds `Low`, `Medium`, `High` (all new) to `Off`, `Half`, `Full`. Anything else is refused |
| `Lighting.PlayersMayTurnLightOff` (new) | off by default (D3) |
| `LightProbeVolume` | as now; where one is, its box counts before the grid |

```luau
local Lighting = game:GetService("Lighting")
Lighting.BouncedLight = Enum.BouncedLightQuality.Medium -- (new)
Lighting.Ambient = Color3.new() -- closed rooms are as dark as they are
```

On a client the line is the player's choice, as today (`LocalBouncedLight`). A traced profile rules over it.

**Steps.** Nodes `light-kept` (new: averages and paths) and `light-grid` (new) come before `deferred-lighting`; the pixel's rays are `ray-trace`, which exists. Each is in the frame's document to copy, set or replace. An author's
shader reads the grid through `LightAround` and may add to its buffer. **Record:** `render.live-light` (new) in the family `render`, one a world and frame, with the counters below. No new family. **Studio:** three view modes
(kept light, how well it is known, places of the grid) and a hint on walls under 10 cm. **Escape menu:** "Bounced light: game's choice, Low, Medium, High", and Off by D3.

### Levers (E6)

| lever | High | Medium | Low | error of each step |
|---|---|---|---|---|
| rays for bounce, 2560x1440 | quarter of a side, 4 each: 921,600 | 1 each: 230,400 | an eighth of a side: 57,600 | half to quarter in traced frames: `Courtyard` 0.016 to 0.019 `[C]`; rest L7 |
| rays for reflection, at most | half: 921,600 | quarter: 230,400 | 0 | L5 |
| paths for cubes | 36,864 | 36,864 | 9,216 | same light within 2 %, later `[M]` |
| rays for the grid | 32,768 | 32,768 | 16,384 | later, not wrong |
| together | 1,912,832 | 530,432 | 83,200 | |

A change of level keeps cubes and grid and blends over 12 frames.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| cubes | card, one table a world | paths; boxes | 512 of boxes (16 of 32) | shown |
| eyes and offsets | in the block the rays have (K8) | views, origin | 64 and 256 | shown |
| grid | card, one a world | its rays; baked boxes | 0 | shown |
| history | card, a view: 72 bytes a traced pixel for one signal of a size, 120 for two | rays | 0 | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| settle, paths, grid | graphics queue, once a world and frame, before its first view | the rays' scene; never a program that compiles | cubes marked by the last frame; 512 places |
| rays of pixels, filter | graphics queue, each view | depth and normals | tiles |
| boxes, eyes | render recording | nothing | 16, 8 |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `light.cubes`, `light.cubes-known`, `light.jumps`, `light.refused` (new) | settle | count, read 2 to 3 frames late | store is on and has room |
| `light.places`, `light.rays` (new) | grid, rays | count | levers |
| spans `light-kept`, `light-grid` (new) beside those of `ray-trace` | the passes | ms | table one |
| error in 8 views, 5 frames, still, sliding, lamp switched, door opened; step of a still pixel | `suite.engine.render.bench.ray-error` (new) | rms, frames | E1. Path light names the same suite: the first to land builds it |

Off costs 0 passes and 0 bytes. Every gate also asks for `light.rays` over 0, so none passes with the part off.

## Places (E5)

| place | what happens |
|---|---|
| plants | cubes of 1 m, no facing (L6); leaves read the grid near, the crown's share as now |
| smooth ground | as any surface; own cubes |
| water | surface and depth read the grid; the bed is lit by it |
| fog, clouds | fog reads the grid at each step; clouds keep the sky |
| particles | at the middle of each, in the vertex shader, not one light for an emitter |
| fur, shells | light of the skin, read once |
| skinned | lit by rays at once, light others by their posed triangles |
| glass, forward surfaces | grid from both sides, one storage buffer |
| mirrors, cameras | the grid alone: no rays, no history |
| doorways, wormholes | rays pass 4 pairs, as now; far mouths are eyes |
| other worlds | a store each, for 4 worlds; more read flat light |
| planets | names in whole cubes; grid turned to the nearest axis |
| parallel rays | the eye is the middle of the picture |
| browser, Metal | browser: rays need 9 storage buffers, WebGPU promises 8, so Half, and the grid from baked probes. Metal: not tried |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| table for each view (K1) | replace | search | L2 |
| `LightsChanged` for the whole table (K3) | delete | search finds none | L3 |
| `global-illumination` node and shader (K14). Users: `RenderFeaturesDemo`, `RayConsumers.cpp` | delete, with a message for old frames; path light's R4 does its two siblings | `just test`, search | L4 |
| Half, Full (K9), probes (K10), flat `Ambient` | keep: devices without rays, browser, levels off | D2, E3 | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | the judge, and Medium out of what exists (K7): drawn sun, rays at a quarter, native size. No new shader | P1: `Courtyard` at 0.030 or less, and `DefaultPBR` fails the same test. P2: still pixel under 1 of 255. P3: U1's table for 8 views | `just bench suite.engine.render.bench.ray-error` (new), `just bench suite.engine.render.bench.raylighting` | 2.5 ms in all 8 views | over 4 ms or P2 fails with 4 rays: probes on the screen are tried, once |
| L2 | one store a world, eyes, names that outlive a shift | P4: a second view 50 m off has nine tenths of its light in its first frame when a first one stood there. P5: a shift by 1,024 m changes no pixel by over 1 of 255; today's code should fail this. P6: two views, one table | `just render-check "[raytrace]"` | 0 ms, 11.5 MB a world | hashing in 32 bits collides over 1 in 10,000: a second check word |
| L3 | own jumps, boxes, light from the bigger cube, settle only what was marked | P7: lamp on 12 frames, off 4, door 12, to nine tenths in the cubes. P8: 40 torches in another house: known paths here stay 32. P9: cut to a new place: nine tenths in 30 frames | same, tags `[lightkept]` (new; 0 cases counts as failed) | 0.1 ms | U3 |
| L4 | levels in the frames, D1's worlds, fallback, player's choice, old node out | P10: Off, Half, Full equal to the byte in 12 pictures. P11: rays refused by a test switch: the frame draws Half. P12: a saved world opens with its value | `just render-check "[bounced]"`, `just components-check`, `just bindings-check` | table one | any byte differs |
| L5 | reflections from the trees | P13: `MirrorRoom` 0.060. P14: a red wall out of view stands in a floor of roughness 0.3 within 0.03 of the reference. P15: a closed hall mirrors under 1 of 255 of sky | `just bench demo.lighting.mirrorroom`, `just render-check "[lightkept]"` | 0.5 ms at Medium | over 1 ms: roughness 0.4 and less |
| L6 | grid, then fog, particles, water, glass; plants' cubes | P16: smoke in a closed hall under 2 % of that outside, today it is equal. P17: walls of 5, 10 and 20 cm in the finest level: under 1 % of next door, mean. P18: a still grid changes no byte of the picture. P19: `MixedForest` not worse, U4 | `just render-check "[lightkept]"`, `just bench demo.mixedforest` | 0.3 ms, 10.5 MB | plants cost over 0.3 ms or win under 5 %: they stay without |
| L7 | High, Low and its share of sky, baked boxes into the grid, browser | P20: levers above filled in. P15 at Low too. U5. P21: the page of `BouncedLight` draws with its baked house | `just browser-check BouncedLight`, `just bench @light` | table one | U5 |
| L8 | Studio's three views and hint, record, menu row, guide, skill | P22: a copied `light-grid` that adds one green lamp turns smoke green. P23: a client that turns levels 50 times leaks 0 bytes | `just hooks-check`, `just skills-check`, `just docs-pages-check`, `just test-pr` | 0 ms while closed | a closed view costs a pass |
| L9 | three rounds of optimisation, then this plan is pruned | P24: the first two tables hold. Rounds: fewer cubes settled; places in walls skipped; shorter rays | `just bench @light`, `just bench @big`, each in turns with the build before (`--against`) | table one | a round under 3 % |

L1 to L4 are useful alone. L5 and L6 need L2. Path light's R1 may land before or after L2.

**The walk.** Studio, new world: walls of 10 cm, a lid, a lamp, a door. At each level switch the lamp, open the door, walk 1,100 m off and back, add smoke and a second viewport. Off: flat, as before. A word: refused. Then as a player.

## Not doing

- What owners in Joins do: picking lamps, cleaning, trees, sun and lamp shadows, exposure.
- Light through leaves on the way, patterns of glass, light from embers (many lights M8).

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| shared field of distances, 2026-12-31 | 12 to 16 steps against 9 to 28 reads; 27 % of rays through 5 cm `[M]` | not cheaper, leaks | things pass a million in one tree, or two other plans need it |

`/goal Build docs/system-plans/live-light.md, L1 to L9, by its gates`
