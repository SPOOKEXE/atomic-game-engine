# Terrain system plan

**Status: being built for v0.29 since 2027-01-02.** The ground is there, flat and round. This page holds what is added:
T2 and T4 to T8. Checked against `6af6bc6b6` on 2027-01-02. Tags: `[C]` read in code, `[M]` measured, `[W]` a page or
paper, `[U]` asked for, `[G]` a guess with a probe.

| page | what it holds |
|---|---|
| [Smooth terrain](../engine/SMOOTH_TERRAIN.md) | the ground as it works today |
| [Water](../engine/WATER.md), [Vegetation](../engine/VEGETATION.md), [Surface masks](../engine/SURFACE_MASKS.md) | what lies and grows on it |
| [How planets work](../engine/PLANETS.md), [planets plan](planets.md) | round ground, and what it still misses |
| [Procedural generation](procedural-generation.md), [layered generation](procedural-generation.md#part-a-layered-generation) | placing things, regions, and the rules all generators share. T3, rain and crumbling slopes as nodes, is done there |

The ground is one signed distance field: a height function, and sparse bricks where somebody dug or built. The grid of
chunks that a world has with `Smooth` off stays for saved worlds and gets nothing new. `TerrainCore` and
`TerrainRuntime` in `builtin_demos/shared/libraries` stay as script examples and are not a contract.

## Goal

Somebody opens Studio, picks a land from a list, changes its graph while they see each node's picture, draws a ridge and
a river into it, and plays on it: as smooth ground with caves, or as a world of cubes.

| budget | limit | scene, machine, build | today |
|---|---|---|---|
| a height from a graph | 1.2 times the same land in C++ | `Isles` as a graph, `engine.scene.bench.terrain-ground` | 0.96 us for `Isles` `[M]` (guide) |
| world without a graph | same bits, same cost | pinned hashes of all generators | - |
| chunk without a cave, graph without caves | no cost over today's | the same bench | - |
| preview of any node | 512 by 512 in 100 ms, nothing while hidden | Studio, `release` | none |
| one tick of a long edit | 4 ms | `FillHeights` of 1,000 by 1,000 | about 1 s `[M]` (guide) |
| blocks | 0 faces drawn that look away from the eye by group, one changed block on the screen in 2 frames | 256 by 256 by 64 blocks, RTX 4090 | none |
| still camera | 0 bytes to the card, for smooth ground and blocks | any | 0 |

## Known

| # | part | where | what it means here |
|---|---|---|---|
| K1 | a generator is a bare function | `scene/include/engine/scene/content/TerrainGeneration.hpp:44` | it has no context, so a graph cannot be one. `TerrainSnapshot` carries the compiled graph as a `shared_ptr`, as it does `Isles` |
| K2 | the snapshot | `scene/src/terrain/SmoothTerrain.cpp:664`, `:392`, `:413`, `:617`, `:709` | build, `LandAt`, `Heights`, kept ground, signature: all five learn of the graph |
| K3 | a column of 41 by 41 heights, one indirect call each | `scene/src/terrain/TerrainSurface.cpp:1049` | the place for a batch |
| K4 | `GroundPiece::KeyOf` mixes a function pointer | `scene/src/terrain/GroundPieces.cpp:154` | the graph's signature has to be in the recipe |
| K5 | plants call `FindTerrainGenerator` by themselves | `vegetation/src/Sites.cpp:47` | has to read the snapshot |
| K6 | `ang` | `ang/include/engine/ang/Registry.hpp:187`, `Document.hpp:18`, `Compile.hpp:133` | documents, types, versions. 144 to 250 ns a visit: for building a program, never for a place |
| K7 | pictures in nodes | `angview/include/engine/angview/View.hpp:246`, `ui/include/engine/ui/NodeGraphPainter.hpp:21` | the canvas exists, with undo and widgets (`GraphHistory.hpp`, `GraphParams.hpp` of Studio) |
| K8 | equal bits | `scene/CMakeLists.txt:54` | `-ffp-contract=off` a file, `+ - * /`, `floor`, root |
| K9 | cover is rules by slope and height a pixel | `resources/shaders/terrain-weights.glsl` | no generator says what covers its land. `TerrainVertex` of 24 bytes has no room |
| K10 | flat ground is `y - height` in the mesher and in edits | `scene/src/terrain/TerrainSurface.cpp:403`, `TerrainVolume.cpp:906`, `:1059` | caves need a distance there. Round ground has one in batches already |
| K11 | late edits | `scene/src/terrain/LateEdits.cpp:134` | delays, does not split, round ground only |
| K12 | passes that draw ground | `render/src/nodes/TerrainNodes.cpp:31`, `FoliageNodes.cpp:87`, `:171`, `ShadowNodes.cpp:355`, `:519`, `SurfaceNodes.cpp:261`, `:578`, `WormholeNodes.cpp`, `RainNodes.cpp:433`, `DecalNodes.cpp:83`, `raytrace/RayGround.cpp` | blocks join all of them |
| K13 | a map that is baked, packed and published | `.planet`: `ContentForm::Planet`, `game::AddPlanetMapsFrom` | the pattern for baked heights |

Paths are under `mono.engine`.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does a program over blocks of places hold 1.2 times? | the whole of G1 | `Hills` as six steps over 1,681 places against its function, before any other node is written | over 1.5: join noise and sum into one step | open, first in G1 |
| U2 | does a small network give land worth having on a processor? | H2 | train for two hours, 12 pictures in relief beside real land and noise, a judge who is not told which is which | P18 | open, first in H2 |
| U3 | does the network give equal bits on x64 and arm64? | the same ground on every machine | the kernels use `+` and `*` in a written order, no library of the machine; a pinned hash run in CI on both | differs: the node is for a bake alone | open, in H2 |
| U4 | how many chunks and faces has a world of cubes to 1 km? | memory of the card, B2 | count on three presets before the device is written | over 256 MB: fewer shades in corners, larger cubes nearer | open, in B1 |

## Decisions, settled

The user asked for the plan and the build in one go, so these are taken as recommended and can be changed.

| # | question | taken |
|---|---|---|
| D1 | "only the two groups it can see" `[U]` | as many as the eye can see, one to five. Two would leave holes |
| D2 | cubes in the smooth field, or a ground of their own? | of their own: a world has `Smooth`, `Blocks` or the old grid |
| D3 | whose model is `Diffusion`? | ours. The published one only through the bake tool, by the user's own hand |
| D4 | the plugin: script or C++? | a built-in C++ plugin that can be switched off, on public methods that a script plugin can call too. The canvas, undo and previews exist in C++ alone |
| D5 | the references from Discord `[U]` | they are not in the repository and were not found on this machine. Products under "Looked at" stand in for them |

## Joins

| from | to | what crosses | owner | if missing or stale |
|---|---|---|---|---|
| graph text | `TerrainSnapshot` | a `Program`, shared, never changed | `terraingraph` makes, `scene` keeps | old program stays, reason in the log and on the instance |
| baked map | program | a handle by name, its hash in the signature | the store of assets | no ground yet, bodies held as on a planet without its map |
| graph | rivers, roads, pads, islands | heights | the snapshot's order: land, splines and stamps, rivers, roads and pads, edits | - |
| masks | layers, plants, scatter, rays | numbers by chunk, by name | the program | the layer covers nothing, said once |
| graph | planets | nothing. A world with a planet has no flat ground | - | said once in the log |
| blocks | water, plants, [time volumes](../engine/LOCAL_TIME.md), `FindGround`, brushes | the top of a column, solid or not at a place | `scene/terrain/blocks` | - |
| program | [layered generation](procedural-generation.md#part-a-layered-generation) | batches of heights, wear as a node | this page | that plan reads `Program`, and adds its layers as nodes |
| recipe, edits | replication, saving, Studio's undo | text, packed changes | as for bricks today | - |

Not touched: physics solver, sound, weather, navigation, input.

## Placement and instruments

Programs, meshes, caves and the network run on the background workers from copies. The owner's thread asks and lands. The card gets a chunk once.
What decides is made on every machine; masks for the picture, far cubes and previews are only shown.
Spans: `terrain.program` (new, places and ns a place), `terrain.cave-chunks` (new), `blocks.mesh`, `blocks.faces-drawn`, `blocks.faces-away` (new, all three), in the frame graph
and the counters of `just bench`.

## Model

**Rule: the ground at a place is a pure function of the recipe's text, the baked maps it names, the edits and the place.**
Nothing a card, a clock or the order of work can change gets into it.

**Graph (T2).** A module `terraingraph` (new, L6) turns an `ang` document into a `Program` (new): a flat list of steps
over blocks of places, each step writing a row of numbers. Asked for at the same place by two nodes, a step runs once. A
node that moves its input (warp, turn, slope) is the same steps at other places. The program knows the lowest and
highest height it can give, by reckoning with ranges, and its signature is a hash of the document without layout and
labels, and of the maps it names.

| nodes | |
|---|---|
| land | each generator there is, `Islands`, `Height map`, `Diffusion` |
| noise | value, gradient, cells; sums as hills, ridges, billows; furrows down a slope |
| shape | place, distance from a point or a line, box, ring, stamp |
| move | warp, turn, scale, shift, repeat |
| combine | add, take, times, least, most and their soft forms, blend by a mask, sum by weights |
| change | range to range, clamp, curve, steps, terraces, invert, power by whole numbers, slope, hollow or ridge |
| solid (T5) | noise, tunnels and rooms in space, depth under the ground, bands of height |
| out | `Height`, up to 8 `Mask` with a name, `Cave`, and for blocks `Block` |

The document is the text `Source` of an instance `TerrainGraph` (new) under the Terrain, saved and sent as text, as `MaterialGraph`
does it. `Generator` "Graph" reads it. A broken document is refused with a reason, and the ground that stood stays.

**Masks (T2b).** A layer names a mask with `Mask` (new) and covers where it is. The numbers go with the chunk in a stream of
their own, made only for graphs with masks that a layer names. `ReadMask` (new) of the Terrain reads them, and plants and scatter can ask for them by
name like painted ones.

**Caves (T5)** are distances that are taken from the ground in the one field, so digging, collision, `FindGround` and bodies
need no second way. Where the range of `Cave` over a chunk says "nothing", the chunk is made as today.

**Blocks (T7).** `Terrain.Blocks` (new): cubes of `BlockSize` (new), chunks of 32. Kinds are the `TerrainLayer`s. The recipe gives them, and edits are
kept sparse a chunk, packed. Faces that lie in one plane, of one kind and one shade in the corners, are joined. A chunk's faces lie in six
runs by the way they look. An eye past a chunk on three axes can see three, one level with it up to five `[C]`, never "two"; a sun map sees three.
Far chunks use cubes of twice the size a level. Bodies stand on boxes, not triangles.
`TerrainGraph:BuildMesh` (new) writes either kind of ground into an `EditableMesh`, for islands in the sky and props.

**Baked heights (T4).** `.heights` (new): packed tiles of `uint16` over a range of metres, with coarse climate if the source
has it. `scripts/assets/bake-heights.py` (new) fills it from a picture, a GeoTIFF, raw numbers, or a
[terrain diffusion](https://github.com/xandergos/terrain-diffusion) server that the user started. Its weights are MIT by
their cards `[W]`, and its author says that this does not cover the training data, part of which
forbids commercial use. So the engine ships none of them.
`Diffusion` is a second thing: a small model of our own, trained on land that is free of terms (`ETOPO 2022`, CC0, and USGS 3DEP,
public domain), run on the processor in the workers with a fixed order of sums, so that it has equal bits and no edge. Windows
overlap and are blended, and a window's noise comes from the seed and its whole numbers.

**Edits in parts (T8).** A long edit keeps a copy of its heights, is cut into tiles, and one tile lands at a time in ticks that the size sets and not
the workers. What a script reads afterwards has it all, as with `EditTerrainSoon`.

Rivals: a graph that writes GLSL (a server without a card needs the ground), native code made from a graph (a compiler in the client), a
call to a script a place (a million calls). All lose to blocks of places.

## Slices

| id | what | done when | stop when |
|---|---|---|---|
| G1 | `terraingraph`, the height in the field, class, script methods, land presets | P1: `Isles` and `Island` as graphs give today's bits at 10,000 places, at most 1.2 times the cost. P2: pinned hashes of all old generators hold. P3: one worker and all give equal meshes; range never under or over a real height in 1,000,000 places of every preset. P4: saved, sent, joined late: same signature. P5: 2,000 broken documents refused, old ground stands | over 1.5 times after steps are joined |
| G2 | masks to layers, plants, rays, scripts | P6: picture and `ReadMask` agree on 1,000 places. P7: a graph without masks has the vertex bytes of today | - |
| G3 | caves | P8: no open edge over 3 levels in 200 chunks with caves. P9: `FindGround`, collision and picture within a tenth of a voxel in a cave. P10: a chunk without one costs at most 1.05 times today's. P11: a character walks in and through and is not lifted out | - |
| G4 | `TerrainSpline` (new) for ridges, valleys and rivers, `TerrainStamp` (new) | P12: only the chunks it touches are made again. P13: a drawn river has water in it from a `WaterBody`, and it never climbs | - |
| H1 | `.heights`, the bake script, the node | P14: packed and read back to half a step; broken files refused; equal bits at 10,000 places on 1 and all workers. P15: 46 km at 90 m from the real diffusion server, seam under 0.5 m, pictures looked at | - |
| H2 | `Diffusion` of our own | P16: two windows made in any order agree to the bit. P17: under 1.5 s of one worker for 256 by 256 places, kept after. P18: in pictures beside real land and beside `Fractal` with `Furrows` a fresh judge takes it for the real one more often than the noise | P18 fails twice: the node goes, `Height map` stays, and the page says so |
| E1 | T8 | P19: no tick over 4 ms for 1,000 by 1,000 in `release`; same ground as at once, to the bit, on server and client | - |
| B1 | blocks: kinds, edits, meshes, bodies, saving, sending, scripts, `BuildMesh` | P20: joined faces cover the same unit faces as the plain ones on 1,000 random chunks. P21: an edit in the middle makes 1 chunk again, at a corner at most 8. P22: same kinds on server, client, and after saving | - |
| B2 | blocks on the card, in every pass of K12 | P23: counter of faces by group: none that looks away. P24: mirror, doorway, sun, rays and picture agree. P25: 0 bytes for a still camera | - |
| S1 | Studio plugin: panels Land, Graph, Shape, Cover, Sculpt, Blocks, Import | P26: preview 512 by 512 in 100 ms, 0 ms hidden. P27: each tool is one undo step, and a walk through all panels by the control port makes the land of the demo. P28: a script plugin can do the same through public methods | - |
| D1 | two demos, guide, skills, three rounds of speed | P29: in `just bench` with names; a judge that did not build it finds no hole, seam or step | - |

Commands: suites `engine.terraingraph`, `engine.scene` `[terrain]`, `engine.render` `[terrain]` through `just test`; `just bench suite.engine.scene.bench.terrain-ground`;
`just test-architecture`, `just determinism`, `just bindings-check`, `just docs-pages-check`, `just skills-check`; for D1 `just bench` of both demos. A slice without a stop rule
stops after two failed approaches and says so.

Order: G1, B1, H1 and H2 start together. G2, G3, G4, E1 wait for G1's first landing, B2 for B1's header, S1 for G1. D1 is last.

## Goes away

Nothing old is replaced: generators stay as they are, and get nodes. What the sculpt panel does moves into the plugin in S1, and the old panel goes in that slice.

## Not doing

Rain and crumbling slopes as simulation (T3, layered generation), graphs on planets, blocks on planets, and what the next table holds.

### Decided against for now

| idea | why | look again when |
|---|---|---|
| terrain generated on the GPU | a server without a GPU needs the same ground, and reading it back costs frames | the workers cannot keep up with a camera at 50 m a second |
| a module for all ground | only the graph has users outside `scene` (Studio), and it gets one | - |
| a journal of strokes | bricks are bounded by the ground they cover, strokes are not | an edit has to be undone by a server hours later |
| script called for each sample | a million samples are a million calls | never. A graph is the answer |
| native height field shape for physics | the mesh is shared with drawing | collision shows up in a profile |
| virtual texturing | [measured](../engine/SMOOTH_TERRAIN.md#virtual-texturing-was-measured-and-not-built): it saves part of 0.05 to 0.075 ms | real terrain shimmers in motion, or blends many more layers than four |

## Rules that hold for all of it

- **One copy of each fact.** The recipe, the layers and the edited bricks are kept. Meshes, collision, rivers and grown
  islands are made from them on each machine and thrown away.
- **Equal bits.** What bodies stand on is a function of the seed, the numbers and the place. It uses `+ - * /`,
  `floor` and the root, never sine or a power, and does not depend on the number of workers or the order they end in.
  The seed of a part comes from names and whole numbers, never from the order things were registered in.
- **Coordinates.** Metres. A chunk is named by whole numbers and a level. Samples come from those numbers, so two
  chunks that meet read the same place.
- **Only what changed.** A new layer colour makes no mesh. A brush makes the chunks it touched.
- **Never a hole.** A new set of ground is shown when all of it is there, and the old ground stays solid until then.
- **Interest, not cameras.** Collision follows bodies on the server. Drawing follows the eyes. Neither asks for the
  other's level.
- **Hostile input.** A file, a message, a graph and a script call are all untrusted. Counts and sizes are checked
  before anything is allocated, sums are checked for overflow, numbers that are not finite are refused, bounds are
  worked out and not believed, and a refusal leaves what was there as it was.
- **Limits.** Every queue, cache, brush, read and count of nodes has a ceiling that a script cannot raise.
- **The server decides.** A client asks for an edit. It never sends ground or collision that others must believe.
- **Late work is dropped.** Work owns copies of its inputs, and a result whose recipe has changed since is thrown away.

## Proof that new ground has to bring

- Closed: every edge of a mesh over 3 levels has two triangles, in the middle, at a face, an edge and a corner of the
  lattice, on negative numbers and far from zero.
- Equal: the same bits with one worker and with all, and against a table kept in the suite.
- The same thing: the picture, the collision and `FindGround` agree on a place within a tenth of a voxel.
- Saved, sent, joined late, undone: the ground is the same each time.
- Broken files and messages: refused, with the old ground still there.
- Cost: a line in `engine.scene.bench.terrain-ground`, with the machine and its load beside it. Speed is judged in
  `release` by the big worlds, and never in a gate ([profiling](../PROFILING.md)).

## Looked at

What each of these does that is worth taking. Ideas only, no formats and no code.

| product | what to take |
|---|---|
| [World Machine](https://help.world-machine.com/topic/device-erosion/) | erosion that also gives wear, deposit and flow; tiles that overlap because a simulation needs neighbours |
| [World Creator](https://docs.world-creator.com/reference/terrain/biome) | biomes as a tree, with filters for where they count |
| [Houdini](https://www.sidefx.com/docs/houdini/heightfields/index.html) | named layers, and a mask is a layer like any other |
| [Gaea](https://docs.gaea.app/reference/nodes/) | nodes sorted by what they are for |
| [FastNoise2](https://github.com/Auburn/FastNoise2/wiki/Node-Graph-Architecture) | a graph turned into one loop, so nothing in between is written to memory |
