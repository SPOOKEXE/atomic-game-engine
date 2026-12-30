# Plant graph plan

**Status: proposed.** Branch: new (+ modernise). Checked against `3894cd540` on 2026-12-31. Nothing here is built.
Keeps rules V1 to V10 of [the video page](video-features.md).

Tags: `[C]` read in our code, `[M]` measured, `[U]` asked for, `[W]` from the web; "worked out" is arithmetic from `[C]`
numbers. **Every limit below is a target** until a slice measures it.

## Goal

An author opens an oak, sees the steps that grew it, changes one, and every oak in the world follows; and a forest of a
million plants can age while the game runs.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| grow one big tree, all four levels | 1.1 times today's code | Oak, one worker, `release` | "tens of milliseconds", `engine/vegetation/Authoring.hpp:44`; not measured |
| one edit in Studio to picture | 150 ms | Oak, one number moved | not measured |
| plant meshes of one biome | 128 MB | the largest biome, 48 species | not measured (U1) |
| still forest | 0 bytes, 0 runs | 1,000,000 plants | 0 bytes for rows `[C]` |

The ladder of V2, machine as V2 says:

| rows, all ageing over one hour | owner's thread, a tick | sent to the card, a tick | rows on the card / on the host | card time added |
|---|---|---|---|---|
| 1,000 | 0.01 ms | 10 bytes on average | 0.03 / 0.06 MB | 0.01 ms |
| 100,000 | 0.02 ms | 1 KB | 3.2 / 6.4 MB | 0.02 ms |
| 1,000,000 | 0.10 ms | 10 KB | 32 / 64 MB | 0.05 ms |

Past it: a field holds 1,048,576 plants and the card 8,388,608 (K9). More are refused, counted and said once in the
log. Six oaks are worked out at 24 MB today and 6.5 MB with shared branches.

| reference | we take | we leave |
|---|---|---|
| [Epic's vegetation editor](https://dev.epicgames.com/documentation/en-us/unreal-engine/procedural-vegetation-editor-in-unreal-engine) `[W]` | its steps, palette, distributor, locked preview, an output for each variant | skinned trees; experimental there: files of 5.7 do not open in 5.8 |
| Procedural Plant Generator, a film `[U]` | leaves by curves, golden angle, a branch as the next leaf, baked cards | drawn atlases as the only leaves |
| [Space colonisation](https://www.algorithmicbotany.org/papers/colonization.egwnp2007.html) `[W]` | branches that reach for free space | bud by bud life |
| [Synthetic Silviculture](https://research.google/pubs/synthetic-silviculture-multi-scale-modeling-of-plant-ecosystems/) `[W]` | branches shared between plants | its solver |

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | must every old world keep exactly the plants it has? | yes: the first graph gives today's bytes, and that is its test | shipped graphs may look better at once, saved forests change |
| D2 | does a forest age by itself? | no, unless its layer is given a life in seconds | every forest ages, and needs nearly 3 times the shapes |
| D3 | what does a felled tree do? | it falls as a body, the stump stays, nothing grows back unless the layer ages | it vanishes, as `Harvest` does now |
| D4 | is growth into free space in? | yes, one step, slice P4 | the step is dropped, nothing else changes |

Assumed, say if wrong: the 70 built-in species keep their names and numbers; no plant bends for itself to a wall.

## Known

All `[C]`. Paths may leave out their front.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | recipe | `engine/vegetation/Species.hpp:103`, table `SpeciesFields` | 77 numbers with ranges, 11 forms, JSON up to 64 KiB, 70 species | stays, as the inputs of a graph |
| K2 | growing | `GrowPlant`, `vegetation/src/Growth.cpp:30` | a `switch` over forms to nine growers | the switch goes |
| K3 | a skeleton, hidden | `vegetation/src/GrowBranched.cpp:63` (limb), `:107` (leaf site), `:117` | points, radii, parent, order, rank, vigour; functions for branches `:281`, twigs `:226`, bend `:150`, thicken `:181`, light `:469`, leaves `:769` | table and nodes |
| K4 | levels | `engine/vegetation/Growth.hpp:37`, `vegetation/src/GrowBranched.cpp:596` | 60,000, 24,000, 7,000 and 1,400 triangles at most | the shares move into a node |
| K5 | trunks | `TrunksOf`, `engine/vegetation/Growth.hpp:147`; `EVEN_CIRCLE`, `vegetation/src/Trunks.hpp:25` | at most 24 cylinders; solid wood uses arithmetic equal on every machine, the picture the C library's sine | one wood |
| K6 | one plant grown once | `GrowOnce`, `vegetation/src/GrownPlants.cpp:34` | meshes by content hash, shared by all worlds of a process | also keeps parts, cards, trunks |
| K7 | variants | `engine/vegetation/Placement.hpp:42` | 6 individuals a species, young to old | becomes shapes of age when ageing is on |
| K8 | streaming | `vegetation/src/LayerStream.cpp:1137`, `engine/vegetation/Streaming.hpp:39` | 16 m chunks, 128 m tiles, trunks within 56 m | tiles also change with age |
| K9 | plants on the card | `foliage/FoliageField.hpp:54`, `:79`, `foliage/FoliageDevice.hpp:59` | 32 bytes a plant with a free byte in `Tint`, 16,384 a batch, 131,072 sent a frame, 8,388,608 held, culled on the card | a growth rate in the byte, a clock a batch |
| K10 | vertex channels | `vegetation/src/PlantGeometry.hpp:6` | colour, sky light; lean, shake, phase, tissue | `skin` and `leaves` write them |
| K11 | leaves | `scene/foliage/FoliageSpray.hpp`, `foliage-spray.glsl` | cut-outs worked out in the shader. The CPU sees no holes | a C++ twin of the outline |
| K12 | CPU cards | `DrawCard`, `mono.engine/assets/src/ProxyMesh.cpp:302` | three crossed cards, colour only, 48 pixels | moves to `procedural`, more pictures |
| K13 | impostors, rays | `impostor/ImpostorLibrary.hpp:117`, `raytrace/RayPlants.cpp:5` | 4 MiB an atlas, 80 places; plants as haze, finest mesh in `reference-trace` | nothing: they get the flat mesh |
| K14 | graphs, curves | `engine/ang/Registry.hpp:157`, `engine/ang/Runner.hpp:114`, `types/Sequence.hpp:143` | versions, subgraphs, cached outputs, budgets, hooks; 20 points a curve | a curve as a parameter |
| K16 | Studio | `mono.studio/src/VegetationPanel.cpp:238`, `MaterialGraphCanvas.hpp` | numbers, a preview grown on a worker; a graph canvas | both in one panel |
| K17 | scripts | `script/src/VegetationService.cpp:229`, `NodeGraphService.hpp` | `CreatePlant`, `InventRecipe`, `Harvest`; graphs, 250 ms a run | new calls, below |
| K18 | glTF | `mono.engine/bake/src/Gltf.cpp:512` | skins and joints; `bake` is in no client or server | import is a tool step |

`vegetation` is L8 and may not see `imagegraph`, `bake` (L9) or `render` (L12). It needs links to `ang`, `graphcore` and
`procedural`, in `mono.tools/architecture/expected_graph.json` and its own `AGENTS.md`.

The dev test program of 2026-12-30 passes 14 of 15 growth tests `[M]`. The one at `vegetation/tests/Growth.cpp:273` fails for
"Forest Seedling", which today's sources do not name: an old build. P1 first passes that suite.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | how much memory do the meshes of each biome take? | parts only pay on repeats | print `MeshBytes` of `GetStats` for all biomes | largest under 64 MB: P7 waits until ageing (P8) is wanted | open |
| U2 | what does each step of an oak cost in `release`? | every budget above | spans around the functions of K3, 100 oaks | the limits are rewritten here | open |
| U3 | does a graph give today's bytes? | D1 | hash 4 levels of 70 species, 6 individuals, old against new | a differing bit not found in two days: graphs for new species only | open |
| U4 | do shared branches look repeated? | P7 | four and eight kinds of branch side by side at 3 m, shown to you | repeats seen at eight: parts at level 1 only | open |
| U5 | does a C++ outline match the shader's leaf? | cards from the CPU | 64 leaves both ways, share of pixels that differ | over 2 %: the card is baked from polygon leaves | open |
| U6 | is `math.sin` in Luau equal on Windows, Linux and macOS? | custom steps that shape trunks | hash 1,000,000 values in CI | equal: trunks need not be sent | open |

**Megaplants** `[W]`: free under the Fab Standard License, [says
Quixel](https://quixel.com/news/quixel-on-fab-new-megascans-and-megaplants). [That licence](https://www.fab.com/eula), read
through a summary, allows any tool and sold projects and forbids passing the files on by themselves. So we ship none, and
a user may import their own. Open: a person should read it, and see in what files they come outside Unreal, before P9.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | graph text | a compiled plan | `ang` document | `vegetation` | on change | refused with the node's name, the last good plant stays |
| join | kind | foliage | meshes, parts, cards by content hash | `vegetation` | when grown | the batch waits, as today (K8) |
| join | flat finest mesh | impostor, crown numbers, `reference-trace` | one mesh, dropped after the bake | `render` | once a kind | grown again on demand |
| join | mesh node | [foliage look](foliage-look.md) | channels 0 and 1, and 2 with the joint of a branch (foot, stiffness) if that plan's U6 asks. Channel 3 is its own | this plan | P3 | today's channels |
| join | card atlas | foliage draw | a normal picture beside the colour one; a run has one texture today | this plan | P6 | the card's flat normal |
| join | [placement graph](placement-graph.md) | species by name | rows | that plan | as drawn | not drawn, counted |
| join | HLOD ([page](../engine/HLOD.md)) | card baker | one function | `procedural` | cook | crossed cards of today |
| join | v0.29, virtual geometry | levels 0 and 1 | clusters may draw the wood | that line | after P7 | parts stay |

Not touched: which species stands where, dates of seasons, trample, wind field, bark.

## Model

**Rule:** a graph makes kinds and never plants. It runs once for each (document, individual, shape of age, season) on
a worker; a plant in the world is one row that names a kind.

Second rule: **what is solid is read from the wood columns**, and the built-in wood steps use only arithmetic that is
equal on every machine. New documents have one wood for picture and collider; old ones keep today's two circles
(D1), which differ in the last bits.

**Document.** `VegetationSpecies` keeps `Recipe` and gets `Graph` (new), saved and sent. Empty means the shipped graph that
the recipe's form names, so an old save opens as it was. At most 256 nodes and 64 KiB; its inputs are the 77 numbers plus
its own. "Oak" is the shipped Tree graph with Oak's numbers. Node versions migrate through `ang`.

**Skeleton table**, `PlantSkeleton` (new), every column a flat array:

| table | columns | limit |
|---|---|---|
| limbs | parent, at, generation, age, phase, rank, vigour, first point, count | 16,384 |
| points | position, radius, length from root, sky light | 131,072 |
| sites | limb, along, base, facing, size, shade, phase, rank, part or leaf | 65,536 |

An oak is worked out at 361 limbs, 1,543 points, 6,600 sites and 0.3 MB, alive only while it grows. Past a limit the
lowest ranks go first, counted, as they do in coarse levels.

**Steps.** Each takes whole columns and gives whole columns. Names are `plant.` (new) and these:

| group | steps |
|---|---|
| wood | `stem`, `fork`, `branch`, `twig`, `root`, `reach` (free space, D4), `skeleton` (import) |
| shape | `bend` (down or to light: direction, strength, angle put right), `slope`, `scale`, `noise`, `thicken`, `sky` (light on a grid of 14 x 14 x 14), `carve` (by length from root, from the bottom, height, radius), `prune` (by light, age, generation, length, radius) |
| dress | `along` (spacing, golden angle, curves for place, size, droop, spiral, noise of pitch and roll), `end` (share kept near a tip, the ethylene threshold), `tip` (blossom, fruit), `mirror` (compound leaves), `palette` (leaf or part by weight, height, light) |
| mesh | `skin` (profile curve, sides, bark), `leaves`, `joints` (merges short joints), `levels`, `card`, `output` (one for each individual) |
| other forms | `frond`, `blade`, `pad`, `cap`, `log`, `litter`, from today's growers |

**Assemblies.** A part is a plant document of its own, grown once by hash and used by any plant. Parts nest to depth
4; loops are refused. A kind holds one flat list of part rows (32 bytes each); deeper parts
are joined into their parent's mesh. Levels 0 and 1 are stem mesh plus parts; the cull pass writes one 16-byte index
row for each part of each near plant into a table of 262,144 rows (4 MB). A plant that finds it full is drawn at level
2, which is flat. Levels 2, 3 and the impostor are as today. No upload.

**Cards.** One rasteriser on the CPU, so a cook, a client and a test make the same bytes: colour, opacity, normal,
roughness and light passing through, 16 samples a pixel. An atlas is 512 pixels by default (256 to 2,048), two
pictures, packed as BC7 only in a cook, where the encoder is. Aim: 600 triangles for 8,000, cover of 78 to 123 % (the
gate of today's levels) and mean colour within 0.05.

**Wind and joints.** Lean and shake are summed along the parents into the vertex channels. A part leans with the place
that carries it. No bones.

**Age.** Age is a function: `(now - born) / life`, never stored. Births follow from the layer's seed, the cell and the
turn, so a dead plant's successor needs no row; the layer's start tick is saved and sent. A kind has 8 shapes of age;
between them size covers at most a factor of 1.24 (from the smallest size, 0.18). 64 steps in a life, each about 3 % in size, rewrite a tile's rows;
between two steps the shader grows each plant by its rate byte and
the batch's clock, so size never jumps. A change of shape is drawn twice with a dither for 1 second. Colliders take
the size at the tile's step, the same tick on server and client.

Worked out: 1,000,000 trees at 10,000 a square kilometre are 6,104 tiles. An hour of life renews 1.8 tiles, 296 plants
and 9.5 KB a tick; ten minutes, 11 tiles and 57 KB. Two individuals for each of 8 shapes are 16 kinds a species,
against 6 now: ageing needs P7. Far pictures use 4 shapes: three tree species take 24 of the 80 places.

**Exceptions.** Only a plant that was planted, felled or set to another age by hand has a stored row: 16 bytes, saved and
sent, at most 65,536 a layer. Past it the call returns `false`.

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

local rows = veg:GetPlants(region)                   -- (new) buffer: id, species, place, size, age
veg:SetPlants(rows)                                  -- (new) whole batch, authority only
veg:Fell(id, { Height = 0.6, Push = Vector3.xAxis }) -- (new) the falling Model
layer.LifeSeconds = 3600                             -- (new) 0 is off, 60 to 31,536,000
```

A custom step may not touch the world and is cached by its inputs. Over 5 ms it is cut off, named in the log, and the graph
runs without it. If it moves wood, the authority sends the trunks, at most 672 bytes an individual (U6). The sketch is not
exact: editing calls are those of `NodeGraph`.

### Studio

The Vegetation panel shows the canvas beside the plant, with a 1.8 m figure for scale. A pin on a node holds the picture
at that step while another node is edited: the runner keeps its output. Limbs can be coloured by any column. Below:
triangles, bytes and ms by level and node, a tab for each individual, curves. "Make own" copies a shipped species. One
edit is one undo.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| parts | a branch repeats 8 times | a part of 10 triangles | its index row costs more |
| a custom step | a shape no step makes | one for each plant | it is refused: steps see kinds |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| graph, recipe, exceptions | components, saved, sent | the setter | on change only | decides |
| trunks, crown, age | CPU, client and server | kind hash, tile step | exceptions only | decides |
| meshes, part rows, cards | card, host copy until sent | kind hash | once a kind, inside today's mesh budget | shown |
| plant rows | host and card | tile step | still 0; ageing about 10 KB | shown |
| batch clock | card | the layer's clock | 4 bytes a visible ageing batch, at most 8 KB; still 0 | shown |
| part index rows | card | cull pass | 0 | shown |

| stage | thread | may wait for | grain |
|---|---|---|---|
| custom step | script thread | - | an individual |
| grow, mesh, card | workers | its parts | an individual |
| renew a tile | workers, owner publishes | its kinds | 128 m, nearest first |

The tick never waits. The age that a script reads is right even when the picture is late.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `vegetation.grow` (exists), `vegetation.step` (new) | the graph run | ms for each node | budgets, U2 |
| kinds grown and reused; their bytes by level, part, card | `GrowOnce` | count, bytes | V1, U1, P7 |
| tiles renewed or late, plants sent | publish | count a tick | the ladder |
| part rows drawn, plants sent to level 2; limbs, sites thinned | cull pass, delayed counters; end of a run | count | limits are seen |

Counters are always on, in `GetStats`, the panel and `just bench suite.engine.vegetation.bench`. Records `plant.grown`,
`plant.felled` and `plant.shape` go into a new hook family `vegetation`, off by default.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| the form `switch` and nine growers of K2 | replace by shipped graphs | U3 hash equal | P1, P2 |
| hidden structs of K3, constant shares of K4 | replace by the table and `levels` | no second skeleton in the module | P1 |
| `LOOKS_CIRCLE` for wood | keep in version 1 of `stem` only; version 2 uses the even one | new documents: same wood hash on three systems | P2 |
| `DrawCard` in `assets` | modernise, moves to `procedural` | HLOD tests pass | P6 |
| `SpeciesFields`, `InventRecipe`, `GrowOnce`, `Harvest` | keep | their suites | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| P1 | the table, 12 steps, Tree and Shrub as graphs, spans | 4 levels of every woody species, 6 individuals, hash as the old code; at most 1.1 times its time | `just test engine.vegetation.growth`, `just bench suite.engine.vegetation.bench` | 0.5 MB an oak | U3 |
| P2 | the other forms, switch deleted | 70 of 70 species equal; 20,000 fuzz runs of graph text, 0 faults | `just test engine.vegetation.species`, `just vegetation-fuzz` | as P1 | a form needs over 6 steps of its own |
| P3 | shape and dress steps, curves, parts joined flat | 4 carve and 5 prune modes tested on a known skeleton; never over 60,000 triangles at any corner of the ranges | `just test engine.vegetation.growth` | 2 ms a step on an oak | a step over 10 ms |
| P4 | `reach` | 4,000 points of free space fill to 90 % with no limb crossing a given box | `just test engine.vegetation.growth` | 30 ms a tree | over 60 ms: dropped |
| P5 | scripts, custom steps, Studio canvas with pin | a pinned node runs 0 times while a later one is edited 20 times; an endless custom step is cut at 5 ms; edit to picture 150 ms | `just test studio.vegetation_panel`, `just test engine.scripthost.vegetationservice` | 0 when closed | a custom step cannot be cut off: steps stay in C++ |
| P6 | cards in the engine and the cook | the aim under Cards; the same bytes at 1, 3 and all workers | `just test engine.vegetation.growth`, `just content-cook` | 20 ms a 512 atlas on a worker | U5, then polygon leaves |
| P7 | parts on the card's cull pass | largest biome uses under half its bytes; draw calls equal for 1 and 1,000,000 plants; picture within the impostor gates of today | `just bench demo.mixedforest` | 0.3 ms a view, 4 MB | no gain in bytes, or ms over the limit |
| P8 | age, exceptions, batches of plants | the ladder holds; hash of age, size and trunks equal at 1, 3 and all workers, on server and client; 0 bytes with `LifeSeconds` (new) 0 | `just bench suite.engine.vegetation.bench`, `just test engine.vegetation.streaming` | ladder | a tile over 1 ms on the owner |
| P9 | felling; skeleton from glTF | 100 trees felled in one tick: one body each, trunk within 5 cm of the plant's length; a file with a bad parent, 0 joints or a loop is refused by name | `just test engine.vegetation.layer`, `just test engine.bake.model` | 2 ms a tick for 100 | the licence, for Megaplants only |
| P10 | three rounds of optimisation, guides, skill, this page pruned | every limit above holds or is changed here with a number | `just bench suite.engine.vegetation.bench`, `just docs-pages-check` | - | a round gains under 5 % |

P1 is first because all else rests on U3.

What people see, in `demo.mixedforest`:

- P5: five oaks (shipped, carved at 6 m, bent 0 to 1, pruned by light 0 to 1, own lean), walked from 2 to 200 m and
  back; one number moves and all follow. P6, P7: the hillside, parts and cards on and off.
- P8: ten minutes of life at 1 to 60 times speed. P9: ten trees felled on a slope by a joined client.

## Not doing

- Where plants stand: placement graph. Shading, crown normals, fading, giving way to buildings: foliage look.
- Exporting trees, reading Unreal assets, cutting a plant at any place by a blade.
- Competition for light between neighbours: a script can do it with `GetPlants` and `SetPlants` (new).

## Tried and rejected

Judged on paper; none was tried.

| idea | number | why | reopen when |
|---|---|---|---|
| bones, or a draw for each branch | 100 joints x 48 bytes x 1,000,000 = 4.8 GB; 361 draws an oak | V1 | hero trees under 100 |
| ageing every plant every tick | 32 MB a tick against 10 KB | V3 | never |
| growing or baking on the card | impostors share 1,000,000 triangles a frame there | a cook and a server must not need one | a bake over 100 ms |
| each tree grown to its own surroundings | [the whole tree grows again](https://www.scitepress.org/Papers/2014/46905/46905.pdf) when they change `[W]` | every tree becomes a kind | a small garden game |
