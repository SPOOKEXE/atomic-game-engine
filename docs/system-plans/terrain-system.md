# Terrain system plan

**Status: the ground is built, flat and round. This page holds what is still wanted from it: T2 and T4 to T8.** Checked
against `3b9f0a18b` on 2027-01-02.

| page | what it holds |
|---|---|
| [Smooth terrain](../engine/SMOOTH_TERRAIN.md) | the ground as it works today |
| [Water](../engine/WATER.md), [Vegetation](../engine/VEGETATION.md), [Surface masks](../engine/SURFACE_MASKS.md) | what lies and grows on it |
| [How planets work](../engine/PLANETS.md), [planets plan](planets.md) | round ground, and what it still misses |
| [Procedural generation](procedural-generation.md), [layered generation](procedural-generation.md#part-a-layered-generation) | placing things, regions, and the rules all generators share |

The ground is one signed distance field: a height function, and sparse bricks where somebody dug or built. The grid of
chunks that a world has with `Smooth` off stays for saved worlds and gets nothing new. `TerrainCore` and
`TerrainRuntime` in `builtin_demos/shared/libraries` stay as script examples and are not a contract.

## What is still wanted

Each line is a system of its own and gets a plan before it is built. The order is a proposal. T1, planets, is built,
and its open parts are in the [planets plan](planets.md).

| # | what | first useful slice | done when | waits for |
|---|---|---|---|---|
| T2 | Terrain graph | a graph that gives a height and named layers replaces the generator name in the recipe | `Isles` as a graph gives the ground it gives today, to the bit, for at most 1.2 times the cost of a height | nothing. Fine ground of planets is built, so one compiled form can serve flat and round ground |
| T3 | Simulation nodes: rain, crumbling slopes, sand, snow | the rain of `Isles` and of the planet's bake as nodes with flow, wear and deposit as outputs | two neighbouring tiles of a result agree to the bit on their edge | **done in [layered generation](procedural-generation.md#part-a-layered-generation)**, not here |
| T4 | Terrain diffusion as a source of land | a tool that turns a coarse map into a finer one, in a bake only | 46 km square at 90 m, with the seam between two runs under 0.5 m | a licence for the weights that allows it. The planet's map, its other need, is built |
| T5 | Generated caves | a graph output that is a distance and not a height, asked for only where it says it has something | a cave crosses chunks and levels with closed ground, and a chunk with no cave costs what it does today | T2 |
| T6 | Studio tools | graph editor with a preview of any node, splines for rivers and ridges, stamps | a preview of 512 by 512 follows a changed number within 100 ms, and stops when its panel is hidden | T2 |
| T7 | Blocks: a world of cubes | faces joined into large ones and kept in six groups by the way they look, so a view draws at most the ones that can face it | a scene of 256 by 256 by 64 blocks draws no face that looks away from the eye | nothing |
| T8 | Splitting a long edit | `FillHeights` over many ticks | no tick over 4 ms for a square of 1,000 | nothing |

T2 goes on the graph library that exists (`ang`), as material graphs and image graphs did. It brings no second graph
runtime.

T4: a map of 23 km cells goes in and heights at 90 m come out, 0.66 s for 46 km a side on an RTX 3090 Ti, by its
[paper](https://arxiv.org/abs/2512.08309). All land of a planet of 1,000 km would take about 20 minutes, by reckoning.
Its [code](https://github.com/xandergos/terrain-diffusion) is MIT. The licence of its weights was not found. It
promises equal output for a seed and not equal bits on two cards, so it is for a bake and never for play.

T7 is ground of another kind, not a way to draw the field. The roadmap says that a view needs two of the six groups.
That is not so: an eye beyond a chunk on all three axes can see three, and an eye level with it on an axis can see
both groups of that axis, so up to five. The gain is about half of the faces for most chunks.

T8: a square of 512 takes `FillHeights` about a third of a second in one tick, and one of 1,000 about a second and 12
MB ([guide](../engine/SMOOTH_TERRAIN.md#from-a-script)). Large balls and blocks on round ground already land some
ticks later, by `EditTerrainSoon`. That function leaves out heights and flat ground
(`mono.engine/scene/src/terrain/LateEdits.cpp:141-145`), and it is the place to start from.

### Decided against for now

| idea | why | look again when |
|---|---|---|
| terrain generated on the GPU | a server without a GPU needs the same ground, and reading it back costs frames | the workers cannot keep up with a camera at 50 m a second |
| a module of its own | nothing outside `scene` and `render` needs it yet | T2 gives it a compiler that others call |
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
