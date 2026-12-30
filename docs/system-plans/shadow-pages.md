# Shadow pages plan

**Status: proposed for v0.29.** Branch: modernise, with new parts. Checked against `809c6a775` on 2026-12-31. Keeps V1 to V10 of [the first set](video-features.md)
and E1 to E6 of [better light](light-features.md).

Tags: `[C]` code, `[M]` measured here, `[W]` web, `[G]` target or guess. Shaders are in `mono.engine/resources/shaders`, the rest in
`mono.engine/render/src` unless said. A **page** is 128 by 128 texels.

## Goal

Shadows of sun and lamps have edges one or two pixels fine from a room to the horizon, as soft as the light is wide, and a view where nothing moves draws none again.

| budget | small | busy | huge |
|---|---|---|---|
| scene | `Courtyard` of `Lighting` | `MixedForest`, wind, a walk at 5 m/s | `Planet` flight, and `SurvivalIsles` with a day of 24 minutes |
| sun, drawing, card | 0 ms still, 0.2 with movers `[G]` | 1.0 ms `[G]` | mean 1.0, worst frame 2.5 ms `[G]` |
| sun, reading with true softness, 2560x1440 | 0.3 ms `[G]` | 0.4 ms `[G]` | 0.4 ms `[G]` |
| lamps, drawing | 16 still: 0 ms. Today up to 96 maps in every frame `[C]` | 100 movers among 16 lamps: 0.8 ms `[G]` | 1,024 faces held, 24 drawn a frame: 0.8 ms `[G]` |
| memory of maps | 64 MiB | 160 MiB | 160, 24 for each of two far eyes, 12 for small lamp maps |
| sent a frame, still / moving | 0 / 4 bytes a picked row | 0 / 64 KB `[G]` | the same |

Today's times in these scenes are open (U1).
Real uses: a hall lit through one door; leaf light on a forest path; a range's shade on a plain at sunset; a stage of moving lamps.
References: the Nanite talk (46:39 to 52:22) for keeping, not for its page table; the Dark Souls sheets for hard leaf flecks beside soft crown shade and shafts through one opening.

## The hole

One texel covers this many pixels, 2560x1440, 70 degrees high, world of 16 km `[M]` (probe from the code's constants):

| distance, m | 3 | 10 | 30 | 90 | 300 | 900 | 2,000 | 3,500 |
|---|---|---|---|---|---|---|---|---|
| today | 32 | 9.6 | 3.2 | 11 | 3.3 | 13 | 5.7 | 3.2 |
| this plan | 2.7 | 1.6 | 2.1 | 1.4 | 1.7 | 1.1 | 2.1 | 1.2 |

1. **Shadows ten pixels coarse** near the eye and at the end of each map, and one fixed soft edge for a twig and a tower.
2. **A turning sun draws every map in every frame**, and the near map is drawn in every frame anyway (K2).
3. **Lamps keep nothing** (K6): each face in view is a map of 2048 by 2048 and a pass over the picture, every frame; up to 96 of each.
   Plants and smooth ground cast none.
4. **Some readers know the near map only** (K5): water, its light nets, mesh particles and the ground in mirrors are in full sun past 96 m.
   Sun shines into a `FogVolume` through a roof (`volume.glsl:345` asks media only); billboard particles ask lamps only.
5. **19 functions answer "is the sun seen"** (K4), and 3 for lamps with two ways of drawing.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do all worlds get this, once SP9 has passed? | Yes, and the five old maps go. Old worlds look sharper and a little different | a choice for each world, two ways to maintain |
| D2 | True softness by default? The edge of a tower's shade, 100 m up, is then a metre wide | yes, `ShadowSoftness` (new) 1 | 0: hard everywhere as today |
| D3 | 160 MiB on a desktop card, where today's maps take up to 104? | yes; Low takes 40 with lamps at half size | a texel is 2 to 4 pixels |
| D4 | Do plants and ground throw shade from lamps? | yes, within the page budget | gardens at night stay flat |
| D5 | Is fog in shade dark? | yes, it makes shafts. Rooms with a `FogVolume` get darker | fog glows in closed rooms, as today |

Assumed: no script or server reads shadows; `CastShadow`, `Light.Shadows` and `ShadowDistance` keep their meaning.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | maps of the sun | `RenderTypes.hpp:552`, `RenderTypes.hpp:716`, `graph/src/Shadow.cpp` | squares of 2048: fine, near 96 m, middle 1,000 m, outer, far. 4 bytes a texel | become levels |
| K2 | what is kept | `nodes/ShadowNodes.cpp:538` (`WideSunContent`), `nodes/SunCasters.hpp` | one hash a wide map: any change draws all of it | a bit for each page |
| K3 | what changed | `capture/RowChangeSight.hpp`, `capture/SceneRowWatch.hpp` | changed rows, before and after; `ShadesIn` for a lamp | also asked by pages |
| K4 | who answers | **maps, 8:** `DirectionalShadowVisibility`, `SunWideLit`, `SunBeyondFine`, `SunCascade`, `ShadowFactor` twice, `PictureSun`, `SunShare`. **Depth and colour, 3:** `SunBuried`, `SunThrough`, `SunTint`. **Others, 8:** `ContactLit`, `MicroLit`, `SurfaceSunlit`, `CrownShadow`, `WoodShadow`, `WeatherShadowFactor`, `PlanetCloudShadow`, `LightTransmittance` | | one door, `SunSeen` (new) |
| K5 | near map only | `water-lighting.glsl:121`, `water-caustics-under.frag:59`, `terrain-forward.frag:55`, `particle-mesh-picture.frag` | | all levels |
| K6 | lamps | `nodes/ShadingNodes.cpp:1031`, `nodes/ShadowNodes.cpp:72`, `RenderTypes.hpp:121` | 16 a view (`MAX_SCENE_LIGHTS`); surfaces: 2048 a face; fog and particles: a second drawing, 256 a face | pages |
| K7 | plants, ground | `foliage/FoliageDevice.hpp:362`, `terrain/TerrainDevice.hpp:323` | cull for any list of looks; sway in the near map alone; impostors in wide ones | looks for page areas |
| K8 | far side of a doorway | `nodes/WormholeNodes.cpp:1017` | one map of 2048, nearest mouth only | a set of small levels |
| K9 | SDL | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 16 samplers, 8 storage buffers, 4 uniform blocks a stage, 4,096 bytes a block (`mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:71`), depth clamp, D16 on every device. No sparse images | |
| K10 | traced frames | `deferred-lighting.glsl:275` | rays shade parts, maps plants | stays |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | cost and error of today's maps, against rays into the sun's disc? | every target | the bench of SP1 | see SP1 | open |
| U2 | cost of a page area with its own cull of plants? | 4 levels sway in each frame | SP1, `MixedForest` | over 0.15 ms a look: sway in 2 levels | open |
| U3 | how many pages does a picture need? | budget | 1.5 million places over flat ground, things to 40 m | the limits below | of 2,816: 407 to 514 at a sun of 10 degrees, 616 to 710 at 30, 758 to 810 at 60 `[M]` |
| U4 | how many drawn pages are hidden? | they are wasted | SP3 counts pages no pixel read | under a third read: use card scene's depth test | open |
| U5 | which games' shaders read `shadowMap` or `beamMap`? | the slots change meaning | `grep -rl shadowMap builtin_demos` | names stay, a warning at compile | 3 files: `BenchmarkSkyGrid`, `Materials`, `Tuft` `[M]`. Users' own: open |

New pages a frame at 60 frames a second, sun at 30 degrees `[M]`: walk 5 m/s 1.4; drive 40 m/s 7; fly 250 m/s 12; turn of 90 degrees in half a second 17. 100 people within 48 m touch 125 to 192.

## Published state

- Unreal: maps of 16,384 in pages of 128, one a doubling of distance for the sun. A turned light, a moved thing and bending materials end pages ([manual](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine)) `[W]`.
- Fortnite: "the decision to stop chasing caching for the sun" ([Epic](https://www.unrealengine.com/tech-blog/virtual-shadow-maps-in-fortnite-battle-royale-chapter-4), read only as a search excerpt, the page refused) `[W]`.
- In 5.7 pages with moving things are not kept, still ones are ([staff](https://forums.unrealengine.com/t/constant-invalidation-of-vsm-dynamic-shadows-in-5-7-0/2686534)) `[W]`.
- Maps that scroll left out about 70 % of still things ([Insomniac, 2012](https://advances.realtimerendering.com/s2012/insomniac/Acton-CSM_Scrolling(Siggraph2012).pdf)). `[W]`

## Model

**Rule:** a page is drawn when something in it changed or it comes into use, a count limits how many, and whoever finds no page reads the next coarser level, never "lit".

```
sun:   11 levels, half widths 8, 16 ... 8,192 m, each 16 by 16 pages at a fixed place that wraps round
       12 slots in one image (4 by 3) + 4 still copies of the first four levels
       rows that changed, scroll, sun step -> stale bits (256 a level) -> areas -> draw -> held bits
lamps: one image of 4,096, squares of 64 to 1,024 texels by size on screen, a table lamp and face -> square
all:   SunSeen(place), LampSeen(lamp, place)   (new)
```

- **No page table for the sun.** Levels of 2,048 that double give 1.0 to 2.2 pixels a texel by themselves. A page's place in the image is its light-space texel modulo 2,048,
  worked out in doubles from `WorldOrigin`, so a moved origin ends no page. A read whose four texels straddle the wrap takes four fetches.
- **Needed pages** are those under the view's cone, cut into the shells of the levels. The processor knows them before the frame, so nothing is late.
  What the budget leaves fills the rest, nearest first, until a still view costs 0.
- **Last level**: as wide as the world if that is more, as the far map today. A room takes 3 and a spare.
- **Depth**: 16 bits over four half widths, a step is a sixteenth of a texel. When the eye has gone half a half width along the light, that level is drawn again: some 23 pages a frame at 40 m/s towards a sun at 30 degrees.

**What ends a page**

| cause | how it is known | what is done |
|---|---|---|
| a part moved, came, went, changed mesh or cut-out | K3, box before and after | its pages |
| bones, deformers, shaders with `Vertex`, bodies on the card | the "always" rows of K2 | levels 0 to 3: drawn over the still copy in each frame. Further: every 4th frame, by turns |
| wind in plants | - | the same in levels 0 to 3 (64 m), at rest beyond; today 96 m |
| plants came or went, ground edited | box of the batch or chunk | its pages |
| level of detail | - | nothing: it follows from the texel, not from the eye |
| a mesh of clusters loads finer pieces | [cluster geometry](cluster-geometry.md) says which row | its pages, last in line |
| the sun turned | below | whole level |

Still copy: a page of levels 0 to 3 is drawn into the still image and copied by a small draw (D3D12 copies depth only whole `[W]`); movers and leaves go on top, cut to exactly what was copied, or old leaves would stay.

**A turning sun.** Each level is read with the direction it was drawn with. It is drawn anew when the sun has gone an eighth of its own width, or half a texel for the highest thing in it, whichever is more:
a shift under an eighth of the soft edge at every height. It grows in the spare slot and is put on show whole.

| day | levels drawn a second | pages a frame at 60. Today 768 to 1,024 pages of area |
|---|---|---|
| 24 minutes | 23 | 27 |
| 10 minutes | 55 | 64 |
| 1 minute | 552 wanted, about 300 drawn | 384, the limit: steps nearly twice as long |

`[M]`, 70 needed pages a level, things to 60 m high.

**Budget a frame, in counts:** 384 still pages (1,024 after a camera cut, the area of four maps today), 512 pages with movers, 8 areas for the sun and 24 faces for lamps. [Card scene](card-scene.md) lists the first 16 of these 32,
the processor the rest. Order: movers, scroll near to far, sun steps by age, filling. Past it a page not yet drawn leaves the answer to the coarser level, and a stale one shows its old shade. Both are counted.

**Softness.** Eight taps find what blocks and how far above; width = 2 tan(half the sun's width) times that gap; 12 taps over it
([percentage closer soft shadows](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf)). Past 8 texels a coarser level is read, so taps never grow. The pattern hangs on the pixel, not the frame: a still picture
does not swim. Neighbours are averaged as in `ContactQuad`. Width: `sun.width` of [look and light](look-and-light.md).

**Lamps.** A face gets the power of two nearest to half the pixels its light covers, 64 to 1,024, if it lights something in view. One drawing serves surfaces, fog and particles. The image holds 64 squares of 512 or 1,024 of 128.
Full: the largest is halved, then the least seen given up. A square ends when `ShadesIn` says so. At most 24 faces a frame: lamps that moved, then the oldest. Softness from the lamp's `Radius`.
[Many lights](many-lights.md) decides page or ray and which lamps ask, up to 32. It also wants 32 by 32 texels a face for up to 1,024 lamps: a second image, 12 MiB, 64 faces a frame `[G]`, read by its own pass alone.

**Rivals:** a full page table (at the end). Maps without keeping: 11 of 256 pages are 2,816 a frame. Rays for all: leaves cost most there, and glass, water and fog still need maps.
The screen alone knows nothing off the picture; `ContactShadowLength` stays.

### One door

```glsl
struct SunAnswer { float Open; vec3 Tint; float Under; };           // share seen, colour left, metres lain under
SunAnswer SunSeen(vec3 place, vec3 normal, float pixel, uint asks); // sun-seen.glsl (new)
float LampSeen(uint lamp, vec3 place, vec3 normal, uint asks);      // lamp-seen.glsl (new)
```

`asks` picks terms: maps, clouds, air, contact, soft or one tap. The 19 functions become terms behind it, or go.
11 levels of 80 bytes (three rows and 256 held bits) go at the end of `BeamUniforms`, 2,192 bytes then, as own shaders declare its layout. The two images take the slots of `shadowMap` and `beamMap`: no sampler more.

**Use:** areas of pages as one draw (339 pages of swaying leaves at a sun of 30 degrees `[M]`), impostors of plants past 128 m, D16. **Avoid:** a draw a page, viewports outside the image.

## Places

| place | what happens |
|---|---|
| plants | `ShadowDistance` as today. `OwnShade` of [foliage look](foliage-look.md) moves the place asked |
| smooth ground | chunks by the texel of the level |
| water | surface, net and shallows ask `SunSeen` at every distance; casts nothing |
| fog, clouds | `FogVolume` one tap a step gives shafts; clouds stay their own maps, a term of the door |
| fur, shells, skinned | cast as movers, fur as its skin; receive as today |
| glass | coloured takes stay one image round the eye, now at level 4 (128 m) |
| mirrors | read the eye's levels, coarser outside its cone until filling is done |
| doorways, wormholes | nearest far side has 11 levels of 1,024, 24 MiB. Still no sun patch through a doorway |
| other worlds, second views | a set by world and eye: the main one, two small ones, then the coarse levels are shared. Two eyes of a headset share one |
| planets | light space in doubles; past 8 km the normal says night |
| parallel rays | the level by the pixel's size |
| particles | mesh particles ask all levels; billboards ask once at their middle |
| browser, Metal | 8,192 by 6,144 fits WebGPU's least limit of 8,192 `[G]`. Cards that draw in tiles load the whole image: start at 1,024 |

E1: views are `Courtyard`, `MixedForest`, `IceThrone`, `Concert`, `Planet` and `Oasis`. Sun alone and the whole frame, against `reference-trace`. `Courtyard` whole is 0.075 today,
mostly missing bounced light. Sun alone is not known (SP1); wanted is half of it, and no change of a still pixel.

## What an author touches

| name | range | start | zero and junk |
|---|---|---|---|
| `Lighting.ShadowDetail` (new) | 0, or 0.25 to 2 | 0 until D1, then 1 | texels for each pixel wanted, times. 0 is the old maps; NaN is refused |
| `Lighting.ShadowSoftness` (new) | 0 to 8 | 1 | times the sun's true width; 0 is hard |
| `#pragma shadow still` (new) in a `ShaderScript` | | off | past 64 m its moving vertices cast at rest and end no page |

```luau
local Lighting = game:GetService("Lighting")
Lighting.ShadowSoftness = 1.5
lamp.Shadows = true -- as today, now kept while nothing near it moves
```

Steps to replace, in a render graph: the node `shadow` takes levels, size, first width, pages, lamp image and taps as parameters (new); `deferred-lighting` takes an optional image `sun-mask` (new) from an author's node, as for hatched shade.
Hooks: records on the boundary `render.shadow`. Studio: two paints of the view, by level and by why a page was drawn (new), and the ten rows that end most pages.
Players: Quality in the [escape menu](escape-menu.md) moves the ladder.

## Ladder

Cost and error come with SP10; texels are `[M]`.

| step | pixels a texel, 1440 lines | memory | saves | error |
|---|---|---|---|---|
| High: 2,048, 8 + 12 taps | 1.0 to 2.2, from 5 m on | 128 + 32 MiB | - | base |
| Medium: 6 + 8 taps, 256 still pages | same | same | reading, about a third `[G]` | grain in wide edges |
| Low: 1,024, 4 taps, no softness, sway in 2 levels | 2.0 to 4.4 | 32 + 8 | three quarters of the texels | hard, coarser edges |
| 64 still pages a frame | same | same | worst frames | coarser after a turn |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | here | card scene | up to 16 sights | they list, we own maps | before the pass | `SunCasters` and `LampCasters` list as today |
| join | row changes | here | boxes | `RowChangeSight` | each frame | unknown: every page is stale |
| join | many lights | here | faces wanted, texels a metre | they choose, we keep | each frame | the 16 of today |
| join | here | many lights | boxes in which something moved | here | same frame | its shares are asked again |
| join | look and light | here | `sun.width`, colour, haze | they | on change | 0.53 degrees |
| join | all light and water plans | here | `SunSeen`, `LampSeen` (new) | here | in shaders | - |
| join | [frame budget](frame-budget.md) | here | pages a frame, taps; never the size of the images | they pick | when late | High |
| link | lamp row | square | index and stamp | here | when given | stamp differs: no square |

Not touched: physics, replication, sound, interface, rain's map, crowns' sky light.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| levels 8,192 x 6,144, still copies and lamp squares 4,096 x 4,096 each, D16: 96 + 32 + 32 MiB | card | stale bits | 0 | shown |
| stale, held, needed bits: 96 bytes a level | processor | rows, scroll, sun | 880 pushed a program | shown |
| lamp table: 6 words a lamp | card | square given | 24 a changed lamp | shown |
| picked rows | card | area drawn | 4 a row | shown |

Boxes to bits: jobs of 256 rows. Areas and picks: a job an area. Drawing: recording, a pass for the sun and one for lamps, waits for the lists. Nothing waits for the card.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.shadow.pages_drawn` (new), by cause | areas | count | keeping works |
| `render.shadow.pages_late` (new), `render.shadow.levels_age` (new) | budget | count, frames | what a limit costs |
| `render.shadow.lamp_faces` (new) | passes | count | lamps are kept |
| `render.shadow.pages_unread` (new) | tests only | count | U4 |
| spans `shadow.still`, `shadow.copy`, `shadow.moving`, `shadow.lamps` (new) | passes | ms | budgets |

Always counted, timed in `ProfilingTier::Full`. Every picture test fails when `render.shadow.pages_drawn` (new) stayed 0 since the start.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| near, fine, middle, outer, far maps; `DirectionalShadowDomain`, `SunPlace`, `PlaceFar`, `BeamContent` | delete | P17 | SP9 |
| 8 functions that read maps | delete | P3 | SP2 |
| lamp map of 2,048 drawn by face, the 256 atlas, `MediumShadowVisibility` | replace | P13 | SP7 |
| `SunCasters`, `LampCasters` | modernise: areas, then card scene's lists | P18 | SP3, SP10 |
| `FineShadowDistance` | keep the name, no effect, says so once | docs | SP9 |
| `sun-margin.glsl`, contact, micro, tint, clouds | keep | - | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| SP1 | bench: today's maps, and 11 levels drawn whole each frame behind a node parameter; sun alone against rays | P1: ms a map and a level, and share of pixels wrong by over a tenth, in the goal's scenes. P2: U1, U2 answered here | `just bench suite.engine.render.bench.sunpages` (new) | parameter off: same to the byte | wrong pixels not under two thirds of today's |
| SP2 | `SunSeen` over today's maps; all readers through it | P3: rule `sun-asked-once` (new) finds no second reader and fails on a planted one. P4: 12 pictures of the test worlds same to the byte | `just source-check`, `just render-check "[shadow]"` | 0.02 ms | a program passes 16 samplers |
| SP3 | keeping: place, scroll, bits, areas, held bits, budget, `WorldOrigin` | P5: still 0 pages and 0 bytes; at 5 m/s mean under 6 pages a frame. P6: after 600 random frames of moves, adds, removals and origin shifts the image equals one drawn whole within a step of depth. P7: at 8 pages a frame no place reads lit that the next level has in shade | `just render-check "[sunpages]"` (new) | 0.3 ms a level of parts | P6 fails twice for one cause: keep whole levels, not pages |
| SP4 | movers and plants over still copies | P8: `MixedForest` walking in wind within 1.0 ms. P9: 100 frames of sway, then wind off, equal a fresh image | `just render-check "[sunpages]"` (new), `just bench demo.mixedforest` | 0.15 ms a look | over 1.5 ms: sway in 2 levels |
| SP5 | the turning sun | P10: at 0.25 degrees a second under 40 pages a frame on average, no edge jumps by over an eighth of its soft width or one texel. P11: 6 degrees a second keeps the limit | `just render-check "[sunpages]"` (new) | one spare slot | steps show in a film: blend two levels |
| SP6 | softness | P12: width of half shade within 15 % of rays at gaps of 1, 10 and 50 m, sun of 0.53 and 2 degrees; a still pixel changes by 0 | `just render-check "[sunpages]"` (new) | 0.4 ms at 1440 lines | over 0.6: Medium becomes the start |
| SP7 | lamps: squares, one drawing, plants and ground cast | P13: 16 still point lamps draw 0 faces (today 96) and look within 0.01 of the old. P14: 100 movers: at most 24 faces a frame, none over 4 frames old. P15: a tree before a lamp shades a wall | `just render-check "[lamp]"`, `just bench demo.lighting.lampfield` | 0.8 ms | the light of a room changes |
| SP8 | water, mirrors, particles, fog shafts, glass at level 4, far sides, second views | P16: a tower's shade on water at 300 m, on ground in a mirror and as a shaft in fog, each against rays within 0.05 | `just render-check "[sunpages]"` (new) | fog 0.2 ms | over 0.4: half the steps |
| SP9 | D1: on for all, old maps deleted, guides rewritten | P17: a search for the deleted names finds nothing; no world of `@big` slower by over 3 % | `just test-pr`, `just bench @big` | - | one is slower: a choice until SP10 |
| SP10 | card scene's sights over 4,096 rows; three rounds of optimisation; ladder filled | P18: the goal's budgets met, or number and reason here | `just bench suite.engine.render.bench.sunpages` (new), `just bench @big` | - | a round gains under 3 % |

Walk (SP9): in Studio set softness 2, drag `ClockTime`, paint by level, save, load, play, walk from a room to a hill and through a doorway.

## Not doing

Rays, choosing lamps, culling on the card, coloured shade from lamps, sun patches through doorways, baking.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| page table and pool for the sun | 1.0 instead of 1.0 to 2.2 pixels; 407 to 810 pages needed of 2,816 | saves some of 96 MiB, costs a lookup and draws split by the card | clusters are drawn in compute, or phones need the memory |
| pages from last frame's depth | 1 frame late | a turn shows holes | U4: under a third are read |
