# Live light plan

**Status: proposed.** Branch: new, over parts that exist. Checked against `c98f7164b` on 2026-12-31, after one cold review. Nothing here is built. v0.29.
Keeps E1 to E6 and the owners of [better light](light-features.md) and V1 to V10 of [the first set](video-features.md).

`[C]` read in our code or docs, `[M]` measured for this plan, `[U]` asked for, `[W]` web or video, `[G]` target. Shaders are in `mono.engine/resources/shaders`, render files in `mono.engine/render/src`.

## Goal

In the ordinary drawn frame a room is lit by the sun on the floor behind you, an opened door lets light in, smoke in a dark hall is dark, and a dull floor shows
the lamp out of view `[U]`. No bake, one level to set.

| world | cubes that hold light, one eye `[M]` | Low, Medium, High `[G]` | sent a frame, still / busy |
|---|---|---|---|
| small: a house | 11,169 | 0.4, 0.9, 1.7 ms | 0 / 0.9 KB |
| busy: a town, 22,401 boxes | 102,144 in a street; 129,128 over its roofs at a run, 49 % of the table | 0.6, 1.4, 2.6 ms | 0 / 0.9 KB |
| huge: 131,072 things | 50,887; 60,446 at a run | 0.8, 1.8, 3.2 ms | 0 / 0.9 KB |

What the level adds to `DefaultPBR` at 2560x1440, native, RTX 4090, `release`. Processor: 0.1 ms over the upkeep of the rays' scene.
Medium's 1.4: rays of pixels and filter 0.7, paths and averages 0.2 (L1), reflections 0.3 (L5), grid 0.2 (L6).

Memory at 2560x1440: 26.2, 49.7 and 105.0 MB. Of these each world has 11.5 for 262,144 cubes of 44 bytes and 10.5 for the grid, and each view 4.1, 27.6 or 82.9 for the filter's history. The rays' scenes come on top (K6, U1).

**Error (E1)**, root mean square of the shown value, one is white. Today `[C]` from [the table of profiles](../engine/RENDERING_PRESETS.md#choosing-a-frame):

| view, still / sliding | `RasterUpscaled` | `RayTracedPerformance` | Medium wanted `[G]` |
|---|---|---|---|
| `Courtyard` | 0.075 / 0.077 | 0.019 / 0.020 | 0.030 |
| `MirrorRoom` | 0.427 / 0.428 | 0.042 / 0.041 | 0.060 |
| the six other views of E1 | L1 | L1 | half of today's in `BouncedLight` and `IceThrone`, nowhere over today's |

A still pixel changes under 1 of 255 from frame to frame. A lamp switched on or off, or a door opened, shows **in the picture** to nine tenths in 25 frames at Medium and High, 40 at Low `[G]`: the cubes need 10 and 25
`[M]`, the filter gets the rest. Traced frames take about 32 today `[C]`.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | What does a new world made in Studio start with? | Medium, once path light has counted arrivals (U1). What exists stays to the byte (E4) | Off as today |
| D2 | `BouncedLight` is Off, Half, Full. Add Low, Medium, High beside them? | yes. Half and Full stay, and a device without rays falls back to Half | worlds that use Half and Full change |
| D3 | Traced frames read the same cubes. May they change where they get nearer to the reference? | yes, when no E1 view gets worse | two tables |
| D4 | May a script ask how light a place is? | no: late, differs by card, never on a server | a client function, only for what is shown |

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | light kept by place | `raytrace/RayCache.hpp:28`, `ray-cache.glsl` | 262,144 cubes, 6 ways to face, 36,864 paths a frame, 25 cm within 16 m | held **for one view**: in `RayLightingImages`, `raytrace/RayLighting.hpp` |
| K2 | names of cubes | `CellOf`, `path-common.glsl:697` | place measured from the drawing origin | **after a shift of `WorldOrigin` old names mean other places** (deduced, not run) |
| K3 | reaction | `LightsChanged`, `raytrace/RayCache.cpp:43` | any lamp that changes shortens **every** average | one torch keeps the whole table noisy |
| K5 | plants | `KeepsLight`, `path-common.glsl` | keep none: a path ends in them | L6 |
| K6 | the scene | `RaySceneOf`, `raytrace/RayScene.cpp:1844` | one for each world, name, **eye that hides its own body** and use; past 4 the oldest goes | path light's. Cubes may not hang on it: L2 |
| K6b | its lamps | `raytrace/RayScene.cpp:353` | at most 16, of the view that asked last | two eyes swap them each frame |
| K6c | its room | `raytrace/GeometryScene.hpp:54`, `KeepInBudget` | 262,144 things; 1,048,576 triangles, 4,194,304 at most. Past the triangles **shapes get coarser**; past the things some are missing | counted: L1 |
| K7 | traced bounce over a drawn sun | `RaytraceDocument`, `presentation/WorldFrame.cpp:85` | `Lighting.Raytrace*` can say it **today** | it **replaces** a frame of the world's own (`:191`), so levels do not go through it |
| K8 | bindings of a ray program | `raytrace/RayLighting.cpp` | 8 of 8 read buffers and 4 of 4 uniforms used, 7 written buffers free | cubes stay in the written one; path light keeps the table of slots |
| K9 | screen traced light | `nodes/BounceNodes.cpp`, `bounced-light-trace.comp` | 1.1 ms Half, 3.3 Full at 1080p; no history; blind outside the picture | stays for devices without rays |
| K10 | baked probes | `scene/environment/BouncedLight.hpp`, [guide](../engine/BOUNCED_LIGHT.md) | 1,600 bytes each, 16 boxes | also fill the grid |
| K11 | particles, fog, water, glass | `RenderParticles.cpp:2313`, `volume.glsl`, `water-lighting.glsl:113`, `surface-shading.glsl:64` | flat `Ambient`; the last uses all 16 samplers | read the grid, a buffer |
| K13 | missed reflections | `ssr-trace.comp` | what leaves the picture takes the sky, indoors too | L5 |
| K14 | node `global-illumination` | `global-illumination.comp`, `PipelineCatalogue.cpp:313` | **noise times colour, no light** | goes |

### Probes for this plan

On the processor, in made scenes: they settle order, not milliseconds.

**A shared field of distances: no** `[M]`. With cells of 10 cm 27.4 % of rays get through a closed wall of 5 cm, with 20 cm 26.9 % through 10. Cells grown by half a diagonal let none through, but stop rays 14 and 28 cm early: dark corners. A bounced ray reads 8.8
nodes and boxes of our tree in a house, 22 in a street, 28 among 131,072 things; a perfect field takes 12, 16 and 16 steps, for 15.7 MB of bricks, their upkeep and a second store of surfaces. [GI-1.0](https://arxiv.org/pdf/2310.19855) tried it too: the gain "was not big enough" `[W]`.

**How a drawn frame should read the cubes** (error of the bounced part, a lit room and a dark one behind a door) `[M]`:

| way | lit | dark | leak through 10 cm, mean and worst spot, of about 1.2 next door |
|---|---|---|---|
| one even light, the best there is | 0.041 | 0.041 | - |
| rays that end in cubes, many | 0.007 | 0.012 | **0 and 0**, also at 5 cm |
| probes every 0.5 m, 64 rays, 64 distances | 0.015 | 0.021 | 0.0006 and **0.273** |
| probes every 1 m | 0.021 | 0.048 | 0.0125 and 1.244 |
| probes, a ray to each place read | 0.014 | 0.017 | 0 and 0, also at 5 cm |

Of 500 spots behind a wall, plain probes at 0.5 m light 7 over 4 % at 5 cm (worst 1.164), 1 at 10 cm and none at 20 cm. So surfaces send rays; probes serve what has none.

**How fast it shows**, frames to nine tenths, without the filter `[M]`. Told: averages cut everywhere, as today for lamps. Own: a cube has a second, short average and jumps to it when the two part.

| paths a frame | lamp on: told, not told, own | lamp off | door, eye in the dark room |
|---|---|---|---|
| 36,864 | 20, 12, **9** | 2, 12, 10 | 39, 11, **10** |
| 9,216 | 26, 32, **25** | 2, 33, 17 | 67, 37, **20** |

In 60 still frames own jumps by mistake 1,275 times among 11,348 cubes; the mean light stays.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | What do the rays' trees cost a frame that never had them? | first users of them outside traced frames | L1: memory and upkeep in 8 views, and `just bench suite.engine.render.bench.rayarrival` in `release` | over 1 ms in the middle or 8 at worst: D1 waits, a level stays the author's risk | development build, 1,024 new things a frame: 19 ms middle, 177 worst `[C]` |
| U2 | Is a sixteenth of a ray a pixel quiet enough? | the look of Medium | L1, still and sliding | over 1 of 255 still: 4 rays a tile | open |
| U3 | Do false jumps show? | own replaces told | L3, `IceThrone` with 40 flickering lamps | flicker higher than now: a jump needs two looks | open |
| U4 | How many cubes of 1 m does a wood ask for? | why plants keep none | L6, `MixedForest` | over 65,536: crowns alone | open |
| U5 | Is an eighth of each side enough? | Low | L7 against Half | not better than Half in 6 of 8 views: Low goes | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [path light](path-light.md) | this | `TraceScene`; its slice that counts arrivals | they | in the shader | until then a frame uses the tree it has; late things give no light, and `light.late` counts them |
| join | this | path light | `CachedLight`; the number of cubes, 262,144 or 524,288, sizes its guide (34.9 or 52.7 MB); a cube given up clears its row | this | in the shader | the path goes on |
| join | path light | this | the filter, `RayClean` (new there) | they | each frame | today's |
| join | [many lights](many-lights.md) M1, before L1 | this | one table of lamps a world, for all its eyes | they | on change | K6b: one eye's lamps |
| join | many lights | this | `PickLamp`, `GlowPicked` (new there): a ray that hits a patch picked as a lamp adds nothing for it | they | in the shader | `DirectLobes`; the ray adds the glow |
| join | [shadow pages](shadow-pages.md) | this | `SunSeen` (new there) in view | they | in the shader | today's maps |
| join | [look and light](look-and-light.md) L6 | this | sky for rays that meet nothing, by roughness | they | on change | sky as today |
| join | row changes | this | at most 16 boxes a frame: lamps switched, big things moved | this | same frame | cubes notice alone |
| map | `WorldOrigin` | this | offset in whole cubes for each size | this | on a shift | must be there: K2 |
| map | baked probes | grid | to 4 numbers a colour, lossy | this | on load | its own rays |
| join | this | fog, particles, [water](water.md), glass | `LightAround` (new): light at a place from a side | this | in the shader | flat `Ambient` |
| join | this | [frame budget](frame-budget.md), [escape menu](escape-menu.md) | rows of levers; the row "Bounced light" under Graphics | they | L9; L8 | the author's level |

Not touched: server, physics, sound.

## Model

**Rule:** light is kept once for a world, by place. A picture only asks for it, no picture owns it, and nothing that decides ever reads it.

**Cubes.** The table of K1, one for each world by id and name, whatever eyes and scenes look at it. Paths run in the scene that hides no body, or in the first there is. A scene that ends does not empty it. Size follows the nearest of at most 8 eyes: views, cameras, mirrors in use, far mouths of doorways. A world's eyes share one number
of paths, half for the main one. Two eyes over 32 m apart get 524,288 cubes, 23.1 MB, filed again in one pass. A full row refuses, as now, and the path goes on.

**Origin and planets.** A name counts whole cubes from the true middle of the world, wrapped at 32 bits, so a shift changes no name. On a planet the six facings stay the world's.

**A new cube** takes the light of the one twice its size as 4 paths, so an eye that runs finds no black rim. **A changed one** jumps by itself (own). Boxes from the processor cut averages
inside them alone, so a lamp goes dark at once and a torch disturbs only its room. A door needs nothing: rays go through it.

**Surfaces.** One ray for each tile of pixels, turned by pixel and frame, ends in a cube at its first hit, or goes on once. The sun of the drawn frame stays a map. The filter is that of traced frames. The result replaces
`Ambient`; contact shadows stay `ssao`.

**Grid.** 4 levels of 32 x 16 x 32 places, 0.5, 1, 2 and 4 m apart, flat side to the axis nearest to up: 65,536 places of 160 bytes, 128 m across. A place holds 4 numbers a colour (24 bytes), 64 distances with their spread
(128) and its state (8). 512 places a frame, 256 at Low, 64 fixed rays each that end in cubes: fixed, so it does not flicker. First changed boxes, then new places (256 a frame at 8 m/s), then half to the finest level, all of it in
64 frames. Too fast an eye loses that level. Other eyes over 16 m off get the two coarse levels, 5.2 MB, for at most 3. Past the grid the light is flat, as now.
It is read without a ray, so a spot behind a wall under 20 cm can show in smoke or glass (P17).

**Frames.** `LiveLightDocument` (new) puts the nodes into the document the world has, its own too, as `UpscaledDocument` does for upscalers, and runs before that in `InstallWorldFrame`. A frame with no `deferred-lighting`, or that traces already, stays as it is: the log says why
once, the menu row is grey. Under a level `bounced-light` rests.

**Too much for the trees** (K6c). Shapes get coarser, so a far wall may open a slit. Past 262,144 things some are drawn but let light pass. `light.coarse` and `light.missing` say so, and Studio.

**Rough reflections.** Screen first, as now. What the picture lacks asks the trees instead of the sky, and the hit reads its cube. Above a roughness of 0.6 the bounced light stands in. A flat
mirror stays a drawn picture. At Low no rays go, but the sky's share falls with what the grid sees that way.

**Glowing things.** Glow is added at the hit and never kept. Small ones sparkle until many lights picks them (its M6); `brightest-ray` 32 bounds them till then.

| rival | why it loses |
|---|---|
| distance field with cards of kept surfaces, as [Lumen](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf) in software | the probe above. It asks for walls of [10 cm or more](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine) `[W]` |
| probes on the screen, 16 rays for 16 x 16 pixels | the same 230,400 rays, and a second filter. Reopen if U2 fails |
| volumes of probes for all, as [DDGI](https://jcgt.org/published/0010/02/01/paper.pdf) | leaks, table above |
| [patches grown on what is seen](https://advances.realtimerendering.com/s2021/SIGGRAPH%20Advances%202021%20-%20Surfel%20GI.pdf) | start from the picture alone |

### What an author touches

| thing | values |
|---|---|
| `Lighting.BouncedLight` | adds `Low`, `Medium`, `High` (all new) to `Off`, `Half`, `Full`. Anything else is refused. Inside a baked `LightProbeVolume` the grid starts from its light |
| `Lighting.FlatLight` (new) | the flat colour drawn when a **player** turned the level off. Unset: `Ambient` and `OutdoorAmbient` |

```luau
local Lighting = game:GetService("Lighting")
Lighting.BouncedLight = Enum.BouncedLightQuality.Medium -- (new)
Lighting.FlatLight = Color3.fromRGB(20, 20, 24) -- (new) what Off draws here
```

A traced profile rules over a level. The player always has Off, and may go above the author ([escape menu](escape-menu.md) D1). A default no brighter than the kept light is not cheap: with the level off nothing knows how dark a place is. So it is
`Ambient`, and Studio hints at a level without `FlatLight`.

**Steps.** Nodes `light-kept` (new: averages and paths) and `light-grid` (new) come before `deferred-lighting`; the pixel's rays are `ray-trace`, which exists. Each can be copied, set or replaced. An author's
shader reads the grid through `LightAround` and may add to it. **Record:** `render.live-light` (new) in the family `render`, one a world and frame, with the counters below. **Studio:** three view modes
(kept light, how well known, the grid) and a hint on walls under 10 cm. **Escape menu:** "Bounced light: game's choice, Off, Low, Medium, High".

### Levers (E6)

| lever | High | Medium | Low | error of each step |
|---|---|---|---|---|
| rays for bounce, 2560x1440 | quarter of a side, 4 each: 921,600 | 1 each: 230,400 | an eighth of a side: 57,600 | traced, half to quarter: `Courtyard` 0.016 to 0.019 `[C]`; rest L7 |
| rays for reflection, at most | half: 921,600 | quarter: 230,400 | 0 | L5 |
| paths for cubes | 36,864 | 36,864 | 9,216 | same light within 2 %, later `[M]` |
| rays for the grid | 32,768 | 32,768 | 16,384 | later, not wrong |

A change of level blends over 12 frames.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| cubes | card, one table a world | paths; boxes, eyes, origin | 512 (16 boxes of 32), 128 (8 eyes of 16), 256 (8 sizes of 32) | shown |
| grid | card, one a world | its rays; baked boxes | 0 | shown |
| history | card, a view: 72 bytes a traced pixel for one signal of a size, 120 for two | rays | 0 | shown |

All on the graphics queue. Averages, paths, grid: once a world and frame, before its first view, over cubes the last frame marked and 512 places. Rays of pixels and filter: each view, after depth and normals. No stage waits for a program that compiles.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `light.cubes`, `light.cubes-known`, `light.jumps`, `light.refused` (new) | settle | count, read 2 to 3 frames late | store is on and has room |
| `light.places`, `light.rays` (new) | grid, rays | count | levers, part is on |
| `light.late`, `light.coarse`, `light.missing` (new) | `Sync` of the scene | count | K6c, U1 |
| spans `light-kept`, `light-grid` (new) beside those of `ray-trace` | the passes | ms | table one |

**The judge.** `just light-check VIEW` (new), VIEW one of the eight, any scene of `Lighting`, or `all`; a second word names the frame. A test in `mono.engine/render/tests/e2e/LightCheck.cpp` (new), as `test_render` links the demos already
(`mono.engine/render/CMakeLists.txt:186`) and the tests of `mono.engine/examples` have no renderer. It prints the error against `reference-trace`, still and sliding, frames until a lamp or door shows, and the step of a still pixel, and fails over a limit, on an unknown view and on 0 cases. Limits stand in one table, a row for each view, frame and plan. It measures no time. Off costs 0 passes and 0 bytes. Every gate also asks for `light.rays` over 0.

## Places (E5)

| place | what happens |
|---|---|
| plants | cubes of 1 m, no facing (L6); leaves read the grid |
| smooth ground, water | as any surface; water's depth reads the grid |
| fog, clouds | fog reads the grid; clouds keep the sky |
| particles | one by one, not one light for an emitter |
| fur, shells, skinned | rays and grid light them; posed triangles light others |
| glass, forward surfaces | grid, both sides |
| mirrors, cameras | the grid alone, no history |
| doorways, wormholes | rays pass 4 pairs; far mouths are eyes |
| other worlds | a store each, for 4; the rest flat |
| planets | names in whole cubes; grid turned to the nearest axis |
| parallel rays | the eye is the middle of the picture |
| browser, Metal | rays need 9 storage buffers, WebGPU promises 8: Half, and the grid from baked probes. Metal: not tried |

### Reflection probes, built after this plan was written

`ReflectionProbe` was built on 2027-01-01: a baked picture of a room that `ssr-trace.comp` asks when a ray leaves the
picture. See [BOUNCED_LIGHT.md](../engine/BOUNCED_LIGHT.md#what-shines-baked-too). What it changes here:

- **K13 is now true only outside a probe's box.** Inside one, a missed reflection takes the room.
- **L5 has to say the order.** Proposed: screen, trees, probe, sky. At Low, and on devices without rays, the probe
  stays the answer.
- **Metal loses its flat light in the last pass of `bounced-light`** (`bounced-light.frag`). Where a level rests that
  node, L4 and L5 must do this step elsewhere, or mirrors in a box get too bright: 1.49 where rays say 1.20, and 1.22
  with the step. This is deduced from the code, not measured.
- **Still without bounced light:** round mouths, the thin ring round a ball, and the pictures in mouths of drawn
  frames. They have no G-buffer to read. L6's grid in the forward shaders could give it to them.
- **Glass, water and particles do not read reflection probes.** That was decided, not forgotten. Open it again if an
  indoor pool or a glass is judged by it.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| table for each view, emptied by scene (K1, K6); `LightsChanged` (K3) | delete | search finds none | L2, L3 |
| `global-illumination` node and shader (K14). Users: `RenderFeaturesDemo`, `RayConsumers.cpp` | delete, with a message for old frames; path light's R4 does its two siblings | `just test`, search | L4 |
| Half, Full (K9), probes (K10), flat `Ambient` | keep: devices without rays, browser, levels off | D2, E3 | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | the judge; then Medium out of what exists (K7): drawn sun, rays at a quarter, reflections off, native size. No new shader | P1: `Courtyard` at 0.030 or less, `DefaultPBR` fails the same row. P2: still pixel under 1 of 255. P3: table of 8 views: error, `light.late`, `light.coarse`, `light.missing`, and U1 | `just light-check all` (new). Read the ray passes in `just bench suite.engine.render.bench.raylighting` | 0.9 ms, busy | over 2 ms, or P2 fails with 4 rays: probes on the screen are tried, once |
| L2 | one store a world, eyes, names that outlive a shift | P4: a second view has nine tenths of its light in its first frame where a first one stood. P5: a shift by 1,024 m changes no pixel by over 1 of 255; today's code should fail this. P6: first person, mirror and split screen of one world: 1 table, `light.cubes` steady, still pixels under 1 of 255 | `just render-check "[lightkept]"` (new tag, 0 cases is a fail) | 0 more | names collide over 1 in 10,000: a second check word |
| L3 | own jumps, boxes, light from the bigger cube, settle only what was marked | P7: cubes: lamp on 12 frames, off 4, door 12. **P7b: the picture**: lamp on, lamp off, door: 25 frames at Medium, 40 at Low's paths and rays. P8: 40 torches in another house: known paths here stay 32. P9: cut to a new place: nine tenths in 30 frames | same; `just light-check BouncedLight` (new) | 0 more, busy | U3; P7b missed with P7 met: a shorter history where cubes jumped, by path light's filter |
| L4 | levels by `LiveLightDocument`, D1's worlds, fallback, player's choice, `FlatLight` (new), old node out | P10: Off, Half, Full equal to the byte in 12 pictures. P10b: a frame of the world's own keeps its nodes and gets the light; one without `deferred-lighting` is equal to the byte and logs once. P11: rays refused by a test switch: the frame draws Half. P12: a saved world opens with its value | `just render-check "[bounced]"`, `just components-check`, `just bindings-check` | table one | any byte differs |
| L5 | reflections from the trees | P13: `MirrorRoom` 0.060. P14: a red wall out of view shows in a floor of roughness 0.3, within 0.03 of the reference. P15: a closed hall mirrors under 1 of 255 of sky | `just light-check MirrorRoom` (new), `just render-check "[lightkept]"` | 0.3 ms at Medium, busy | over 1 ms: roughness 0.4 and less |
| L6 | grid, then fog, particles, water, glass; plants' cubes | P16: smoke in a closed hall under 2 % of that outside, today it is equal. P17: worst spot, of next door: 2 % behind 20 cm, 25 % behind 10. Behind 5 cm at most 2 spots in 100 over 4 %. P18: a still grid changes no byte of the picture. P19: `MixedForest` not worse, U4 | `just render-check "[lightkept]"`, `just light-check MixedForest` (new) | 0.2 ms, busy | P17 fails: 0.25 m for the finest level. Plants cost over 0.3 ms or win under 5 %: they stay without |
| L7 | High, Low and its share of sky, baked boxes into the grid, browser | P20: levers above filled in. P15 and P7b (40) at Low. U5. P21: the page of `BouncedLight` draws with its baked house | `just light-check all` (new), `just browser-check BouncedLight`, `just bench @light` | table one | U5 |
| L8 | Studio's three views and hint, record, menu row, guide, skill | P22: a copied `light-grid` with a green lamp turns smoke green. P23: 50 changes of level leak 0 bytes | `just hooks-check`, `just skills-check`, `just docs-pages-check`, `just test-pr` | 0 ms while closed | a closed view costs a pass |
| L9 | three rounds of optimisation (cubes settled, places in walls, length of rays), levers handed over, plan pruned | P24: the budgets of Goal hold. P25: the four levers are rows in frame budget's table, for worlds with a level | `just light-check all` (new), `just bench @light`, `just bench @big`, in turns with the build before | table one | a round under 3 % |

Order: many lights M1, L1, L2, path light R1 and R2, L3 to L9.

**The walk.** Studio: walls of 10 cm, a lid, a lamp, a door. At each level switch the lamp, open the door, walk 1,100 m off and back, add smoke and a second viewport. As a player: Off.

## Not doing, and rejected

Light through leaves, patterns of glass, light from embers (many lights M8). A shared field of distances: reopen when one tree holds a million things, or two other plans measure a need.

`/goal Build docs/system-plans/live-light.md, L1 to L9, by its gates`
