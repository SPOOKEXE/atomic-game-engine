# Foliage look plan

**Status: proposed.** Branch: new, on top of what is built. Checked against `96bf315fd` on 2026-12-31. Nothing here is built.
It keeps rules V1 to V10 of [the video features](video-features.md).

Tags: `[C]` read in our code, `[M]` measured, `[W]` from a page or video, `[U]` asked for, `[G]` a guess with a probe.

## Goal

An author gives plants one style, painted or real, and sees it the same in the leaf before the eye, the wood on the horizon,
the ground between and the ray traced frame. Plants leave where something is built and come back when it goes. Whoever
passes through a crown moves it, and sound and effects hear of it.

Real uses: a painted meadow with soft round trees; a base builder with thousands of houses on grass; a glider or a helicopter
among real spruces.

| reference | we take | we leave | proof |
|---|---|---|---|
| "Better foliage than 99 %" `[W]` | normals up and out of clumps, a ramp over a field, gust tint, faded cards, bluish and inner shade, grass cut under houses | batches made again for each cut | one scene, `Natural` and `Painted` side by side |
| "Mountain forest" 07:10 to 09:40, 16:00 `[W]` | wrapped light, no sheen, branches that do not stretch, rough normals, flight through crowns | far trees that cast: built | a glider through 100 crowns, each heard of once |

**Three sizes**, plants in one field of view. All limits are **targets** until a slice measures them, on the machine of V2
(RTX 4090, 2560 by 1440, `release`). "Added" is over the same scene without this plan.

| | 1,000 | 100,000 | 1,000,000 | past it |
|---|---|---|---|---|
| all plant passes and the sun's maps, GPU | 0.3 ms | 1.5 ms | 4 ms | coarser levels, then the furthest batches left out, counted, one log line |
| a style, added, GPU | 0.03 ms | 0.10 ms | 0.25 ms | 63 styles a world, the next draws as `Natural` |
| blockers, added to the cull, GPU, 131,072 boxes | 0.02 ms | 0.05 ms | 0.20 ms | more boxes are refused, counted |
| contacts of 64 movers, CPU | 0.05 ms | 0.05 ms | 0.10 ms | 256 rows a tick, the nearest merged, counted |
| memory added | 1 MB | 6 MB | 12 MB with 8 styles, 8 MB of it the full table of boxes | |

One field holds a million, the device 8,388,608 (K1); there the triangle budget rules. Today 100,000 trees take 0.73 ms in the
plant pass, at 1080p in a `dev` build ([impostors](../engine/IMPOSTORS.md)).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | does everything built push plants away by itself? | no. A `PlantBlocker` (new) in a part, model or folder, or one for a whole tag, says so | every world that has parts in its grass today changes its picture |
| D2 | a house over a tree: does the tree go too, with its trunk? | yes, and it stands again when the house goes. `Trees` off spares it | a trunk stands in the living room until a script calls `Clear` |
| D3 | do existing worlds change? | no. `Natural` is today's picture to the pixel, `Painted` ships beside it, demos keep their look | all plant demos are judged again |
| D4 | may a style bring light code of its own? | no: 13 numbers, a ramp and a field that are graphs. Light has to be the same in four shaders and in rays | near and far drift apart, and each style compiles its own set of shaders |

Assumed, say if wrong: contacts and local gusts are picture and sound only, so a server does not know a glider brushed a
crown (it still knows trunks). A plant returns over 1.5 s, leaf by leaf. Bullets touch plants only if a script hands them in.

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
| K7 | grown trees | `GrowBranched.cpp:467`, `GrowBranched.cpp:834` | sky seen through leaves, normals out of the **whole** crown | nothing for `Natural` |
| K8 | imported trees | `foliage-paint.glsl:24` | without channels 0 and 1 all is leaf and open, normals of the file | a crown pass |
| K9 | vertex channels | `mono.engine/assets/include/engine/assets/Mesh.hpp:159` | 4 free ones of 16 bytes, plants use 0 and 1. **Not stored in a mesh file** | 3 is ours, 2 is for `plant-graph` |
| K10 | impostors | `ImpostorLedger.hpp:31`, `impostor-bake.frag:15` | 80 atlases: colour, normal, depth, openness, share of leaf | baked with the style's normals |
| K11 | wind | `wind-sway.glsl:19` | travelling gusts, one wind a view | lengths, local gusts |
| K12 | pushing | `FoliageView.hpp:68`, `Trample.hpp:47` | 16 bodies a view bend plants, 32 press trails, only in a world with trails | movers without a trail |
| K13 | clearing | `mono.engine/vegetation/include/engine/vegetation/Layer.hpp:116`, `LayerStream.cpp:280` | 1,024 balls a layer, for good, chunks grown again, vegetation layers only | stays, for harvest |
| K15 | plants in rays | `RayPlants.cpp:527` | haze boxes in the mean colour of 256 plants | asks the style on the CPU |
| K16 | depth pyramid | `GeometryNodes.cpp:880` | hides parts. Plants do not ask it | a candidate of P2 |
| K18 | counters | `RenderCounters.cpp:30` | plants sent and tested | triangles, styles, blockers |

`FoliageLook` is taken: it is how an eye looks at plants (`FoliageDevice.hpp:174`). So the class here is `FoliageStyle` (new).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does a stem keep its length? | the shader says so | K11 in 30 lines, `WindStrength` 0.35, peak gust | under 1 %: leave it | **No** `[M]`: 1 m tall is 4 % longer at 10 m/s, 25 % at 20, 70 % at 30. At 8 m under 1 % |
| U2 | what does fading cards on edge cost in cover? | thin crowns | 400,000 cards that lie any way | the largest angle | `[M]` 1.0 % at 10 degrees, 2.2 at 15, 8.3 at 30: sine squared over 3, so it can be given back |
| U3 | can clumps be found without the author? | any imported mesh | density in 32³ cells, 2,000 to 200,000 cards climb to a peak | slow or wrong: ask for a mark | `[M]` 1 to 2.2 ms on one core. 12 of 12 clear clumps found, 29 to 40 of 40 that touch |
| U4 | is a list of boxes cheap to ask? | thousands of houses | 4,096 houses of 30 boxes, a million plants, one core | cells of 4 or 8 m: 4 | `[M]` 0.2 tests a plant over 4 km, 2.7 where they fill 1 km: 26 and 97 ms on one core |
| U5 | does the way out of the crown hold for the sun's map? | tree shades ground but not itself | L4 on the crowns of `mono.engine/render/tests/CrownsGpu.cpp` | under 3 % of leaves dark by their own crown | open |
| U6 | do grown plants stretch along a branch? | flexible trees | longest and still length of each limb in 1,000 grown plants at 30 m/s | over 2 %: channel 2 carries the joint | open |
| U7 | has the collector a crown ball without a wait? | contacts run on the world's thread | ask by mesh content in `CollectFoliage`, count misses | misses last over 2 frames: the ball round the mesh's box | open |

The probes were small CPU programs, not kept, on a busy Ryzen 9 9900X.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| link | species, `VegetationLayer`, `TerrainLayer` | style | `Style`, a name, found as species are | the style | on change | `Natural` |
| map | image graph | ramp, field | two pictures, 64 by 16 and at most 256 by 256 at 2 bytes a texel | `imagegraph` | when the graph changes | last good one, white at first |
| join | style | near, far, ground, rays | one row and the same two pictures | `render` | on change | `Natural` |
| join | style | atlas | normals and faded cards are baked, colour is not | `ImpostorSubject::Look` | on change, once it rests | old atlas until the new one is done |
| map | mesh | channel 3 | clump normal and depth in the clump | crown pass | first use by a style that asks | file normals |
| join | `plant-graph` | this | channels 0, 1 and later 2, the joint of a branch | `plant-graph` | at bake | K8, U6 |
| join | blockers | `placement-graph` | a rule may read `PlantBlockers` (new) and make no row | this plan owns the boxes | on change | the cull hides the plant |
| join | parts, tags | blockers | boxes of parts that carry the mark | `scene` | in the tick of the write | nothing blocked |
| join | blockers | trunks, `GetPlantsNear`, `Harvest`, shade | `IsBlocked` (new) beside each `IsCleared`; sun maps, crown map and rays ask the same | `vegetation`, `render` | in the tick | trunk stays |
| join | movers, local gusts | contacts | `FoliageContacts` (new) in `scene` | this plan | once a world frame | no sound, no leaves |
| join | contacts | `sound-fields`, effects, scripts | copied rows, read past a cursor as `TakeVegetationEvents` does | the reader | after the frame | counted as lost |

`TerrainPad` shapes ground, `Clear` is a harvest for good, a blocker holds while it stands. A plant goes if **any** says so.
Not touched: physics, water, how trails are kept.

## Model

**Rule: a style is numbers and pictures that one function reads, and nothing about a plant is worked out twice in two ways.**
A new pass that shows plants calls that function or shows `Natural`.

```text
image graph --> ramp, field ---.
FoliageStyle --> one row -------+--> foliage-style.glsl (new): colour, normal, light
                                |      near mesh | impostor | mirror | ground layer, turf | haze (C++ twin)
parts, tags --> boxes in cells -+--> cull: is my stem in a box?  = IsBlocked on the CPU for trunks
movers, gusts --> local winds ----> WindSway, and rows of FoliageContacts
```

### A style

`FoliageStyle` is an instance with ordinary properties, saved and sent. The shipped ones are documents of the same fields.
A number out of range is brought into it, and one that is no number takes its default.

| property | range | `Natural` | `Painted` (first guess) | does |
|---|---|---|---|---|
| `Ramp`, `RampMix` (new) | picture, 0 to 1 | none, 0 | shipped graph, 1 | colour by field across and depth in the clump up. At 1 the mesh gives only its brightness |
| `Field`, `FieldSize` (new) | picture, 4 to 4,096 m | none, 120 | noise, 90 | asked at the plant's root, in metres from the world's zero |
| `GustTint` (new) | 0 to 1 | 0 | 0.25 | the gust that bends a plant lightens it |
| `Wrap` | 0 to 1 | 0 | 0.5 | light past the edge of shade, as (cos + w) / (1 + w)². By that factor no light is added `[W]` [1] |
| `ShadeColor` (new), `ShadeLight` (new) | colour, 0 to 1 | white, 0 | (190, 215, 255), 0.35 | sky light added where the sun does not reach |
| `Sheen` | 0 to 1 | 1 | 0 | share of `LeavesMirror` kept |
| `OwnShade` (new) | 0 to 1 | 1 | 0 | at 0 the sun's map is asked from outside the crown, `CrownSpan` metres nearer the sun |
| `Round`, `Rough` | 0 to 1 | 0, 0 | 0.9, 0.25 | normals away from the clump's middle, then uneven by a noise a third of a clump wide |
| `Upright` | 0 to 1 | 0 | 1 for ground cover | normals along the plant's up |
| `ClumpShade` (new) | 0 to 1 | 0 | 0.5 | dark within a clump |
| `EdgeFade` | 0 to 30 degrees | 0 | 15 | a card closer to edge-on wears away to its middle |

- **Light** needs the style at a lit pixel. K3 writes `-(32 * style + way)` into the alpha it wrote 0 to: 6 bits of style and
  5 of the way out, whole numbers that a 16 bit float holds. No new plane, and `Natural` writes the old 0.
- **Edge fade** raises the alpha cut with the angle, so a card shrinks and no pattern shows. All cards lower theirs by the
  cover of U2. The atlas is baked through the same code from the eye of each view. Shadow maps do not fade.
- **Crown pass** on a worker: leaf triangles by alpha or tissue, clumps as in U3, then channel 3. Wood keeps its normals. It
  runs only for a style with `Round` or `ClumpShade`.
- **Round planets** ask the field on three planes from the body's middle, blended by its up.

### Nothing grows under me

A `PlantBlocker` acts for the parts of its parent, or of all things with its `Tag`. `Margin` is 0 to 4 m (0.1), `Shape` is
`Parts` or `Bounds`, one box for a whole model, `Trees` and `GroundCover` choose what goes, `ReturnSeconds` (new) is 0 to 10 (1.5).

**A plant goes when the first 4 metres of its stem would pass through a box.** So a floor on the ground clears all, a cellar
and a bridge 5 m up clear nothing, an awning at 2.5 m spares grass and takes a tree, and a tree house keeps its tree.

- Boxes are 48 byte rows, filed by 4 m cells of the world (U4) in runs that stay where they are (`RunSpace`). A change sends
  its rows and cells. Nothing is grown again.
- A box let go keeps its row and the time until `ReturnSeconds` is over: the shader fades leaves in by the clock, 0 bytes.
- Trunks are decided on the CPU, in the tick, by the same rows and arithmetic. Within 1 mm of an edge the two may differ.
- At most 131,072 boxes, the next is refused. At most 1,024 move in a tick, the next waits. Both are counted, and said once.

### Wind and touch

- **Length.** What leans is turned about its root by the angle whose arc is the old lean, and a leaf's shake loses its part
  along the way from the stem. Crysis scales the bent point back to its length `[W]` [2].
- **Local gusts.** Up to 16 rows beside the wind of the view: place, radius, speed, start, length. `WindSource` (new) under a
  part or attachment gives one that lasts: `Outward` is downwash, `Along` a fan. `VegetationService:Gust` (new) gives a
  blast, a mover gives its wake. Plants take them through the sway they have. A server's gusts reach clients as `TrampleCalls`
  do. God of War has such wind motors too `[W]` [3].
- **Contacts.** Movers are characters, awake parts within 60 m of a viewer (64, up from 32, with or without a trail), and the
  strips a script hands to `TouchPlants` (new), at most 1,024 a frame. Batches near one get a grid of 8 m cells on first
  touch. A mover's strip through a crown ball gives leaf area = twice the ball's density times the volume swept.

One row, 48 bytes: `Position` and `Velocity` (3 floats each), `Leaf` in m² brushed, `Size` of the crown in m, species index,
plant key, mover index, `Kind` (`Enter`, `Brush`, `Leave`, `Land`, `Gust`) and how many rows it stands for. A ring of 2,048,
the oldest overwritten and counted. It is a resource and no engine hook, because sound acts on it and
[hooks](engine-hooks.md) only report.

```lua
local vegetation = game:GetService("VegetationService")
local style = vegetation:CopyStyle("Painted", "Autumn") -- a FoliageStyle to change (new)
style.Ramp = "autumn.imagegraph#ramp"
workspace.Meadow.Style, workspace.Terrain.Grass.Style = "Autumn", "Autumn"

local built = Instance.new("PlantBlocker") -- one for every house there is or will be
built.Tag = "Built"
built.Parent = workspace

vegetation:Gust(blast, 18, 40) -- metres, metres a second
vegetation:TouchPlants(strips) -- a buffer: from, to, radius, seconds. 32 bytes each
vegetation.PlantsTouched:Connect(function(rows: buffer, count: number, species: { string }) end) -- once a frame, only if any
```

Studio: the Foliage and Vegetation panels list styles and show the picked plant as mesh beside impostor, baked again when a
slider is let go. View, Viewport Diagnostics gets Plant Blockers, Plant Contacts and Plant Overdraw.

Use a graph for colour, numbers for light, the cull for clearing. Avoid a material graph for each species, since near, far,
bake, mirror and rays would each compile it, and new normals in the mesh, since no way leads back to `Natural`.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| style rows, ramps, fields | device: 64 B, 4 KB and at most 171 KB a style | writer of the property or graph | still 0, else that style | shown |
| channel 3 | device, 16 B a vertex | crown pass, once a mesh | 0 | shown |
| boxes and cells | CPU, and a copy on the device | the write of a part, tag or blocker | still 0; a house of 30 boxes about 4 KB | **decides** trunks and queries on the CPU |
| local gusts | uniform, 16 rows of 48 B | mover, source, script | 768 while one lives, else 0 | shown |
| contacts | CPU, ring of 2,048 | collector | 0 | shown and heard |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| graph to pictures | device, or worker without one | nothing, last good stays | one style |
| crown pass | job workers | the mesh | one mesh, 1 to 3 ms |
| boxes | world's thread, in the tick | nothing | changed parts, inline |
| trunks | as trunks today | their due tick | one chunk |
| contacts | world's thread, in `CollectFoliage` | nothing (U7) | 64 movers, inline |

A server without a card holds boxes and trunks, and none of the rest. State hashes are equal at 1, 3 and all workers.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.foliage.style_bytes` (new), `render.foliage.blocker_bytes` (new) | the uploads of `FoliageDevice::Prepare` | bytes | V3: 0 in a still view |
| `render.foliage.triangles_most` (new), `render.foliage.batches_left` (new) | the walk that sizes buckets | count | P1 |
| `foliage.blocked_boxes` (new), `foliage.boxes_refused` (new) | the box table | count | limits |
| `foliage.contacts` (new), `foliage.contacts_lost` (new) and a span of that name | the collector | count, ms | C1 |
| pixels written a pixel shown | the overdraw view, read by the bench alone | ratio | P2 |

Always on but the last. The report is `just bench suite.engine.render.bench.foliagelook` (new): three sizes, `Natural` and
`Painted`, 0 and 131,072 boxes, by turns.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| lean of `WindSway` | replace. `Blow` for parts calls it too (`engine-vertex.glsl:109`), so parts keep length as well | U1 under 1 % | W1 |
| the rule that things press only where a trail is | delete | trail tests pass | C1 |
| "Planned, not built" in [foliage](../engine/FOLIAGE.md) | delete, the number moves to its table | P1 | P1 |
| `Clear`, `TerrainPad`, `CrownShade`, trails | keep | K13 | |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | row, leaf alpha, `Wrap`, `Sheen`, shade colour; the bench and its counters | `Natural` differs in 0 pixels. For `Painted`, mean colour of mesh and impostor within 0.05 of 1 with the sun on 3 sides, also in a mirror | `just render-check "[foliage]"` | 0.10 ms at 100,000 | a capture or decal needs that alpha |
| L2 | ramp, field, gust tint, on ground, turf, haze and `GetGroundColor` | meadow and ground within 0.04 where plants end; haze and raster means within 0.05; 0 bytes when still | `just render-check "[foliage]"` | 171 KB a style | pictures in the vertex stage cost over 0.1 ms |
| L3 | crown pass, `Round`, `Rough`, `Upright`, `ClumpShade`, `EdgeFade`, baked too | an imported cross-card tree: 12 of 12 clumps, cover within 3 % at 0, 15 and 30 degrees, atlas accepted | `just render-check "[impostor]"` | 3 ms a mesh on a worker | a third of 20 real trees finds bad clumps: ask for a mark in the mesh |
| L4 | `OwnShade` | at 0 under 3 % of lit leaves are dark by their own crown, and the ground's shade differs in 0 pixels | `just render-check "[crowns]"` | 0.05 ms | U5 fails: keep 1 |
| B1 | boxes, tag, cull, fade back, crown map, sun maps, rays | 4,096 houses, 122,880 boxes: 0 stems in one; one house moved sends under 16 KB and the plants are back in 1.5 s; still sends 0 | `just render-check "[foliage]"` | 0.20 ms at a million | over 0.4 ms: a mark a batch first |
| B2 | trunks and queries, on a server too | trunk gone in the tick after the write, back when it goes; `GetPlantsNear` agrees; hash equal at 1, 3 and all workers | `just test` | 0.1 ms a tick for 30 changed boxes | chunks near a change cost over 1 ms: spread over ticks |
| W1 | lengths | stems of 0.5 to 20 m at 30 m/s within 1 %, a gust travels as before, no jump at the impostor | `just render-check "[foliage]"` | 0 | U6: then channel 2 with `plant-graph` |
| W2 | local gusts and `WindSource` | a blast bends grass and trees outwards at 10 m and nothing at 2 radii; 0 cost without one | `just render-check "[foliage]"` | 0.2 ms with 16 | over: a grid of wind round the eye |
| C1 | movers, grid, rows, reader and signal | a body through 100 crowns gives 100 `Enter` and 100 `Leave`; leaf area within 20 % of the mesh's; standing still gives 0 rows | `just test` | 0.10 ms | U7 |
| C2 | `TouchPlants`, `Land`, wakes in crowns | 1,000 strips a frame, 0 lost under 256 rows, crowns move in the frame after | `just test` | 0.3 ms | over 0.6 ms: 256 strips |
| P1 | triangle budget: count, then `FoliageFrame::Detail` down with a gap of 20 % before it goes up, then furthest batches | 8,388,608 plants stay under 32 million triangles, no flicker of levels in 600 still frames, `MixedForest` unchanged | `just bench demo.mixedforest` | 0.02 ms CPU | a level flickers: leave out batches only |
| P2 | three rounds: what overdraw says first, then plants behind the pyramid (K16), then nearest batches first | all plant passes under 0.3, 1.5 and 4 ms at the three sizes, `Natural` 0 pixels off | `just bench "demo.mixedforest"` and `just bench "suite.engine.render.bench.foliagelook"` (new) | | a round gains under 5 % |

L1 is first: if near and far part there, the plan ends. B, W, C and P1 stand alone. Each slice brings its panel, guide, skill
row and [what is new](../learn/whats-new.md).

The walk, in a new demo: copy `Painted`, turn `Round` and `Wrap`, walk from a leaf to 500 m away and see no change of colour.
Drop ten tagged houses, move one, delete one. Fly a glider through the wood, set off a blast.

## Not doing

- Contacts that a server's rules read. `GetPlantsNear` with `Standing` answers that today.
- Leaves, twigs and trees that fall.
- The shape of a plant and where rows are made: `plant-graph`, `placement-graph`. The sound: `sound-fields`.
- `Wrap`, `Sheen` and shade colour in `PathTraced` and `reference-trace`, which take colour and normals only.
- Fur and shells of [scatter](../engine/SCATTER.md): slices have no stem to test.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| a scrolling picture for the wind, as in the video | K11 | our waves have no edge and no repeat | an author wants gusts of a shape |
| a `Clear` ball for each house | 1,024 a layer | round, for good, grows chunks again, and authored fields have none | |
| normals baked into the mesh file | K9 | needs a new file version, and 2 ms a mesh is cheaper | start-up shows it |
| screen pattern for edge-on cards | | crawls as the eye moves, as level fades once did (`foliage-cutout.glsl:34`) | |

## Sources

1. The factor 1 + w is in [Self Shadow](https://blog.selfshadow.com/page/10/). Over the sphere (cos + w) / (1 + w) sums to
   pi (1 + w), so it follows. McAuley's own page did not open.
2. Sousa, [GPU Gems 3, chapter 16](https://developer.nvidia.com/gpugems/GPUGems3/gpugems3_ch16.html), listing 16-3.
3. Feeley, [Interactive Wind and Vegetation in God of War](https://gdcvault.com/play/1026036/Interactive-Wind-and-Vegetation-in),
   GDC 2019: the summary only. How crowns soften by borrowed normals:
   [Airborn trees](https://simonschreibt.de/gat/airborn-trees).
