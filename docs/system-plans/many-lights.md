# Many lights plan

**Status: proposed.** Branch: new, with parts that replace old ones. Checked against `204dd3a96` on 2026-12-31. Nothing here is built.
Keeps E1 to E6 and the owners of [better light](light-features.md), and V1 to V10 of [the first video page](video-features.md).

`[C]` read in our code, `[M]` measured here, `[U]` asked for, `[W]` web or video, `[G]` target. Errors are root mean squares in steps of 255 as shown. Paths
are written by their unique end.

## Goal

A city at night, a concert, a cave of embers: every lamp and glowing thing lights what is near it, with a shadow, and the frame costs what the
picture costs, not what the count costs `[U]`. Drawn and traced frames pick from the same lists.

| lamps in the world | rows on the card | sent a frame, still / all moving | light in a drawn frame | light in a traced frame, no cleaning |
|---|---|---|---|---|
| 20, a hall | 2 KB | 0 / 1 KB | 0.3 ms `[G]` | 1.0 ms `[G]` |
| 1,000, a concert or town | 96 KB | 0 / 48 KB | 1.5 ms `[G]` | 1.5 ms `[G]` |
| 10,000, a city | 0.96 MB | 0 / 480 KB | 2.0 ms `[G]` | 1.5 ms `[G]` |
| 262,144, the most. More are refused, counted, logged once | 25.2 MB | 0 / 12.6 MB | 2.0 ms `[G]` | 1.5 ms `[G]` |

A row is 48 bytes, and a tree over N rows holds as many again. From 65 rows on, cells add a fixed 30.3 MB and small shadow maps at most
12.6 MB. Times are for 2560 by 1440 on the RTX 4090 in `release`, without the drawing of shadow pages (that plan's budget).

**Error (E1).** [Today](../engine/RENDERING_PRESETS.md), one is white `[M]`: `MirrorRoom` raster 0.427, traced 0.039; `Courtyard` 0.075, 0.016. Wanted: none rises.
New views: `LampCity` (new) at three sizes, `Concert`, `IceThrone`. Lamp light alone against all lamps added up: under 1.5 of 255 in the city, 5 in the hall.

From the films `[W]`: "hundreds or even thousands" of sources go in real time, but only with good cleaning (Path to Real Time, 36:09). Small glowing spots
flicker and vanish out of view (Stop Guessing, 43:37, 48:18). Dozens of candles, embers round a knight, a lit blade in a wet floor (Dark Souls).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do worlds that exist show all their lamps, not the 16 nearest? | yes, with M4. Worlds with 16 or fewer change only in their shadows | a switch a world, and both ways of choosing stay |
| D2 | Do glowing parts light their surroundings in drawn frames too? | yes, together with D1. Traced frames do it today | authors tick it part by part |
| D3 | Do particles that glow light things? | only where the emitter asks | fires that have a lamp beside them get twice as bright |
| D4 | `SurfaceLight` shines as a cone from the middle of its part (K6). Shall it shine from the whole face? | a choice on the lamp. Old ones stay a cone, new ones made in Studio are a face | every sign and window in saved worlds changes |

Assumed, say if wrong: all of this is only shown. No script reads how light a place is.

## Known

| # | part | where `[C]` | gives | must change |
|---|---|---|---|---|
| K1 | cap | `MAX_SCENE_LIGHTS`, `render/SceneLight.hpp:36` | 16 lamps a view | goes |
| K2 | choice | `ChooseLights`, `render/src/presentation/WorldLights.cpp:399` | the 16 **nearest** a seen surface, never the brightest | goes |
| K3 | lamps past 16 | `LampGlow`, `render/presentation/Media.hpp:42`: 32 x 8 x 32 cells of 8 m | light in fog, no shadow, none on any surface | goes |
| K4 | loops over 16 | `deferred-lighting.glsl:179`, `surface-shading.glsl:316`, `picture-lighting.glsl:78`, `medium-lighting.glsl:196`, `volume.glsl:432` and 3 more shaders | same falloff in each | one reader of lists (E2) |
| K5 | shadows | `applyLocalShadowCorrections`, `nodes/ShadingNodes.cpp:1031`: a map of 2048 by 2048 for each face, each frame, nothing kept: up to 96 a view. Fog and particles read an atlas of 256 a face | sharp | [shadow pages](shadow-pages.md) and M4 |
| K6 | shapes | `LightKind`, `scene/Components.hpp:1370`. Drawn highlights are as wide as the ball. A `Surface` lamp is a cone from one point (`environment/LocalLight.cpp`), though its comment says the whole face. No light profile exists | ball, cone | M7 |
| K7 | lamps for rays | `GatherLamps`, `raytrace/RayScene.cpp:1437`: at most 64, but it is handed the view's 16. **The reference tracer sees 16 too** | picked by arriving light: reads every lamp twice | M1, M5 |
| K8 | glowing triangles | `GatherEmitters`, `raytrace/RayScene.cpp:1482`: 65,536, whole materials left out when full. Chance is area by colour, blind to the texture | 8 tries by power, `path-common.glsl:464` | M6: the cause of specks |
| K9 | effects | `MAX_EFFECT_FLASHES` 32, `effects/VisualEffects.hpp:175` | lamps that follow particles | rows |
| K10 | smooth ground in mirrors and doorways | `terrain-forward.frag` has no lamp code | dark | M3 |
| K11 | doorway pictures from another process | `MAX_PORTAL_CAPTURE_LIGHTS` 16, `portal/PortalExchange.hpp:124` | a fixed message | stays 16, filled by the strongest rows |
| K12 | limits a stage | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`: 16 samplers, 8 storage buffers, 8 storage textures, 4 uniform slots | `opaque.frag` and `water-surface.frag` use all 16 samplers, and water 2 buffers and 4 uniforms | lamps come through 2 buffers, with **no new texture** |
| K13 | scenes | `LampField` of `Lighting`: 512 lamps, bench `demo.lighting.lampfield`. `Concert`: 72 drawn heads and 40 blinders that light nothing; 10 real lamps stand in | parts for the bench | M1, M7 |

### What the lists give, by probe

`[M]`, one CPU core, made scenes, no shadows. City: a lamp each 100 square metres, ranges 6 to 60 m. Hall: all lamps in 40 by 40 m, range 30 m.
Cells as in Model, 64 entries.

| | city 1,000 | city 10,000 | city 100,000 | hall 1,000 | hall 10,000 |
|---|---|---|---|---|---|
| lamps that reach a point, mean | 33 | 27 | 32 | 763 | 7,715 |
| shown error of a list of 64 | 0.12 | 0.67 | 0.64 | 2.84 | 4.59 |
| step at a cell's edge, worst twentieth | 0.17 | 0.93 | 0.55 | 3.61 | 2.92 |
| share of light from the strongest 8, median | 0.95 | 0.94 | - | 0.39 | 0.14 |
| noise of one pick, by power (true value is 1) | 9.89 | 34.4 | 127 | 3.9 | 4.8 |
| 8 tries by power, as K8 does | 3.07 | 8.60 | 2.28 | 1.18 | 1.52 |
| 8 tries down a tree | 1.52 | 1.88 | 1.10 | 0.57 | 0.75 |
| one pick from the cell's list | 0.60 | 0.67 | - | 0.37 | 0.32 |

A pick weighed at the pixel itself leaves only the noise of shadows. Building the tree at 10,000 lamps takes 7.4 ms.

### What others show `[W]`

| work | number | what we take or leave |
|---|---|---|
| [MegaLights, 2025](https://www.advances.realtimerendering.com/s2025/content/MegaLights_Stochastic_Direct_Lighting_2025.pdf) | 941 area lamps on screen, one sample a pixel, 5.51 ms on a PlayStation 5 at 1080p with fog and cleaning | take: pick by full weight from a list; each tile of 8 by 8 remembers lamps it saw, up to 20 % of picks go to others. Leave: lists that follow the camera |
| [ReSTIR DI, 2020](https://research.nvidia.com/labs/rtr/publication/bitterli2020spatiotemporal) | 3.4 million glowing triangles, under 50 ms, at most 8 rays a pixel | a rival in M5. MegaLights left it for its extra rays and noise that is hard to clean |
| [Light trees, 2018](https://fpsunflower.github.io/ckulla/data/many-lights-hpg2018.pdf), [stochastic lightcuts, 2019](https://www.cemyuksel.com/research/stochasticlightcuts) | - | take: nodes with power, box and cone; a cut shared by neighbours. Leave: a walk for each pixel, 14 to 28 nodes `[M]` |

M5 writes reuse from the paper, not from NVIDIA's code. Patents were searched for and not settled: check before it ships.
Highlights of panels come from [LTC](https://github.com/selfshadow/ltc_code/blob/master/LICENSE), BSD terms: keep the notice, name the paper.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Do lists on the card reach the probe's error and time in a built town? | everything reads them | M1, 100, 1,000 and 10,000 lamps | over 3 ms: 48 entries. Over 1.5 of 255: another merged lamp | open |
| U2 | Does a tree that is refitted keep still while lamps move? | merged lamps that change flicker | M3: 1,000 heads swing, step of a pixel | over 1 of 255 a frame: moving lamps get a tree of their own | open |
| U3 | Does reuse between pixels beat lists? | rejected with 11 lamps (last table) | M5, equal time, 1,000 and 10,000 | 20 % less error in both, at rest and moving: it goes in | open |
| U4 | How fine must light of particles be gathered? | too coarse shows blocks | 10,000 embers of 6 m reach over 20 by 20 m, CPU | size of the leaf | `[M]` 0.5 m: 1.8 of 255, 21,064 rows. 1 m: 8.1. 2 m: 24. So 0.5 m near, coarser with distance |
| U5 | Is one lit share for a cell of 2 m good enough where no page is? | forward surfaces and particles have only this | M4, `Concert` and `LampCity`, against rays | over 3 of 255: 1 m first cells near the eye | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | this | shadow pages | "faces of these lamps, at this many texels a metre", and a small map of 32 by 32 a face for up to 1,024 lamps | asks: this. Maps: they | each frame, by count | a lamp keeps its last page, then the cell's lit share |
| join | shadow pages | this | boxes in which something moved | they | same frame | shares there are asked again |
| join | this | live light, path light | one function `PickLamp` (new): lamp, chance, and the chance for a ray that hit it by luck | this | in the shader | walks the tree |
| join | path light | this | what a ray meets | they | in the shader | no rays: maps |
| join | this | path light | lamp light, apart from colour, with its count of picks | filter: they | each traced frame | uncleaned |
| map | look and light | this | `Lumens` and `Temperature` become colour and `Brightness` before a row is made | they | on write | plain `Brightness` |
| join | frame budget | this | which lever stands where | they | each frame | the author's level |
| map | mesh and material | this | glow patches: at most 64 triangles, mean colour with its texture (`SurfaceMeans`), normal, spread, area | this, one time a mesh | on load or change | no patch, counted; rays that hit it see it |
| link | list entry | row | 22 bits. A freed row has power 0, and is used again only once no changed cell waits | this | - | stale name: dark, never a wrong lamp |

`LampBatch` follows `InstanceGroup` (`scene/meshes/InstanceGroup.hpp:100`): one buffer, copied to clients and saved. Not touched: physics, sound.

## Model

**Rule:** a list may be late, merged or short, but it names every watt that reaches its cell; so a budget makes light softer or more even, never absent.

```text
lamps, batches, glow patches, flashes --changed rows--> table --refit--> tree --cut--> lists of 64 for each cell
particles that glow --gathered on the card--> octree of 0.5 m leaves ----------------/        |
          drawn: add up the whole list      traced: pick 1 from the list, send 1 ray      fog, water, second hits: same list
```

**Table and tree.** Lamps lie along a space filling curve in a tree of pairs. A node is a row like a lamp: power, middle, spread, mean range, cone. A moved lamp
refits its line of parents. A new lamp goes into a spare leaf, a removed one leaves a dark leaf, so nobody else moves. A worker sorts again when the tree
costs 20 % more to read than when it was made, and both are kept until the last cell has moved over (28 frames at 4,096 a frame).

**Cells.** 7 levels of 32 x 16 x 32 cells round the eye, first cells 2 m: 114,688 cells of 256 bytes and 8 more of counts, 30.3 MB, the last level 4,096 m
across. An entry is 22 bits of name, 6 bits of lit share, 4 bits of fade. Cells lie still in the world: a still eye builds none, one that runs builds a rim.
At most 4,096 are built a frame, nearest first. A late list names rows, not copies, so a moving lamp shines from where it is, and light is 0 at `Range`, so a late edge is dark. Up to 64 rows need no cells: one list.

**Nothing pops.**

| when | what is seen |
|---|---|
| more than 64 count in a cell | neighbours merge into one lamp of their power and size. Near the limit parent and children both stand in the list and share by fade |
| the eye leaves a level | both levels are read over the outer eighth, and mixed |
| a lamp loses its page | its edge goes soft over 16 frames, toward the cell's share. It stays as bright |
| a far city | windows and lamps merge up to one row a block. The glowing surface itself is still drawn |

**Page or ray.** The card adds up, for each row, the light it gives to seen tiles. The answer is read two or three frames late.

| device | sharp shadow | the rest |
|---|---|---|
| no rays | the 32 strongest ask for pages. A lamp with over 1/12 of a pixel's light is tested; the test fades out at 1/24, so 23 are the most | lit share of the cell, from the small maps of 1,024 lamps |
| rays | the 8 strongest get pages, as pages have no noise | one ray to the picked lamp |
| past 1,024 near lamps without rays | - | the rest shine without shadow. Counted |

To take a page, a lamp must be 1.25 times as strong as the weakest that has one. In the city 8 lamps hold 94 % of the light at a point; in the hall
of 10,000 no single edge can be seen `[M]`. Lamps with `Shadows` off ask for nothing.

**Glowing things.** A patch is picked by the light it sends to the point, with its texture's mean, near by one of 4 by 4 colours. A ray that hits a
patch by chance is weighed against the pick, by the chance the list gives. Every patch has a row or a parent, so none is all or nothing (K8).

**Shapes.** Ball (today), tube, panel, and panel with a picture. A profile of a real lamp comes from an [IES file](https://webstore.ansi.org/preview-pages/IESNA/preview_ANSI%2BIESNA%2BLM-63-02.pdf), 32 by 32
half floats, 2 KB; 256 of them are 0.5 MB in the lamp buffer, not a texture (K12). Falloff and `Range` stay for lamps that exist. Panels take true
area light times the same window, so `Lumens` holds near them too.

**Fog.** A grid of 80 x 45 x 64 along the view holds lamp light: 230,400 cells of 8 bytes, two frames, 3.7 MB. It tests the 4 strongest rows of a cell for shadow. Particles
read one place of it instead of looping. Shafts that swing trail by at most 4 frames.

| rival | why it loses |
|---|---|
| choose a level by chance in drawn frames | noise with nothing to clean it |
| lists in slices of the view | made again when the eye moves, none behind it, one set a mirror. City 10,000: 1.27 against 0.67 of 255 `[M]` |
| walk the tree for each pixel | noise 1.88 against 0.67 `[M]`, no use without rays. Kept for places outside the cells |
| raise 16 to 64 | up to 384 maps a frame (K5), still the nearest |

### What an author touches

| thing | values |
|---|---|
| `Light.Shape` (new) | `Ball`, `Tube`, `Panel`, and `Cone` for old `SurfaceLight`; `Light.Size` (new) 0 to 100 m; `Light.Profile` (new) an asset |
| `Light.Importance` (new) | 0 to 16, 1 by default. Who gets pages and picks, never how bright. Junk is refused |
| `LampBatch` (new) | up to 65,536 lamps of one kind without an instance each |
| `BasePart.CastLight` (new) | on by default with D2, off for screens that only glow |
| `ParticleEmitter.LightReach` (new) | 0 to 60 m. 0 is none, the default |

```luau
local heads = Instance.new("LampBatch") -- (new)
heads.Shape, heads.Range, heads.Shadows = Enum.LightShape.Ball, 40, true -- LightShape (new)
heads.Parent = workspace
local rows = buffer.create(72 * 48)
-- once a frame: place, direction, colour and cone of each head
heads:SetRows(rows) -- (new), all rows in one call, false when refused
```

**Steps.** Two graph nodes, each a document to copy: `lamp-rows` (new), a compute shader that writes rows into a range of its own, and `lamp-importance` (new), the weight of a row at a point. **Record:** `render.lamps` (new) in the family
`render`, one a view, with the counters below. No new family.
**Studio:** two view modes, lamps for each pixel and lit share of the selected lamp, and a hint when over 64 overlap. **Escape menu:** "Lamp
shadows: few, more, all". It never removes a lamp.

### Levers (E6)

| lever | steps | cost | error |
|---|---|---|---|
| length of lists | 64, 48, 32 | 1, 0.75, 0.5 of the adding up | city 10,000: 0.67, 2.5, 11 of 255. Hall: 4.6, 6.3, 9.7 `[M]`. Never below 32 |
| rays for lamps, a pixel | 2, 1, 1/4 | 2, 1, 0.25 | noise before cleaning 0.7, 1, 2 |
| lamps with pages | 32, 16, 8, 0 | that plan's | soft edges; measured in M4 |
| sharp test from | 1/24, 1/12, 1/6 of the light | up to 23, 11, 5 tests | measured in M4 |
| fog grid | whole, half each way | 1, 1/8 | measured in M9 |

## Placement

| data | lives | who marks change | crosses, bytes a frame |
|---|---|---|---|
| rows | world to card | the writer: property, `SetRows`, material, flash | 48 a changed row |
| tree | worker, card refits | adding, removing, 20 % rule | 48 a node, only when sorted |
| cells and lit shares | card | eye's rim, reach of changed rows, moved boxes | 0 |
| light of particles | card: 65,536 rows, 3.1 MB | each step of the particles | 0 |
| the 64 strongest rows | card to host | each frame | 512 back |
| lamps seen by tiles | card: 57,600 tiles x 16 names, two frames, 7.4 MB | each traced frame | 0 |

Order: view workers gather changed rows; the card refits, cuts at most 4,096 cells, asks 65,536 lit shares, then adds up or picks. One background worker
sorts. No stage waits for another processor: a frame uses the tree, pages and strongest rows that it has.

A second world seen through a doorway has its own table and 3 levels of cells, 13.0 MB, at most 4 such worlds; the next use the one-list form of 64.

## Instruments

Counters, always on, at the row upload, the cut, the page request and the pick: `lamps.rows`, `lamps.sent`, `lamps.cells`, `lamps.full`, `lamps.pages`, `lamps.rays`,
`lamps.unshadowed` (all new). Spans: `lamp-cut`, `lamp-light`, `lamp-pick` (new). In the bench only: `lamps.step` (new), the largest change of a pixel
between two frames, of 255. The bench prints them; times come from the profiler that exists.

## Places (E5)

| place | what happens |
|---|---|
| plants, impostors | list of their cell, 6 bit share; one list for a plant, not for each leaf |
| smooth ground | like any surface; in mirrors and doorways for the first time (K10) |
| water | list for glints and depth, no sampler needed |
| fog, clouds | fog grid. Clouds: the list at their place, 8 strongest |
| fur, shells | list read once, at the root |
| skinned things | as others. Glow patches move with their middle bone |
| glass | forward list, lit share. Coloured shadows: rays only |
| mirrors | same cells: they lie in the world, not the view |
| doorways, wormholes, other worlds | the far world's own table; K11 between processes. [Light through things](light-through-things.md) carries lamps through, from these rows |
| planets | cells follow the eye. A float at 100 km is 8 mm fine, enough for lamps |
| parallel rays | cells lie round the middle of the picture on the ground |
| browser, Metal | 2 storage buffers, no storage texture, no rays: whole lists, small maps. Browser: 48 entries |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `LightUniforms` of 16 and 8 loops (K4) | replace | search finds one falloff function | M2 |
| `ChooseLights`, `LightReceivers`, `ReceiverIndex` (K2) | delete, with D1. Callers: render, `mono.studio/src/Editor.cpp:3995`, their tests | search finds none | M4 |
| maps of 2048 each frame, atlas of 256 (K5) | delete | `render.shadow` counts 0 maps in a still view | M4 |
| `MOST_LIGHTS`, `MOST_EMITTERS`, search by power (K7, K8) | replace | search | M5, M6 |
| `LampGlow`, `LampGlowGpu` (K3) | delete | search | M9 |
| `MAX_EFFECT_FLASHES` | keep the events, raise to 1,024 rows | effects test | M8 |

## Slices

M4 needs shadow pages. M5 comes after live light.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| M1 | The scene first: `LampCity` in `Lighting`, from `StormKit`'s town, `LampField` and `Concert`'s heads, 100 to 10,000 lamps. The reference reads all rows (K7). A worker makes lists, one bench pass adds them up, no shadows | P1: under 1.5 of 255 from all lamps added up at 10,000, and today's 16 fail the same test. P2: the reference at 1,000 differs from one with 16 by over 5 | `just bench demo.lighting.lampcity-10000` (new) | 3 ms for the pass | over 3 of 255: change the merged lamp before all else |
| M2 | One reader of lists in all 8 shaders. The list is filled with today's 16 | P3: the views of E1 equal to the byte with before. P4: no `MAX_LIGHTS` left | `just render-check`, `just shader-check` | 0.1 ms more than today | any byte differs and nobody can say why |
| M3 | Table, tree, cells on the card, behind a switch. Smooth ground in mirrors | P5: still view sends 0 bytes and builds 0 cells. P6: a flight at 30 m/s changes no pixel by over 1 of 255 a frame beyond the same flight with all lamps added up. P7: 1,000 swinging heads, 48 KB a frame | `just bench demo.lighting.lampcity-1000` (new) | 1.5 ms at 1,000, 2 at 10,000 | U2 fails twice: moving lamps apart |
| M4 | Lit shares, pages, small maps. D1 | P8: a lamp behind a wall adds under 1 of 255. P9: still view draws 0 maps. P10: walking past 200 torches, no step over 2 of 255 a frame. P11: error in all E1 views no higher than today | `just bench demo.lighting.lampcity-1000`, `just render-check` | 0.5 ms for shares | U5 over 3 of 255 with 1 m cells |
| M5 | Rays pick from lists, tiles remember seen lamps. Then the trial of reuse, U3 | P12: 1,000 and 10,000 lamps within 10 % of the same time. P13: a quarter of the squared error of today's pick (K7, given all rows) in `LampField` at one ray. U3 written down either way | `just bench suite.engine.render.bench.raylighting` | 1.5 ms, no cleaning | reuse under 20 % better: its code leaves |
| M6 | Glow patches, drawn and traced. D2 | P14: `NeonHall` drawn is nearer to the reference than before. P15: at 64 frames, under 1 in 10,000 pixels over 4 times the reference. P16: 100,000 windows, none dropped | `just bench demo.lighting.neonhall` | 0.3 ms | error up in one E1 view |
| M7 | `LampBatch`, shapes, profiles, both steps, record, Studio views. `Concert` with 112 real lamps | P17: 65,536 rows by one call under 1 ms on the CPU. P18: a panel of 2 by 1 m within 3 of 255 of the reference at 0.5 m. P19: a copied `lamp-importance` gives equal bytes | `just test`, `just hooks-check`, `just bench demo.concert.lamps` (new) | 0.3 ms for 72 heads over plain | a shape needs a 17th sampler |
| M8 | Light of particles | P20: 100,000 embers light a floor within 3 of 255 of each one added up. P21: an ember that crosses leaves steps under 1 of 255. P22: emitters that do not ask cost 0 dispatches | `just bench demo.particles.embers` (new) | 0.5 ms | more than 65,536 leaves in `Orrery`: 1 m leaves |
| M9 | Fog grid | P23: `Concert` shafts within 4 of 255 of rays. P24: particle shader has no loop over lamps | `just bench demo.concert.lamps` | 0.6 ms | trails over 4 frames |
| M10 | Three rounds of optimisation; levers filled in; browser; docs, skill, this plan | P25: the first table holds. P26: 100 lamps play in the page at 48 entries | `just bench @light`, `just browser-check Lighting` | first table | a round gains under 3 % |

**The walk.** Open `LampCity` in Studio, drag the count from 100 to 10,000, view lamps for each pixel, fly from roof to street, stand behind a wall, turn each
lever, set `Range` to 0 (off) and to a word (refused). Nothing pops, and the frame time stands still.

## Not doing

- What the owners in Joins do: cleaning, rays in hardware, kept maps, bounced light, exposure.
- More than 262,144 rows.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| reuse of picks between pixels, 2026-12-29 | 11 lamps in `IceThrone`, at most 1 of 10 ms to win `[M]` | picking was not the cost | `LampCity` at 1,000 and 10,000 stands (U3) |
| lists of 16 merged rows | 60 of 255 in the city `[M]` | too few | no |
