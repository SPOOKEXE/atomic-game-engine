# ECS improvements plan

**Status: decided, for v0.29, not started.** Branch: faster, and new for the card part. Checked against `3c2ed6896` on 2027-01-02. Nothing here is built.

## Goal

The store knows what changed, so nothing compares whole worlds to find out. Points on the card can remember, so 100,000 birds can avoid each other. Fur lags, settles and takes the mark of a hand.

**What the survey found.** The store is not slow, and a faster one would not be felt. Most of a card ECS exists already, under other names:

1. One write through `GetMutable` makes the store distrust that component **until the store is destroyed**, so others compare every row from then on (K1, K2). This is the one real fault.
2. Mesh instancing already lives on the card, and so do its lists, culling and levels (K12). Scene rows and groups already send only what changed (K10). What points lack is a **memory** (K11).
3. Fur has no hairs in memory. It is a drawing of slices (K13). **A card ECS cannot make fur faster, and is not needed to make it move**: a herd needs some hundred springs, which the processor does in microseconds `[G]`, U5.
4. The card is the busier side in 16 of 20 demos (K15). Work moved there makes those frames longer.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| look for changes, nothing written | 0 rows compared | server, 23,842 still things | all rows of `Transform` read each tick, part of 0.1 ms `[M]` |
| look for changes, 1 % of 100,000 rows written | 0.02 ms | probe, release, Ryzen 9 9900X | 0.008 ms from the list, 0.034 ms by runs `[M]` |
| 100,000 birds that avoid each other | 1.0 ms of card, 0.05 ms of main thread, 0 bytes sent | new bench `groupstep`, RTX 4090, 2560x1440 | not possible |
| moving coats, 20 animals of 30 bones | 0.05 ms of main thread, 0.1 ms of card | `demo.fur` with a herd, same machine | coats stand still |
| no built-in world slower | 1 % | `just bench @big` | - |

Real uses: a tick of a large server; a flock that parts round a tower; a coat that lags behind a running animal. References: Madrona runs a whole ECS on the card for batches of training worlds ([paper](https://madrona-engine.github.io/shacklett_siggraph23.pdf)) `[W]`. We take its idea of small kernels over columns and leave game logic on the card. Unity's older renderer sent only chunks that changed ([changes](https://docs.unity3d.com/Packages/com.unity.rendering.hybrid@0.4/changelog/CHANGELOG.html)) `[W]`. We take "only what changed" and leave the chunk as its unit.

## Decisions

Settled on 2027-01-02: the user took the recommended answer to all five `[U]`.

| # | question | decided | otherwise |
|---|---|---|---|
| D1 | What is the GPU ECS? | `InstanceGroup` with a memory: its points are the rows, and a `StepShader` (new) moves them. Only for what is **seen**; the world, physics and the server never read them | A whole ECS on the card: gameplay waits frames for answers, differs between makers of cards, and a server needs a card |
| D2 | Build it though no demo needs it today (K17)? | yes, after E1 to E4, with a flock as its first user | stop at E4 and E6 |
| D3 | What should fur do? | hairs stay slices. Each bone under a coat gets a small spring on the processor, and a hand leaves a mark | no E6 |
| D4 | One shared table for all rows sent to the card? | no. The only worlds measured, four views of the planet, send 0 to 14 KB a frame (K16), so it would win tidiness and risk every picture. U4 measures the others and may open this again | a slice that moves groups, scene rows, particles and bodies over, before card scene CS3 |
| D5 | v0.28 or v0.29? | all of it in v0.29 | E1 and E2 alone in v0.28 |

Assumed, say if wrong: what a flock or a coat does is not saved, not sent to other players, and may differ a little between two machines. It starts again when the world loads, and stops when the world is paused. A machine with no compute shows points where they were placed. Engine code may no longer keep a `GetMutable` pointer past the clear at the start of a tick.

## Known

Counts are of product code, without tests, benchmarks and the `ecs` module. `[M]` without a name is a probe linked to the release libraries on a machine in use, smallest of several rounds.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | distrust for good | `Store::EscapeMutable` at `mono.engine/ecs/src/Store.cpp:1480`, `Escaped` at `mono.engine/ecs/src/StoreState.hpp:489` | set by `GetMutable` and by each loop with a term that is not `const`; nothing clears it `[C]`. After one loop it still stood 1,000 clears later `[M]` | E1: a date |
| K2 | who pays | `ComponentMutationEscaped` is read in 16 files outside `ecs`, most of all `mono.engine/replication/src/Authority.cpp:1096` | replication compares rows; caches of roots, interface and animation rebuild or compare `[C]`. On the server 0.1 ms a tick is left of 0.6; on a client 0.15 to 0.19 ms a frame at most (`BIG_BOTTLENECKS_BRIEF.md`, K11 and I6) | E2 |
| K3 | bulk loops say nothing | `Store::VisitRows` at `mono.engine/ecs/include/engine/ecs/Store.hpp:2838` | a writing loop marks no row and moves no version, only K1 `[C]` | E1: marks the table |
| K4 | the clear | `PrepareTick` in `mono.engine/world/src/World.cpp:92` | once for a batch of ticks, not while replication holds changes. A suspended, faulted or remote world has no ticks and so no clear. `mono.studio/src/RobloxImportJob.cpp:178` clears once more, before the world is shown `[C]` | E1 dates by it |
| K5 | lists of changes | `EachConstChangedRuns`, `ChangedEntities`, and `TakeMembership` in `mono.engine/ecs/include/engine/ecs/MembershipJournal.hpp:132` | 1 % of 1,000,000 rows: 0.14 ms by list, 0.40 by runs. 25 %: 19.3 by list, 6.4 by runs `[M]`. The clear empties the lists; `TakeMembership` keeps them for each reader that asked, up to 262,144, but knows nothing of K3 `[C]` | E1, E3: the one reader |
| K6 | caches keyed to `LayoutRevision` | 16 files, such as `mono.engine/gui/src/Compile.cpp`, `mono.engine/scene/src/characters/Accessories.cpp` | any tag on any row breaks them. `MembershipStamp` was made for this and is used at 8 places `[C]` | E3 |
| K7 | bulk tags | `RetagEach` at `mono.engine/ecs/src/StoreState.cpp:766` | sorts, then mostly falls back to single moves: 97.6 ns a row against 82.5 one by one, at 100,000 rows `[M]` | E4 |
| K8 | loops that look their own row up again | 69 of 542 loops, 100 lookups, such as `mono.engine/physics/src/BodyInspection.cpp:43` | `Store.hpp` has no "if it has one" term `[C]`. A lookup is 5 to 10 ns at 100,000 rows `[M]` | E4 |
| K9 | systems side by side | `Scheduler::AddParallel` at `mono.engine/ecs/include/engine/ecs/Scheduler.hpp:174` | nobody uses it `[C]`. With perfect knowledge of who touches what, 20 stored profiles allow 1.0 to 5.3 % of main thread time in 17 demos, 7 to 14 % in three `[M]` | E4 deletes it |
| K10 | rows sent to the card | `InstanceResidency`, `IndexResidency`, `SentBytes`, `RowStaging`, `RowStream`, `StagingPool`, `ParticlePool`, `BodyField` under `mono.engine/render/src` | 67 `gpu::CreateBuffer(` in 42 files, 79 compute passes opened in 43 `[C]`. Untidy, but the large ones send changed rows only: scene rows by ranges and a scatter kernel (`mono.engine/render/src/ScenePasses.cpp:278`), groups by changed blocks (`mono.engine/render/src/groups/InstanceGroups.cpp:398`) `[C]` | nothing (D4) |
| K11 | memory on the card | `mono.engine/render/src/compute/ComputeGraph.hpp`, `program.Owned` in `mono.engine/render/src/compute/MeshDeformStage.cpp:1413` | a script's compute graph uploads, runs and reads back, and keeps nothing. The program of a `MeshDeformer` keeps its buffers for each part. Particles, bodies and cloth have private ones. Points of a group have none `[C]` | E5 |
| K12 | points | `InstanceGroup`, `GroupRoom` at `mono.engine/render/src/groups/InstanceGroups.hpp:69` | up to 1,048,576 points of 48 bytes, listed and drawn by the card. `GroupRoom` gives all groups room in shared buffers, one for each column: that took 23 groups from 0.77 to 0.09 ms, for SDL makes the card wait where a pass binds another buffer `[C]`. **This is the table a card ECS needs** | E5 adds a column |
| K13 | fur | `ShellSway` in `mono.engine/resources/shaders/engine-shell.glsl:57`, `GrowShell` in `mono.engine/resources/shaders/engine-vertex.glsl:127` | hairs are worked out in each pixel. `GrowShell` already bends the coat by a `lean` for each corner, and keeps strands at their length `[C]` | E6 fills `lean` |
| K14 | skinned corners on the card | `MeshDeformStage` in `mono.engine/render/src/compute` | runs for parts with a deformer only; switches off levels (`mono.engine/render/src/presentation/WorldView.cpp:446`), skips packed meshes, forgets a part after 120 unseen frames `[C]` | nothing: wrong place for fur |
| K15 | which side is busy | [card simulation](card-simulation.md) | the card in 16 of 20 demos. Work moved there makes those frames longer | rule of place below |
| K16 | bytes sent | `render.upload-bytes`, `upload_bytes_per_frame` in the bench | 0 to 14 KB a frame in four planet views, 320 KB in flight `[M]` | nothing: it is the instrument |
| K17 | who would use kernels today | demos | crowd and fish move in vertex shaders with no memory. Birds are 94 points from a script, on a path known in advance. Herds of `PlanetLife` walk on ground the processor knows `[C]` | honest answer: **no demo needs a memory yet** |
| K18 | scripts over components | `World:ForEach` in `mono.engine/scriptluau/src/LuauEcs.cpp` | builds a table for each component of each entity; no built-in demo calls it `[C]` | not now |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does any code write through a pointer after the clear? | E1 would lose that write | the audit of E1 over all suites and `just bench @big` | a few: fix them. Over 20 places: that component keeps the old way, by a flag on its type | open |
| U2 | how many components are distrusted in real worlds, and how many rows does that compare? | the gain of E2 | counters of E1 in `just bench @big` and `server.stressphysics` | under 0.1 ms a frame in all: E2 converts replication only | open; 5 on the Island client by the brief |
| U3 | what do 100,000 points with 32 bytes of memory and neighbours cost? | E5 | bench `groupstep` with cells of 2 m, 8 and 32 neighbours | over 2 ms: 8 neighbours at most, then stop | open |
| U4 | how many bytes do worlds other than the planet send, and for whom? | D4 | `render.upload-bytes` in `just bench @big`, labels of `core::GpuTraffic` | over 1 MB a frame from rows that did not change: D4 is asked again | open |
| U5 | does a spring for each bone look like fur that moves, in slices? | E6 | first step: one rabbit, one spring for the whole part, given to `GrowShell` through a material parameter, filmed at 60 frames | tips tear or swim: smaller `lean`, then no E6 | open |
| U7 | can the vertex stage read a lean for each bone with no new buffer? | E6; 8 storage buffers a stage | read the layout of bone rows for `opaque.vert`, `shadow.vert`, `velocity.vert` and count | no room: one lean a part | open |
| U6 | `presentation signature` is 8.5 % of the main thread in StreamedTown and 2.9 % in StressPhysics `[M]`. Can it sign changed rows only? | largest single reader of whole rows | E3: count rows signed against rows changed | under a third changed: a sum of row hashes kept by slot. Else leave it | open; its rule is that it depends on rows alone |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | any writer | store | row or table, and the date | store | at the write | the audit names the component |
| join | store | each reader | rows changed, tables written whole, rows gone; or "look at all" | store keeps it for each reader | a reader that asks at least once between two clears gets lists | slower reader, more than 262,144 rows, first call: look at all, as today |
| link | reader | store | identity of the store with the date | reader | each time it asks | `Load` changes the identity: look at all |
| join | store | replication | the above, and its own hashes of rows | replication owns the hashes | at a publish | see E2: a hash never describes older bytes than were sent |
| join | world suspended by Studio | store | no clear happens | world | until it ticks | distrust lasts that long, as today |
| join | world clock | `StepShader`, springs | seconds, later the rate by place of card simulation S2 | world | each drawn frame | paused: 0 steps |
| join | [card scene](card-scene.md) CS2, CS5 | here | lists for each eye and `PlaceShader` | card scene | step, then place, then list | no `StepShader`: as card scene says |
| join | [card simulation](card-simulation.md) S1, S8, S9 | here | nothing is shared but the prefix sum | each its own | - | - |
| join | bones | springs of `Fur` | joint frames, now and before; a `Fur` may come from the Model above | scene finds the coat, render owns springs | after bones, before rows are packed | no bones: one spring for the part |
| join | springs | `opaque.vert`, `shadow.vert`, `velocity.vert` | `lean` into `GrowShell`, this frame's and the last | render | with the bone rows | 0: the picture of today |
| link | `StepShader` | `ShaderScript` | its name | scene | on change | unknown or refused: points as placed, one line in the log |

Not touched: the layout of tables and columns, snapshots and their format, entity handles, physics, cloth, plants, water, sound, particles.

## Model

**Rule:** a write is dated where it happens, every reader asks "what changed since I looked", and the world never asks a row that lives on the card.

```
write by row   -> row marked, listed                          (as today)
write by loop  -> table written whole, in this date           (new)
row leaves such a table -> that row is marked and listed      (new; a table that moves whole takes its date along)
pointer given  -> row marked; may be written until the clear
clear          -> lists go to each reader that asked; date + 1

reader, trusted     -> lists
reader, same date   -> lists, and once more the rows given by pointer and tables written whole
reader, missed one  -> look at all
```

So distrust lasts until the next clear and not for life. What keeps it sound:

- A reader may look and then the same row is written again, before the clear. Everything dated on or after the reader's own date is therefore looked at again.
- Only an **observed** component has marks and lists. For any other, and for `GetUnobserved`, the date belongs to the component: its readers look at all rows in that date and trust it after.
- A table written whole costs its rows only, not those of other tables.

**Where new work goes.** It decides something: processor. Only seen, and worked out from place and time: a shader with no memory. Only seen, must remember, thousands of them: `StepShader`. Only seen and under about 1,000: processor, as the springs of fur.

Rivals. *A whole ECS on the card*: D1. *A date for each page of rows, like Unity*: with 1 % of rows written at random, 366 of 391 pages are touched, 94 % `[M]`. *Every `GetMutable` to `GetMutableImmediate` by hand*: about 282 places, and the next careless one brings the fault back.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `GroupRoom`, one buffer a column for all groups | several groups in one pass | a buffer for each group | SDL waits at each new binding (K12) |
| list of rows | under about a tenth changed | the list for many rows | 3 times slower at 25 % of 1,000,000 (K5) |
| two state buffers that change places | a row reads its neighbours | reading and writing one buffer in a pass | SDL does not order it ([SDL](https://wiki.libsdl.org/SDL3/SDL_BeginGPUComputePass)) `[W]` |
| jobs inside a system | thousands of rows | systems side by side | K9 |

No new module. Dates are in `ecs`, `StepShader` in `scene` and `mono.engine/render/src/groups`, springs in `render`.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| dates of tables | store, 8 bytes a table and watched component | the loop | 0 | decides |
| placed points | processor, copy on the card | script | 48 a changed point, by blocks of 4,096 as today | only shown |
| memory of points | card, a column of `GroupRoom`: 32 bytes a point, twice, 64 MB at 1,048,576 | step kernel | 0 | only shown |
| springs of coats | processor, 32 bytes a bone | render | 16 a bone of a coat in sight: 9.6 KB for the herd | only shown |
| touches | processor | contactors near a coat | 32 each, 4 a coat | only shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| gather changes | owner of the world | nothing | a component |
| springs | workers, after bones | bones | 256 bones |
| record steps | render thread, graphics queue | placed points sent | one pass for all groups that share a shader |
| steps | card | the copies | 64 points a group of threads; fixed 1/60 s, at most 4 a frame |

A step runs once for a world in a frame, however many eyes see it, and not at all when no eye did for 1 s. Afterwards it goes on from where it stood.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `ecs.tables`, `ecs.distrusted` (new) | `Store::ClearChanges` | count | U2 |
| `ecs.rows.compared` (new), by reader | the reader of E3 | rows | budget rows 1, 2 |
| `ecs.audit.late` (new) | debug audit in `Store::ClearChanges` | writes, with the component's name | U1 |
| `render.groups.steps` (new) and a card timer | step pass | count, ms | budget row 3 |
| `render.coats.springs` (new) and a span | springs | count, ms | budget row 4 |

The counts are always on and are added once a clear or a frame, not once a row. The audit is a switch: it keeps a hash of each row that has readers and compares at the clear, so it is for tests only. All print in `just bench ID`.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `Escaped` for life | replace | U1 audit at 0 | E1 |
| row comparing in `Authority.cpp` for distrusted components | replace; keep for "look at all" | replication suites, same state on the client | E2 |
| `LayoutRevision` as a key of caches in 16 files | replace where the cache asks who has a component; keep where any layout matters, with a line that says why | `rg LayoutRevision` | E3 |
| `Scheduler::AddParallel` and waves | delete | no callers; its bench, tests, `docs/learn/frame-and-tick.md` and `skills/atomic-cpp-engine/SKILL.md` go with it | E4 |
| sort in `RetagEach` | modernise: count by table first, sort only a table that moves whole | bench `structure` | E4 |
| uploaders of K10 | keep | D4 | - |

## Slices

In this order. E1 to E4 need nothing that comes after them. E5 is built after E4. E6 needs none of the others, and may move forward.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| E1 | dates for pointers and for tables written by a loop, rows that leave such a table, audit, counters | P1: a reader that asked before the clear compares 0 rows after it. P2: the audit finds 0 late writes in all suites and all worlds of `@big`; U1, U2, U4 have answers here. P3: a planted late write is found and named. P4: loop, then move by tag, by whole table and by destroy: the reader hears of each row | `just test-pr --all`, `just bench @big` | a loop 1 % slower | more than 20 late writers |
| E2 | the 16 files of K2 ask by date; replication signs again each row it sent while it trusted | P5: 23,842 still things: 0 rows compared, no `Transform` read. P6: 10,000 random steps of pointer, loop, `Set`, add, remove, destroy, load, held changes and suspend, with two readers at different rates: each hears of every row a full compare finds. P7: value A, sent B, a loop back to A: the client has A | `just bench link.replicationstress`, `just test-pr --all` | nothing slower by 1 % | U2 says replication only |
| E3 | one reader `ChangedSince` (new) over `TakeMembership`, that picks list or runs; caches of K6 to stamps; U6 | P8: within 10 % of the better way at 1, 10 and 25 % of 100,000 and 1,000,000 rows. P9: a tag on 1,000 rows that no cache asks about rebuilds 0 caches | `just bench suite.engine.ecs.bench.iteration`, `just test-pr --all` | budget row 2 | a cache gains nothing: it stays, with the reason |
| E4 | `Maybe` (new) term for loops, used in the 69 loops of K8; `RetagEach`; `AddParallel` deleted | P10: bulk tags never over 1.05 times the single ones, whole tables as fast as today. P11: 0 loops look up a component of their own row | `just bench suite.engine.ecs.bench.structure`, `just sims-test` | 1 % in `server.stressphysics` | `Maybe` slows loops without it |
| E5 | memory column in `GroupRoom`, `StepShader`, neighbours by cell with the sums of `body-scan.comp`, demo `Flock` (new) | P12: budget row 3, no two birds nearer than half a wing for over 1 s. P13: paused for 10 s, 0 steps and not one bird moves. P14: a hash of the world is the same with it on and off. P15: the same bird stands at the same place in the eye, a mirror and a wormhole | `just bench suite.engine.render.bench.groupstep` (new), `just render-check` | groups with no `StepShader` cost what they do today | over 2 ms at 100,000 |
| E6 | U5 first; then springs for each bone, `lean` in the three vertex stages, touch | P16: budget row 4. P17: after a stop the tips rest within 1.5 s and pass the middle at most twice. P18: with `Sway` at 0 the picture is today's to the byte. P19: a part that jumps 5 m in a frame keeps its coat still. P20: shadow and motion lean with the picture | `just bench demo.fur`, `just render-check` | budget row 4 | U5 fails |
| E7 | three rounds of speed against the goal's table, then this page is cut down | P21: each budget met, or its number and reason here | `just bench @big`, `just check-pr` | - | a round gains under 3 % |

**E5, what an author touches.** `StepShader` on `InstanceGroup`, a `ShaderScript` with one function, here for a flock:

```glsl
void Step(inout PointState p, StepInput i) {
	vec3 away = vec3(0.0);
	for (Near n = NearFirst(p, 2.0); NearNext(n);) away += p.Position - n.Position;
	p.Velocity += (away * 4.0 + (i.Home - p.Position) * 0.05) * i.Seconds;
	p.Position += p.Velocity * i.Seconds;
}
```

`Reach` (new): metres a point may leave its place, 0 to 1,000, 50 by default. The kernel holds it there, so the processor still knows when a whole group is out of sight. 0 means the shader may only turn and scale. A number that is not finite puts the point back to its place. At most 32 neighbours are seen. `SetPoints` starts again the points of changed blocks only. Walk: open `Flock`, fly through it, pause, look in a mirror and through a wormhole.

**E6, what an author touches.** On `Fur`: `Sway` (new), 0 to 1, 0 by default so that old worlds stay as they are; `Stiffness` (new), 0 to 1, 0.5 by default; `Touch` (new), on or off, which uses the `DeformCollider` parts that deformers know. Numbers outside are brought to the nearest end. Walk: open `Fur`, run with the rabbit, stop, stroke it with a hand, look at close range and from 20 m.

## Not doing

- Gameplay, physics or a server on the card (D1).
- Rows for single hairs (K13), or a shared table for cloth and water, which have their own kernels.
- A shared table for everything sent to the card (D4).
- Columns as buffers for scripts: no demo loops over components (K18). Reopen with a game that loops over 10,000 from a script.
- Queries cached across worlds and relations between entities: a loop over 1,024 tables costs 2.3 us to start `[M]`.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| dates for each page of 256 rows | 94 % of pages touched by 1 % of rows | sends nearly all | writes become local |
| systems side by side by declared access | 1.0 to 5.3 % in 17 of 20 demos, as an upper bound | every system would need true declarations | a world with many heavy systems that share nothing |
| fur springs for each corner, on the card | switches off levels and needs a new way out of `MeshDeformStage` (K14) | 600 springs on the processor do the same work | a coat must show single finger marks |
| rows aligned to cache lines, tables with holes | `mono.engine/ecs/docs/TODO.md` | decided there | as that page says |
| loops made cheaper | 100,000 rows in 0.04 ms, 0.4 ns a row | already near memory speed | - |

Ready line: `/goal build docs/system-plans/ecs-improvements.md, E1 to E7 in order, one commit a slice, with the answer to each unknown written into the page before the slice that needs it`
