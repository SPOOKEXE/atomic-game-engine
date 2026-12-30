# Shadow pages plan

**Status: proposed for v0.29.** Branch: modernise, with new parts. Checked against `ff11eac87` on 2026-12-31. Keeps V1 to V10 of [the first set](video-features.md)
and E1 to E6 of [better light](light-features.md).

`[C]` code, `[M]` measured here, `[W]` web, `[G]` target or guess. Shaders are in `mono.engine/resources/shaders`, the rest in
`mono.engine/render/src`. A **page** is 128 by 128 texels.

## Goal

Shadows of sun and lamps have edges one or two pixels fine from a room to the horizon, as soft as the light is wide, and a still view draws none again.

| budget | small | busy | huge |
|---|---|---|---|
| scene | `Courtyard` of `Lighting` | `MixedForest`, wind, a walk | `Planet` flight, `SurvivalIsles` with a day of 24 minutes |
| sun, drawing, card | 0 ms still, 0.2 with movers `[G]` | 1.0 ms `[G]` | mean 1.0, worst frame 2.5 ms `[G]` |
| sun, reading with true softness, 2560x1440 | 0.3 ms `[G]` | 0.4 ms `[G]` | 0.4 ms `[G]` |
| lamps, drawing | 16 still: 0 ms. Today up to 96 maps in every frame `[C]` | 100 movers among 16 lamps: 0.8 ms `[G]` | 32 lamps, 192 faces held, 24 drawn a frame: 0.8 ms `[G]` |
| memory of maps, see Placement | 96 MiB | 160 MiB | 220 MiB |
| sent a frame, still / moving | 0 / 1 KB, and 4 bytes a picked row | 0 / 64 KB `[G]` | the same |

Today's times in these scenes are open (U1).
Uses: a hall lit through one door, a forest path, a stage of moving lamps. From the Nanite talk (46:39 to 52:22): keeping. From the Dark Souls sheets: hard leaf flecks beside soft crown shade, and shafts.

## The hole

One texel covers this many pixels, 2560x1440, 70 degrees high, world of 16 km `[M]` (probe from the code's constants):

| distance, m | 3 | 10 | 30 | 90 | 300 | 900 | 2,000 | 3,500 |
|---|---|---|---|---|---|---|---|---|
| today | 32 | 9.6 | 3.2 | 11 | 3.3 | 13 | 5.7 | 3.2 |
| this plan | 2.7 | 1.6 | 2.1 | 1.4 | 1.7 | 1.1 | 2.1 | 1.2 |

1. **Shadows ten pixels coarse** near the eye and at the end of each map, one soft edge for a twig and a tower.
2. **A turning sun draws every map in every frame**, the near map also without one (K2).
3. **Lamps keep nothing** (K6): up to 96 maps of 2048 by 2048 and as many passes over the picture, every frame. Plants and smooth ground cast none.
4. **Water, its light nets, mesh particles and the ground in mirrors are in full sun past 96 m** (K5). Sun shines into a `FogVolume` through a roof (`volume.glsl:345`).
5. **19 functions answer "is the sun seen"** (K4), and 3 for lamps.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do all worlds get this, once SP10 has passed? | yes, and the five old maps go. Old worlds look sharper; their own shaders keep working | two ways to maintain |
| D2 | True softness by default? The edge of a tower's shade, 100 m up, is then a metre wide | yes, `ShadowSoftness` (new) 1 | 0: as today |
| D3 | More memory? A room 96 MiB where today takes 40, a large world 160 (72 to 104), at most 220 with small maps of far lamps and two far eyes (16 more for old shaders of authors) | yes; Low takes a quarter | a texel is 2 to 4 pixels |
| D4 | Do plants and ground throw shade from lamps? | yes | gardens at night stay flat |
| D5 | Is fog in shade dark? | yes, it makes shafts | fog glows in closed rooms, as today |

Assumed: no script or server reads shadows; `CastShadow`, `Light.Shadows`, `ShadowDistance` keep their meaning.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | maps of the sun | `RenderTypes.hpp:552`, `RenderTypes.hpp:716`, `graph/src/Shadow.cpp` | squares of 2048: fine, near 96 m, middle 1,000 m, outer, far. 16 MiB each | become levels |
| K2 | what is kept | `nodes/ShadowNodes.cpp:538` (`WideSunContent`), `nodes/SunCasters.hpp` | one hash a wide map: any change draws all of it | a bit for each page |
| K3 | what changed | `capture/RowChangeSight.hpp` | changed rows, before and after; `ShadesIn` for a lamp | also asked by pages |
| K4 | who answers | **maps, 8:** `DirectionalShadowVisibility`, `SunWideLit`, `SunBeyondFine`, `SunCascade`, `ShadowFactor` twice, `PictureSun`, `SunShare`. **Depth and colour, 3:** `SunBuried`, `SunThrough`, `SunTint`. **Others, 8:** contact, micro, planes, crowns, far woods, two for clouds, media | | one door, `SunSeen` (new) |
| K5 | near map only | `water-lighting.glsl:121`, `water-caustics-under.frag:59`, `terrain-forward.frag:55`, `particle-mesh-picture.frag` | | all levels |
| K6 | lamps | `nodes/ShadingNodes.cpp:1031`, `nodes/ShadowNodes.cpp:72`, `RenderTypes.hpp:121` | 16 a view (`MAX_SCENE_LIGHTS`); surfaces 2048 a face; fog and particles a second drawing, 256 | pages |
| K7 | plants, ground | `foliage/FoliageDevice.hpp:362`, `terrain/TerrainDevice.hpp:323` | cull for any list of looks; sway in the near map alone | looks for areas |
| K8 | far side of a doorway | `nodes/WormholeNodes.cpp:1017` | one map of 2048, nearest mouth only | a small set |
| K9 | traced frames | `deferred-lighting.glsl:275` | rays shade parts, maps plants | stays |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | cost and error of today's maps? | every target | the runs of SP1 | see SP1 | open |
| U2 | cost of an area with its own cull of plants? | 4 levels sway | SP1, `MixedForest` | over 0.15 ms a look: sway in 2 levels | open |
| U3 | how many pages does a picture need? | budget | 1.5 million places, flat ground, things to 40 m | the limits below | of 2,816: 407 to 514 at a sun of 10 degrees, 616 to 710 at 30, 758 to 810 at 60 `[M]` |
| U4 | how many drawn pages are hidden? | they are wasted | SP3 counts pages no pixel read | under a third read: use card scene's depth test | open |
| U5 | which games' shaders read `shadowMap` or `beamMap`? | the slots change meaning | `grep -rl shadowMap builtin_demos` | flat copies, see One door | 3 files `[M]`, only `Tuft` reads one. Users' own: open |

New pages a frame at 60 frames, sun at 30 degrees `[M]`: walk 5 m/s 1.4; drive 40 m/s 7; fly 250 m/s 12; turn by 90 degrees in half a second 17. 100 people within 48 m touch 125 to 192.

## Published state

- Unreal: maps of 16,384 in pages of 128, one a doubling of distance. A turned light, moved things and bending materials end pages ([manual](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine)) `[W]`.
- Fortnite's makers chose "to stop chasing caching for the sun" ([Epic](https://www.unrealengine.com/tech-blog/virtual-shadow-maps-in-fortnite-battle-royale-chapter-4), read as a search excerpt) `[W]`.

## Model

**Rule:** a page is drawn when something in it changed or it comes into use, a count limits how many, and whoever finds no page reads the next coarser level, never "lit".

```
sun:   11 levels, half widths 8, 16 ... 8,192 m, 16 by 16 pages each, in one image of 4 by 3 (a room: 2 by 2)
       levels 0 to 3 are kept in a still image; what is shown = copy + movers and leaves
       changed rows, scroll, sun step -> stale bits (256 a level) -> areas -> draw -> held bits
lamps: one image of 4,096, squares of 64 to 1,024 texels, a table lamp and face -> square
```

- **No page table for the sun.** Levels of 2,048 that double give 1.0 to 2.2 pixels a texel by themselves. A kept page's place is its light-space texel modulo 2,048,
  in doubles from `WorldOrigin`, so a moved origin ends no page. A read that straddles the wrap takes four fetches.
- **An area is one rectangle that does not wrap:** one offset in the matrix, one scissor, one list. What the eye uncovers is at most four areas a level. A level drawn whole starts its wrap at the edge: one area.
  Shown levels 0 to 3 do not wrap, as the copy unrolls them: four swaying levels, four areas.
- **Needed pages** are those under the view's cone, cut into the shells of the levels. The processor knows them before the frame. What the budget leaves fills the rest, nearest first, until a still view costs 0.
- **The twelfth slot** is a level of 16 km half width, or as wide as a wider world. A room takes 3 or 4 levels.
- **Depth**: 16 bits over four half widths, a sixteenth of a texel a step. When the eye has gone half a half width along the light, that level is drawn whole: some 23 pages a frame at 40 m/s, sun at 30 degrees.

**What ends a page**

| cause | how it is known | what is done |
|---|---|---|
| a part moved, came, went, changed; plants or ground too | K3, box before and after, of a batch or chunk | its pages |
| bones, deformers, shaders with `Vertex`, bodies on the card | the "always" rows of K2 | levels 0 to 3: over the copy, each frame. Further: every 4th frame, by turns |
| wind in plants | - | the same in levels 0 to 3 (64 m), at rest beyond; today 96 m |
| finer pieces of a mesh | [cluster geometry](cluster-geometry.md) says the row | its pages, last |
| the sun turned | below | whole level |

The copy is a small draw; movers and leaves go on top, cut to exactly what was copied, or old leaves would stay.

**A turning sun.** Each level is read with the direction it was drawn with. It is drawn anew when the sun has gone an eighth of its own width, or half a texel for the highest thing in it, whichever is more:
a shift under an eighth of the soft edge at every height. A step draws the needed pages of its level in **one frame**, 25 to 92 of them `[M]` and never over 256, or waits for one with room. No level is ever half old:
no spare slot, no second still copy for movers.

Levels drawn a second and pages a frame, at 60 frames, 70 pages a level, things to 60 m high `[M]`: day of 24 minutes 23 and 27; 10 minutes 55 and 64; 1 minute 552 wanted, 300 drawn at the limit of 384, so steps are
nearly twice as long. Today each frame draws all maps, the area of 768 to 1,024 pages.

**Budget a frame, in counts:** 384 still pages (1,024 after a camera cut, the area of four maps today), 512 with movers, 12 areas for the sun, 24 faces for lamps (96 after a cut, as today). That is 36 sights asked of [card scene](card-scene.md), in this order:
4 swaying levels (moving), lamps that moved (both), scroll near to far and sun steps by age (still), stale lamps (both), filling (still). Refused: filling waits, the rest is listed by the processor with `SunCasters` and `LampCasters` as today.
Past the budget the coarser level answers for a page not drawn, and a stale one shows its old shade. Both are counted.

**Softness.** Eight taps find what blocks and how far above; width = 2 tan(half the sun's width) times that gap; 12 taps over it
([percentage closer soft shadows](https://developer.download.nvidia.com/shaderlibrary/docs/shadow_PCSS.pdf)). Past 8 texels a coarser level is read, so taps never grow. The pattern hangs on the pixel, not the frame. Width: `sun.width` of [look and light](look-and-light.md).

**Lamps.** A face gets the power of two nearest to half the pixels its light covers, 64 to 1,024, if it lights something in view. One drawing serves surfaces, fog and particles. The image holds 64 squares of 512 or 256 of 256.
Full: the largest is halved, then the least important given up. A square ends when `ShadesIn` says so. At most 24 faces a frame: moved lamps, then the oldest; 32 point lamps that all move are 8 frames old at worst. Softness from `Radius`.
[Many lights](many-lights.md) says page or ray, which lamps (up to 32) and how important; the size is set here.

**Small maps of far lamps:** 32 by 32 texels a face, up to 1,024 lamps, parts and ground, 64 faces a frame `[G]`, listed by the processor, strongest first. All take 96 frames, the 64 strongest 6.
They belong to the world: a cut inside a town finds them. A lamp without one **shines unshaded**, and its shade fades in over 16 frames: a far leak shows less than a missing lamp.

### One door

```glsl
struct SunAnswer { float Open; vec3 Tint; float Under; };           // share seen, colour left, metres lain under
SunAnswer SunSeen(vec3 place, vec3 normal, float pixel, uint asks); // sun-seen.glsl (new)
float LampSeen(uint lamp, vec3 place, vec3 normal, uint asks);      // lamp-seen.glsl (new)
```

`asks` picks terms: maps, clouds, air, contact, soft or one tap. The 19 functions become terms behind it, or go. All levels are in one image: **one** sampler for the sun. The table (matrix rows and held bits, 960 bytes)
is a read buffer, sent when it changed. Slots today, read from the built programs `[M]`, limits 16, 4 and 8 (`mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`):

| programs | samplers, blocks, buffers | sun image | table |
|---|---|---|---|
| `water-surface`, flat and round, `water-river-round` | **16, 4**, 1 to 2 | for `shadowImage`. Clouds share the slot of the tint, as today | buffer 2 or 3 |
| six other water programs | 5 to 11, **4**, 0 to 1 | for `shadowImage` | buffer |
| `opaque`, `transparent-layer` | **16**, 3 to 4, 1 | for `shadowMap`; lamps for `beamMap` | buffer 2 |
| deferred, plants, impostors | 4 to 12, **4**, 0 to 1 | the same | buffer; `Beams` goes, a block is free |
| `terrain-forward`, `path-compose`, `particle-mesh-picture` | 3 to 13, 2 to 3, 0 to 2 | for the near map | buffer |
| `volume`, particles | 2 to 4, 3 to **4**, 0 to 2 | one sampler more; lamps for `mediumShadowAtlas` | buffer |
| ray programs | full | none: a ray is the map | clouds only, in the slot of [path light](path-light.md)'s table, for its R4 |

**Authors' shaders.** One that reads slot 0 or 3 and not the new table is an old one. It gets what it expects: two flat copies (levels 4 and 10, 16 MiB, only in a world with such a shader),
their matrices in `LightViewProjection` and `Beams.SunFar`, whose layout stays. New ones call `SunSeen`.

## Places

| place | what happens |
|---|---|
| plants, ground | `ShadowDistance` as today; detail by the texel, not by the eye; impostors past 128 m. `OwnShade` of [foliage look](foliage-look.md) moves the place asked |
| water | surface, net and shallows ask at every distance; casts nothing |
| fog, clouds | one tap a step gives shafts; clouds stay their own maps, a term of the door |
| fur, shells, skinned | cast as movers, fur as its skin; receive as today |
| glass | coloured takes stay one image round the eye, now at level 4 (128 m) |
| mirrors | read the eye's levels, coarser outside its cone until filling is done |
| doorways, wormholes | nearest far side has a small set: levels of 1,024, 24 MiB. Still no sun patch through a doorway |
| two eyes, second views | one full set, round the middle of two eyes. Two small sets for others; further eyes read their world's coarse levels |
| other worlds, Studio with several | never share. The second small set gives its 12 slots away, one to a world, round what its view shows, drawn when it changed. A thirteenth has no sun shade, counted |
| planets, parallel rays | light space in doubles, past 8 km the normal says night; the level by the pixel's size |
| particles | mesh particles ask all levels; billboards ask once at their middle |
| browser, Metal | 8,192 is WebGPU's least limit `[G]`. Cards that draw in tiles load the whole image: start at 1,024 |

E1, in the judge of [live light](live-light.md): views are `Courtyard`, `MixedForest`, `IceThrone`, `Concert`, `Planet` and `Oasis`. Sun alone and the whole frame, against `reference-trace`.
`Courtyard` whole is 0.075 today, mostly bounced light. Sun alone is open (SP1); wanted: half of it, and no change of a still pixel.

## What an author touches

| name | range | start | zero and junk |
|---|---|---|---|
| `Lighting.ShadowDetail` (new) | 0, or 0.25 to 2 | 0 until D1, then 1 | texels a pixel, times. 0 is the old maps; NaN is refused |
| `Lighting.ShadowSoftness` (new) | 0 to 8 | 1 | times the sun's true width; 0 is hard |
| `#pragma shadow still` (new) in a `ShaderScript` | | off | past 64 m its moving vertices cast at rest and end no page |

```luau
game:GetService("Lighting").ShadowSoftness = 1.5
lamp.Shadows = true -- as today, now kept while nothing near it moves
```

Steps to replace, in a render graph: the node `shadow` takes the numbers of the ladder as parameters (new); `deferred-lighting` takes an image `sun-mask` (new) from an author's node.
Hooks: records on the boundary `render.shadow`. Studio: paints of the view by level and by why a page was drawn (new).
Players: Quality in the [escape menu](escape-menu.md).

## Ladder

SP12 measures cost and error and hands these rows to [frame budget](frame-budget.md), which moves taps, pages, faces and swaying levels. Size is the player's choice, no lever.

| step | pixels a texel, 1440 lines | memory | saves | error |
|---|---|---|---|---|
| High: 2,048, 8 + 12 taps | 1.0 to 2.2, from 5 m on | 160 MiB | - | base |
| Medium: 6 + 8 taps | same | same | a third of reading `[G]` | grain in wide edges |
| Low: 1,024, 4 taps, no softness, sway in 2 levels | 2.0 to 4.4 | 40 | three quarters of the texels | hard, coarser edges |
| late frame: 256 still pages, 12 lamp faces | same | same | worst frames | coarser after a turn |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | here | card scene | up to 36 sights, by priority, still, moving or both | they list, we own maps | before the pass | the processor lists |
| join | row changes | here | boxes | `RowChangeSight` | each frame | unknown: every page is stale |
| join | many lights | here | lamps for pages and small maps, importance | they choose, we size and keep | each frame | today's 16 |
| join | here | many lights | boxes that changed | here | same frame | its shares are asked again |
| join | look and light | here | `sun.width`, haze | they | on change | 0.53 degrees |
| join | all light and water plans | here | `SunSeen`, `LampSeen` (new) | here | in shaders | - |
| join | frame budget | here | ladder; the eye, the middle of two | they pick | each frame | High |
| link | lamp row | square | index and stamp | here | when given | stamp differs: no square |

Not touched: physics, replication, sound, interface, rain's map, crowns' sky light, `sun-margin.glsl`, contact, micro, tint and cloud maps.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| levels 8,192 x 6,144, 96 MiB; a room 4,096 x 4,096, 32 | card | stale bits | 0 | shown |
| still image and lamp image, 32 MiB each; when asked: small lamp maps 12, two small sets 24 each, flat copies 16 | card | the same | 0 | shown |
| stale, held, needed bits | processor | rows, scroll, sun | 960 when changed | shown |
| lamp table, picked rows | card | square given, area drawn | 24 a changed lamp, 4 a row | shown |

All D16. Today: near 16, each other map of the sun 16, lamps 24. Bits: jobs of 256 rows. Areas and picks: a job each. Drawing: recording, a pass for the sun, one for lamps. Nothing waits for the card.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.shadow.pages_drawn` (new) by cause, `render.shadow.lamp_faces` (new) | passes | count | keeping |
| `render.shadow.pages_late` (new), `render.shadow.levels_age` (new) | budget | count, frames | what a limit costs |
| `render.shadow.pages_unread` (new) | tests | count | U4 |
| spans `shadow.still`, `shadow.copy`, `shadow.moving`, `shadow.lamps` (new) | passes | ms | budgets |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| the maps of K1; `DirectionalShadowDomain`, `SunPlace`, `PlaceFar`, `BeamContent` | delete | P20 | SP11 |
| 8 functions that read maps | delete | P3 | SP2 |
| lamp map of 2,048 drawn by face, the 256 atlas, `MediumShadowVisibility` | delete, here and not in many lights | P13 | SP7 |
| `SunCasters`, `LampCasters` | modernise: areas, then card scene's lists | P18 | SP3, SP10 |
| `FineShadowDistance` | keep the name, no effect, says so once | docs | SP11 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| SP1 | today's maps against 11 levels drawn whole each frame, behind the flag `render.sun-pages` (new) | P1: ms a map and a level in the goal's scenes; share of pixels wrong by over a tenth, sun alone, in six E1 views. P2: U1, U2 answered here | times: `just bench demo.lighting.courtyard demo.mixedforest demo.planet demo.survivalisles --flag render.sun-pages=on`; pictures: `just render-check "[sunpages]"` (new) | off: same to the byte | wrong pixels not under two thirds |
| SP2 | `SunSeen` over today's maps; all readers through it. Water still has the near map alone | P3: rule `sun-asked-once` (new) finds no second reader and fails on a planted one. P4: 12 pictures of the test worlds same to the byte | `just source-check`, `just render-check "[shadow]"` | 0.02 ms | a program passes a limit |
| SP3 | keeping: place, scroll, bits, areas, budget, `WorldOrigin`, the table as a buffer | P5: still 0 pages and 0 bytes; at 5 m/s mean under 6 pages a frame. P6: after 600 random frames of moves, adds, removals and origin shifts the image is that of one drawn whole. P7: sun still, 8 pages a frame: nothing reads lit that the next level has in shade | `just render-check "[sunpages]"` (new) | 0.3 ms a level of parts | P6 fails twice for one cause: keep whole levels, not pages |
| SP4 | movers and plants over the still image | P8: `MixedForest` in wind within 1.0 ms. P9: 100 frames of sway, then wind off, equal a fresh image | `just render-check "[sunpages]"` (new), `just bench demo.mixedforest` | 0.15 ms a look, copies 0.1 | over 1.5 ms: sway in 2 levels |
| SP5 | the turning sun | P10: at 0.25 degrees a second under 40 pages a frame on average, no edge jumps by over an eighth of its soft width or one texel, a walker's shade is there in all of 300 frames. P11: 6 degrees a second keeps the limit | the same | one level a step | steps show in a film: blend two |
| SP6 | softness | P12: width of half shade within 15 % of rays at gaps of 1, 10 and 50 m, sun of 0.53 and 2 degrees; a still pixel changes by 0 | the same | 0.4 ms at 1440 lines | over 0.6: Medium becomes the start |
| SP7 | lamps: squares, one drawing, plants and ground cast; old lamp maps deleted | P13: 16 still point lamps draw 0 faces (today 96) and, softness 0, plants and ground not casting, are within 0.01 of the old. P14: all moving, at most 24 faces a frame, none over 4 frames old at 16 lamps, 8 at 32. P15: a tree before a lamp shades a wall | `just render-check "[lamp]"`, `just bench demo.lighting.lampfield` | 0.8 ms | the light of a room changes |
| SP8 | small maps of far lamps; many lights M4 waits | P16: 1,024 lamps, a cut: the 64 strongest have theirs in 6 frames, all in 96, no pixel changes by over 2 of 255 a frame; then 0 faces | `just render-check "[lamp]"` | 0.3 ms | over: 32 faces a frame |
| SP9 | water, mirrors, particles, fog shafts, glass at level 4, far sides, second views, other worlds | P17: a tower's shade on water at 300 m, on ground in a mirror and as a shaft in fog, each within 0.05 of rays; two worlds in one window each have their own | as SP3 | fog 0.2 ms | over 0.4: half the steps |
| SP10 | card scene's sights (its CS3) for scenes over 4,096 rows; flat copies; `Tuft` calls `SunSeen` | P18: 131,072 parts, eye and sun moving: under 0.3 ms of main thread, picture as listed by the processor. P19: a shader that samples `shadowMap` by hand shades within 0.02 of before to 96 m | `just render-check "[sunpages]"` (new), `just bench demo.tuft` | 36 sights | CS3 not there: SP11 waits |
| SP11 | D1: on for all, old maps deleted, guides rewritten | P20: a search for the deleted names finds nothing; no world of `@big`, nor `demo.planet` or `demo.survivalisles`, slower by over 3 % | `just test-pr`, `just bench @big demo.planet demo.survivalisles` | - | one is slower: a choice until SP12 |
| SP12 | three rounds of optimisation; ladder measured and its rows handed to frame budget | P21: the budgets met, or number and reason here | the same | - | a round gains under 3 % |

Each picture test fails when `render.shadow.pages_drawn` (new) stayed 0. Walk (SP11): in Studio set softness 2, drag `ClockTime`, save, load, play, walk from a room through a doorway to a hill.

## Not doing

Rays, choosing lamps, culling on the card, coloured shade from lamps, sun patches through doorways, baking.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| rays for all | open (SP1) | leaves cost most there; glass, water and fog still need maps | rays in hardware land |
| page table and pool for the sun | 1.0 instead of 1.0 to 2.2 pixels | saves some of 96 MiB, costs a lookup and draws split by the card | clusters are drawn in compute, or phones need the memory |
