# Plant graph plan

**Status: proposed.** Branch: new (+ modernise). Checked against `8e072235a` on 2026-12-31. Nothing here is built.
Keeps rules V1 to V10 of [the video page](video-features.md).

Tags: `[C]` our code, `[M]` measured, `[U]` asked for, `[W]` the web; "worked out" is arithmetic from `[C]`. **Every
limit below is a target** until a slice measures it.

## Goal

An author opens an oak, sees the steps that grew it, changes one, and every oak in the world follows, and a forest to
the horizon can age while the game runs.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| grow one big tree, four levels | 1.1 times today's code | Oak, one worker, `release` | "tens of milliseconds", `engine/vegetation/Authoring.hpp:44` |
| one edit in Studio to picture | 150 ms | Oak | not measured |
| plant meshes of one biome | 128 MB | the largest biome, 48 species | not measured (U1) |
| still forest | 0 bytes, 0 runs | 527,000 trees | 0 bytes for rows `[C]` |

The ladder of V2. Closed wood has about 10,000 trees a km² and `FarDistance` ends at 4,096 m, so **527,000 trees are
what stands round one viewer** and take the place of the million. Ageing over one hour:

| canopy trees | groves | owner's thread, a tick that fills a grove | sent to the card: average, worst tick | rows on card / host |
|---|---|---|---|---|
| 1,000 | 1 | 0.1 ms | 10 bytes, 32 KB | 0.03 / 0.06 MB |
| 100,000 | 39 | 0.3 ms | 1 KB, 84 KB | 3.2 / 6.4 MB |
| 527,000 | 201 | 0.3 ms | 5 KB, 84 KB | 17 / 34 MB |

Past it a layer keeps its 4,096 nearest tiles, a field 1,048,576 plants, the card 8,388,608 (K8, K9). The rest is not
drawn, counted, and said once. Six oaks are worked out at 24 MB today and 6.5 MB with shared branches.

| reference | we take | we leave |
|---|---|---|
| [Epic's vegetation editor](https://dev.epicgames.com/documentation/en-us/unreal-engine/procedural-vegetation-editor-in-unreal-engine) `[W]` | its steps, palette, distributor, locked preview | skinned trees |
| Procedural Plant Generator, a film `[U]` | leaves by curves, golden angle, a branch as the next leaf, baked cards | drawn atlases |
| [Space colonisation](https://www.algorithmicbotany.org/papers/colonization.egwnp2007.html) `[W]` | branches that reach for free space | bud by bud life |

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | must every old world keep exactly the plants it has? | yes: the first graph gives today's bytes, and that is its test | shipped graphs may look better at once, saved forests change |
| D2 | does a forest age by itself? | no, unless its layer is given a life in seconds | every forest ages, and needs nearly twice the shapes |
| D3 | what does a felled tree do? | it falls as a body, the stump stays, nothing grows back until `Restore` | it vanishes, as `Harvest` does now |
| D4 | is growth into free space in? | yes, one step, slice P4 | the step is dropped, nothing else changes |

Assumed, say if wrong: the 70 built-in species keep their names and numbers.

## Known

All `[C]`. Paths may leave out their front.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | recipe | `engine/vegetation/Species.hpp:103`, table `SpeciesFields` | 77 numbers with ranges, 11 forms, JSON up to 64 KiB, 70 species | stays, as the inputs of a graph |
| K2 | growing | `GrowPlant`, `vegetation/src/Growth.cpp:30` | a `switch` over forms to nine growers | the switch goes |
| K3 | a skeleton, hidden | `vegetation/src/GrowBranched.cpp:63` (limb), `:107` (leaf site), `:117` | points, radii, parent, order, rank, vigour; functions for branches `:281`, twigs `:226`, bend `:150`, thicken `:181`, light `:469`, leaves `:769` | table and nodes |
| K4 | levels | `engine/vegetation/Growth.hpp:37`, `vegetation/src/GrowBranched.cpp:596` | at most 60,000, 24,000, 7,000, 1,400 triangles | shares move into a node |
| K5 | trunks | `TrunksOf`, `engine/vegetation/Growth.hpp:147`; `EVEN_CIRCLE`, `vegetation/src/Trunks.hpp:25` | at most 24 cylinders, by arithmetic equal on every machine; the picture has the C library's sine | one wood |
| K6 | one plant grown once | `GrowOnce`, `vegetation/src/GrownPlants.cpp:34` | meshes by content hash, shared by all worlds of a process | also keeps parts, cards, trunks |
| K7 | variants | `engine/vegetation/Placement.hpp:42`, `IndividualsOf` in `vegetation/src/Placement.cpp:912` | 6 individuals a species, young to old; 3 to 6 for a tree, so that a biome keeps to 26 far pictures | shapes of age when ageing is on |
| K8 | streaming | `engine/vegetation/Streaming.hpp:46`, `vegetation/src/FarTrees.cpp:40`, `:356` | 4,096 tiles of 128 m, groves of 4 x 4 tiles. A grove is one field with **one batch for each individual**, filled whole, 4 a tick. 48 species x 6 x 4 stays under 2,048 batches (`vegetation/src/LayerStream.hpp:46`) | groves also change with age |
| K9 | plants on the card | `foliage/FoliageField.hpp:54`, `foliage/FoliageDevice.hpp:59` | 32 bytes a plant, 16,384 a batch, 131,072 sent a frame, 8,388,608 held, culled on the card | - |
| K11 | leaves, vertex channels | `foliage-spray.glsl`, `vegetation/src/PlantGeometry.hpp:6` | cut-outs made in the shader, no holes on the CPU; colour, sky light, lean, shake, phase, tissue | a C++ twin of the outline |
| K12 | CPU cards | `DrawCard`, `mono.engine/assets/src/ProxyMesh.cpp:302` | three crossed cards, colour only, 48 pixels, over `MeshData` of L8 | its core over plain spans goes to `procedural` |
| K13 | impostors, rays | `impostor/ImpostorLibrary.hpp:117`, `raytrace/RayPlants.cpp:5` | 80 places of 4 MiB; plants as haze, finest mesh in `reference-trace` | nothing: they get the flat mesh |
| K14 | graphs, curves | `engine/ang/Registry.hpp:157`, `types/Sequence.hpp:143` | versions, subgraphs, cached outputs, budgets, hooks; 20 points a curve | a curve as a parameter |
| K17 | Studio, scripts | `mono.studio/src/VegetationPanel.cpp:238`, `script/src/VegetationService.cpp:229` | numbers and a preview grown on a worker; `CreatePlant`, `InventRecipe`, `Harvest`; a graph canvas and script graphs elsewhere | a canvas in the panel, new calls |
| K18 | storage buffers | `foliage/FoliageDevice.cpp:285`, `:290`, `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | `foliage.vert` binds 6 of 8, the cull reads 4 and writes 2 of 8 | see Assemblies |

`vegetation` is L8 and may not see `imagegraph`, `bake` (L9) or `render` (L12). It needs links to `ang`, `graphcore`
and `procedural` (L3 or lower), in `mono.tools/architecture/expected_graph.json` and its own `AGENTS.md`.

The growth suite was last run from an old build, with 1 of 15 failing `[M]`. P1 first passes it.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | how much memory do the meshes of each biome take? | parts only pay on repeats | print `MeshBytes` of `GetStats` for all biomes | largest under 64 MB: P7 waits until ageing (P8) is wanted | open |
| U2 | what does each step of an oak cost in `release`? | every budget above | spans around the functions of K3, 100 oaks | the limits are rewritten here | open |
| U3 | does a graph give today's bytes? | D1 | hash 4 levels of 70 species, 6 individuals, old against new | a differing bit not found in two days: new species only | open |
| U4 | do shared branches look repeated? | P7 | four and eight kinds of branch at 3 m, shown to you | repeats seen at eight: parts at level 1 only | open |
| U5 | does a C++ outline match the shader's leaf? | cards from the CPU | 64 leaves both ways, pixels that differ | over 2 %: baked from polygon leaves | open |
| U6 | how long does a worker take to place a tile again? | `GetPlants` on a big wood | `MeanTileMilliseconds` of a 4,096 m wood | over 1 ms: a survey runs over more ticks | open |

Whether Luau gives equal bits everywhere is A-U7 of [layered generation](procedural-generation.md#part-a-layered-generation), not asked twice.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | graph text | a compiled plan | `ang` document | `vegetation` | on change | refused with the node's name, the last good plant stays |
| join | kind | foliage | meshes, parts, cards by content hash | `vegetation` | when grown | the batch waits, as today (K8) |
| join | flat finest mesh | impostor, crown numbers, `reference-trace` | one mesh, dropped after the bake | `render` | once a kind | grown again |
| join | mesh node | [foliage look](foliage.md) | channels 0 and 1, and 2 with the joint of a branch if that plan's FU6 asks; 3 is its own | this plan | P3 | today's channels |
| join | card atlas | foliage draw | a normal picture beside the colour one; a run has one texture | this plan | P6 | the card's flat normal |
| join | [placement graph](procedural-generation.md#part-b-placement-graph), `VegetationLayer` | kind | rows with a species name and a key; the record of a felled tree is theirs | the layer that made the row | as drawn | not drawn, counted |
| join | a step of a grove | foliage look | old and new batch, side by side for half a second | foliage look: one way, one time | P8 | the size changes at once |
| join | HLOD ([page](../engine/HLOD.md)) | card core | plain spans | `procedural`, adapter in `assets` | cook | crossed cards of today |
| join | v0.29, virtual geometry | levels 0 and 1 | clusters may draw the wood | that line | after P7 | parts stay |

## Model

**Rule:** a graph makes kinds and never plants. It runs once for each (document, individual, shape of age, season) on
a worker; a plant in the world is one row that names a kind.

Second rule: **what is solid is read from the wood columns**, and built-in wood steps use only arithmetic that is
equal on every machine. Old documents keep today's two circles (D1), which differ in the last bits.

**Document.** `VegetationSpecies` keeps `Recipe` and gets `Graph` (new), saved and sent. Empty means the shipped graph
that the recipe's form names, so an old save opens as it was. At most 256 nodes and 64 KiB; its inputs are the 77
numbers plus its own. "Oak" is the shipped Tree graph with Oak's numbers. Node versions migrate through `ang`.

**Skeleton table**, `PlantSkeleton` (new), every column a flat array:

| table | columns | limit |
|---|---|---|
| limbs | parent, at, generation, age, phase, rank, vigour, first point, count | 16,384 |
| points | position, radius, length from root, sky light | 131,072 |
| sites | limb, along, base, facing, size, shade, phase, rank, part or leaf | 65,536 |

An oak is worked out at 361 limbs, 6,600 sites and 0.3 MB, freed when grown. Past a limit the lowest ranks go first,
counted.

**Steps.** Each takes whole columns and gives whole columns. Names are `plant.` (new) and these:

| group | steps |
|---|---|
| wood | `stem`, `fork`, `branch`, `twig`, `root`, `reach` (free space, D4) |
| shape | `bend` (down or to light: direction, strength, angle put right), `slope`, `scale`, `noise`, `thicken`, `sky` (light on a grid of 14 x 14 x 14), `carve` (by length from root, from the bottom, height, radius), `prune` (by light, age, generation, length, radius) |
| dress | `along` (spacing, golden angle, curves for place, size, droop, spiral, noise of pitch and roll), `end` (share kept near a tip, the ethylene threshold), `tip` (blossom, fruit), `mirror` (compound leaves), `palette` (leaf or part by weight, height, light) |
| mesh | `skin` (profile curve, sides, bark), `leaves`, `joints` (merges short joints), `levels`, `card`, `output` (one for each individual) |
| other forms | `frond`, `blade`, `pad`, `cap`, `log`, `litter`, from today's growers |

**Assemblies.** *Drawing them comes earlier, with [extreme foliage](foliage.md) in v0.29: its posed rows take the
place of the index table and part rows below. This plan fills its tables.* A part is a plant document of its own, grown once by hash and used by any plant. Parts nest to depth
4; loops are refused. A kind holds one flat list of part rows (32 bytes each); deeper parts are joined into their
parent's mesh. Levels 0 and 1 are stem mesh plus parts; the cull pass writes one 16-byte index row for each part of
each near plant into a table of 262,144 rows (4 MB). A plant that finds it full is drawn at level 2, which is flat.
Levels 2, 3 and the impostor are as today. No upload. Slots: 6 + part rows + index table = **8 of 8** in
`foliage.vert`, as foliage look keeps its style inside the species row. The cull reads 5 and writes 3.

**Cards.** One rasteriser on the CPU, `RasteriseCard` (new) over spans of numbers in `procedural`, so a cook, a client
and a test make the same bytes: colour, opacity, normal, roughness and light passing through, 16 samples a pixel. An
atlas is 512 pixels (256 to 2,048), two pictures, packed as BC7 only in a cook. Aim: 600 triangles for 8,000, cover of
78 to 123 % (the gate of today's levels) and mean colour within 0.05.

**Wind and joints.** Lean and shake are summed along the parents into the vertex channels. A part leans with the place
that carries it. No bones.

**Age.** Only canopy trees age. Age is a function, `(now - born) / life`, never stored: births follow from the layer's
seed, the cell and the turn, and the layer's start tick is saved and sent. A species has 5 shapes of age, two
individuals each, or one where a biome has over 2 tree species. That is at most 10 kinds, and 48 x 10 x 4 = 1,920
stays under the 2,048 batches of K8. Between two shapes size covers a factor of 1.41. An ageing biome may take 40 far
pictures, against 26 today, of the 64 that a view holds.

A life has 64 steps, and **a grove steps as a whole**, at a tick that follows from its key. So a grove keeps one batch
for each kind, at most 10 a species against 6 now. A step makes a seedling 14 % larger and an old tree under 1 %; the
picture changes by foliage look's swap of batches. Trunks change at the grove's tick, prepared before it, the same
tick on server and client.

A full grove is 2,621 trees and 84 KB. 201 groves over an hour are one in 17 ticks. Ageing may use 2 of the 4 groves a
tick, so the shortest life is 120 s: 1.8 groves and 150 KB a tick, with some 54 of 201 groves drawn twice for the half
second of the swap. A late grove is counted, and only its picture is late.

**A million trees without a viewer**, 10 x 10 km on a server, cost nothing while nobody asks: no step runs, and trunks
stand only near bodies. `GetPlants` places the tiles of a region again on workers with the age of that tick, at most
65,536 rows a call. All 6,104 tiles at 64 a tick take 96 ticks if U6 holds.

### Scripts

```luau
local veg = game:GetService("VegetationService")
local g = veg:GetGraph("Oak")                       -- (new) a copy of the shipped graph
local cut = g:AddNode("plant.carve", { by = "height", from = 0, to = 6 })
veg:SetGraph("Broken Oak", g, { Copy = "Oak" })     -- (new) one definition, all its plants follow

-- (new) A step of your own: called once for each individual, never for each plant.
veg:DefineStep("game.lean", { Amount = 1 }, function(p, points: buffer, limbs: buffer)
	for i = 0, buffer.len(points) - 24, 24 do -- x, y, z, radius, length, light
		buffer.writef32(points, i, buffer.readf32(points, i) + p.Amount * buffer.readf32(points, i + 16) ^ 2 * 0.01)
	end
end)

local rows = veg:GetPlants(region)                   -- (new) buffer: key, species, place, size, age
local tree = veg:Fell(key, { Height = 0.6 })         -- (new) the layer records it, this makes the Model
layer.LifeSeconds = 3600                             -- (new) 0 is off, 120 to 31,536,000
```

A custom step may not touch the world and is cached by its inputs. Its limit is a count (V6): one call an individual,
4 individuals a tick, rows as in the table above. One that fails, or that the script host ends as endless, **refuses
the kind**: the last good plant stays, and none is made with the step left out. A kind with such a step has its trunks
from the authority alone, 672 bytes at most; what a client grows is only shown. That stays until layered generation's
probe says yes. Editing calls are those of `NodeGraph`.

### Studio

The Vegetation panel shows the canvas beside the plant, with a 1.8 m figure for scale. A pin on a node holds the
picture at that step while another node is edited: the runner keeps its output. Below: triangles, bytes and ms by
level and node, a tab for each individual, curves. "Make own" copies a shipped species.

### Use and avoid

Parts pay when a branch repeats 8 times, not for one of 10 triangles. A custom step is for a shape that no step makes.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| graph, recipe | components, saved, sent | the setter | on change only | decides |
| trunks, crown, age | CPU, client and server | kind hash, grove step | 0; with a custom step its trunks once | decides |
| meshes, part rows, cards | card, host copy until sent | kind hash | once a kind, inside today's mesh budget | shown |
| plant rows | host and card | grove step | still 0; ageing 5 KB on average, 84 KB a grove | shown |
| part index rows | card | cull pass | 0 | shown |

| stage | thread | may wait for | grain |
|---|---|---|---|
| custom step | script thread | - | an individual, 4 a tick |
| grow, mesh, card | workers | its parts | an individual |
| step a grove | workers, owner publishes | its kinds | 512 m, nearest first |

The tick never waits.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `vegetation.grow` (exists), `vegetation.step` (new) | the graph run | ms for each node | budgets, U2 |
| kinds grown and reused; their bytes by level, part, card | `GrowOnce` | count, bytes | V1, U1, P7 |
| groves stepped or late, plants sent | publish | count a tick | the ladder |
| part rows drawn, plants sent to level 2; limbs, sites thinned | cull pass, delayed counters; end of a run | count | limits are seen |

Counters are always on, in `GetStats` and the panel. Records `plant.grown`, `plant.felled` and `plant.shape` go into a
new hook family `vegetation`, off by default; if it is the first new one, it also widens the mask as the video page
says.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| the form `switch` and nine growers of K2 | replace by shipped graphs | U3 hash equal | P1, P2 |
| hidden structs of K3, constant shares of K4 | replace by the table and `levels` | no second skeleton in the module | P1 |
| `LOOKS_CIRCLE` for wood | keep in version 1 of `stem` only; version 2 uses the even one | new documents: same wood hash on three systems | P2 |
| `DrawCard` in `assets` | modernise: a thin adapter over `RasteriseCard` | HLOD tests pass | P6 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| P1 | the table, 12 steps, Tree and Shrub as graphs, spans | 4 levels of every woody species, 6 individuals, hash as the old code; at most 1.1 times its time | `just test`, suite `engine.vegetation.growth`; `just bench suite.engine.vegetation.bench` | 0.5 MB an oak | U3 |
| P2 | the other forms, switch deleted | 70 of 70 species equal; 20,000 fuzz runs of graph text, 0 faults | `just test`, suite `engine.vegetation.species`; `just vegetation-fuzz` with a target `fuzz_plant_graph` (new) | as P1 | a form needs over 6 steps of its own |
| P3 | shape and dress steps, curves, parts joined flat | 4 carve and 5 prune modes tested on a known skeleton; never over 60,000 triangles at any corner of the ranges | `just test`, suite `engine.vegetation.growth` | 2 ms a step on an oak | a step over 10 ms |
| P4 | `reach` | 4,000 points of free space fill to 90 % with no limb crossing a given box | the same suite | 30 ms a tree | over 60 ms: dropped |
| P5 | scripts, custom steps, Studio canvas with pin | a pinned node runs 0 times while a later one is edited 20 times; an endless step leaves the last good plant, and trunks hash equal on server and client; edit to picture 150 ms | `just test`, suites `studio.vegetation_panel`, `engine.scripthost.vegetationservice` | 0 when closed | the host cannot end an endless step: steps stay in C++ |
| P6 | cards in the engine and the cook | the aim under Cards; the same bytes at 1, 3 and all workers | `just test`, suite `engine.vegetation.cards` (new); `just content-cook` | 20 ms a 512 atlas on a worker | U5, then polygon leaves |
| P7 | parts from the graph, into the tables of [extreme foliage](foliage.md) | largest biome under half its bytes; draw counts of 1, 1,000 and 100,000 plants of one kind equal; picture within today's impostor gates | `just test-pr`, suite `engine.render.plantparts` (new), which compares the counts; time from `just bench demo.agingwood` (new) | 0.3 ms a view, 4 MB | no gain in bytes, or ms over the limit |
| P8 | age, `GetPlants` | the ladder holds; hash of age, size and trunks equal at 1, 3 and all workers, on server and client; 0 bytes with `LifeSeconds` (new) 0 | `just bench demo.agingwood`; `just test`, suite `engine.vegetation.streaming` | ladder | a grove over 1 ms on the owner |
| P9 | felling | 100 trees felled in one tick: one body each, trunk within 5 cm of the plant's length, one record each in the layer, equal after a save and a late join | `just test`, suite `engine.vegetation.layer` | 2 ms a tick for 100 | over 5 ms: fewer a tick |
| P10 | three rounds of optimisation, guides, skill, this page pruned | every limit above holds or is changed here with a number | `just bench suite.engine.vegetation.bench`, `just docs-pages-check` | - | a round gains under 5 % |

What people see. In `demo.mixedforest`, P5: five oaks (shipped, carved at 6 m, bent 0 to 1, pruned by light 0 to 1,
own lean), walked from 2 to 200 m; one number moves and all follow. P9: ten trees felled on a slope by a joined
client. In a scene `AgingWood` (new), a closed wood of 1,000, 100,000 or 527,000 trees to 4,096 m, P6 and P7: parts
and cards on and off; P8: a life of ten minutes, then of 120 s, with the counters on screen.

## Not doing

- Where plants stand: placement graph. Their look: foliage look.
- Exporting trees, reading Unreal assets, cuts at any place by a blade.
- An age set by hand, competition between neighbours: hand edits belong to the layer that made the row.
- Import of skeletons from glTF, though `bake` reads joints. The one named source is Megaplants, whose
  [licence](https://www.fab.com/eula) nobody has read in full. Reopen when somebody has a file and has.

## Tried and rejected

Judged on paper.

| idea | number | why | reopen when |
|---|---|---|---|
| bones, or a draw for each branch | 100 joints x 48 bytes x 1,000,000 = 4.8 GB; 361 draws an oak | V1 | hero trees under 100 |
| ageing every plant every tick | 17 MB a tick against 5 KB | V3 | never |
| ageing by tile | a batch mixes the 16 tiles of a grove: one tile resends up to 84 KB, or needs some 50 batches | a grove as a whole sends the same once | never |
| each tree grown to its own surroundings | [the whole tree grows again](https://www.scitepress.org/Papers/2014/46905/46905.pdf) when they change `[W]` | every tree becomes a kind | a small garden game |
