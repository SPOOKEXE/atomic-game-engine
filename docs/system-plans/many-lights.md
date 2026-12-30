# Many lights plan

**Status: proposed.** Branch: new, with parts that replace old ones. Checked against `204dd3a96` on 2026-12-31. Nothing here is built.
Keeps E1 to E6 and the owners of [better light](light-features.md), and V1 to V10 of [the first video page](video-features.md).

`[C]` read in our code, `[M]` measured here, `[U]` asked for, `[W]` web or video, `[G]` target. Errors are root mean squares in steps of 255 as shown. Paths
are written by their unique end.

## Goal

A city at night, a concert, a cave of embers: every lamp and glowing thing lights what is near it, with a shadow, and the cost follows
the picture, not the count `[U]`. Drawn and traced frames use the same lists.

| lamps in the world | rows on the card | sent a frame, still / all moving | drawn frame, all of this plan | traced frame, picks and rays, no cleaning |
|---|---|---|---|---|
| 20, a hall | 2 KB | 0 / 1 KB | 0.7 ms `[G]` | 1.0 ms `[G]` |
| 1,000, a concert or town | 96 KB | 0 / 48 KB | 2.5 ms `[G]` | 1.5 ms `[G]` |
| 10,000, a city | 0.96 MB | 0 / 480 KB | 2.8 ms `[G]` | 1.5 ms `[G]` |
| 262,144, the most. More are refused, counted | 25.2 MB, twice while sorted anew | 0 / 12.6 MB | 2.8 ms `[G]` | 1.5 ms `[G]` |

A row is 48 bytes, and a tree over N rows holds as many again. Fixed, from 65 rows on: cells 30.3 MB, small lamp maps 12.6 (also in their plan), fog 3.7, tiles 7.4 (traced
only), particles 3.1 (when asked), two other worlds 26.0: **83.1 MB at most**. 2560 by 1440, RTX 4090, `release`. Drawing maps is in the budget of
[shadow pages](shadow-pages.md).

**Error (E1).** [Today](../engine/RENDERING_PRESETS.md), one is white `[M]`: `MirrorRoom` raster 0.427, traced 0.039; `Courtyard` 0.075, 0.016. Wanted: none rises.
New views: `LampCity` (new) at three sizes, `Concert`, `IceThrone`. Lamp light alone against all lamps added up: under 1.5 of 255 in the city, 5 in the hall.
The judge sees 16 lamps today (K7), so earlier errors of `Concert` and `LampField` are void after M1 and measured anew.

From the films `[W]`: thousands of sources need good cleaning (Path to Real Time, 36:09); small glowing spots flicker (Stop Guessing, 43:37).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do worlds that exist show all their lamps, not the 16 nearest? | yes: 64 in traced frames with M1, all in drawn ones with M4. Worlds with 16 or fewer change only by shadow pages | a switch a world, and both ways of choosing stay |
| D2 | Do glowing parts light their surroundings in drawn frames too, as they do in traced ones? | only parts made in Studio from then on, by a box that is ticked. Saved parts stay off, and a part that holds a lamp that is on is always skipped | on for all: every neon bulb with a lamp inside lights twice |
| D3 | Do particles that glow light things? | only where the emitter asks | fires that have a lamp beside them get brighter |
| D4 | Shall `SurfaceLight`, a cone from one point today (K6), shine from the whole face? | a choice on the lamp. Old ones stay a cone, new ones made in Studio are a face | signs and windows in saved worlds change |

Assumed, say if wrong: all of this is only shown. No script reads how light a place is.

## Known

| # | part | where `[C]` | gives | must change |
|---|---|---|---|---|
| K1 | cap | `MAX_SCENE_LIGHTS`, `render/SceneLight.hpp:36` | 16 lamps a view | goes |
| K2 | choice | `ChooseLights`, `render/src/presentation/WorldLights.cpp:399` | the **nearest** to a seen surface, never the brightest | goes |
| K3 | lamps past 16 | `LampGlow`, `render/presentation/Media.hpp:42`: 32 x 8 x 32 cells of 8 m | light in fog, no shadow, none on any surface | goes |
| K4 | loops over 16 | `deferred-lighting.glsl:179`, `surface-shading.glsl:316`, `picture-lighting.glsl:78`, `medium-lighting.glsl:196`, `volume.glsl:432` and 3 more shaders | same falloff in each | one reader of lists (E2) |
| K5 | shadows | `applyLocalShadowCorrections`, `nodes/ShadingNodes.cpp:1031`: a map of 2048 by 2048 for each face, each frame, nothing kept: up to 96 a view. Fog and particles read an atlas of 256 a face | sharp | shadow pages, SP7 |
| K6 | shapes | `LightKind`, `scene/Components.hpp:1370`. Drawn highlights are as wide as the ball. A `Surface` lamp is a cone from one point (`environment/LocalLight.cpp`), though its comment says the whole face. No light profile exists | ball, cone | M7 |
| K7 | lamps for rays | `GatherLamps`, `raytrace/RayScene.cpp:1437`: at most 64, but it is handed the view's 16. **The reference sees 16 too** | picked by arriving light: reads every lamp twice | M1, M5 |
| K8 | glowing triangles | `GatherEmitters`, `raytrace/RayScene.cpp:1482`: 65,536, whole materials left out when full. Chance is area by colour, blind to the texture | 8 tries by power, `path-common.glsl:464` | M6: the cause of specks |
| K9 | effects | `MAX_EFFECT_FLASHES`, `effects/VisualEffects.hpp:175` | 32 lamps at particles | rows |
| K10 | smooth ground in mirrors and doorways | `terrain-forward.frag` has no lamp code | dark | M3 |
| K11 | doorway pictures from another process | `MAX_PORTAL_CAPTURE_LIGHTS` 16, `portal/PortalExchange.hpp:124` | a fixed message | stays 16, filled by the strongest rows |
| K12 | limits a stage | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`: 16 samplers, 8 storage buffers, 8 storage textures, 4 uniform slots | `opaque.frag` and `water-surface.frag` use all 16 samplers, and water 2 buffers and 4 uniforms | 3 read buffers: rows, cells, small maps. Water then has 5. **No new texture** |
| K13 | scenes | `LampField` of `Lighting`: 512 lamps, bench `demo.lighting.lampfield`. `Concert`: 112 drawn heads and blinders that light nothing; 10 real lamps stand in | parts for the bench | M1, M7 |
| K14 | rays | 8 of 8 read buffers taken: six in `ray-scene.glsl:72`, two in `path-common.glsl:31` | | rows replace `lights`, lists and tiles go to written buffers. `distribution` is free after M6. Path light keeps the table of slots, and says what a ray meets |

### What the lists give, by probe

`[M]`, one CPU core, made scenes, no shadows. City: a lamp each 100 square metres, range 6 to 60 m. Hall: all in 40 by 40 m, range 30 m.

| | city 1,000 | city 10,000 | city 100,000 | hall 1,000 | hall 10,000 |
|---|---|---|---|---|---|
| lamps that reach a point, mean | 33 | 27 | 32 | 763 | 7,715 |
| shown error of a list of 64 | 0.12 | 0.67 | 0.64 | 2.84 | 4.59 |
| step at a cell's edge, worst twentieth | 0.17 | 0.93 | 0.55 | 3.61 | 2.92 |
| light from the strongest 8, median | 0.95 | 0.94 | - | 0.39 | 0.14 |
| noise of one pick, by power (true value is 1) | 9.89 | 34.4 | 127 | 3.9 | 4.8 |
| one pick from the cell's list | 0.60 | 0.67 | - | 0.37 | 0.32 |

A pick weighed at the pixel itself leaves only the noise of shadows. A tree of 10,000 takes 7.4 ms.

### What others show `[W]`

- [MegaLights, 2025](https://www.advances.realtimerendering.com/s2025/content/MegaLights_Stochastic_Direct_Lighting_2025.pdf): 941 area lamps on screen, one sample a pixel, 5.51 ms on a PlayStation 5 at 1080p with fog and cleaning. Taken: pick by
  full weight from a list; tiles of 8 by 8 remember lamps they saw, up to 20 % of picks go to others.
- [ReSTIR DI, 2020](https://research.nvidia.com/labs/rtr/publication/bitterli2020spatiotemporal): 3.4 million glowing triangles, under 50 ms. The rival in M5, written from the paper. MegaLights left it for extra rays and
  noise that is hard to clean. Patents: not settled, check before it ships.
- [Light trees](https://fpsunflower.github.io/ckulla/data/many-lights-hpg2018.pdf), [stochastic lightcuts](https://www.cemyuksel.com/research/stochasticlightcuts): nodes with power, box and cone, a cut shared by neighbours.
- Panels: [LTC](https://github.com/selfshadow/ltc_code/blob/master/LICENSE), BSD: keep the notice, name the paper.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Do lists on the card reach the probe's error and time in a built town? | everything reads them | M2 and M3, 100 to 10,000 lamps | over 2 ms: 48 entries. Over 1.5 of 255: another merged lamp | open |
| U2 | Does a refitted tree keep still while lamps move? | flicker | M3: 1,000 heads swing | over 1 of 255 a frame: moving lamps get a tree of their own | open |
| U3 | Does reuse between pixels beat lists? | last table | M5, equal time, 1,000 and 10,000 | 20 % less error in both, at rest and moving: it goes in | open |
| U4 | How fine must light of particles be gathered? | blocks | 10,000 embers over 20 by 20 m, CPU | size of the leaf | `[M]` 0.5 m: 1.8 of 255; 1 m: 8.1. So 0.5 m near |
| U5 | Is a map of 32 texels a face fine enough where no page is? | light through thin walls | M4, a wall of 10 cm, no page | over 2 of 255: 64 texels for the nearest 256 lamps, 12.6 MB too | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | this | shadow pages | how much each lamp matters, the 32 (traced: 8) that ask for pages, and up to 1,024 for small maps. Faces lie by the world, so a swinging lamp keeps its map. Small maps come back as a read buffer (K12) | asks: this. Size of a face, maps, `LampSeen` (new there): they | each frame, by count | see Late |
| join | this | reference, live light, path light | the lamps of a world; `PickLamp` (new): lamp and chance | this | from M1; lists from M5 | today's `DirectLobes` |
| join | this | live light, path light | `GlowPicked` (new): is this patch picked as a lamp, for a surface this rough. Yes: a ray that hits it adds nothing. No, as in a mirror: the ray adds it | this | in the shader | no: the ray adds it |
| join | this | path light | signal of kind `Lamp` (new there), at half size: light without surface colour, length of the ray, a bit "the lamp here changed". Size and bytes: they | filter: they | each traced frame | uncleaned |
| map | look and light | this | `Lumens`, `Temperature` as colour and `Brightness` | they | on write | plain `Brightness` |
| join | this | frame budget | rows of the levers below, in M10 | table: they | world starts | the author's level |
| map | mesh and material | this | glow patches: at most 64 triangles, mean colour with its texture (`SurfaceMeans`), normal, spread, area | this, one time a mesh | on load or change | not picked: rays add it |
| link | list entry | row | 22 bits. A freed row has power 0, and is used again only once no changed cell waits | this | - | stale name: dark, never a wrong lamp |

`LampBatch` follows `InstanceGroup` (`scene/meshes/InstanceGroup.hpp:100`): one buffer, copied to clients (`replication/src/Defaults.cpp:299`) and saved.

Not touched: physics, sound.

## Model

**Rule:** a list may be merged or short, but it names every watt that reaches its cell; a budget makes light softer, or its shadow late, never the light absent.

```text
lamps, batches, glow patches, flashes --changed rows--> table --refit--> tree --cut--> lists of 64 for each cell
particles that glow --gathered on the card--> octree of 0.5 m leaves ----------------/
```

**Table and tree.** Lamps lie along a space filling curve in a tree of pairs. A node is a row like a lamp: power, middle, spread, mean range, cone. A moved lamp
refits its line of parents. New lamps take spare leaves, removed ones leave dark leaves, so nobody else moves. A worker sorts again when the tree
costs 20 % more to read, and both are kept until the last cell has moved over (28 frames).

**Cells.** 7 levels of 32 x 16 x 32 cells round the eye, first cells 2 m: 114,688 cells of 256 bytes and 8 more of counts, 30.3 MB, the last level 4,096 m
across. An entry is 22 bits of name, 6 of strength, 4 of fade. A still eye builds none, one that runs builds a rim.
At most 4,096 are built a frame, nearest first; after a camera cut 16,384, coarse levels first, as a missing cell reads the next coarser.
A late list names rows, so a moving lamp shines from where it is. Up to 64 rows need no cells: one list.

**Nothing pops.** Past 64 in a cell neighbours merge into one lamp of their power and size; near the limit parent and children both stand in the list and share by fade.
Two levels are mixed over the outer eighth. A lamp that loses its page gets a softer edge over 16 frames. A far city merges up to one row a block.

**Page or ray, by the kind of frame.** The card adds up what light each row gives to seen tiles. That answer, two or three frames late, orders the asking.

| frame | the strongest | the rest |
|---|---|---|
| drawn, on every device | the whole list is added up, nothing is picked. 32 lamps ask for pages. An entry with over 1/12 of a pixel's light is tested there or in its small map; that fades out at 1/24, so 23 are the most | tested in the small map once for each block of 4 by 4 pixels alike in depth and normal. Forward surfaces test each entry. A merged entry asks for its strongest lamp |
| `RayTracedPerformance`, `RayTracedQuality` | 8 with pages, added up | one pick and one ray for each 2 by 2 pixels, cleaned as `Lamp`. A merged pick walks down to one lamp |
| `PathTraced` | - | one pick and one ray, all lamps. No page |
| `reference-trace` | - | all rows, no lists, none merged |

**Late.** Shadow pages draws 24 page faces (96 after a cut) and 64 small faces a frame, strongest lamp first. A lamp with no map yet is **lit without shadow**, and its shade fades in
over 16 frames: light never drops out, and a weak lamp leaks for a moment. A flash asks for its page in its first frame. Maps belong to the world, so a cut inside a town finds them. At a new place
the 64 strongest are right by frame 22, 1,024 ball lamps (6,144 faces) by frame 112. A lamp that travels, or has things moving near it, shades from its last map: 10 are redrawn a
frame, 1,000 take 94. Past 1,024 near lamps a drawn frame shows the rest without shadow, counted.

To take a page, a lamp must be 1.25 times as strong as the weakest that has one. Lamps with `Shadows` off ask for nothing.

**Glowing things.** A patch is picked by the light it sends to the point, with its texture's mean, near by one of 4 by 4 colours. Light from a patch comes
by pick or by the ray that hits it, never both: `GlowPicked` says which. Every patch has a row or a parent, so none is all or nothing (K8).

**Shapes.** Ball (today), tube, panel, and panel with a picture. A profile of a real lamp comes from an [IES file](https://webstore.ansi.org/preview-pages/IESNA/preview_ANSI%2BIESNA%2BLM-63-02.pdf), 32 by 32
half floats, 2 KB; 256 of them are 0.5 MB in the lamp buffer, not a texture (K12). Falloff and `Range` stay for lamps that exist. Panels take true
area light times the same window, so `Lumens` holds near them too.

**Fog.** A grid of 80 x 45 x 64 along the view holds lamp light: 230,400 cells of 8 bytes, two frames, 3.7 MB. Each entry is tested in its map. Particles
read one place of it instead of looping. Shafts that swing trail by at most 4 frames.

**Rivals.** Lists in slices of the view: made again when the eye moves, none behind it, 1.27 against 0.67 of 255 in the city of 10,000 `[M]`. A walk down the tree for each pixel, 8 tries: noise 1.88
against 0.67 `[M]`, no use without rays; kept for places outside the cells.

### What an author touches

| thing | values |
|---|---|
| `Light.Shape` (new) | `Ball`, `Tube`, `Panel`, and `Cone` for old `SurfaceLight`; `Light.Size` (new) 0 to 100 m; `Light.Profile` (new) an asset |
| `Light.Importance` (new) | 0 to 16, 1 by default. Who gets pages and picks, never how bright |
| `LampBatch` (new) | up to 65,536 lamps of one kind without an instance each. After its first `SetRows` a server may change 1,024 rows in 60 ticks, 48 KB for each client; more is refused. Batches that move belong to clients: 72 heads are 207 KB/s |
| `BasePart.CastLight` (new) | false by default; D2 |
| `ParticleEmitter.LightReach` (new) | 0 to 60 m. 0 is none, the default |

```luau
local heads = Instance.new("LampBatch") -- (new), in a LocalScript
heads.Shape, heads.Range, heads.Shadows = Enum.LightShape.Ball, 40, true -- LightShape (new)
heads.Parent = workspace
local rows = buffer.create(72 * 48)
heads:SetRows(rows) -- (new), once a frame for all, false when refused
```

**Steps.** Two graph nodes, each a document to copy: `lamp-rows` (new), a compute shader that writes rows into a range of its own, and `lamp-importance` (new), the
weight of a row at a point. **Record:** `render.lamps` (new) in the family `render`, one a view, with the counters below.
**Studio:** views of lamps for each pixel and of what one lamp lights, a hint when over 64 overlap. **Escape menu:** no row of its own; Quality moves the levers.

### Levers (E6)

| lever | steps | cost | error |
|---|---|---|---|
| length of lists | 64, 48, 32 | 1, 0.75, 0.5 of the adding up | city 10,000: 0.67, 2.5, 11 of 255. Hall: 4.6, 6.3, 9.7 `[M]`. |
| rays for lamps, a pixel | 1, 1/4 (start), 1/16 | 4, 1, 1/4 | noise before cleaning 0.5, 1, 2 |
| lamps with pages | 32, 16, 8, 0 | that plan's | soft edges, M4 |
| sharp test from | 1/24, 1/12, 1/6 of the light | up to 23, 11, 5 tests | M4 |
| fog grid | whole, half each way | 1, 1/8 | M9 |

## Placement

| data | lives | who marks change | crosses, bytes a frame |
|---|---|---|---|
| rows | world to card | the writer: property, `SetRows`, material, flash | 48 a changed row |
| tree | worker, card refits | adding, removing | 48 a node, only when sorted |
| cells | card | eye's rim, reach of changed rows | 0 |
| particles, 65,536 rows; lamps seen by 57,600 tiles, 16 names, two frames | card | each step; each traced frame | 0 |
| 1,024 strongest rows | card to host | each frame | 8 KB back |

View workers gather rows, one background worker sorts, the card does the rest. Nothing waits for another processor.

Another world in view has its own table and 3 levels of cells, 13.0 MB, for at most 2 worlds; the next have one list of 64.

## Instruments

Counters, always on, at the row upload, the cut, the page request and the pick: `lamps.rows`, `lamps.sent`, `lamps.cells`, `lamps.full`, `lamps.pages`, `lamps.waiting`,
`lamps.rays`, `lamps.unshadowed` (all new). Spans of the profiler that exists: `lamp-cut`, `lamp-light`, `lamp-pick` (new).

## Places (E5)

Mirrors and parallel rays need nothing: cells lie in the world.

| place | what happens |
|---|---|
| plants, impostors | one list and one test for a plant, not for each leaf |
| smooth ground | like any surface; in mirrors and doorways for the first time (K10) |
| water | list for glints and depth |
| fog, clouds | fog grid. Clouds: the 8 strongest of the list |
| fur, shells | list read once, at the root |
| skinned things | glow patches move with their middle bone |
| glass | forward list and tests. Coloured shadows: rays only |
| doorways, wormholes, other worlds | the far world's own table; K11 between processes. [Light through things](light-through-things.md) carries lamps through |
| planets | cells follow the eye. A float at 100 km is 8 mm fine |
| browser, Metal | 3 storage buffers, no storage texture, no rays: whole lists, small maps. Browser: 48 entries |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `LightUniforms` and 8 loops (K4) | replace | one falloff function | M2 |
| `ChooseLights`, `LightReceivers`, `ReceiverIndex` (K2) | delete, with D1. Also called from `mono.studio/src/Editor.cpp:3995` | search | M4 |
| maps of 2048 each frame, atlas of 256 (K5) | shadow pages deletes them | its P13 | its SP7 |
| `MOST_LIGHTS`, `MOST_EMITTERS`, search by power (K7, K8) | replace | search | M5, M6 |
| `LampGlow`, `LampGlowGpu` (K3) | delete | search | M9 |

## Slices

**M1 is v0.29, before live light's L1; the rest is v0.30.** M4 needs SP7 and SP8, M5 live light's L2 and path light's R2.
Errors are judged by tests: `[manylights]` (new) on scenes of its own, which fails with no case or no list read, and `just light-check VIEW` (new, live
light's L1) on demos. A bench gives times only, to hold against the cost column.

| id | what | done when | command | cost limit at 1,000 lamps | stop when |
|---|---|---|---|---|---|
| M1, **v0.29** | The lamps of a WORLD in one table, changed rows only. The reference reads all rows, other rays the 64 strongest at the eye. Scene `LampCity` in `Lighting`, from parts of K13 and `StormKit`'s town, 100 to 10,000 lamps | P1: the reference of 1,000 lamps differs by over 5 of 255 from one with 16. P2: worlds with 16 or fewer equal to the byte, and 0 bytes sent when still. P3: errors of `Concert` and `LampField` written anew | `just render-check "[manylights]"`, `just bench demo.lighting.neonhall` | 0.1 ms | `NeonHall` over 5 % slower: rays keep 16 until M5 |
| M2 | Lists of 64 made by a worker, read by one function in all 8 shaders. A test pass adds up whole lists; frames get today's 16 | P4: at 10,000 under 1.5 of 255 from all lamps added up, and the nearest 16 fail that test. P5: frames equal to the byte. P6: no `MAX_LIGHTS` left | `just render-check "[manylights]"`, `just shader-check` | 0.1 more than today | over 3 of 255: change the merged lamp before all else |
| M3 | Tree and cells on the card, behind a switch. Smooth ground in mirrors | P7: still: 0 bytes, 0 cells. P8: a flight at 30 m/s changes no pixel by over 1 of 255 a frame beyond the same flight with all lamps added up. P9: 1,000 swinging heads, 48 KB a frame | `just render-check "[manylights]"`, `just bench demo.lighting.lampcity-1000` (new) | 1.2 ms; 1.5 at 10,000; 0.2 at 20 | U2 fails twice: moving lamps apart |
| M4 | Pages and small maps through `LampSeen`, importance sent. D1: the choice of the nearest 16 goes | P10: a lamp 5 m before a wall of 10 cm, **with and without a page**, adds under 2 of 255 on the floor from 0.25 m behind it on. P11: past 200 torches, no step over 2 of 255 a frame. P12: after a cut to a new place under 10 of 255 from the settled picture at frame 1, under 2 at frame 22, 0 lamps without a map at frame 112. P13: views of E1 no worse than today | `just render-check "[manylights]"`, `just light-check Concert` (new) | 0.3 ms | U5 |
| M5 | Traced frames pick from lists, tiles remember seen lamps. Then the trial of reuse, U3 | P14: 1,000 and 10,000 lamps within 10 % of the same time. P15: a quarter of the squared error of today's pick given all rows, at one ray. U3 written down either way | `just bench suite.engine.render.bench.raylighting`, `just render-check "[manylights]"` | 1.5 ms traced, no cleaning | reuse under 20 % better: its code leaves |
| M6 | Glow patches, `GlowPicked`. D2 | P16: `NeonHall` drawn, boxes ticked, nearer to the reference than before; unticked equal to the byte. P17: traced, at 64 frames under 1 in 10,000 pixels over 4 times the reference; a glowing wall gives its light once, within 2 %. P18: 100,000 windows, none dropped | `just light-check NeonHall` (new), `just render-check "[manylights]"` | 0.1 ms | error up in one E1 view |
| M7 | `LampBatch`, shapes, profiles, both steps, record, Studio views. `Concert` with 112 real lamps | P19: 65,536 rows by one call under 1 ms on the CPU. P20: a panel of 2 by 1 m within 3 of 255 of the reference at 0.5 m. P21: a copied `lamp-importance` gives equal bytes. P22: changed row 1,025 in 60 ticks is refused on a server | `just test`, `just hooks-check`, `just render-check "[manylights]"` | 0.2 ms | a shape needs a 17th sampler |
| M8 | Light of particles | P23: 100,000 embers light a floor within 3 of 255 of each one added up. P24: an ember that crosses leaves steps under 1 of 255. P25: emitters that do not ask cost 0 dispatches | `just render-check "[manylights]"`, `just bench demo.particles.embers` (new) | 0.3 ms | more than 65,536 leaves in `Orrery`: 1 m leaves |
| M9 | Fog grid | P26: `Concert` shafts within 4 of 255 of rays. P27: particle shader has no loop over lamps | `just light-check Concert` (new), `just bench demo.concert.lamps` (new) | 0.4 ms | trails over 4 frames |
| M10 | Three rounds of optimisation; lever rows to frame budget; browser; docs, skill, this plan | P28: the first table holds: 1.2 + 0.3 + 0.1 + 0.2 + 0.3 + 0.4 = 2.5 ms at 1,000. P29: 100 lamps play in the page at 48 entries | `just bench @light`, `just browser-check Lighting` | first table | a round gains under 3 % |

**The walk.** In Studio drag `LampCity` from 100 to 10,000, view lamps for each pixel, fly to the street, stand behind a wall, set `Range` to 0 (off) and to a word (refused).

## Not doing

What the owners in Joins do.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| reuse of picks between pixels, 2026-12-29 | 11 lamps in `IceThrone`, at most 1 of 10 ms to win `[M]` | picking was not the cost | `LampCity` at 1,000 and 10,000 stands (U3) |
