# Foliage look plan

**Status: proposed.** Branch: new, on top of what is built. Checked against `96bf315fd` on 2026-12-31. Nothing here is built.
Keeps rules V1 to V10 and the table of owners of [the video features](../video-features.md).

Tags: `[M]` measured, `[W]` from a page or video. The table Known was read in our code.

## Goal

An author gives plants one style, painted or real, and sees it the same in near leaves, far woods, ground and rays.
Plants leave where something is built and come back when it goes. Whoever passes through a crown moves it, and sound hears it.

Real uses: a painted meadow; a base builder with thousands of houses on grass; a glider among real spruces.
From "Better foliage than 99 %" `[W]`: clump normals, a ramp over a field, faded cards, bluish shade, grass cut under houses.
From "Mountain forest" (07:10 to 09:40, 16:00) `[W]`: wrapped light, no sheen, branches that keep length, flight through crowns.

**Three sizes**, plants in one field of view. All limits are **targets**, on the machine of V2. The first
row is a mixed wood of 42 kinds seen from inside, the worst we know. The others are added cost.

| | 1,000 | 100,000 | 1,000,000 | past it |
|---|---|---|---|---|
| all plant passes and the sun's maps, GPU | 0.5 ms | 4 ms | 5 ms, held by the budget of P1 | coarser levels, then furthest batches left out, counted |
| a style, GPU | 0.03 ms | 0.10 ms | 0.25 ms | 63 styles a world, the next draws as `Natural` |
| 131,072 boxes, GPU | 0.02 ms | 0.05 ms | 0.20 ms | more boxes are refused, counted |
| contacts of 64 movers, CPU | 0.05 ms | 0.05 ms | 0.10 ms | 256 rows a frame, the nearest merged, counted |
| memory added | 1 MB | 18 MB with 42 kinds | 25 MB: 15.5 clump words of 42 kinds, 8 boxes, 1.4 for 8 styles | |

Today at 100,000 trees, 1080p, `dev` with the renderer optimised ([impostors](../../engine/IMPOSTORS.md)): one kind takes 0.73 ms
in the plant pass and 1.5 ms in all passes. 42 kinds take 3.11 and 3.89 ms from above, and 4.17 ms in the plant pass from inside.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does everything built push plants away by itself? | no. A `PlantBlocker` (new) in a part, model or folder, or one for a whole tag, says so | every world with parts in its grass changes |
| D2 | a house over a tree: does the tree go too, with its trunk? | yes, and it stands again when the house goes. `Trees` off spares it | a trunk stands in the living room |
| D3 | do existing worlds change? | no, except how far things lean in wind (W1): short plants stretch today and will not. Else `Natural` is today's picture to the pixel | all plant demos are judged again |
| D4 | may a style bring light code of its own? | no: 13 numbers, a ramp and a field that are graphs. Four shaders and rays must agree on light | near and far drift apart |

Assumed, say if wrong: contacts and local gusts are picture and sound only. Plants leave and return
leaf by leaf in half a second. Bullets touch plants only if a script hands them in.

## Known

Files are in `mono.engine`: shaders in `resources/shaders`, `Foliage*` in `render` but for `FoliageField.hpp` in `scene`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | plants, species | `FoliageField.hpp:59`, `FoliageField.hpp:181`, `FoliageDevice.hpp:59` | 32 byte rows, 4 levels, wind, `Translucency`, `CrownShade` | species name a style |
| K2 | device cull | `foliage-cull.comp:63`, `FoliageDevice.cpp:285` | level, fade, impostor for camera, sun maps, mirrors. 4 of 8 read buffers used | asks the blockers |
| K3 | leaf in the G-buffer | `foliage-surface.glsl:15` | near and far write the same planes, `emissive` as 0 | its alpha says style and way out |
| K4 | who reads that alpha | `deferred-lighting.glsl:119` skips leaves, `water-surface-main.glsl:346` takes the largest of 4 | a **negative** number changes neither | nothing |
| K5 | light of a leaf | `deferred-lighting.glsl:217`, `plant-picture.glsl:14` (mirrors, doorways) | clamped cosine, `LeavesMirror`, light through | wrap, sheen, shade colour |
| K6 | a crown shades itself | `crown-shade.glsl:11`, `impostor-crown.glsl:17` | `CrownSpan`, metres to leave the ball of leaves | also moves the look-up in the sun's map |
| K8 | crowns | `foliage-paint.glsl:24`, `GrowBranched.cpp:834` | an imported mesh is all leaf, all open, with the normals of its file. Grown ones point out of the **whole** crown | a crown pass |
| K9 | vertex channels | `mono.engine/assets/include/engine/assets/Mesh.hpp:159` | 4 free ones of 16 bytes, plants use 0 and 1. **Not stored in a mesh file**. A table of words with a mask a mesh (`editable-attributes.glsl:20`) | one word a vertex beside them. 2 is for `plant-graph`, 3 stays free |
| K10 | impostors | `ImpostorLedger.hpp:31`, `impostor-bake.frag:15` | 80 atlases: colour, normal, depth, openness, share of leaf. A place is a mesh and its look | styles that differ in what is baked take a place each |
| K11 | wind | `wind-sway.glsl:19` | travelling gusts, one wind a view | lengths, local gusts |
| K12 | pushing | `FoliageView.hpp:68`, `Trample.hpp:47` | 16 bodies a view bend plants, 32 press, only in a world with trails | movers without a trail |
| K13 | clearing | `mono.engine/vegetation/include/engine/vegetation/Layer.hpp:116`, `LayerStream.cpp:280` | 1,024 balls a layer. Batches are made again, not grown. Only `Restore` gives back, all of a layer at once. Vegetation layers only | stays, for harvest |
| K14 | fades | `foliage-fade.glsl:20`, `foliage-common.glsl:54` | leaves of a mesh and clumps of an impostor go one by one, the new level is whole before the old one goes | also for what leaves and comes |
| K15 | plants in rays | `RayPlants.cpp:527` | haze boxes in the mean colour of 256 plants | asks the style on the CPU |

`FoliageLook` is taken (`FoliageDevice.hpp:174`), so the class here is `FoliageStyle` (new).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does a stem keep its length? | the shader says so | K11, `WindStrength` 0.35, peak gust | under 1 %: leave it | **No** `[M]`: 1 m tall is 4, 25 and 70 % longer at 10, 20 and 30 m/s. At 8 m under 1 % |
| U2 | what does fading cards on edge cost in cover? | thin crowns | 400,000 cards that lie any way | the largest angle | `[M]` 1.0 % at 10 degrees, 2.2 at 15, 8.3 at 30: sine squared over 3 |
| U3 | can clumps be found without the author? | any imported mesh | density in 32³ cells, up to 200,000 cards climb to a peak | slow or wrong: ask for a mark | `[M]` 1 to 2.2 ms. 12 of 12 clear clumps found, 29 to 40 of 40 that touch |
| U4 | is a list of boxes cheap to ask? | thousands of houses | 4,096 houses of 30 boxes, a million plants, one core | cells of 4 or 8 m: 4 | `[M]` 0.2 tests a plant over 4 km, 2.7 where they fill 1 km: 26 and 97 ms on one core |
| U5 | does the way out of the crown hold for the sun's map? | `OwnShade` (new) | L4 on `mono.engine/render/tests/CrownsGpu.cpp` | over 3 % dark by themselves: keep 1 | open |
| U6 | do grown plants stretch along a branch? | flexible trees | limbs of 1,000 grown plants at 30 m/s | over 2 %: the joint in channel 2 | open |
| U7 | has the collector a crown ball without a wait? | contacts | count misses in `CollectFoliage` | over 2 frames: the ball round the mesh's box | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| link | species, `VegetationLayer`, `TerrainLayer` | style | `Style`, a name | the style | on change | `Natural` |
| map | image graph | ramp, field | two pictures, 64 by 16 and at most 256 by 256 at 2 bytes a texel | `imagegraph` | when the graph changes | last good one |
| join | style | atlas | normals and faded cards | `ImpostorSubject::Look` | on change, once it rests | old atlas |
| join | `plant-graph` | this | channels 0, 1, later 2 | `plant-graph` | at bake | K8, U6 |
| join | blockers | `placement-graph` | rows stay under a box. Its `colliders` and `GetRows` ask `IsBlocked` (new) | this plan owns the boxes | in the tick | the row counts as standing |
| join | blockers | trunks, `GetPlantsNear`, `Harvest`, shade | `IsBlocked` beside each `IsCleared`; sun maps, crown map and rays ask the same | `vegetation`, `render` | in the tick | trunk stays |
| join | placement, `plant-graph`, layers | leaving batches | `SwapBatches` (new): old and new batches | `scene` | on rewrite | they change at once, as today |
| join | movers, local gusts | contacts | `FoliageContacts` (new) in `scene` | this plan | once a world frame | no sound, no leaves |
| join | contacts | `sound-fields`, effects, scripts | rows past a cursor, as `TakeVegetationEvents` | the reader | after the frame | counted as lost |

`TerrainPad` shapes ground, `Clear` is a harvest until `Restore`, a blocker holds while it stands: all three stay, and **any**
hides a plant. Not touched: physics, water, trails.

## Model

**Rule: a style is numbers and pictures that one function reads, and nothing about a plant is worked out twice in two ways.**

```text
image graph --> ramp, field ---.
FoliageStyle --> one row -------+--> foliage-style.glsl (new): colour, normal, light
                                |      near mesh | impostor | mirror | ground layer, turf | haze (C++ twin)
parts, tags --> boxes in cells -+--> cull: is my stem in a box?  = IsBlocked on the CPU for trunks
movers, gusts --> local winds ----> WindSway, and rows of FoliageContacts
```

### A style

`FoliageStyle` is an instance, saved and sent as recipes are (`mono.engine/script/src/VegetationService.cpp:180`). The shipped
ones are documents of the same fields.

| property | range | `Natural` | `Painted` (first guess) | does |
|---|---|---|---|---|
| `Ramp`, `RampMix` (new) | picture, 0 to 1 | none, 0 | shipped graph, 1 | colour by field across and depth in the clump up. At 1 the mesh gives only its brightness |
| `Field`, `FieldSize` (new) | picture, 4 to 4,096 m | none, 120 | noise, 90 | asked at the plant's root, in metres from the world's zero |
| `GustTint` (new) | 0 to 1 | 0 | 0.25 | the gust that bends a plant lightens it |
| `Wrap` | 0 to 1 | 0 | 0.5 | light past the edge of shade: (cos + w) / (1 + w)², which adds no light `[W]` [1] |
| `ShadeColor` (new), `ShadeLight` (new) | colour, 0 to 1 | white, 0 | (190, 215, 255), 0.35 | sky light added where the sun does not reach |
| `Sheen` | 0 to 1 | 1 | 0 | share of `LeavesMirror` kept |
| `OwnShade` | 0 to 1 | 1 | 0 | at 0 the sun's map is asked `CrownSpan` metres nearer the sun, outside the crown |
| `Round`, `Rough` | 0 to 1 | 0, 0 | 0.9, 0.25 | normals away from the clump's middle, then uneven by noise |
| `Upright` | 0 to 1 | 0 | 1 for ground cover | normals along the plant's up |
| `ClumpShade` (new) | 0 to 1 | 0 | 0.5 | dark within a clump |
| `EdgeFade` | 0 to 30 degrees | 0 | 15 | a card closer to edge-on wears away to its middle |

- **The row** is 64 bytes at the end of the species row (112 today), so no stage binds another storage buffer: `foliage.vert`
  has 6 of 8, and `plant-graph` wants the other two. Ramp and field are samplers.
- **Far pictures.** `Round`, `Rough`, `Upright`, `ClumpShade` and `EdgeFade` are baked: a mesh in two styles that differ there
  takes two of the 80 places, and 42 kinds in two such styles want 84. Past 80 the meshes that save least stay meshes, as today
  (`ImpostorLedger.cpp:314`), counted. Styles that differ in colour or light share a place.
- **Light.** K3 writes `-(32 * style + way)` into the alpha it wrote 0 to: 6 bits of style and
  5 of the way out, whole numbers that a 16 bit float holds. `Natural` writes the old 0.
- **Edge fade** raises the alpha cut with the angle, so a card shrinks. All cards lower theirs by the cover of U2. The
  atlas is baked through the same code from the eye of each view. Shadow maps do not fade.
- **Crown pass** on a worker: leaf triangles by alpha or tissue, clumps as in U3, then one word a vertex: 11 and 11 bits of
  normal folded on an octahedron, 10 of depth. 42 kinds take 15.5 MB, and as a channel would 62. It runs only for a style with
  `Round` or `ClumpShade`. Wood keeps its normals.

### Nothing grows under me

A `PlantBlocker` acts for the parts of its parent, or of all things with its `Tag`. `Margin` is 0 to 4 m (0.1), `Shape` is
`Parts` or `Bounds`, one box for a whole model, `Trees` (over 3 m) and `GroundCover` choose what goes.

**A plant goes when the first 4 metres of its stem would pass through a box.** So a floor on the ground clears all, a cellar
or a bridge 5 m up nothing, an awning at 2.5 m only trees, and a tree house keeps its tree.

- Boxes are 48 byte rows, filed by 4 m cells of the world (U4) in `RunSpace`. A change sends its rows and cells.
- A box carries when it was set or let go, and the row of one let go stays for half a second. A box that moves leaves such a row
  behind and keeps its own start, so what it newly covers is gone at once, inside it.
- `IsBlocked` is the same test on the CPU, in the tick. Within 1 mm of an edge they may differ.
- At most 131,072 boxes, the next is refused. At most 1,024 move in a tick, the next waits. Both counted, said once.

### How a plant leaves and comes

One way and one time, for blockers, placement rules, water and size steps: **leaf by leaf, in half a second**, by the fade that
levels have (K14). What comes is whole after the first half, what goes starts then.

- **Rows that change:** `SwapBatches` keeps the old batch beside the new one for half a second. A plant in both shows
  the same leaves in the same places, and one that changed shape crosses over as levels do.
- **What a row carries:** a batch its start in seconds, negative when it leaves, in `Position.w`, which is 0 today
  (`FoliageDevice.cpp:1118`). A box the same, a plant nothing. The cull writes the share, 7 bits, above the 23 bits of the
  plant's number, so a level's fade runs on beside it.
- **Cost:** the new batch is sent as today, the old one's row of 80 bytes at the start and the end. The changed batches are drawn
  twice and hold their old rows (32 MB for a million) for half a second. The sun's kept maps are drawn
  again meanwhile. The triangle budget counts both. Where the device has no room the old batch goes at once, counted.
- **What decides does not fade:** it changes in the tick.

### Wind and touch

- **Length.** What leans is turned about its root by the angle whose arc is the old lean, and a leaf's shake loses its part
  along the way from the stem.
- **Local gusts.** Up to 16 rows beside the wind of the view: place, radius, speed, start, length. `WindSource` (new) under a
  part or attachment gives one that lasts and blows outward, as downwash does. `VegetationService:Gust` (new) gives a
  blast, a mover its wake. A server's gusts reach clients as `TrampleCalls` do.
- **Contacts.** Movers are characters, awake parts within 60 m of a viewer (64, up from 32, with or without a trail), and the
  strips a script hands to `TouchPlants` (new), at most 1,024 a frame. Batches near one get a grid of 8 m cells.
  Leaf area is twice the density of a crown's ball times the volume swept in it.

One row, 48 bytes: `Position` and `Velocity` (3 floats each), `Leaf` in m² brushed, `Size` of the crown in m, species,
plant key, mover index, `Kind` (`Enter`, `Brush`, `Leave`, `Land`, `Gust`) and how many rows it stands for. In a merged row `Leaf` is the sum of them. A ring of 2,048,
the oldest overwritten and counted. Species is a place in `FoliageContacts.Species`, a list of names
beside the ring that only grows, so a reader finds its profile by name. At most 256 rows are written a frame.
It is a resource and no [hook](engine-hooks.md), because sound acts on it.

```lua
local vegetation = game:GetService("VegetationService")
local style = vegetation:CopyStyle("Painted", "Autumn") -- (new)
style.Ramp = "autumn.imagegraph#ramp"
workspace.Meadow.Style = "Autumn"

local built = Instance.new("PlantBlocker") -- one for every house
built.Tag = "Built"
built.Parent = workspace

vegetation:Gust(blast, 18, 40) -- metres, metres a second
vegetation:TouchPlants(strips) -- a buffer: from, to, radius, seconds. 32 bytes each
vegetation.PlantsTouched:Connect(function(rows: buffer, count: number, species: { string }) end) -- once a frame
```

Studio: the Foliage and Vegetation panels list styles and show the picked plant as mesh beside impostor. Viewport Diagnostics
gets Plant Blockers, Plant Contacts and Plant Overdraw.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| style rows, ramps, fields | device: 64 B a species, 4 KB and at most 171 KB a style | writer of the property or graph | still 0, else that style | shown |
| boxes and cells | CPU, and a copy on the device | the write of a part, tag or blocker | still 0; a house of 30 boxes about 4 KB | **decides** trunks and queries on the CPU |
| local gusts | uniform, 16 rows of 48 B | mover, source, script | 768 while one lives, else 0 | shown |
| contacts | CPU | collector | 0 | shown, heard |

Graphs draw on the device, or on a worker without one. The crown pass runs on workers, one mesh each. Boxes run on the world's
thread in the tick, trunks at their due tick as today, contacts in `CollectFoliage`. A server holds
boxes and trunks only. State hashes are equal at 1, 3 and all workers.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.foliage.style_bytes` (new), `render.foliage.blocker_bytes` (new) | the uploads of `FoliageDevice::Prepare` | bytes | V3: 0 in a still view |
| `render.foliage.triangles_most` (new), `render.foliage.batches_left` (new), `render.foliage.batches_leaving` (new) | the walk that sizes buckets | count | P1, B0 |
| `foliage.blocked_boxes` (new), `foliage.boxes_refused` (new) | the box table | count | limits |
| `foliage.contacts` (new), `foliage.contacts_lost` (new) and a span of that name | the collector | count, ms | C1 |

The report is `just bench suite.engine.render.bench.foliagelook` (new): the three sizes and a full device
(8 fields of 1,048,576), `Natural` and `Painted`, 0 and 131,072 boxes, by turns.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| lean of `WindSway` | replace. `Blow` for parts calls it too (`engine-vertex.glsl:109`), so parts keep length as well | U1 under 1 % | W1 |
| things press only where a trail is | delete | trail tests pass | C1 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | row, leaf alpha, `Wrap`, `Sheen`, shade colour; the bench and its counters | `Natural` differs in 0 pixels. `Painted` mesh and impostor within 0.05 in mean colour, sun on 3 sides, in a mirror too | `just render-check "[foliage]"` | 0.10 ms at 100,000 | a capture or decal needs that alpha |
| L2 | ramp, field, gust tint, on ground, turf, haze and `GetGroundColor` | meadow and ground within 0.04 where plants end; haze and raster means within 0.05; 0 bytes when still | `just render-check "[foliage]"` | 171 KB a style | pictures in the vertex stage cost over 0.1 ms |
| L3 | crown pass, `Round`, `Rough`, `Upright`, `ClumpShade`, `EdgeFade`, baked too | an imported cross-card tree: 12 of 12 clumps, cover within 3 % at 0, 15 and 30 degrees, atlas accepted | `just render-check "[impostor]"` | 3 ms a mesh on a worker | a third of 20 real trees finds bad clumps: a mark in the mesh |
| L4 | `OwnShade` | at 0 under 3 % of lit leaves are dark by their own crown, the ground's shade 0 pixels off | `just render-check "[crowns]"` | 0.05 ms | U5 fails: keep 1 |
| B0 | leaving and coming | swapping a batch for its own copy differs in 0 pixels in 40 frames; a tree taken out goes over 12 frames or more at 60 a second, as mesh, impostor and shade; 80 bytes a batch at start and end | `just render-check "[foliage]"` | 0.05 ms in the cull at a million | over it: beyond 40 m they change at once |
| B1 | boxes, tag, cull, crown map, sun maps, rays | 4,096 houses, 122,880 boxes: 0 stems in them; one house moved sends under 16 KB and the plants are back in 0.5 s; still sends 0 | `just render-check "[foliage]"` | 0.20 ms at a million | over 0.4 ms: a mark a batch first |
| B2 | trunks and queries, on a server too | trunk gone in the tick after the write, back when it goes; `GetPlantsNear` and placement's `GetRows` agree; hash equal at 1, 3 and all workers | `just test` | 0.1 ms a tick for 30 changed boxes | chunks near a change cost over 1 ms: a fixed count of chunks a tick |
| W1 | lengths | stems of 0.5 to 20 m at 30 m/s within 1 %, a gust travels as before, no jump at the impostor | `just render-check "[foliage]"` | 0 | U6: then channel 2 with `plant-graph` |
| W2 | local gusts and `WindSource` | a blast bends grass and trees outwards at 10 m, nothing at 2 radii; 0 cost without one | `just render-check "[foliage]"` | 0.2 ms with 16 | over: 8 gusts |
| C1 | movers, grid, rows, reader and signal | a body through 100 crowns gives 100 `Enter` and 100 `Leave`; leaf area within 20 % of the mesh's; standing still gives 0 rows | `just test` | 0.10 ms | U7 |
| C2 | `TouchPlants`, `Land`, wakes in crowns | 1,000 strips a frame, rows past 256 a frame merged and counted, crowns move in the frame after | `just test` | 0.3 ms | over 0.6 ms: 256 strips |
| P1 | triangle budget: count, then `FoliageFrame::Detail` down with a gap of 20 % before it goes up, then furthest batches | the full device of the bench: over 32 million triangles with the budget off, or the test fails, and under with it on; levels do not flicker in 600 still frames | `just bench suite.engine.render.bench.foliagelook` (new) | 0.02 ms CPU | a level flickers: leave out batches only |
| P2 | three rounds: what the new overdraw view says, plants behind the depth pyramid that parts ask (`GeometryNodes.cpp:880`), nearest batches first | all plant passes under 0.5, 4 and 5 ms at the three sizes, `Natural` 0 pixels off the picture after W1 | `just bench suite.engine.render.bench.foliagelook` (new) | | a round gains under 5 % |

L1 is first: if near and far part there, the styles end. B, W, C and P1 stand alone. Each slice brings its panel, guide and
skill row.

The walk: copy `Painted`, walk from a leaf to 500 m away and see one colour. Drop ten tagged houses, move one, delete one. Fly
through the wood, set off a blast.

## Not doing

- Contacts that a server's rules read: `GetPlantsNear` answers that.
- `Wrap`, `Sheen` and shade colour in `PathTraced` and `reference-trace`, which take colour and normals only.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| a `Clear` ball for each house | 1,024 a layer | round, batches made again, and authored fields have none | |
| plants that sink or shrink as they leave | | impostors have one size, crowns slide through each other | |

## Sources

1. [Self Shadow](https://blog.selfshadow.com/page/10/) has one factor 1 + w; the integral over the sphere gives the second.
