# Parallax occlusion and real relief plan

**Status: decided, for v0.29, not started.** Branch: new. Checked against `1e13cfa8e` on 2027-01-02. Nothing here is built.

Tags: `[U]` the user said it, `[M]` measured, `[C]` read in code, `[W]` from the web, `[E]` worked out from the others,
`[G]` guess with a probe in Unknown. **Every limit is a target** until a slice measures it.

## Goal

Stones stand out of a path, bark has deep plates, moss lies thick on a log and the ground rolls in small hills, near the eye,
with no model made for any of it `[U]`.

**The blunt answer.** Parallax occlusion mapping is one of three tools, and it cannot do all of this alone. It moves the picture
inside a flat triangle. It makes stones and bark look deep, but the outline stays straight and nothing can be stood on.

| what | tool | outline | collides |
|---|---|---|---|
| pebbles, stones, clods, bark, moss cushions, up to 0.15 m deep | **march**: the pixel walks through a height map | stays flat | no |
| the same within about 16 m, and mounds up to 0.3 m | **fine mesh**: the card cuts near triangles small and moves them | real | no |
| small hills, 0.2 to 3 m high and at least 4 m wide | **hummocks**: part of the ground's own height | real | **yes, at no extra step** |

Real uses: a cobbled yard and a river bank; the trunks, rocks and fallen logs of a wood; a wood floor that rolls.

| reference `[U]` | we take | made by | we leave |
|---|---|---|---|
| farm yard, lane, river bank, flat on the left and deep on the right | stones that hide each other and hold their own shade | march, then fine mesh | the straw, which is real blades |
| wood with a fallen log | bark plates, a ragged edge of moss, rolling ground | march and fine mesh; hummocks | clover and ferns: leaf sheets of [extreme foliage](extreme_foliage_trees.md) |
| mossy arch | deep bark at the roots, thick cushions | march and fine mesh | the shaggy coat (`engine.Fur` does it today) and moss that hangs down: strands. A height map holds one height a place, so it can do neither |

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| B1 march on ground | 0.25 ms card on top | `Island`, eye at 1.8 m, 1920x1080, RTX 4090, `release` | ground with maps takes 0.34 ms in all, on "a desktop GPU", `-O2` `[M]` ([smooth terrain](../engine/SMOOTH_TERRAIN.md#how-it-is-drawn)) |
| B2 relief window | 0.05 ms card at 10 m/s, 0 when still; 6 MB | the same | none |
| B3 march on parts and trunks | 0.15 ms card | a wood, 20 trunks within 15 m | none |
| B4 fine mesh | 0.35 ms card, 40 MB | ground and trunks within 16 m | none |
| B5 a world that uses none of it | 0 ms, 0 bytes, equal pictures | all demos | - |
| B6 hummocks | a height costs at most 1.15 times today's | `engine.scene.bench.terrain-ground` | 0.96 us a place on `Isles` `[M]` (the same guide) |

## Decisions

Settled on 2027-01-02: the user took the recommended answer to all four `[U]`.

| # | question | decided | otherwise |
|---|---|---|---|
| D1 | May old worlds look deeper by themselves? | no. A material without a depth keeps today's look. The demo materials get theirs, since their depth is already written down (K8) | every world with a height map changes unasked |
| D2 | Do small hills collide? | always. Feet that sink to the knee in a hill look broken | a switch, and two grounds to keep apart |
| D3 | Does relief under 0.3 m collide? | no. Bodies stand on the highest stones, and hollows lie under them | collision at 0.125 m round each body: 64 times the cells a square metre of today's 1 m `[E]`, equal on server and client. A plan of its own |
| D4 | Fine mesh in v0.29 or later? | in v0.29, last. Without it outlines stay flat, and your two woods are all outline | march and hummocks alone, about two thirds of the look `[G]` |

Assumed, say if wrong: the depth is a length in metres, not a strength; it is saved and sent like any property of a material; it
works in mirrors, doorways and wormholes; a browser or weak card may turn it off and loses only depth.

## Known

Shaders are in `mono.engine/resources/shaders/`, the rest in `mono.engine/`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | one-step parallax on parts | `opaque-eligibility.glsl:44`, `surface-shading.glsl:435` | reads the height **once** and shifts the picture `[C]`. Stones never hide each other | one shared march in place of both copies |
| K2 | its strength | `render/src/RenderInstances.cpp:1042`, `render/src/nodes/GeometryNodes.cpp:502` | fixed at 0.04 of a tile, for every material `[C]` | metres, by the material |
| K3 | `Material.HeightMap`, or a channel of `PackedPbrMap` | `scene/include/engine/scene/materials/MaterialRef.hpp:83` | saved, sent, imported `[C]` | `HeightDepth` (new) beside it |
| K4 | switch `Displacement`, bit 512 | `scene/include/engine/scene/content/RenderFeatures.hpp:33` | world, camera and part can refuse it; on by default `[C]` | nothing |
| K5 | height of the ground's maps | `terrain-layer.frag:29`, `engine-ground.glsl:264` | in the alpha of the colour array. Only decides which layer covers the other `[C]`: **ground has no parallax at all** | read by the relief window |
| K6 | reading ground | `engine-ground.glsl:124` | 4 layers, 3 sides, 2 patches, 2 sizes: up to 48 places, each from 2 maps `[E]` | never in a march step |
| K7 | ground cells | `VoxelSize`, `scene/include/engine/scene/terrain/SmoothTerrain.hpp:56` | 1 m, one mesh for picture and collision `[C]` | nothing |
| K8 | depth of the demo grounds | `builtin_demos/shared/source/ground/make.py:147` | `relief` in metres: stones 0.14, pebbles 0.11, woodland 0.085, track 0.045, cliff 1.0, crag 2.4 `[C]` | handed on to the material, held at 0.15 for the march |
| K9 | pass order where far grass grows | `render/src/terrain/TerrainDevice.cpp:295` | depth first, then colour where the depth is `EQUAL` `[C]` | both turns give one depth, or none is written (U1) |
| K10 | depth written by a pixel | `terrain-woods-shell.glsl:13` | `depth_less`, since far is 0 here. The shell of far woods does it `[C]` | the pattern to copy |
| K11 | depth of a plant's impostor | [impostors](../engine/IMPOSTORS.md#the-depth-of-a-plant) | writing it drew far trees before near ones on an RTX 4090 in four of ten runs `[M]`; cause unknown | impostors stay out. U1 repeats that run here |
| K12 | small shade from the sun | `contact-shadow.glsl:10` | a march of 12 steps over the depth image `[C]`. Relief that writes depth is shaded by it for nothing | nothing |
| K13 | bark | `foliage-detail.glsl:76` | arithmetic in the pixel, colour and normal, no height map `[C]` | baked to one tile for each kind of bark |
| K14 | moss as a layer | `MaterialLayer` with `Blend` `Height`, field `engine-surface.glsl:25` | joins two looks by height `[C]` | its height reaches the march |
| K15 | triangles cut on the card | `tessellate.comp:17`, node `tessellate` | cuts each triangle evenly, **moves nothing**, takes no packed mesh, and one factor for a whole thing `[C]` | the start of the fine mesh |
| K16 | shader stages | `mono.vendor/sdl/include/SDL3/SDL_gpu.h:1020` | vertex and fragment, and compute apart: no tessellation or mesh shaders `[C]` | cutting is done in compute |
| K17 | shape of the ground | `scene/src/terrain/SmoothTerrain.cpp:290`, `:296` | land, then rivers, then roads and pads `[C]` | hummocks go between rivers and roads |
| K18 | slots | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 16 samplers and 4 uniform blocks a stage; wooded ground has no block left ([card simulation](card-simulation.md), K22) | the window's numbers go into the block `TerrainColours` |

Today one can already make small hills that collide, with `Terrain:FillHeights`. They are edits, about 3 MB for 512 by 512 voxels
`[M]`, and not a setting.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | may ground and parts write a depth, on this driver, and for how much? | shade, feet and upscaling all read depth | 40 s of `Island` and of a wood, written and not, both runs ten times; count frames whose depth jumps by over 1 m | one jump, or over 0.1 ms: no written depth, and the march makes its own sun shade in 6 steps | open |
| U2 | steps that are enough | the cost of the march | a plane with the heights of `stones` beside a real mesh of them, 8, 16, 24 and 32 steps at 90, 45, 20 and 10 degrees | the fewest with 95 % of pixels within 5 mm | open |
| U3 | does one window of heights look like the ground? | the march must meet the picture drawn on it | draw the window's height against `GroundMaterial`'s own at 10,000 places | over 2 mm apart: the window also keeps which layer and patch won | open |
| U4 | do plants and props float over hollows? | relief goes inward, so tops stay where they were | 30 pictures of grass, ferns and crates on `stones` at 0.14 m | a gap over 1 cm: roots are set down by half the depth | open |
| U5 | does the far look of a trunk match the near one? | no pop where the march fades | one trunk from 2 to 40 m, frame by frame | a step over 2 of 255 in the mean: fade by pixels of depth, not by metres | open |
| U6 | triangles of the fine mesh that are drawn | B4 | 3 rings of 320 by 320 cells, 512,000 triangles `[E]`, culled by 1 m cells | over B4: the first ring at 4 cm, not 2.5 | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | material asset and its `.mat` | `Material` | `HeightDepth`, metres, 0 to 0.3; 0 is today's look | material | load | old files read 0 |
| join | layers of the ground | relief window | height in metres, top side only | render, for each eye | the strip the eye moved into | not there yet: flat |
| join | relief window | [prints](card-simulation.md) (S10) | feet and wheels press into the same window, one texture and one march | the window, this plan | before the ground is drawn | whoever is built first makes it |
| join | ground march | contact shade, ambient shade, decals, upscaling | depth of the place met | G-buffer | the same pass | U1 says no: they see flat ground, as today |
| join | march | mirrors, doorways, wormholes | the same function, the picture's own eye | `surface-shading.glsl`, `terrain-forward.frag` | each picture | ground jumps as an eye goes through a mouth |
| link | a mouth within 8 m | relief window | a second window on the far side, at most one | render | while near | flat through it |
| join | trunks, rocks, logs | fine mesh | source triangles, cut and moved on the card | render | once, kept while near | the plain mesh is drawn |
| join | hummocks | rivers, roads, collision, `FindGround`, plants | one height function on every machine | `scene/terrain` | recipe change | there is no second copy to be stale |
| map | bark arithmetic | a height tile of 256, one for each kind | lossy, by content hash | plant bake | load | K13 as today |
| join | [packed PBR](extreme_packed_pbr.md) | height maps | BC4 at half size: 0.14 m in 256 steps is 0.5 mm `[E]` | that plan | bake | plain maps work |

Not touched: physics of small relief, replication beyond a property, audio, saves beyond a property, planets' far pictures. Rays
keep flat ground with its normals, and sun shadow maps keep the plain mesh: both are at most 0.3 m off.

## Model

**Rule:** what a body can stand on is the ground's own height, what only an eye can see is relief, and relief only goes inward from it.

So a new case answers itself. A hill is ground. A stone of 10 cm in a path is relief. A boulder is a part with a collider, and
its cracks are relief.

```
height map, metres ---- parts, trunks ----------------> march in the pixel -> colour, normal, depth
ground layers -> relief window (2 levels) ------------> march in the pixel -> the same
                 1,024 square: 16 m across at 1.6 cm, 64 m across at 6.3 cm
either one ------------------> cut and move triangles near the eye -> G-buffer with a real outline
land -> rivers -> hummocks (new) -> roads and pads --> the one mesh that is drawn and collides
```

- **March.** Even steps to the first place under the relief, then a few halvings of that last step. 8 steps seen from above, 24
  along the ground. Depth fades to none where it is under a pixel, so far ground costs what it costs today. Normals and colours are
  read once, with the gradients of the flat place, or seams of mip levels show.
- **Ground does not march through its layers** (K6). The window holds the height they make together, and a step reads one texture.
  The window lies flat, so ground steeper than 45 degrees fades to today's look.
- **Fine mesh.** Inside it the march is off. At its outer ring the movement is zero and edges are cut as their neighbours are,
  so there are no cracks. Meshes with hard edges, such as a box, would tear open there: they get the march alone.
- **Hummocks.** `HummockHeight` (new), 0 to 3 m, and `HummockSize` (new), 4 to 64 m, on `Terrain`. Smooth noise from the seed, with
  `+ - * /` and `floor` only. None within 4 m of a river; roads and pads cut through them. At least four cells wide, or the mesh
  cannot show them.

Rivals: **march alone** has no outline, and nobody can stand on it. **Fine mesh alone** needs a triangle every 2 cm out to
60 m. **Smaller voxels** give everything collision, for 16 times the cells of ground at 0.25 m. **Cone maps** step faster, but need
a second map baked for each height, and the window changes as one walks.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| even steps, then halving ([GPU Gems 3, ch. 18](https://developer.nvidia.com/gpugems/gpugems3/part-iii-rendering/chapter-18-relaxed-cone-stepping-relief-mapping)) `[W]` | relief under 0.15 m | `discard` at a tile's edge for an outline | holes in all that shares the tile |
| `depth_less` ([conservative depth](https://developer.download.nvidia.com/opengl/specs/GL_ARB_conservative_depth.txt)) `[W]` | the depth only goes farther | plain `gl_FragDepth` | the test before shading may be lost `[W]` |
| the contact shade there is (K12) | depth is written | a second march to the sun | paid twice |
| one window for relief and prints | both are on | two windows round the eye | 4 MB and two sets of numbers |

GIANTS did the same in this order: parallax occlusion in Farming Simulator 22
([news](https://farming-simulator.com/newsArticle.php?news_id=238)), then displaced ground that also collides, at 0.125 m where it
was 0.5 m, in Farming Simulator 25 ([interview](https://www.farming-simulator.com/newsArticle.php?news_id=569)) `[W]`.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| `HeightDepth` | material row | property write | 4, once | shown |
| relief window, 2 levels of 1,024 x 1,024 x 16 bit | card, 4.2 MB `[E]` | eye moved, layers or edits changed | under 1 KB | shown |
| fine mesh | card, at most 40 MB | a thing came within 16 m | 36 a mesh part, once | shown |
| hummocks | the height function | recipe | 0 | **decides** |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| window strips | graphics queue, before the G-buffer | nothing | the strip that is new |
| cutting triangles | the same | nothing; the plain mesh shows until it is done | one thing |
| march | pixel | - | - |
| hummocks | terrain workers, as today | - | a chunk |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| span `relief-window` (new), count `relief.texels` (new) | its node | ms, texels | B2; 0 with a still eye |
| `terrain`, `gbuffer` (there today) | their nodes | ms | B1, B3, B5 |
| span `relief-cut` (new), count `relief.triangles` (new) | its node | ms, triangles | B4 |
| view `relief-steps` (new) | debug view | steps a pixel | where the march is dear |

All are read in the frame graph that exists. Cost off: none, since a world without depth records none of the nodes.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| the two one-step copies (K1) | replace by one function in `relief.glsl` (new) | pictures of depth 0 stay equal | S1 |
| the fixed 0.04 (K2) | modernise: the meaning of depth 0 | the same | S1 |
| even cutting in `tessellate.comp` (K15) | keep: a pipeline of a game may use it | `RenderFeaturesDemo` | - |
| bark arithmetic in the pixel (K13) | keep for far trunks, near ones read the tile | P8 | S4 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | march on parts, `HeightDepth`, U1 and U2 settled | P1: 95 % of pixels within 5 mm of a real mesh of the same heights, 30 degrees and steeper. P2: depth 0 draws equal pictures. P3: a doorway and a mirror show the same relief | `just render-check "[relief]"` (new tag) | B3 | U1 finds a jump: go on without written depth |
| S2 | relief window and march on ground, in the view and in pictures | P4: U3 within 2 mm. P5: a still eye writes 0 texels. P6: no frame differs by over 2 of 255 in the mean as an eye goes through a mouth | `just render-check "[relief]"`, `just bench demo.island` | B1, B2 | over twice B1 after one round: near 16 m only |
| S3 | hummocks | P7: picture, collision and `FindGround` agree within a tenth of a voxel; equal bits with 1 and all workers; rivers lie where they lay | `just test`, `just bench engine.scene.bench.terrain-ground` | B6 | over 1.3 times |
| S4 | bark tiles and march on near trunks, moss layers add their height | P8: U5 under 2 of 255. P9: moss over bark stands higher than the bark beside it in 99 % of its pixels | `just render-check "[relief]"`, `just bench demo.mixedforest` | B3 | more than two heights in one march: refuse the third |
| S5 | fine mesh for ground, trunks, rocks and logs | P10: 0 holes in 1,000 random views against a red background. P11: a trunk's outline at 3 m leaves the plain one by 2 cm or more in places | `just render-check "[relief]"` | B4 | over B4 after two rounds: trunks and logs only |
| S6 | demo and three rounds of speed | P12: B1 to B5 in numbers; a fresh judge picks the relief picture in 9 of 10 pairs | `just bench @big` | all | - |

S3 needs no other slice. S4 needs S1, S5 needs S2. Each slice brings its docs, its `skills/` row and its component texts.

**Actors:** player, free camera, spectator, Studio's view, mirrors, wormholes. **Settings:** `HeightDepth` 0 to 0.3, the march uses at
most 0.15 of it; below 0 or not a number is refused as other properties are. `HummockHeight` 0 is off.

**Walk, S6.** A wood like the references: a path of stones between hummocks, a mossy log across it, two trunks close by. Kneel
at the path: stones hide each other. Walk over the hummocks: feet follow them. Put the eye to a trunk: its edge is ragged. Step back
20 m: nothing pops. Turn `Displacement` off: all goes flat but the hills.

## Not doing

Overhangs, hanging moss and shaggy coats. Clover and ferns. Relief in rays and in sun shadow maps. Colliders for relief under 0.3 m (D3).

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| march through the ground's own layers | up to 48 places a step (K6) | 24 steps are over 1,000 reads a pixel `[E]` | never |
| parallax hills | - | no outline, no collision, and the eye goes through them | never |
