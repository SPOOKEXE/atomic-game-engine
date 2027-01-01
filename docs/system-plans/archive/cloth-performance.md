# Cloth performance

Where a cloth tick goes in `ClothBench.luau` and `Cloth.luau`, which tool
answers which question, what is done about it and what was tried and refused.
Figures are from the `bench` preset on a 12 core, 24 thread Ryzen 9 9900X.
Tick figures are the mean of five runs, with the least and the most. Solver
figures are one thread's own CPU time on captured steps. The current figures
are from commit `d4416fffc` at a load of 2 to 8; the older tables, at a load of
40 to 70, compare with them only as noted.

## Who steps the cloth

- A client playing a script steps it once, in its one world, and draws it.
- A server steps it too (scripts read it and parts are pushed by it) and draws
  nothing. A client joined to that server steps its own copy as well: cloth is
  simulated on both sides from the same rows and never sent.
- Studio's Play steps the server world and its client world in one process,
  and its server world is registered to present, since a panel may show it.
  While no panel shows it, it presents nothing (`deform/Presentation.hpp`), as
  a server never does. While one does, the link leaves out what it draws: a
  drawable's `Transform`, `Bounds` and `EditableMesh` cross only when it
  appears (`mono.engine/replication/src/Defaults.cpp`), and a mesh a soft body deforms in
  place crosses only when someone else edits it
  (`scene::EditableMeshContentKey`).
- An overlay or a promotion gives a store a new identity. Cloth, soft bodies
  and strands keep their state by identity, so a client used to build every
  one of them again from rest on each overlay, a real client too whenever an
  oversized row arrived. Their state now moves to the new identity when the
  clock went on by one tick across the change (`WorldLease.hpp`).
- The device solves a group only when nothing but the picture depends on it.
  In `Cloth` that is the flag, the stall and the crane's banner. The rest use
  self collision, tear, or are read by the script. In `ClothBench` it is the
  flag field's 64 flags on a client that draws them: every other group draws
  its particles, or uses self collision, tear or pushed parts. `MeshCloth` is
  never sent.

## Where a tick goes

Server, 300 ticks without pacing, the first 20 left out, ms a tick:

| ClothBench | 30 ticks a second | 60 ticks a second |
|---|---|---|
| tick | 19.53 (19.42 to 19.68) | 10.39 (10.36 to 10.43) |
| `deform.softbody` | 13.85 (13.76 to 13.99) | 6.16 (6.10 to 6.21) |
| `deform.cloth` | 2.00 (1.99 to 2.00) | 1.83 (1.81 to 1.84) |
| `script-heartbeat` | 2.80 (2.78 to 2.81) | 1.86 (1.84 to 1.88) |
| `deform.strands` | 0.58 (0.58 to 0.59) | 0.31 (0.30 to 0.31) |

| Cloth | 30 ticks a second | 60 ticks a second |
|---|---|---|
| tick | 7.54 (7.52 to 7.56) | 3.90 (3.87 to 3.92) |
| `deform.softbody` | 7.42 (7.39 to 7.44) | 3.79 (3.76 to 3.80) |
| `deform.cloth` | 0.04 (0.04 to 0.04) | 0.04 (0.04 to 0.04) |

`deform.softbody` holds the cloth's last solve (`ClothHandoff`): in ClothBench
every island of one group, in Cloth every group. A server ticks 30 times a
second unless told otherwise.

Substeps count each 1/60 s since `6d44f917b`, so a 30 tick server takes twice
the substeps a tick it took before and costs about what a 60 tick server costs
in solver time. The same tool on ClothBench, at a load of 4 to 6:

| ClothBench, ms a tick | `ebeb22504` | `6d44f917b`, substeps each 1/60 s | `d4416fffc`, VBD search in shares |
|---|---|---|---|
| tick, 30 ticks a second | 15.41 (15.36 to 15.49) | 23.26 (23.19 to 23.35) | 19.53 (19.42 to 19.68) |
| `deform.softbody`, 30 | 10.03 (10.00 to 10.10) | 17.76 (17.73 to 17.80) | 13.85 (13.76 to 13.99) |
| tick, 60 ticks a second | 13.32 (13.28 to 13.35) | 13.31 (13.22 to 13.37) | 10.39 (10.36 to 10.43) |
| `deform.softbody`, 60 | 9.24 (9.15 to 9.27) | 9.20 (9.16 to 9.26) | 6.16 (6.10 to 6.21) |

### Before the cloth remake

These compare with nothing above. ClothBench's stations were rebuilt since
(`docs/system-plans/cloth-remake.md`), the server stepped half today's
substeps a tick, and the load was 40 to 70. "Before" is commit `a1cf42a85`,
whose solver was as it was before any of this. Frame figures are the mean of
five runs; solver figures the least of 20.

| ClothBench | before | after |
|---|---|---|
| tick | 98.9 (96.9 to 100.6) | 32.3 (29.0 to 36.1) |
| `deform.softbody` | 42.3 (41.5 to 42.7) | 8.1 (7.2 to 9.4) |
| `deform.cloth` | 40.8 (40.1 to 41.7) | 11.4 (10.4 to 12.6) |
| `script-heartbeat` | 13.5 (13.1 to 14.0) | 11.4 (9.9 to 12.7) |
| `deform.strands` | 1.54 (1.50 to 1.58) | 0.72 (0.69 to 0.75) |

| Cloth | before | after |
|---|---|---|
| tick | 30.9 (30.0 to 31.5) | 9.6 (8.7 to 10.5) |
| `deform.cloth` | 27.1 (26.4 to 27.7) | 8.1 (7.4 to 8.9) |
| `deform.softbody` | 3.0 (2.9 to 3.0) | 0.8 (0.7 to 0.9) |

Client, headless, ClothBench, ms a frame: 110.7 (92.7 to 120.6) before, 49.8
(44.7 to 51.6) after; its `simulation` 91.6 and 29.2. In a client's table a span
is the worst single reading of a frame, and a frame this long holds two ticks.

Solver time a tick, one of each cloth, the same captured steps at a load of 67:

| Phase, ms | ClothBench before | after | Cloth before | after |
|---|---|---|---|---|
| links and tethers | 17.6 | 6.9 | 22.0 | 4.3 |
| shapes against faces | 28.8 | 14.7 | 0 | 0 |
| shapes against links | 10.7 | 6.0 | 0 | 0 |
| shapes against particles | 24.9 | 9.7 | 7.8 | 2.4 |
| stretch limit | 8.9 | 5.0 | 0 | 0 |
| self contact | 6.8 | 2.7 | 13.8 | 5.5 |
| volumes and clusters | 2.0 | 1.9 | 0 | 0 |
| all | 84.6 | 42.2 | 39.7 | 9.9 |

Links in Cloth count the caller's share only: its largest group is split over
workers.

A plain sheet (`just bench suite.engine.deform.bench.cloth-solvers`, load 60), ms a step:

| | before | after |
|---|---|---|
| XPBD 32 x 32 | 1.06 | 0.41 |
| XPBD 32 x 32, self collision | 1.89 | 0.64 |
| XPBD 64 x 64 | 4.01 | 1.80 |
| XPBD 64 x 64, self collision | 7.45 | 2.87 |
| VBD 32 x 32 | 2.58 | 2.73 |
| VBD 32 x 32, offset self contact | 9.5 | 7.4 |
| VBD 64 x 64 | 13.2 | 12.5 |
| VBD 64 x 64, offset self contact | 102 | 92 |

VBD's own sweeps are as they were: what moves in those rows is the load.

## What is done

Same bits as solving one by one, at any number of workers, unless it says so.

| What | Where | Gain |
|---|---|---|
| Near lists by distance to the shape's own box, not to its centre | `NearLists` | replay: ClothBench 0.77, Cloth 0.93 of the time |
| Links, tethers and the stretch limit four at a time, in an order that answers as one by one | `LinkBatches` | 0.77 and 0.53 |
| Self collision read by columns of cells, four particles at a time; slack tethers passed over | `SelfGrid` | 0.92 and 0.67 |
| Cloths on different Bodies side by side, those on one Body in a chain on one worker | `SoftBodySystem` | `deform.softbody` 33.7 to 8.6 ms; the chain 10.2 to 6.7 |
| Groups that push parts side by side unless they may meet the same part | `ClothSystem` | `deform.cloth` 18.9 to 10.3 ms |
| A cloth particle's place on a body's surface found once a query | `BodySurface` | within that of the two above |
| Each particle's side of a shape worked out four at a time, so a face or link wholly past one side is passed over | `ShapeCodes` | 0.89 and 0.99 |
| Faces between the points of a large box passed over | `ShapeCodes::NearGrid` | tablecloth 0.89, net 0.91 |
| `ShowParticles` sheets and bodies move their drawn vertices | `ParticleView` | client: finishing cloth 4.7 to 1.2 ms |
| Sheets of one group that nothing joins, with no shape near, on a worker each for a whole substep | `LinkOrder` | the Cloth tick 10.2 to 8.9 ms |
| The VBD search tests boxes four at a time | `OffsetContact` | replay under VBD 0.81 |
| The VBD offset self contact search in fixed shares of 32 particles or edges side by side, joined in share order, each item's features marked with a stamp on a list per thread and each share's gaps kept as a list | `OffsetContact` | replay: the wring 15.0 to 4.59 ms a step; bench server ClothBench at 30 ticks, five interleaved pairs: tick 23.0 to 19.4 ms, `deform.softbody` 17.6 to 13.8; `just bench suite.engine.deform.bench.cloth-solvers`, load under 1, VBD with offset self contact: 32 x 32 5.46 to 2.76 ms, 64 x 64 59.8 to 15.2 (the same run on one thread 5.41 and 61.8); every captured step of 600 ticks at 30 and 60 the same |
| A soft body's links in colours, not by corner (`ColourOrder`) | `SoftBodySystem` | the soft ball's step 3.54 to 2.73 ms, its links 1.67 to 0.82 |
| The cloth step's last solve beside the soft bodies, while none may meet a part it pushes | `ClothHandoff`, `ClothMayReach` | server ClothBench: `deform.cloth` and `deform.softbody` 16.9 to 11.9 ms, `simulation` 20.1 to 15.2 (six pairs, same binary, load 29) |
| A Studio Play server world that no panel shows draws no cloth, soft bodies or strands | `deform/Presentation.hpp`, `Editor::Simulate` | release studio, headless, ClothBench, play with the server panel closed, 900 frames, three interleaved pairs at a load of 15 to 24: frame 54 to 59 ms became 11 to 19, play links 20 to 23 ms became 0.6 to 0.9, the client world 15 ms became 8 to 9, overlays (`replica.snapshot`) in 56 to 62 frames of the window became none, client cloth builds in 29 to 32 frames became 2 |
| With a server panel open, the play link leaves out what the server draws: a drawable's `Transform`, `Bounds` and `EditableMesh`, and an in-place soft body's picture of its mesh | `mono.engine/replication/src/Defaults.cpp`, `scene::EditableMeshContentKey` | release studio, headless, server panel open, 900 frames, three interleaved pairs: ClothBench frame 33.4 to 34.5 ms became 19.6 to 21.1, play links 12.1 to 12.7 became 0.62 to 0.66, `Authority::Streaming` 5.6 to 6.0 became 0; Cloth frame 3.1 to 3.6 became 1.6 to 1.8, play links 0.87 to 1.04 became 0.14 to 0.17. `just bench suite.studio.bench.clothplay`: 627,280 bytes a tick became 1,337, as a non-presenting server sends |
| A client keeps its cloth, soft body and strand state across an overlay or promotion, which give its store a new identity with the clock kept | `WorldLease.hpp` | release studio, headless, Play with the default panels (server view open), 30 s, two interleaved pairs, ms a tick: ClothBench client world 15.7 to 16.7 became 8.0 to 9.9, client cloth builds in 29 to 30 frames of the window became 1, frame 56 to 61 ms became 36 to 42; Cloth client world 5.4 to 6.7 became 0.9 to 1.0, builds in 183 to 189 frames became at most 1 |
| A drawn particle is two octahedra, the one its look does not show shrunk to a point, so touching or not moves vertices instead of recolouring them, which made the renderer build the whole mesh again | `ParticleView` | client ClothBench capped at 60 fps, four pairs, ranges: `mesh-residency` 0.58 to 0.97 ms became 0.44 to 0.45, `cloth finish` 0.71 to 1.05 became 0.59 to 0.63, CPU per drawn frame 5.0 to 10.6 became 3.2 to 3.4 |
| Soft bodies readied while the cloth's last solve runs: item 0 of the joint solve readies them on the stepping thread, the cloth's groups start at once, and each body's chain waits only for item 0 | `SoftBodySystem` | bench server, ClothBench, 400 ticks, four interleaved pairs beside other agents' builds: `deform.softbody` outside its parallel solve 0.58 to 0.59 ms became 0.05, the span 9.95 to 10.27 ms became 9.57 to 9.66; every captured step of 600 ticks the same file for file |
| A soft body's picture (its drawn vertices, a body in place's mesh-space vertices, its particles' looks) made on the worker that solved its chain, and its triangles listed only when its mesh is built again | `SoftBodySystem` | release studio, headless, ClothBench Play, three interleaved pairs: the stepping thread's `soft body finish` 0.45 to 0.52 ms of CPU a tick (mean) became 0.39 to 0.46; every drawn mesh, normal, box and revision over the soft body tests the same |
| Both, as they ship | `SoftBodySystem` | release studio, windowed 1280 x 720, default Play layout (server view open), 60 tps, 900 frames, seven interleaved pairs, load about 11: `deform.softbody` (the worse of the two worlds each frame) p50 2.50 to 2.82 ms became 1.56 to 1.93, mean 2.84 to 4.21 became 2.17 to 2.51; frame time moved within its noise (mean 36 to 45 ms either way) |
| A lattice's and a soft body copy's next drawing (moved vertices, their normals, the particle spheres, the box) worked out by the worker that solved it and handed to its mesh whole; what builds the mesh again, tints it or finds it written meanwhile draws from the start | `scene/editable/EditableMeshMotion.hpp`, `ClothSystem`, `SoftBodySystem` | release client, headless, ClothBench, three interleaved rounds at a load of 55 to 70, ms a frame of the stepping thread: `cloth finish` 2.04 to 2.10 became 0.49 to 0.50, `soft body finish` 0.93 to 0.95 became 0.23 to 0.29; captured steps the same to the bit |
| Moved meshes written into the mesh table side by side, from the meshes' own arrays without a copy first | `MeshTable::PatchAll`, `EditableMeshUploader` | release client, headless, ClothBench, three interleaved rounds at a load of 65 to 95: `editable meshes` on the frame thread 4.9 to 5.3 ms a frame became 3.0 to 4.2, for about 5 ms of worker time; Cloth, with fewer than 16,000 vertices, stays on one thread |
| A mesh that moves casts its own shape in the wide sun maps, and is simplified for them only once it has rested for 60 updates | `CasterShapes` | release client, headless, Cloth, three interleaved rounds: `Renderer::Render views` 3.8 to 4.5 ms a frame became 1.7 to 1.9 and the workers' 4.3 to 5.4 ms of `sun caster shape` went; one picture of each demo the same as before |
| The pieces of a moved mesh are bounded only when a view reads them, which none does for cloth | `MeshTable::BoundClusters` | client ClothBench, headless, 320 x 180, base and new in turns, two rounds, million instructions a frame: `WritePatch` 22.8 and 21.6 to 6.5 and 6.4 in the release build, 121 and 127 to 35 in the unoptimised one |
| A strand set and an in-place body that draw their particles move the vertices they drew before, where a new mesh was built each tick | `StrandGeometry`, `ParticleView` | the same runs, unoptimised build: `PublishStrands` 29 and 23 to 5 and 8, `PublishInPlace` 7.7 and 9.0 to 1.3 and 1.2 |
| A search for the nearest face keeps the distance of each box it put off, and a face normalises its three edges once, not once for each corner | `BodySurface` | the same runs: `Nearest` 24.8 and 26.1 to 21.8 and 21.4 in the release build, 597 and 534 to 431 and 455 in the unoptimised one |
| Particles out of a shape's reach are left out before they are turned into its frame | `ParticleSystem`, `StrandSystem` | the same runs: `Overlap` 5.7 and 3.4 to 1.5 and 1.3 in the release build, 59 and 55 to 9 and 13 in the unoptimised one. All four together: the unoptimised server 22.5 to 21.9 thousand million a tick, the release one 1.84 to 1.82 |

Results that differ from the one by one solver:

- A MeshSoftBody, or a SoftTissue on no lattice, pulls its links in colours.
  Built by corner, the sphere's 34,560 links were a chain 8,383 deep that filled
  a batch with fewer than three. It is a different order of the same links, so
  the ball's bits change; on the same captured steps its mean stretch error goes
  from 0.440% to 0.426% and its largest stretch from 9.76% to 9.95%.

- Self collision meets a pair in another order where two cells share a bucket.
  Over the captured sail pile 15,503 particles are met for 15,506, with the same
  stretch and depth.
- A part that one cloth shoves more than 4 studs in a step toward another cloth,
  or toward a soft body solved beside it, is met by that one a step late. The
  frame graph counts the soft body case as `cloth pushed into a soft body late`.
- With `LayerCoupling` above 0, a lower layer is drawn after the layer over it
  has pushed it back.
- A particle's drawn sphere keeps the normals it was first drawn with.
- A drawn particle is an octahedron, not an icosahedron: twelve corners a
  particle for its two looks, as many as one icosahedron had.

## What limits it now

Replayed from 600 ticks of a 30 tick server, one thread, ms a step:

- ClothBench's tick waits for the trampoline: 12.4 ms in one line, 24
  substeps against 19 shapes. Its faces against bricks take 4.1, links
  against bricks 2.3, particles against shapes 1.3, the stretch limit 2.5
  (41 passes a substep) and its links 0.8. No two of its passes may overlap.
  With the trampoline left out (`ClothBenchStations`) the tick is 16.4 ms, not
  19.4.
- Next are the soft ball (5.3) and the cover worn on it (5.0), a chain of
  10.3 on one worker, then the tablecloth (6.6), the strand lengths (5.4) and
  the wring (4.7, of it 2.2 its search in shares). The cover is links,
  particles against the ball and self contact; its particles are all touching
  the ball, so most of that is real contact.
- `deform.softbody` waits for the cloth more than for its own bodies. Its
  joint solve holds the cloth's last solve, and in ClothBench that is the
  trampoline's group. Before the remake, in headless
  Studio Play, thread CPU over 1,122 ticks, the longest cloth group's p50 was
  5.8 ms and the cover's 4.7; the cover was the longer in 8% of ticks. Faster
  soft bodies only shorten the span in those ticks, or where the cloth is not
  handed over. What is left of the soft bodies on the stepping thread is
  drawing: in a presenting world about 0.4 ms a tick, of it about 0.19 the
  normals (`RecalculateEditableMeshNormals`) and 0.14 the vertex writes.
- `deform.cloth` leaves its last solve to `deform.softbody`, registered right
  after it in every host, and the two solve side by side. The soft bodies are
  then readied before the cloth's pushed parts move, so `ClothMayReach` lets it
  happen only while no soft body could gather a pushed part (swept from where
  it remembers it, plus 4 studs of shove), hang from, press on or take a bone
  or deform collider from one. A body that only remembers a part has it
  remembered again where the push left it. In ClothBench and Cloth that holds
  every tick and every captured step is the same to the bit. The joint solve
  now waits for the trampoline and the cover together.
- Cloth waits for the sail pile, 6.4 ms a 30 tick step: 3.4 self contact and
  2.4 two shapes against 2,376 particles.
- `script-heartbeat`, mostly the demo's own measuring in Luau, is 2.8 ms of
  ClothBench's 19.5 at 30 ticks.

## Tried and refused

| What | Why |
|---|---|
| The stretch limit begun from the last substep's pulls | Halves the passes (trampoline 0.92, tablecloth 0.85), but a yanked cloth drags a cup 1.0 studs where it dragged it 0.18 under XPBD, and 3.8 for 0.20 under VBD |
| A list of self collision pairs kept over steps | Wring 3.8 times slower, the soft cover 1.6 times: the cloth moves too far between steps |
| Volumes four at a time | Every tetrahedron of a ball shares its centre particle, so none may go together |
| Links of the sail pile split over workers | Its shapes need a join every iteration: links 0.5 ms become 0.65 to 1.0, the tick 10.0 (9.2 to 10.5) becomes 10.4 (9.6 to 11.3) |
| Sleep for settled cloth | Of 31 cloths five are ever still (the metal, silk and shirt cloths, the stall and the tarp): 3.3 of 30 ms of solver time in ClothBench and 0.25 of 8 in Cloth, none on what the tick waits for |
| Wider rules for what the device solves | Every ClothBench group draws particles, is read by the script, or uses edge contact, self collision or pushed parts. In Cloth, what is left once self collision and tearing are in is under 1.5 ms of CPU a tick, spread over workers |
| Colours of 256 particles a range in VBD | 29.5 and 31.2 ms for 29.7 and 30.5 |
| Leaving out of the VBD search what was built beside a particle before finding its nearest point | No change: what remains is pairs that are near |
| MeshCloth links in colours too | On the same captured steps the skirt's mean stretch error goes from 1.69% to 2.13% and its largest from 20% to 34%, and the drapes' mean error 1 to 5% higher: a pass in corner order carries a pin's hold down a hanging sheet. Starting the colours from the pins, ring by ring, was worse still (skirt 43%, cover 86%). The cover alone got better (3.63% to 3.54%) |
| Batches reordered by how many batches each must follow | Same bits and no faster: a mesh's corner order is a chain, and the trampoline's batches were already in order of depth |
| A body's volumes read and written as 16 byte places | Same bits and no faster: every tetrahedron waits on the one before through the centre, about 100 cycles each, store forwarding or not |
| Stretch limit batches passed over while none of their particles moved | 61% of the trampoline's batches pull on every pass and 86% of the idle ones have a moved neighbour, so it would save little. Built with a moved clock a place: same bits, the trampoline's limit 2.59 ms a step for 2.53 |
| Two icosahedra a drawn particle for its two looks | Twice the corners to send each step: in four client pairs `mesh-residency` went from 1.0 to 1.7 ms to 1.5 to 2.8 and `cloth finish` from 1.1 to 1.5 ms to 1.5 to 2.6. A recolour costs more than a move, but a move of twice the corners costs more again |
| Drawing a presenting world's soft bodies inside the joint solve, on the stepping thread once their chains were done | Item 0 then waited for the cover and solved chains itself; with Studio's two worlds sharing the pool the caller took nearly every chain, and `deform.softbody` p50 went from 6.3 ms to 12.1 to 12.6 (three headless pairs) |
| Strand sets of different parts solved side by side | `strand solve` on the stepping thread 0.55 ms a frame became 0.63 with 0.3 to 0.8 of worker time on top: too small a piece of work |
| The device's drawn vertices read back in shares on workers | `mesh deform poll` 0.42 to 0.48 ms became 0.40 to 0.49 |

## Tools

| Question | Tool |
|---|---|
| What does each phase of each demo cloth cost, and did a bit change? | `just cloth-capture`, then `just bench suite.engine.deform.bench.cloth-replay` |
| Do two builds simulate whole demos alike, surfaces and pushed parts too? | `just cloth-capture <directory>` with each, then `diff -r` |
| What does a tick cost by span? | a bench server with `--game`, `--ticks 300 --unpaced --profile-out PATH --profile-window 1`, five times, or `just bench --a` for two builds |
| What does a plain sheet cost at each size and solver? | `just bench suite.engine.deform.bench.cloth-solvers`, `just bench suite.engine.render.bench.device-cloth` |
| What is hot in a demo? | `perf record -m 16 -e cycles:u` on the bench server with `--game`, `--ticks` and `--unpaced` |
| What does a frame cost? | `client --script <demo> --headless --frames N --max-fps 60 --profile-snapshot PATH` |
