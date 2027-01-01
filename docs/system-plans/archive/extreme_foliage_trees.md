# Extreme foliage and trees plan

**Status: decided, for v0.29, not started.** Branch: new (+ faster). Checked against `397fac5eb` on 2026-12-31. Nothing here is built.
Keeps rules V1 to V10 of [the video page](../video-features.md).

Tags: `[U]` the user said it, `[M]` measured here, `[C]` read in code, `[W]` from the web, `[E]` worked out from `[M]` and
`[C]`, `[G]` guess with a probe in Unknown. **Every limit is a target** until a slice measures it.

## Goal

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
| E7 leaf pictures, all kinds | 12 MB, 8 with [packed maps](../extreme_packed_pbr.md) | 16 kinds | none, drawn by arithmetic |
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

## Decisions for you

**Settled on 2026-12-31: the user took every recommendation, D1 to D5** `[U]`. The last column says what was turned down.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May the plants of old worlds look different? | yes. Place, size, trunk and seed stay exactly; branches and leaves get the new look | both ways are kept alive, at twice the work for ever |
| D2 | How many shared branches has a tree species? | eight big limbs, turned, scaled and bent differently. You see four and eight at 3 m first (U4) | more memory, about 25 KB each, no more time |
| D3 | Coral and sea plants too? | yes: two new forms in the generator, moved by swell instead of wind. The Reef demo changes over only when ours look better | coral stays a script's mesh and takes no part |
| D4 | Does a storm tear leaves off? | no: leaves fold and stream, as real ones do first. A tree that is stripped is another plan | one more state for every tree, saved and sent |
| D5 | Can an author hand in leaf pictures? | yes: base colour with alpha, normal, roughness, height. The engine's own are baked by arithmetic, no files | all leaves look like ours |

Assumed, say if wrong: imported plant meshes keep today's path. Nothing here changes what a server knows.

## Known

Files are in `mono.engine`: shaders in `resources/shaders`, `Foliage*` in `render/src/foliage` unless said. All `[C]` or `[M]`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | plants on the card | `FoliageDevice.hpp:60`, `foliage-cull.comp` | 32 bytes a plant, 16,384 a batch, 8,388,608 held. Culled on the card for each eye into (level of a species) lists | near plants go on to the pose pass |
| K2 | draws | `FoliageDevice.cpp:2543`, `foliage-args.comp` | one indirect draw for each piece of mesh, level and individual, each its own call, with colour, roughness, cut and light through set by uniforms between them | one call with many draws for all leaves; those four numbers move into the species row, 16 bytes beside the 64 of foliage look |
| K3 | a drawing with no vertex input | `FoliageDevice.cpp:371` (`Square`), `foliage-impostor.vert:29` | impostors already read all from buffers and have an own small index buffer | the pattern of leaves |
| K20 | many draws in one call | `mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:5565`, `mono.vendor/sdl/src/gpu/metal/SDL_gpu_metal.m:2923` | Vulkan draws them at once or loops, Metal loops, D3D12 is not used. There is no count buffer, so empty draws are walked | nothing; S1 measures 1,000 empty ones |
| K4 | storage buffers | `FoliageDevice.cpp:285`, `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 6 of 8 in `foliage.vert`; the cull reads 4, writes 2 | see Bindings |
| K5 | corners | `PlantGeometry.hpp`, `editable-attributes.glsl` | 32 bytes + two channels of 16 = 64 a corner, the channels found by a binary search in the shader | leaves have no stored corners |
| K6 | wind | `wind-sway.glsl:19`, `foliage-plant.glsl:90` | travelling gusts; a corner moves by lean and shake painted on it. Whole branches never turn. At 30 m/s a 1 m plant gets 70 % longer (U1 of [foliage look](foliage-look.md)) | replaced for grown plants |
| K7 | motion | `FoliageDevice.cpp:2632`, `nodes/UpscaleNodes.cpp:249` | in frames that build up over time, levels that move over 0.05 pixel are drawn a second time, each corner's wind worked out twice | levels 0 to 2 write it in the first drawing. Level 3, impostors and imported meshes stay |
| K8 | a target nobody else reads | `nodes/GeometryNodes.cpp:637`, `capture/DataCapture.cpp:22`, `foliage-surface.glsl:15` | the eighth target, `MeshUv`, two 16 bit floats, read by data capture only. All 8 are taken. Bark is marked like any part | carries motion where a grown plant stands, wood too, told by a mark in the alpha of the emissive target that foliage look also uses |
| K9 | the look of a leaf | `foliage-detail.glsl`, `foliage-spray.glsl:225`, `foliage-surface.glsl:15` | ribs, veins and cut-outs by arithmetic for each pixel. One picture bound | becomes the recipe of the baked sheets |
| K10 | light of a leaf | `deferred-lighting.glsl:232`, `highlight.glsl:59`, `surface-planes.glsl:50` | light through, share of the crown's shade, a mirror for crowns. `occlusion = material.b * occlusionImage`: a plant is darkened twice | the darker of the two for leaves |
| K11 | wetness | `engine-wet.glsl:60`, `engine-rain.glsl:33` | darkens, smooths, adds a film, asks how open to rain a place is. For parts only | plants call it |
| K12 | sharp shade | `docs/engine/SUN_SHADOWS.md` | `Lighting.FineShadowDistance`: 1 cm a texel at 12 m, off by default; 9 cm else | leaves cast into it through their sheets |
| K13 | the skeleton of a tree | `vegetation/src/GrowBranched.cpp:63`, `:107`, `:117` | limbs with points, radii, order 0 to 2, parent, place on it; leaf sites. Hidden, melted into meshes | its numbers leave as tables |
| K14 | levels | `vegetation/src/Publisher.cpp:25` | trees at 1.4, 3.5 and 7.5 sizes away, ground cover at 8, 20 and 38 m, then impostors | the first three draw parts |
| K15 | individuals | `vegetation/include/engine/vegetation/Placement.hpp:42` | 6 a species, each four whole meshes | six lists of placements over one pool |
| K16 | whole meshes used elsewhere | impostor bake, crown numbers, `raytrace/RayPlants.cpp:11`, `vegetation/src/Authoring.cpp:55`, `script/src/VegetationService.cpp:219`, `mono.studio/src/VegetationPanel.cpp:281` | read the finest mesh, or any level a script or Studio asks for | melted from the same parts, on demand |
| K18 | the way from generator to renderer | `scene/include/engine/scene/foliage/FoliageField.hpp:184` | `render` does not link `vegetation`; levels travel as mesh names in a component of `scene` | the component also names parts |
| K19 | plants in other pictures | `nodes/SurfaceNodes.cpp:206`, `nodes/ShadowNodes.cpp:478`, `nodes/WormholeNodes.cpp:1709` | mirrors, the fine sun map and wormholes cull their plants late, inside their own passes; a rule of `render/AGENTS.md` | they pose their own rows |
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
triangles in 4.17 ms ([impostors](../../engine/IMPOSTORS.md)): 7 to 11 thousand million a second over that page. Plants cost triangles, not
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

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | which plants and levels hold the triangles of the three views? | E1. Oaks in levels 0 to 2 would be half a million in view, the views take 8 to 12 million `[E]` | S0: indices by species and level, read from the argument buffer | under a third in levels 0 to 2: E1 rests on motion alone, and ground cover comes before trees | open |
| U2 | what do pulled corners cost against stored ones? | the whole way | S1: one species both ways, by turns, equal triangles | over 1.15 times: leaves are written out as corners by the pose pass | open |
| U3 | how much of `velocity` is plants? | E1 | the views with wind and in calm, by turns, twice | under 0.25 ms: S6 falls | **Nearly all** `[M]`: 68 and 34 ms with wind, 0.08 without (slope, beech hall; 1280 by 720 on the small AMD chip, as the big card was taken). Waterfalls not measured |
| U4 | do shared limbs look repeated? | D2 | four and eight parts at 3 m, five oaks in a row | seen at eight: parts of each age, then unshared limbs with leaf records, 4 MB a species `[E]` | open |
| U5 | do leaf sheets shimmer or thin out far off? | V9 | S3: leaf cover of each mip against the full picture, 600 frames of slow flight | over 3 %: cover kept by each mip's own cut | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | skeleton | parts, leaves, placements | tables of Records | `vegetation` | once a species, on a worker | today's meshes |
| join | parts | flat mesh | the same parts melted, for level 3, impostor, crown numbers; any level for scripts, Studio and `reference-trace` | `vegetation` | on demand; kept while somebody holds it, as today | grown again |
| join | generator | renderer | parts, leaves and placements, declared in `scene/foliage` as `PlantParts` (new); the species names one, the renderer sends it by hash | `scene` | once a species | today's meshes |
| join | mirrors, wormholes, fine sun map | poses | each poses its own rows after its own cull, big limbs only, counted in E3 | the picture | in its pass | level 3 |
| join | planets | wind and weight | down, and the plane the wind blows in, come from the place's own up | pose pass | each frame | the world's y |
| join | data capture | motion | a frame that records `mesh_uv` keeps the old second drawing | capture | that frame | - |
| join | [plant graph](../plant-graph.md) P7 | here | drawing shared branches is **this** plan's; the graph only fills the tables. Its index table and part rows are not built | this plan | its P7 | recipes fill them |
| join | [foliage look](foliage-look.md) | here | its style row at the end of the species row, its boxes in the cull. Its W1 (lengths) comes with our curves for grown plants; it keeps imported ones | each its own | any order | `Natural` |
| join | [shadow pages](../shadow-pages.md) | posed rows | the same poses for each area of shade | this plan | SP4 | four maps of today |
| join | [packed PBR](../extreme_packed_pbr.md) | leaf sheets | smaller sheets, same reader function | that plan | any | plain BC7 |
| join | trample, bodies | leaves and wood | `FoliageTrodden` as today, live, after the pose | today's | each frame | upright |
| join | rain | leaf surface | film, openness to rain, a drop's place | `render` | each frame | dry |
| join | [water](../../engine/WATER.md) | sea plants | swell and current at the root | `render` | each frame | still |
| link | visible row | pose | a slot number, good for one refresh | pose pass | - | never outlives it |

Not touched: physics and trunks, replication, saves, placement, planets' rows, sound, HLOD.

## Model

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

**Bindings.** Leaves: visible, poses, placements, leaves, species, plants, batches, trample = **8 of 8**, so foliage look keeps its row inside
the species and nobody may add another. Wood: the same with channels in the place of leaves. Cull 4 + 2 as today. Pose: visible, plants, batches,
species, placements read, poses and buckets written = 7.

### Leaf pictures and light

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

### Rivals

| idea | why it loses |
|---|---|
| each corner walks its parents (Habel 2009, Pivot Painter) | an oak would have 60,000 corners and has 335 curves. Kept as the way for chains of 1 |
| bones as on characters | the same poses, but stored corners with weights: 64 bytes and more a corner |
| the pose pass writes finished corners | 24 bytes x 9 x 60,000 leaves = 13 MB an eye. The fallback of U2 |
| mesh shaders | SDL's GPU interface has none |

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| shared limbs | trees with over 8 big limbs | shared twigs | the row would weigh more than the leaves it saves |
| one row for each branch | level 0 | rows for each leaf | 6,600 x 48 bytes an oak |
| 8 to 10 bits | rest shape | under 16 bits for a pose | it steps by pixels |

## Placement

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

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.foliage.triangles` (new) by level | arguments, read back late | count | U1, E1 |
| `render.foliage.posed` (new), `render.foliage.posed_full` (new) | pose pass | rows | the three sizes |
| `foliage.pose` (new) | pose pass | GPU ms | E3 |
| `render.foliage.leaf_bytes` (new), part and sheet bytes | upload, bake | bytes | E5 to E8 |
| view "Plant levels" (new) in Viewport Diagnostics | leaf surface | colour | levels for each branch |

Counters are always on. Reports: `just bench suite.engine.render.bench.leaves` (new) for the three sizes, by turns against
the old way while it lives, and `just bench demo.wildforest`.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| levels 0 to 2 as whole meshes of grown plants | replace by parts | bytes of E5 | S4, S5 |
| lean and shake painted on grown plants | replace by curves; imported meshes keep them | no writer left in `vegetation` | S5 |
| plants drawn a second time for motion | delete for grown plants | `velocity` counts none | S6 |
| leaf arithmetic for each pixel | modernise: runs once, in the bake | `foliage-detail.glsl` read by the bake and by bark only | S3 |
| the product of two occlusions on leaves | replace | fern picture | S3 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S0 | run setup: baseline by turns with a quiet card, counters by level, owners of files, brief | U1 answered; P1: the counters equal a sum on the processor of the same argument buffer | `just render-check "[foliage]"` | 0 when off | the views need over 2 days to measure steadily: go on with one view |
| S1 | the riskiest: curve in both languages, records, leaves without corners, **one** broad plant with real leaves (Elephant Ear) and one tree crown with unshared leaves, its branches standing still; `PlantParts` from generator to card | P2: C++ and card agree within one step of the record. P3: length within 0.5 % at 30 m/s. P4: equal triangles cost at most 1.15 times stored ones. P5: 0 processor work for leaves | `just render-check "[leaves]"` (new) | 0.05 ms for 100,000 leaves over today | U2 fails and written corners cost over 0.5 ms: leaves stay meshes, S3 goes on |
| S2 | pose pass, chain of 4, shelter, weight, joints; wood on the same poses | P6: joints open by at most one step of the pose, 0.44 mm on a tree of 29 m, in any wind. P7: in 15 m/s the lee side swings at most half as far as the windward side. P8: E3 and E8 | `just render-check "[leaves]"` | 0.10 ms at 65,536 rows | over 0.2 ms: O1 at once |
| S3 | sheets, their bake, normals, shine, light through, wetness, shade, occlusion | P9: U5 under 3 %. P10: wet against dry at noon, roughness and colour as `ApplyWetness` says within 2 %. The fine map's limit of E2. P11: ground under a fern at most 10 % darker than its sun map says. P12: pictures beside the user's six | `just render-check "[leaves]"` | 0.10 ms at 1080p | bake over 5 ms a kind |
| S4 | the pool of limbs for the 30 trees, levels for each branch, flat mesh from parts | P13: E5. P14: 5 oaks in a row, no limb pointed out as the same by a fresh judge at 3 m. P15: impostor and level 3 within today's gates. P16: trunks bit equal | `just render-check "[impostor]"`, `just test` | growing not slower | U4 |
| S5 | the other forms: bushes, flowers with many stems, ferns, palms, grass; then coral and sea plants (D3) | P17: 70 of 70 species on their row of the path table. P18: a script's stiffness and gravity show in the next frame, junk is clamped | `just render-check "[foliage]"`, `just test` | E1 | a form looks worse than today: it stays as it is, listed |
| S6 | motion in the first drawing | P19: motion of 1,000 points within 0.1 pixel of the old pass | `just render-check "[foliage]"` | 0.05 ms | the target cannot be told from a mesh coordinate: the second drawing stays |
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

## Not doing

- Collisions with leaves and single branches; felling and ageing: [plant graph](../plant-graph.md).
- Painted styles, clearing, blasts and contacts: [foliage look](foliage-look.md).
- Real leaves in mirrors by rays, before rays in hardware.
- The fur of animals. It asks for curves at each pixel, not for corners; only the curve function could be shared.

## Changed from the note

| the note | the plan | why |
|---|---|---|
| wetness as a map | a mix | the user's own second thought, and the engine has the mix |
| the whole tree one packed array of curves | leaves in shared parts, placements for each individual | 22 times fewer leaf rows for an oak, one more link to walk |
| a recursion on the card | a loop of at most 4 | the card has none, and no plant needs more |
| 8 or 16 bits | 8 to 10 at rest, 16 in motion | measured |
| blend between frames | for branches, on weak cards; not for leaf shake | measured |

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| poses in 10 bits | 4.2 mm a step | 2 pixels at 2 m | the branch is over 8 m off |
| leaf shake blended from 10 Hz | 10.6 % of its swing | jerks | never, it costs nothing to work out |
| a wetness picture for each leaf | 5.6 MB for 16 kinds | rain is one number and a place | - |
