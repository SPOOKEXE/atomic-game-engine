# Foliage plan

**Status: for v0.29, nothing built.** Part 1 is decided, part 2 is proposed and waits for four answers (FD1 to FD4). Written 2026-12-31 as two
pages, checked against `3b9f0a18b` on 2027-01-02. Plants as they are today: [foliage](../engine/FOLIAGE.md), [vegetation](../engine/VEGETATION.md),
[impostors](../engine/IMPOSTORS.md). Keeps rules V1 to V10 and the table of owners of [the video features](video-features.md).

| part | gives | slices |
|---|---|---|
| [1. Leaves and limbs](#part-1-leaves-and-limbs) | real leaves, each bent along its curve, trees from a few shared limbs, motion worked out on the card | S0 to S7 |
| [2. Styles, clearing and touch](#part-2-styles-clearing-and-touch) | one look near and far, plants that give way to what is built, gusts and contacts, a budget of triangles | L1 to L4, B0 to B2, W1, W2, C1, C2, P1, P2 |

Tags: `[U]` the user said it, `[M]` measured here, `[C]` read in code, `[W]` from a page or video, `[E]` worked out from `[M]` and `[C]`,
`[G]` guess with a probe in Unknown. **Every limit is a target** until a slice measures it. The tables Known were read in our code.
Each part counts for itself: decisions, known and unknown things are D, K and U in part 1 and FD, FK and FU in part 2. Proofs in
part 1 are Q1 to Q19; P1 and P2 are always the two slices of part 2.

## Where the parts meet

| both touch | owner | the other |
|---|---|---|
| a stem keeps its length in wind (FU1, K6) | grown plants: the curves of S2. Imported meshes and parts: W1 | neither waits. W1 deletes the old lean |
| the species row, 112 bytes today | each its own: 64 of a style (L1), 16 of colour, roughness, cut and light through (S1) | no new storage buffer: part 1 fills 8 of 8 in the leaf shader |
| the alpha of the emissive target | L1 owns what the number means: `-(32 * style + way)` | S6 tells a grown plant by it. If S6 comes first it brings that encoding with it |
| occlusion by what stands in front | whole plants: P2. Branches of a near crown: O2 of S7 | one read of the depth pyramid serves both |
| counters of triangles by level | S0 | P1 sizes its budget by them |
| local gusts | W2 owns the 16 rows | the pose pass has to read them too, or grown trees would miss a blast `[E]` |
| clump normals and inner shade | L3, one word for each **stored** vertex | leaves of part 1 have no stored vertex. So L3 as written serves imported and melted meshes only. Where a grown leaf takes its clump from, its limb or its record, **is not decided**: settle it before S4 and L3 are both built |
| wet leaves, leaf pictures, sharp leaf shade | S3 | styles change colour and light over them |

Changed in the engine since both pages were written, all on 2026-12-31: the ground's depth is drawn ahead of the plants, so those behind a hill
are thrown out early (`340bc3efe`), and two kinds of beech that were drawn as far meshes are impostors (`7f12944e2`). Island fell from 62.8 to 10.8
million plant triangles and its `foliage` from 7.90 to 2.31 ms, WildForest from 0.92 to about 0.6, and `velocity` there from 0.67 to 0.37 `[M]`
([A1, A2](BIG_BOTTLENECKS_BRIEF.md)). **So "today" in E1 and U3 is out of date: S0 measures it anew before any limit is judged.**
Plants are still not tested against the depth pyramid: `foliage-cull.comp` reads no depth. P2 is open, and the 92 % hidden triangles of Island were
counted before this change.

S0 or L1 may come first; the two do not wait for each other. S1 and S2 rewrite `FoliageDevice`, which B0, B1 and P2 change as well: one owner at a time.

## Part 1: leaves and limbs

**Decided** `[U]`, all of D1 to D5.

### Goal

Stand under a tree and see leaves: each one bent along its own curve, with veins, shine, light through it and a sharp
shadow on the ground. The windy side of a bush thrashes while the far side holds. None of it is worked out on the
processor, and it costs no more than the plants of today, then less.

| budget | limit | scene, size, machine, build | today `[M]` |
|---|---|---|---|
| E1 plants and their motion, GPU | 1.50 / 1.40 / 1.60 ms after S6; S7 aims at 1.25 / 1.10 / 1.35 | `WildForest`: Wooded slope / Beech hall / Waterfalls, 1920 by 1080, RTX 4090, `play` client | 1.60 / 1.43 / 2.13 ms (`foliage` + `velocity`) |
| E2 today's four sun maps, GPU | not above today. The fine map of S3 has a limit of its own, 0.35 ms `[G]` | the same | 1.19 / 1.14 / 1.09 ms; the fine map is off |
| E3 posing branches, GPU | 0.10 ms, pictures included | the same | no such pass |
| E4 processor, a frame | not above today, 0 for leaves and branches | the same | to be read in S0 |
| E5 card memory of a big tree species, six individuals | 2 MB | Oak | 24.6 MB |
| E6 one leaf at the finest level | 16 bytes | Oak, 6,600 leaves | about 280 to 410 bytes `[E]` |
| E7 leaf pictures, all kinds | 12 MB, 8 with [packed maps](extreme_packed_pbr.md) | 16 kinds | none, drawn by arithmetic |
| E8 still view, no wind | 0 bytes sent, posing not run | the same | 0 bytes |

The times are the lower quartile of one run each while another job held the card: compare only by turns (S0).

**Three sizes** (V2). Detail is bounded by how close trees can stand and by the eye, not by how many there are. In a closed wood,
10,000 trees a km², 1440 lines `[E]`:

| trees | finest / second / third level, all round the eye | curves long enough to pose, all round / in view |
|---|---|---|
| Oak, 12 m | 9 / 46 / 199 | 33,000 / 11,000 |
| Hemlock, 29 m | 52 / 270 / 1,164 | 126,000 / 42,000 |
| a fern floor, one a m², 12 fronds | 200 / 1,050 / 3,280 | 17,000 / 6,000 |

At 1080 lines levels start at three quarters of the distance, so rows fall to 56 %. The last column takes limbs as a third to a sixth of
the tree long and small branches as a third of a limb `[G]`; S2 counts them. 1,000, 100,000 and 1,000,000 trees in the world give
the same rows. The table holds **65,536 rows, 3 MB**. It never depends on the kind of tree: a curve is posed only if it is over
32 pixels long, and when the table fills up that length grows (Levels). Past it: coarser, counted, said once.

| reference | we take | we leave |
|---|---|---|
| leaf shapes, a sheet bent by one curve, four trees from five branches (user's pictures) `[U]` | shared sheets, one curve a leaf, a small pool of branches | - |
| maple maps, strips of base colour to normal `[U]` | base colour, normal, roughness, occlusion, height, alpha | metal: a leaf has none |
| dappled shade, monstera on a wall, ferns before and after `[U]` | sharp leaf shadows, no dark blobs under plants | - |
| wet and dry cobbles, balls of rising roughness `[U]` | wetness is a mix of what is there, never a map | a wetness map |
| [Physically Guided Animation of Trees](https://www.cg.tuwien.ac.at/research/publications/2009/Habel_09_PGT/Habel_09_PGT-draft.pdf) `[W]` | parents' bends evaluated on the card, lengths corrected; thousands of branches in 2009 | its walk of all parents for each corner: we walk once a branch |
| [Unreal's Nanite foliage](https://portal.productboard.com/epicgames/1-unreal-engine-public-roadmap/c/2219-nanite-foliage-skinning-experimental-) `[W]` | trees put together from shared parts, bones and not corners moved by wind | its voxels for far woods: we have impostors |

### Decisions for you

**Settled on 2026-12-31: the user took every recommendation, D1 to D5** `[U]`. The last column says what was turned down.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May the plants of old worlds look different? | yes. Place, size, trunk and seed stay exactly; branches and leaves get the new look | both ways are kept alive, at twice the work for ever |
| D2 | How many shared branches has a tree species? | eight big limbs, turned, scaled and bent differently. You see four and eight at 3 m first (U4) | more memory, about 25 KB each, no more time |
| D3 | Coral and sea plants too? | yes: two new forms in the generator, moved by swell instead of wind. The Reef demo changes over only when ours look better | coral stays a script's mesh and takes no part |
| D4 | Does a storm tear leaves off? | no: leaves fold and stream, as real ones do first. A tree that is stripped is another plan | one more state for every tree, saved and sent |
| D5 | Can an author hand in leaf pictures? | yes: base colour with alpha, normal, roughness, height. The engine's own are baked by arithmetic, no files | all leaves look like ours |

Assumed, say if wrong: imported plant meshes keep today's path. Nothing here changes what a server knows.

### Known

Files are in `mono.engine`: shaders in `resources/shaders`, `Foliage*` in `render/src/foliage` unless said. All `[C]` or `[M]`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | plants on the card | `FoliageDevice.hpp:62`, `foliage-cull.comp` | 32 bytes a plant, 16,384 a batch, 8,388,608 held. Culled on the card for each eye into (level of a species) lists | near plants go on to the pose pass |
| K2 | draws | `FoliageDevice.cpp:2559`, `foliage-args.comp` | one indirect draw for each piece of mesh, level and individual, each its own call, with colour, roughness, cut and light through set by uniforms between them | one call with many draws for all leaves; those four numbers move into the species row, 16 bytes beside the 64 of a style (part 2) |
| K3 | a drawing with no vertex input | `FoliageDevice.cpp:292` (`Square`), `foliage-impostor.vert:28` | impostors already read all from buffers and have an own small index buffer | the pattern of leaves |
| K20 | many draws in one call | `mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:5567`, `mono.vendor/sdl/src/gpu/metal/SDL_gpu_metal.m:2923` | Vulkan draws them at once or loops, Metal loops, D3D12 is not used. There is no count buffer, so empty draws are walked | nothing; S1 measures 1,000 empty ones |
| K4 | storage buffers | `FoliageDevice.cpp:263`, `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 6 of 8 in `foliage.vert`; the cull reads 4, writes 2 | see Bindings |
| K5 | corners | `PlantGeometry.hpp`, `editable-attributes.glsl` | 32 bytes + two channels of 16 = 64 a corner, the channels found by a binary search in the shader | leaves have no stored corners |
| K6 | wind | `wind-sway.glsl:26`, `foliage-plant.glsl:144` | travelling gusts; a corner moves by lean and shake painted on it. Whole branches never turn. At 30 m/s a 1 m plant gets 70 % longer (FU1) | replaced for grown plants |
| K7 | motion | `FoliageDevice.cpp:2648`, `nodes/UpscaleNodes.cpp:249` | in frames that build up over time, levels that move over 0.05 pixel are drawn a second time, each corner's wind worked out twice | levels 0 to 2 write it in the first drawing. Level 3, impostors and imported meshes stay |
| K8 | a target nobody else reads | `nodes/GeometryNodes.cpp:637`, `capture/DataCapture.cpp:22`, `foliage-surface.glsl:15` | the eighth target, `MeshUv`, two 16 bit floats, read by data capture only. All 8 are taken. Bark is marked like any part | carries motion where a grown plant stands, wood too, told by a mark in the alpha of the emissive target that part 2 also uses |
| K9 | the look of a leaf | `foliage-detail.glsl`, `foliage-spray.glsl:225`, `foliage-surface.glsl:15` | ribs, veins and cut-outs by arithmetic for each pixel. One picture bound | becomes the recipe of the baked sheets |
| K10 | light of a leaf | `deferred-lighting.glsl:232`, `highlight.glsl:59`, `surface-planes.glsl:50` | light through, share of the crown's shade, a mirror for crowns. `occlusion = material.b * occlusionImage`: a plant is darkened twice | the darker of the two for leaves |
| K11 | wetness | `engine-wet.glsl:60`, `engine-rain.glsl:33` | darkens, smooths, adds a film, asks how open to rain a place is. For parts only | plants call it |
| K12 | sharp shade | `docs/engine/SUN_SHADOWS.md` | `Lighting.FineShadowDistance`: 1 cm a texel at 12 m, off by default; 9 cm else | leaves cast into it through their sheets |
| K13 | the skeleton of a tree | `vegetation/src/GrowBranched.cpp:63`, `:107`, `:117` | limbs with points, radii, order 0 to 2, parent, place on it; leaf sites. Hidden, melted into meshes | its numbers leave as tables |
| K14 | levels | `vegetation/src/Publisher.cpp:25` | trees at 1.4, 3.5 and 7.5 sizes away, ground cover at 8, 20 and 38 m, then impostors | the first three draw parts |
| K15 | individuals | `vegetation/include/engine/vegetation/Placement.hpp:42` | 6 a species, each four whole meshes | six lists of placements over one pool |
| K16 | whole meshes used elsewhere | impostor bake, crown numbers, `raytrace/RayPlants.cpp:11`, `vegetation/src/Authoring.cpp:55`, `script/src/VegetationService.cpp:219`, `mono.studio/src/VegetationPanel.cpp:280` | read the finest mesh, or any level a script or Studio asks for | melted from the same parts, on demand |
| K18 | the way from generator to renderer | `scene/include/engine/scene/foliage/FoliageField.hpp:184` | `render` does not link `vegetation`; levels travel as mesh names in a component of `scene` | the component also names parts |
| K19 | plants in other pictures | `nodes/SurfaceNodes.cpp:245`, `nodes/ShadowNodes.cpp:478`, `nodes/WormholeNodes.cpp:1709` | mirrors, the fine sun map and wormholes cull their plants late, inside their own passes; a rule of `render/AGENTS.md` | they pose their own rows |
| K17 | coral | `builtin_demos/Reef/libraries/ReefCoral/Beds.luau:93`, `builtin_demos/shared/libraries/ReefForms` | meshes made in Luau, points of an `InstanceGroup` | D3 |

**Counted** by growing every species once, age 1, seed 7 (probe kept in `~/.cache/leaf-curves/probe`) `[M]`:

| | limbs: stem / big / small | leaves | triangles by level | leaves' share, levels 0 / 1 | MB an individual |
|---|---|---|---|---|---|
| Oak | 1 / 30 / 305 | 6,600 | 21,903 / 7,657 / 4,472 / 1,400 | 75 / 85 % | 4.10 |
| Beech | 1 / 36 / 411 | 11,999 | 35,317 / 12,579 / 7,000 / 1,400 | 81 / 89 % | 6.78 |
| Hemlock | 1 / 120 / 403 | 5,599 | 38,303 / 14,184 / 4,554 / 636 | 72 / 79 % | 6.52 |
| Hazel | 6 / 42 / 121 | 1,100 | 9,271 / 3,123 / 1,274 / 362 | 38 / 45 % | 1.14 |

All 30 trees with six individuals would hold 860 MB, 718 of it in levels 0 and 1. The 8 shrubs hold 72 MB, everything
else under 45. So **memory is a matter of trees**, and leaves are most of it. A closed wood of 42 kinds draws 33 million
triangles in 4.17 ms ([impostors](../engine/IMPOSTORS.md)): 7 to 11 thousand million a second over that page. Plants cost triangles, not
pixels: an empty pixel shader still took 0.75 of 1.1 ms at the falls.

**How few bits, how seldom** (user's ideas) `[M]`, a script in the same folder, 200,000 random leaves of 12 cm:

| stored | bits | worst error | verdict |
|---|---|---|---|
| bend and curl of a leaf | 5 / 6 / **8** / 16 | tip off by 4.6 / 2.3 / **0.56** / 0.002 mm | 8 |
| how a leaf is turned | 3 x 8 + 2 / **3 x 10 + 2** | 1.95 / **0.50** mm at the tip | 32 in all |
| where a leaf sits, box of 1.2 m | 8 / **10** | 2.35 / **0.59** mm | 10 an axis |
| the pose of a **moving** 1.5 m branch | 10 / **16** | steps of 4.2 mm, 2 pixels at 2 m / 0.07 mm | 16 |
| curve by 3 points of Gauss instead of 400 steps | - | 0.14 mm | 3 points |

| poses worked out at, blended between | small branch (6.2 a second) | tree (2.15) | shaking leaf (9.3) |
|---|---|---|---|
| 30 Hz | 0.5 % of its swing | 0.06 % | 1.2 % |
| 20 Hz | 1.2 % | 0.14 % | 2.7 % |
| 10 Hz | 4.8 % | 0.6 % | 10.6 %, seen as jerks |

So both ideas hold, with one line between them: **what stands still bears 8 to 10 bits, because its error never moves; what
moves needs 16, or it steps.** Branches may be posed at 20 Hz and blended. A leaf's shake is not stored at all, it is
worked out in the corner shader from the time, so there is nothing to blend.

### Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | which plants and levels hold the triangles of the three views? | E1. Oaks in levels 0 to 2 would be half a million in view, the views take 8 to 12 million `[E]` | S0: indices by species and level, read from the argument buffer | under a third in levels 0 to 2: E1 rests on motion alone, and ground cover comes before trees | open |
| U2 | what do pulled corners cost against stored ones? | the whole way | S1: one species both ways, by turns, equal triangles | over 1.15 times: leaves are written out as corners by the pose pass | open |
| U3 | how much of `velocity` is plants? | E1 | the views with wind and in calm, by turns, twice | under 0.25 ms: S6 falls | **Nearly all** `[M]`: 68 and 34 ms with wind, 0.08 without (slope, beech hall; 1280 by 720 on the small AMD chip, as the big card was taken). Waterfalls not measured |
| U4 | do shared limbs look repeated? | D2 | four and eight parts at 3 m, five oaks in a row | seen at eight: parts of each age, then unshared limbs with leaf records, 4 MB a species `[E]` | open |
| U5 | do leaf sheets shimmer or thin out far off? | V9 | S3: leaf cover of each mip against the full picture, 600 frames of slow flight | over 3 %: cover kept by each mip's own cut | open |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | skeleton | parts, leaves, placements | tables of Records | `vegetation` | once a species, on a worker | today's meshes |
| join | parts | flat mesh | the same parts melted, for level 3, impostor, crown numbers; any level for scripts, Studio and `reference-trace` | `vegetation` | on demand; kept while somebody holds it, as today | grown again |
| join | generator | renderer | parts, leaves and placements, declared in `scene/foliage` as `PlantParts` (new); the species names one, the renderer sends it by hash | `scene` | once a species | today's meshes |
| join | mirrors, wormholes, fine sun map | poses | each poses its own rows after its own cull, big limbs only, counted in E3 | the picture | in its pass | level 3 |
| join | planets | wind and weight | down, and the plane the wind blows in, come from the place's own up | pose pass | each frame | the world's y |
| join | data capture | motion | a frame that records `mesh_uv` keeps the old second drawing | capture | that frame | - |
| join | [plant graph](plant-graph.md) P7 | here | drawing shared branches is **this** plan's; the graph only fills the tables. Its index table and part rows are not built | this plan | its P7 | recipes fill them |
| join | [shadow pages](shadow-pages.md) | posed rows | the same poses for each area of shade | this plan | SP4 | four maps of today |
| join | [packed PBR](extreme_packed_pbr.md) | leaf sheets | smaller sheets, same reader function | that plan | any | plain BC7 |
| join | trample, bodies | leaves and wood | `FoliageTrodden` as today, live, after the pose | today's | each frame | upright |
| join | rain | leaf surface | film, openness to rain, a drop's place | `render` | each frame | dry |
| join | [water](../engine/WATER.md) | sea plants | swell and current at the root | `render` | each frame | still |
| link | visible row | pose | a slot number, good for one refresh | pose pass | - | never outlives it |

Not touched: physics and trunks, replication, saves, placement, planets' rows, sound, HLOD.

### Model

**Rule: a plant is a tree of curves with shared sheets on the ends. Whoever is a parent is worked out once and written down;
only the last curve, the leaf's own, is worked out for each corner.**

```text
once a species, worker                  each frame, card
recipe -> skeleton -> parts (8 limbs)   cull (as today) -> near plants
                   -> leaves, 16 B        -> pose: stem, then limb, then branch: wind, weight, shelter
                   -> placements, 32 B       -> posed rows, 48 B  (one row = one curve that carries things)
                   -> flat mesh far off   -> draws: wood (stored corners) | leaves (sheet + 16 B + row)
                                               camera with motion and the four sun maps read the same rows
```

This is the user's "root transforms the next frontier set, then the next": the pose pass goes through the orders of a plant
from the root out. A chain has at most 4 links (stem, limb, branch, twig), so it is a loop with a fixed end and no
recursion, and each shader run walks its own chain from the root: no waiting between orders.

**One curve.** Along its length `s` from 0 to 1 a curve turns by `bend * s + curl * s²` and twists by `twist * s`. Its place is the
length times the integral of (cos, sin), by three Gauss points, so **length is kept by construction**. A thing sits on its
parent at one `s`; it turns with the parent's angle there, so joints never open. The same function, `plant-curve.glsl` (new), serves
stem, limb, frond, blade, petal, coral branch and leaf, and is compiled as C++ for the generator and its tests.

**Forces**, each an angle added to `bend`, none stored for a leaf:

| force | how | set by |
|---|---|---|
| wind | wind across the curve, squared up to a limit, then the leaf folds and streams instead of bending on: load / (1 + load) | stiffness of the curve, 4 bits |
| shelter | the side the wind meets takes all of it, the far side down to 35 % `[G]`: by where the root of the limb stands to the crown's middle, along the wind. Gusts reach the far side later | `Shelter` (new) of a species |
| weight | a leaf's droop is stored for its place of growth; when its branch turns, down turns with it. Rain on it adds up to a tenth `[G]` | stiffness, length |
| own shake | the leaf's own time and phase, only when it is over 2 pixels long | `WindFlutter` |
| growth | light, age, season, vigour: already in the numbers when they are packed | the recipe |
| author | `Stiffness` (new), `Gravity` (new), `WindStrength` as today | the species, live |

**What takes which path**, by the length of its chain:

| plant | chain | way |
|---|---|---|
| trees, big shrubs, branching coral | 3 to 4 | pose pass, parts |
| flowers with many stems, small bushes, ferns, palms, sea fans | 2 | pose pass, one row a stem or frond |
| grass, kelp blade, lone leaf, moss | 1 | no pose: the plant's row is the only parent, worked out in the corner shader |
| cactus, mushroom, log, litter | 0 | stored mesh, as today |

**Levels, for each branch and not each tree.** The near side of a big tree is fine while its far side is not.

- A leaf sheet has 16, 8, 4 or 2 triangles: 4, 2 or 1 steps along the leaf, two halves across it or one. The gap between a bent leaf
  and n straight steps is `length * angle / (8 n²)`; the pose pass takes the least n that keeps it under half a pixel at 1440 lines. A 12 cm
  leaf bent by half a radian needs four steps from 1 to 4 m, two to 15 m, one past it `[E]`. Nearer than 1 m four steps show an edge
  of over half a pixel; the normal is that of the true curve, so only the outline has it.
- Leaves are sorted by rank. A coarser level draws the first half or quarter of them, each larger, so cover stays. This is
  today's thinning, and today's fade.
- **Who is posed.** A curve over 32 pixels long gets a row: big limbs of 4 m to about 130 m, small branches of 1.3 m to about 40 m. A
  shorter one rides stiff on its parent. When the table is over 80 % full the length grows by a quarter for the next frame, and
  shrinks again under 60 %; the count stays on the card.
- Level 3 and impostors stay whole meshes, melted from the same parts, so near and far are the same tree.

**Records.** All little words, tested by packing and unpacking in C++ and on the card:

| record | bytes | holds |
|---|---|---|
| `PlantLeaf` (new) | 16 | `s` on its branch 10, side of it 2 x 10, turn 32; length, bend, curl, twist 4 x 8; stiffness 4, phase 6, tint 5, openness 6, sheet 5; branch within the limb 8 |
| `PlantPlacement` (new) | 32 | part, parent, `s` on it, turn, scale, length, radius, stiffness, rest bend and curl, shelter side, rank |
| `PosedCurve` (new) | 48 | plant slot, placement, tint, wetness; pose now and pose before: place 3 x 16 from the plant's root, turn 48, bend 16, load 16. Level and fade differ for each eye and stay in its visible row |

A leaf is drawn with its branch when that has a row, else with the limb: then the leaf's branch number finds the resting branch among the
placements, and the leaf sits on that. "Pose before" gives motion without working out last frame's wind again. With O1 the two poses are the two ends to blend.

**Leaves without corners.** The shared index buffer holds 1,024 sheets of 16 corners, 370 KB, once. Corner number / 16 is
the leaf, the rest is the place on the sheet. A width profile for each sheet kind pulls the sheet in to the leaf's outline,
so few pixels are drawn and thrown away. All leaves of a view share pipeline, index buffer and picture arrays: one call.

**Bindings.** Leaves: visible, poses, placements, leaves, species, plants, batches, trample = **8 of 8**, so a style keeps its row inside
the species and nobody may add another. Wood: the same with channels in the place of leaves. Cull 4 + 2 as today. Pose: visible, plants, batches,
species, placements read, poses and buckets written = 7.

#### Leaf pictures and light

- **Sheets**: two arrays of 512 by 512 with mips, at most 32 kinds, one layer a kind: base colour as a tint and alpha; and normal
  (2), roughness, height. 16 kinds take 11.2 MB as BC7, 44.7 MB unpacked `[E]`. A kind is one leaf or a spray of many. The engine's own are
  baked on the card at first use, packed there, read back and sent once as pictures are for impostors (0.7 MB a kind, some frames late, the leaf by
  arithmetic until then), from the arithmetic of `foliage-detail.glsl`, better drawn: midrib, side veins, folded edge,
  spots, wax.
- What the user's strips name and where it goes: base colour, normal, roughness as they are; **occlusion** is height inside the
  leaf and the openness of the record; **displacement** is the fold of the sheet over its midrib plus normals; **specular** is 4 %
  for every leaf, and waxy or oily is low roughness, which the map holds.
- **Light through**: thin where the height is low, so veins stay dark against the sun. The existing term, with a map.
- **Wet is a mix**, for all kinds one function, `ApplyWetness`: colour down by how much water it drinks, roughness toward that of
  water, normal toward the smooth film; water stands in the veins and along the lower edge. Wax keeps drops as beads. A wet
  leaf bends a little more. So sun off wet leaves needs no light code of its own.
- **Far**: normals that a mip has averaged away become roughness, so a wood does not sparkle. Impostors are baked through the
  same surface and take the same wetness mix.
- **Shade**: leaves cast through their alpha, one sheet level coarser than seen. `FineShadowDistance` of 8 m is set in the wild
  demos: 0.7 cm a texel. The shape on a wall is then the leaf's.
- **No dark blobs**: for a leaf pixel occlusion is the darker of its own and the screen's, not the product; the screen's does not
  see leaf against leaf nearer than a leaf is long. The traced branch of `deferred-lighting.glsl` multiplies too and changes with it.

#### Rivals

| idea | why it loses |
|---|---|
| each corner walks its parents (Habel 2009, Pivot Painter) | an oak would have 60,000 corners and has 335 curves. Kept as the way for chains of 1 |
| bones as on characters | the same poses, but stored corners with weights: 64 bytes and more a corner |
| the pose pass writes finished corners | 24 bytes x 9 x 60,000 leaves = 13 MB an eye. The fallback of U2 |
| mesh shaders | SDL's GPU interface has none |

#### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| shared limbs | trees with over 8 big limbs | shared twigs | the row would weigh more than the leaves it saves |
| one row for each branch | level 0 | rows for each leaf | 6,600 x 48 bytes an oak |
| 8 to 10 bits | rest shape | under 16 bits for a pose | it steps by pixels |

### Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| parts, leaves, placements | card; host copy until sent | hash of the recipe | once a species: about 1.5 MB for an oak, 1.2 of it the flat level 3 `[E]` | shown |
| sheets | card | the kind | once, 0.7 MB a kind | shown |
| posed rows, draws | card; one table for the camera and the four sun maps, a small one for each other picture | wind, place of the near plants | 0 | shown |
| stiffness, gravity, shelter | species row | the setter | 0 still, else that row | shown |
| trunks, crown | host, as today | kind hash | 0 | **decides**, unchanged |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| grow and pack | worker | nothing | a species |
| bake a sheet | card, one a frame | pipeline | a kind |
| cull | card | - | 64 plants |
| pose | card, after the cull of the camera and four sun maps; again in a picture's own pass | that cull | 64 rows |
| draw | card | pose | one call for leaves, one for each piece of wood |

The tick waits for none of it. A server grows trunks and crowns only.

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.foliage.triangles` (new) by level | arguments, read back late | count | U1, E1 |
| `render.foliage.posed` (new), `render.foliage.posed_full` (new) | pose pass | rows | the three sizes |
| `foliage.pose` (new) | pose pass | GPU ms | E3 |
| `render.foliage.leaf_bytes` (new), part and sheet bytes | upload, bake | bytes | E5 to E8 |
| view "Plant levels" (new) in Viewport Diagnostics | leaf surface | colour | levels for each branch |

Counters are always on. Reports: `just bench suite.engine.render.bench.leaves` (new) for the three sizes, by turns against
the old way while it lives, and `just bench demo.wildforest`.

### Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| levels 0 to 2 as whole meshes of grown plants | replace by parts | bytes of E5 | S4, S5 |
| lean and shake painted on grown plants | replace by curves; imported meshes keep them | no writer left in `vegetation` | S5 |
| plants drawn a second time for motion | delete for grown plants | `velocity` counts none | S6 |
| leaf arithmetic for each pixel | modernise: runs once, in the bake | `foliage-detail.glsl` read by the bake and by bark only | S3 |
| the product of two occlusions on leaves | replace | fern picture | S3 |

### Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S0 | run setup: baseline by turns with a quiet card, counters by level, owners of files, brief | U1 answered; Q1: the counters equal a sum on the processor of the same argument buffer | `just render-check "[foliage]"` | 0 when off | the views need over 2 days to measure steadily: go on with one view |
| S1 | the riskiest: curve in both languages, records, leaves without corners, **one** broad plant with real leaves (Elephant Ear) and one tree crown with unshared leaves, its branches standing still; `PlantParts` from generator to card | Q2: C++ and card agree within one step of the record. Q3: length within 0.5 % at 30 m/s. Q4: equal triangles cost at most 1.15 times stored ones. Q5: 0 processor work for leaves | `just render-check "[leaves]"` (new) | 0.05 ms for 100,000 leaves over today | U2 fails and written corners cost over 0.5 ms: leaves stay meshes, S3 goes on |
| S2 | pose pass, chain of 4, shelter, weight, joints; wood on the same poses | Q6: joints open by at most one step of the pose, 0.44 mm on a tree of 29 m, in any wind. Q7: in 15 m/s the lee side swings at most half as far as the windward side. Q8: E3 and E8 | `just render-check "[leaves]"` | 0.10 ms at 65,536 rows | over 0.2 ms: O1 at once |
| S3 | sheets, their bake, normals, shine, light through, wetness, shade, occlusion | Q9: U5 under 3 %. Q10: wet against dry at noon, roughness and colour as `ApplyWetness` says within 2 %. The fine map's limit of E2. Q11: ground under a fern at most 10 % darker than its sun map says. Q12: pictures beside the user's six | `just render-check "[leaves]"` | 0.10 ms at 1080p | bake over 5 ms a kind |
| S4 | the pool of limbs for the 30 trees, levels for each branch, flat mesh from parts | Q13: E5. Q14: 5 oaks in a row, no limb pointed out as the same by a fresh judge at 3 m. Q15: impostor and level 3 within today's gates. Q16: trunks bit equal | `just render-check "[impostor]"`, `just test` | growing not slower | U4 |
| S5 | the other forms: bushes, flowers with many stems, ferns, palms, grass; then coral and sea plants (D3) | Q17: 70 of 70 species on their row of the path table. Q18: a script's stiffness and gravity show in the next frame, junk is clamped | `just render-check "[foliage]"`, `just test` | E1 | a form looks worse than today: it stays as it is, listed |
| S6 | motion in the first drawing | Q19: motion of 1,000 points within 0.1 pixel of the old pass | `just render-check "[foliage]"` | 0.05 ms | the target cannot be told from a mesh coordinate: the second drawing stays |
| S7 | three rounds of optimisation from the list below, guides, skills, Studio, this page pruned | E1 to E8 hold, or are changed here with a number | `just bench suite.engine.render.bench.leaves` (new), `just test-pr` | - | a round gains under 5 % |

S1 and S2 have one owner, as both live in `FoliageDevice`. After S2 three hands work side by side: S3 (shaders, bake), S4 with
the generator, S5 by form. S6 needs S2 only.

**What a person tries**, in `WildForest` and `VegetationClimates`: stand 30 cm from a leaf with the sun behind it; wind from 0 to 30 m/s
in one drag, and look at both sides of a bush; let it rain, then sun; walk from 2 to 200 m from one oak. Settings, `VegetationSpecies`:
`Stiffness` 0 to 10 (1), `Gravity` -1 to 2 (1), `Shelter` 0 to 1 (0.65), `LeafSheet` (new) a name. 0 stiffness hangs, it never divides.

**The list for S7**, best guess first, each with what it should give `[E]`:

| # | what | gives |
|---|---|---|
| O1 | poses at 20 Hz in four turns, both ends worked out from the time alone, blended for each eye | pose cost by a third; for weak cards |
| O2 | branches outside the view, or behind the depth picture, are not drawn | up to half of a near crown |
| O3 | limbs deep in the crown or on its far side one level coarser | a third of near triangles |
| O4 | nearest limbs first | fewer leaf pixels drawn over |
| O5 | no wind: rows of the last frame are kept | posing goes to 0 |
| O6 | the wide sun maps read poses of level 2 for all, still past 96 m as today | a part of 0.25 ms |

**Where E1 comes from**, ms, slope / beech hall / falls `[E]`: today's `foliage` 1.10 / 0.98 / 1.20; posing 0.10; more triangles in near
leaves, 8 where 2.5 stood, 0.06; corners without storage 0.05; pictures and wetness 0.10; motion as one more target 0.05. That is
1.46 / 1.34 / 1.56, and what level 3 and impostors still draw in `velocity` comes on top. So the first six slices buy the look for
about the price of today, and only the falls get clearly cheaper. **Anything faster than that comes from S7**, and O2 and O3 decide it.

### Not doing

- Collisions with leaves and single branches; felling and ageing: [plant graph](plant-graph.md).
- Real leaves in mirrors by rays, before rays in hardware.
- The fur of animals. It asks for curves at each pixel, not for corners; only the curve function could be shared.

### Changed from the note

| the note | the plan | why |
|---|---|---|
| wetness as a map | a mix | the user's own second thought, and the engine has the mix |
| the whole tree one packed array of curves | leaves in shared parts, placements for each individual | 22 times fewer leaf rows for an oak, one more link to walk |
| a recursion on the card | a loop of at most 4 | the card has none, and no plant needs more |
| 8 or 16 bits | 8 to 10 at rest, 16 in motion | measured |
| blend between frames | for branches, on weak cards; not for leaf shake | measured |

### Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| poses in 10 bits | 4.2 mm a step | 2 pixels at 2 m | the branch is over 8 m off |
| leaf shake blended from 10 Hz | 10.6 % of its swing | jerks | never, it costs nothing to work out |
| a wetness picture for each leaf | 5.6 MB for 16 kinds | rain is one number and a place | - |

## Part 2: styles, clearing and touch

**Proposed.** FD1 to FD4 wait for the user.

### Goal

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

Today at 100,000 trees, 1080p, `dev` with the renderer optimised ([impostors](../engine/IMPOSTORS.md)): one kind takes 0.73 ms
in the plant pass and 1.5 ms in all passes. 42 kinds take 3.11 and 3.89 ms from above, and 4.17 ms in the plant pass from inside.

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| FD1 | does everything built push plants away by itself? | no. A `PlantBlocker` (new) in a part, model or folder, or one for a whole tag, says so | every world with parts in its grass changes |
| FD2 | a house over a tree: does the tree go too, with its trunk? | yes, and it stands again when the house goes. `Trees` off spares it | a trunk stands in the living room |
| FD3 | do existing worlds change? | no, except how far things lean in wind (W1): short plants stretch today and will not. Else `Natural` is today's picture to the pixel | all plant demos are judged again |
| FD4 | may a style bring light code of its own? | no: 13 numbers, a ramp and a field that are graphs. Four shaders and rays must agree on light | near and far drift apart |

Assumed, say if wrong: contacts and local gusts are picture and sound only. Plants leave and return
leaf by leaf in half a second. Bullets touch plants only if a script hands them in.

### Known

Files are in `mono.engine`: shaders in `resources/shaders`, `Foliage*` in `render` but for `FoliageField.hpp` in `scene`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| FK1 | plants, species | `FoliageField.hpp:59`, `FoliageField.hpp:181`, `FoliageDevice.hpp:62` | 32 byte rows, 4 levels, wind, `Translucency`, `CrownShade` | species name a style |
| FK2 | device cull | `foliage-cull.comp:63`, `FoliageDevice.cpp:263` | level, fade, impostor for camera, sun maps, mirrors. 4 of 8 read buffers used | asks the blockers |
| FK3 | leaf in the G-buffer | `foliage-surface.glsl:15` | near and far write the same planes, `emissive` as 0 | its alpha says style and way out |
| FK4 | who reads that alpha | `deferred-lighting.glsl:119` skips leaves, `water-surface-main.glsl:162` takes the largest of 4 | a **negative** number changes neither | nothing |
| FK5 | light of a leaf | `deferred-lighting.glsl:217`, `plant-picture.glsl:14` (mirrors, doorways) | clamped cosine, `LeavesMirror`, light through | wrap, sheen, shade colour |
| FK6 | a crown shades itself | `crown-shade.glsl:11`, `impostor-crown.glsl:17` | `CrownSpan`, metres to leave the ball of leaves | also moves the look-up in the sun's map |
| FK8 | crowns | `foliage-paint.glsl:24`, `GrowBranched.cpp:834` | an imported mesh is all leaf, all open, with the normals of its file. Grown ones point out of the **whole** crown | a crown pass |
| FK9 | vertex channels | `mono.engine/assets/include/engine/assets/Mesh.hpp:159` | 4 free ones of 16 bytes, plants use 0 and 1. **Not stored in a mesh file**. A table of words with a mask a mesh (`editable-attributes.glsl:20`) | one word a vertex beside them. 2 is for `plant-graph`, 3 stays free |
| FK10 | impostors | `ImpostorLedger.hpp:31`, `impostor-bake.frag:15` | 80 atlases: colour, normal, depth, openness, share of leaf. A place is a mesh and its look | styles that differ in what is baked take a place each |
| FK11 | wind | `wind-sway.glsl:26` | travelling gusts, one wind a view | lengths, local gusts |
| FK12 | pushing | `FoliageView.hpp:68`, `Trample.hpp:47` | 16 bodies a view bend plants, 32 press, only in a world with trails | movers without a trail |
| FK13 | clearing | `mono.engine/vegetation/include/engine/vegetation/Layer.hpp:116`, `LayerStream.cpp:339` | 1,024 balls a layer. Batches are made again, not grown. Only `Restore` gives back, all of a layer at once. Vegetation layers only | stays, for harvest |
| FK14 | fades | `foliage-fade.glsl:20`, `foliage-common.glsl:54` | leaves of a mesh and clumps of an impostor go one by one, the new level is whole before the old one goes | also for what leaves and comes |
| FK15 | plants in rays | `RayPlants.cpp:530` | haze boxes in the mean colour of 256 plants | asks the style on the CPU |

`FoliageLook` is taken (`FoliageDevice.hpp:173`), so the class here is `FoliageStyle` (new).

### Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| FU1 | does a stem keep its length? | the shader says so | FK11, `WindStrength` 0.35, peak gust | under 1 %: leave it | **No** `[M]`: 1 m tall is 4, 25 and 70 % longer at 10, 20 and 30 m/s. At 8 m under 1 % |
| FU2 | what does fading cards on edge cost in cover? | thin crowns | 400,000 cards that lie any way | the largest angle | `[M]` 1.0 % at 10 degrees, 2.2 at 15, 8.3 at 30: sine squared over 3 |
| FU3 | can clumps be found without the author? | any imported mesh | density in 32³ cells, up to 200,000 cards climb to a peak | slow or wrong: ask for a mark | `[M]` 1 to 2.2 ms. 12 of 12 clear clumps found, 29 to 40 of 40 that touch |
| FU4 | is a list of boxes cheap to ask? | thousands of houses | 4,096 houses of 30 boxes, a million plants, one core | cells of 4 or 8 m: 4 | `[M]` 0.2 tests a plant over 4 km, 2.7 where they fill 1 km: 26 and 97 ms on one core |
| FU5 | does the way out of the crown hold for the sun's map? | `OwnShade` (new) | L4 on `mono.engine/render/tests/CrownsGpu.cpp` | over 3 % dark by themselves: keep 1 | open |
| FU6 | do grown plants stretch along a branch? | flexible trees | limbs of 1,000 grown plants at 30 m/s | over 2 %: the joint in channel 2 | open |
| FU7 | has the collector a crown ball without a wait? | contacts | count misses in `CollectFoliage` | over 2 frames: the ball round the mesh's box | open |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| link | species, `VegetationLayer`, `TerrainLayer` | style | `Style`, a name | the style | on change | `Natural` |
| map | image graph | ramp, field | two pictures, 64 by 16 and at most 256 by 256 at 2 bytes a texel | `imagegraph` | when the graph changes | last good one |
| join | style | atlas | normals and faded cards | `ImpostorSubject::Look` | on change, once it rests | old atlas |
| join | `plant-graph` | this | channels 0, 1, later 2 | `plant-graph` | at bake | FK8, FU6 |
| join | blockers | placement graph | rows stay under a box. Its `colliders` and `GetRows` ask `IsBlocked` (new) | this plan owns the boxes | in the tick | the row counts as standing |
| join | blockers | trunks, `GetPlantsNear`, `Harvest`, shade | `IsBlocked` beside each `IsCleared`; sun maps, crown map and rays ask the same | `vegetation`, `render` | in the tick | trunk stays |
| join | placement, `plant-graph`, layers | leaving batches | `SwapBatches` (new): old and new batches | `scene` | on rewrite | they change at once, as today |
| join | movers, local gusts | contacts | `FoliageContacts` (new) in `scene` | this plan | once a world frame | no sound, no leaves |
| join | contacts | sound fields, effects, scripts | rows past a cursor, as `TakeVegetationEvents` | the reader | after the frame | counted as lost |

`TerrainPad` shapes ground, `Clear` is a harvest until `Restore`, a blocker holds while it stands: all three stay, and **any**
hides a plant. Not touched: physics, water, trails.

### Model

**Rule: a style is numbers and pictures that one function reads, and nothing about a plant is worked out twice in two ways.**

```text
image graph --> ramp, field ---.
FoliageStyle --> one row -------+--> foliage-style.glsl (new): colour, normal, light
                                |      near mesh | impostor | mirror | ground layer, turf | haze (C++ twin)
parts, tags --> boxes in cells -+--> cull: is my stem in a box?  = IsBlocked on the CPU for trunks
movers, gusts --> local winds ----> WindSway, and rows of FoliageContacts
```

#### A style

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
  has 6 of 8, and part 1 takes the other two. Ramp and field are samplers.
- **Far pictures.** `Round`, `Rough`, `Upright`, `ClumpShade` and `EdgeFade` are baked: a mesh in two styles that differ there
  takes two of the 80 places, and 42 kinds in two such styles want 84. Past 80 the meshes that save least stay meshes, as today
  (`ImpostorLedger.cpp:317`), counted. Styles that differ in colour or light share a place.
- **Light.** FK3 writes `-(32 * style + way)` into the alpha it wrote 0 to: 6 bits of style and
  5 of the way out, whole numbers that a 16 bit float holds. `Natural` writes the old 0.
- **Edge fade** raises the alpha cut with the angle, so a card shrinks. All cards lower theirs by the cover of FU2. The
  atlas is baked through the same code from the eye of each view. Shadow maps do not fade.
- **Crown pass** on a worker: leaf triangles by alpha or tissue, clumps as in FU3, then one word a vertex: 11 and 11 bits of
  normal folded on an octahedron, 10 of depth. 42 kinds take 15.5 MB, and as a channel would 62. It runs only for a style with
  `Round` or `ClumpShade`. Wood keeps its normals.

#### Nothing grows under me

A `PlantBlocker` acts for the parts of its parent, or of all things with its `Tag`. `Margin` is 0 to 4 m (0.1), `Shape` is
`Parts` or `Bounds`, one box for a whole model, `Trees` (over 3 m) and `GroundCover` choose what goes.

**A plant goes when the first 4 metres of its stem would pass through a box.** So a floor on the ground clears all, a cellar
or a bridge 5 m up nothing, an awning at 2.5 m only trees, and a tree house keeps its tree.

- Boxes are 48 byte rows, filed by 4 m cells of the world (FU4) in `RunSpace`. A change sends its rows and cells.
- A box carries when it was set or let go, and the row of one let go stays for half a second. A box that moves leaves such a row
  behind and keeps its own start, so what it newly covers is gone at once, inside it.
- `IsBlocked` is the same test on the CPU, in the tick. Within 1 mm of an edge they may differ.
- At most 131,072 boxes, the next is refused. At most 1,024 move in a tick, the next waits. Both counted, said once.

#### How a plant leaves and comes

One way and one time, for blockers, placement rules, water and size steps: **leaf by leaf, in half a second**, by the fade that
levels have (FK14). What comes is whole after the first half, what goes starts then.

- **Rows that change:** `SwapBatches` keeps the old batch beside the new one for half a second. A plant in both shows
  the same leaves in the same places, and one that changed shape crosses over as levels do.
- **What a row carries:** a batch its start in seconds, negative when it leaves, in `Position.w`, which is 0 today
  (`FoliageDevice.cpp:1061`). A box the same, a plant nothing. The cull writes the share, 7 bits, above the 23 bits of the
  plant's number, so a level's fade runs on beside it.
- **Cost:** the new batch is sent as today, the old one's row of 80 bytes at the start and the end. The changed batches are drawn
  twice and hold their old rows (32 MB for a million) for half a second. The sun's kept maps are drawn
  again meanwhile. The triangle budget counts both. Where the device has no room the old batch goes at once, counted.
- **What decides does not fade:** it changes in the tick.

#### Wind and touch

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
It is a resource and no [hook](../engine/ENGINE_HOOKS.md), because sound acts on it.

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

### Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| style rows, ramps, fields | device: 64 B a species, 4 KB and at most 171 KB a style | writer of the property or graph | still 0, else that style | shown |
| boxes and cells | CPU, and a copy on the device | the write of a part, tag or blocker | still 0; a house of 30 boxes about 4 KB | **decides** trunks and queries on the CPU |
| local gusts | uniform, 16 rows of 48 B | mover, source, script | 768 while one lives, else 0 | shown |
| contacts | CPU | collector | 0 | shown, heard |

Graphs draw on the device, or on a worker without one. The crown pass runs on workers, one mesh each. Boxes run on the world's
thread in the tick, trunks at their due tick as today, contacts in `CollectFoliage`. A server holds
boxes and trunks only. State hashes are equal at 1, 3 and all workers.

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.foliage.style_bytes` (new), `render.foliage.blocker_bytes` (new) | the uploads of `FoliageDevice::Prepare` | bytes | V3: 0 in a still view |
| `render.foliage.triangles_most` (new), `render.foliage.batches_left` (new), `render.foliage.batches_leaving` (new) | the walk that sizes buckets | count | P1, B0 |
| `foliage.blocked_boxes` (new), `foliage.boxes_refused` (new) | the box table | count | limits |
| `foliage.contacts` (new), `foliage.contacts_lost` (new) and a span of that name | the collector | count, ms | C1 |

The report is `just bench suite.engine.render.bench.foliagelook` (new): the three sizes and a full device
(8 fields of 1,048,576), `Natural` and `Painted`, 0 and 131,072 boxes, by turns.

### Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| lean of `WindSway` | replace. `Blow` for parts calls it too (`engine-vertex.glsl:115`), so parts keep length as well | FU1 under 1 % | W1 |
| things press only where a trail is | delete | trail tests pass | C1 |

### Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | row, leaf alpha, `Wrap`, `Sheen`, shade colour; the bench and its counters | `Natural` differs in 0 pixels. `Painted` mesh and impostor within 0.05 in mean colour, sun on 3 sides, in a mirror too | `just render-check "[foliage]"` | 0.10 ms at 100,000 | a capture or decal needs that alpha |
| L2 | ramp, field, gust tint, on ground, turf, haze and `GetGroundColor` | meadow and ground within 0.04 where plants end; haze and raster means within 0.05; 0 bytes when still | `just render-check "[foliage]"` | 171 KB a style | pictures in the vertex stage cost over 0.1 ms |
| L3 | crown pass, `Round`, `Rough`, `Upright`, `ClumpShade`, `EdgeFade`, baked too | an imported cross-card tree: 12 of 12 clumps, cover within 3 % at 0, 15 and 30 degrees, atlas accepted | `just render-check "[impostor]"` | 3 ms a mesh on a worker | a third of 20 real trees finds bad clumps: a mark in the mesh |
| L4 | `OwnShade` | at 0 under 3 % of lit leaves are dark by their own crown, the ground's shade 0 pixels off | `just render-check "[crowns]"` | 0.05 ms | FU5 fails: keep 1 |
| B0 | leaving and coming | swapping a batch for its own copy differs in 0 pixels in 40 frames; a tree taken out goes over 12 frames or more at 60 a second, as mesh, impostor and shade; 80 bytes a batch at start and end | `just render-check "[foliage]"` | 0.05 ms in the cull at a million | over it: beyond 40 m they change at once |
| B1 | boxes, tag, cull, crown map, sun maps, rays | 4,096 houses, 122,880 boxes: 0 stems in them; one house moved sends under 16 KB and the plants are back in 0.5 s; still sends 0 | `just render-check "[foliage]"` | 0.20 ms at a million | over 0.4 ms: a mark a batch first |
| B2 | trunks and queries, on a server too | trunk gone in the tick after the write, back when it goes; `GetPlantsNear` and placement's `GetRows` agree; hash equal at 1, 3 and all workers | `just test` | 0.1 ms a tick for 30 changed boxes | chunks near a change cost over 1 ms: a fixed count of chunks a tick |
| W1 | lengths, of imported meshes and of parts that `Blow` moves. Grown plants get theirs from the curves of S2 | stems of 0.5 to 20 m at 30 m/s within 1 %, a gust travels as before, no jump at the impostor | `just render-check "[foliage]"` | 0 | FU6: then channel 2 with `plant-graph` |
| W2 | local gusts and `WindSource` | a blast bends grass and trees outwards at 10 m, nothing at 2 radii; 0 cost without one | `just render-check "[foliage]"` | 0.2 ms with 16 | over: 8 gusts |
| C1 | movers, grid, rows, reader and signal | a body through 100 crowns gives 100 `Enter` and 100 `Leave`; leaf area within 20 % of the mesh's; standing still gives 0 rows | `just test` | 0.10 ms | FU7 |
| C2 | `TouchPlants`, `Land`, wakes in crowns | 1,000 strips a frame, rows past 256 a frame merged and counted, crowns move in the frame after | `just test` | 0.3 ms | over 0.6 ms: 256 strips |
| P1 | triangle budget: count, then `FoliageFrame::Detail` down with a gap of 20 % before it goes up, then furthest batches | the full device of the bench: over 32 million triangles with the budget off, or the test fails, and under with it on; levels do not flicker in 600 still frames | `just bench suite.engine.render.bench.foliagelook` (new) | 0.02 ms CPU | a level flickers: leave out batches only |
| P2 | three rounds: what the new overdraw view says, plants behind the depth pyramid that parts ask (`GeometryNodes.cpp:895`, `RenderOcclusion.cpp:223`), nearest batches first | all plant passes under 0.5, 4 and 5 ms at the three sizes, `Natural` 0 pixels off the picture after W1 | `just bench suite.engine.render.bench.foliagelook` (new) | | a round gains under 5 % |

L1 is first: if near and far part there, the styles end. B, W, C and P1 stand alone. Each slice brings its panel, guide and
skill row.

The walk: copy `Painted`, walk from a leaf to 500 m away and see one colour. Drop ten tagged houses, move one, delete one. Fly
through the wood, set off a blast.

### Not doing

- Contacts that a server's rules read: `GetPlantsNear` answers that.
- `Wrap`, `Sheen` and shade colour in `PathTraced` and `reference-trace`, which take colour and normals only.

### Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| a `Clear` ball for each house | 1,024 a layer | round, batches made again, and authored fields have none | |
| plants that sink or shrink as they leave | | impostors have one size, crowns slide through each other | |

### Sources

1. [Self Shadow](https://blog.selfshadow.com/page/10/) has one factor 1 + w; the integral over the sphere gives the second.
