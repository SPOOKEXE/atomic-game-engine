# Card simulation and local time plan

**Status: proposed for v0.29.** Branch: faster, with new parts (local time, gas, prints, free water). Checked against `dbd5beb2b` on 2026-12-31. "The card" is the graphics card.

Tags: `[C]` read in our code, `[A]` reported by a reader and not checked again, `[M]` measured, `[U]` asked for, `[W]` from the web, `[G]` a guess that needs a probe. Rules V1 to V10 are in [video-features.md](video-features.md), E1 to E6 in [light-features.md](light-features.md).

## Goal

A beam of light can slow, stop or start time for all it touches: crates, people, cloth, waves, fire, smoke, grass and sand `[U]`.
Work that is only seen leaves the processor for the card, where that makes the whole frame shorter `[U]`.

Every limit is a **target**, on the machine and build of V2: Ryzen 9 9900X, RTX 4090, `release`, 2560x1440.

| budget | limit | scene | today |
|---|---|---|---|
| nothing has a rate | 0 dispatches, 0 bytes, store hash equal to today's | every demo | no such system `[C]` |
| 10,000 moving bodies, 8 volumes | 0.5 ms on the workers a step `[G]` | crates under a sweeping beam | - |
| field of 1,048,576 particles | card time of its step under a fifth of today's | `suite.engine.render.bench.gpu-particle-field` | all rows step, 72,000 can be drawn `[C]` |
| cloth pictures | 1.0 ms less main thread | `demo.clothbench` | meshes 2.51, convert 0.74, record 1.51 ms `[M]` |
| moving parts | 3 ms less main thread | `demo.stressphysics` | blend 2.92, packing 6.04 ms `[M]` |
| 20,000 pieces of debris | 1.5 ms card, 0.1 ms processor | a wall of 20,000 pieces falls | all are full bodies |
| one fire, 1,048,576 cells | 2.5 ms card with its drawing, 48 MB | a bonfire that fills half the picture | sprites |
| prints | 0.15 ms card, 4 MB | 100 walkers on sand | none |
| free water, 500,000 particles | 4 ms card with its drawing, 64 MB | one wave breaks on a beach | none |
| landscapes | no frame longer by over 1 % | `demo.island`, `demo.oasis` | 12.97 and 6.87 ms card `[M]` |

**The premise is half true.** The processor is the busier side in only 4 of 20 demos: StressPhysics 60.69 ms against 5.28 on the card, ClothBench 22.27 / 0.89, StressMirrors 6.60 / 0.93, StressParticles 5.31 / 3.92. In the other 16 the card is, by most in Rally (20.00 / 6.33) and Island (12.97 / 1.12) `[M]`, on a loaded machine with the profiler on. So each move is measured on one stress world **and** one landscape.

Uses: a beach where time runs only in a flashlight; a bullet-time ball in a fight; a frozen explosion that a player walks through.

Reference: a game film by Justin Ankrom, whose post claims up to 10 million water particles, fire over a million cells and a time of its own for each drop, 120 times a second `[W]`. We take the look and the local time. We leave its freedom: nothing shows that it has a server to agree with.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May local time slow gameplay bodies? | **Decided: yes**, for every system here `[U]`. [Game feel](game-feel.md) said never, and is changed | - |
| D2 | What is built first? | the particle field (S1, small), then time (S2 to S6), then the moves and the new matter | moves first: the beam comes months of slices later |
| D3 | A crate pushed to 4 m/s inside a beam at a quarter leaves it at 16 m/s, because it weighed four times as much. Keep? | yes: momentum is kept. `TimeVolume.KeepsPush` (new) off caps it at the speed it was seen at | capped for all: calmer, but a blow is lost |
| D4 | When the beam leaves, water returns to the clock outside. Fine? | yes. A wave that remembers its own past is torn at the edge (Tried, 1) | only free water and gas remember, and those do |
| D5 | How much free water? | 500,000 particles, only near the break, thrown out over the sea's own surface | 10 million: the sources below are far from it |
| D6 | Does fire hurt, and does debris count? | no, both are pictures. Damage stays a rule of the game; debris on the card is asked for per `BreakGroup` | a second, small fire on the server, a plan of its own |

Assumed, say if wrong: sound, sky, sun, weather, scripts, tweens, interfaces and parts that a script moves keep world time. A blow by a script or a strike on a frozen crate waits until time returns; weight, contact and leaning on it do not. A wall does not stop a time cone. Two players in one place share one time. Two players may see different debris, smoke and free water.

## Known

Paths are under `mono.engine/` where none is given.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | particle field | `render/src/RenderParticles.cpp:54`, `:2804`, `:2933` | steps every row, draws the first `budget * 2` rows, 12 times each; the vertex shader drops 11. 32 bytes a row, rows do not read each other `[C]` | S1 |
| K2 | emitter particles | `resources/shaders/particle-step.comp:409` | one delta for all; pool of 1,048,576; every claimed row is drawn; they collide with nothing `[C]` | S2, S8 |
| K3 | cull and birth | `render/src/RenderParticles.cpp:1814`, `:2025`, `resources/shaders/particle-emission.comp:489`, `effects/src/ParticleSystem.cpp:1498`, `:1525` | a row counts as dead after `Lifetime` of pool seconds; a birth writes over the oldest row; the processor sizes blocks and takes them back by the same seconds `[C]` | S2: all wrong for a slow row |
| K4 | mass and speed | `physics/src/Solve.cpp:176`, `:330`, `:372` (assemblies), `physics/src/ContinuousSegments.cpp:396`, `:594` (sweeps), `ApplyImpulse` in `physics/src/BodyMotion.cpp` | the places that read a body's mass to move it | S3: the same factor in each |
| K5 | body as a floor | `physics/src/Solve.cpp:911`, `physics/src/Continuous.cpp:181` | a parked body stands still for a step and keeps its speed, but the sweep leaves it out, so a fast ball could pass; and only a windowed step parks `[C]` | S3 treats rate 0 as a kinematic body that stands still, and does not use this path |
| K6 | step length | `PhysicsStepSeconds` in `physics/include/engine/physics/Clock.hpp:148` | one number for all; 18 reads in `physics/src` `[C]` | S3: each read that moves or pushes a body |
| K7 | gravity | `scene/src/environment/Gravity.cpp:21`, `physics/src/OwnedStep.cpp:179` | adds pull times delta to `Motion.Linear`, on the server and for owned bodies `[C]` | S3 |
| K8 | load, damping, float | `physics/src/BodyMotion.cpp:554`, `:565`, `water/src/Buoyancy.cpp:313`, `water/src/WaterStep.cpp:605` (takes this tick's gravity out again), `physics/src/Vehicles.cpp:289`, `:347` | change speed by a force times delta `[C]` | S3, S4, S6 |
| K9 | character step | `script/src/CharacterController.cpp:552`, `:649`, `:796`, `:848`, `physics/src/MoveCharacter.cpp:862` | set `DeltaTime`; the last adds the ground's speed to the walk and multiplies both by it `[C]` | S4: own walk by own time, the ride by world time |
| K10 | device bodies | `render/src/bodies/BodyField.cpp:452`, `resources/shaders/body-finish.comp` | 1/60 s fixed, expiry by step number; flat colour, no water, 64 commands `[C]`. 100,000 bodies: 1.3 ms falling, 6.4 piled, 246 MB ([X1](extreme-physics-streaming-spatial.md)) `[M]`; 131,072 active at most | S2, S8 |
| K11 | cloth pictures | `deform/src/ClothSystem.cpp:760` to `:859` | doubles the sheet, writes the mesh streams and makes normals on the processor. The device path already does both: `resources/shaders/deform-cloth.comp`, `resources/shaders/deform-normals.comp` `[C]` | S7 |
| K12 | soft bodies, strands | `deform/src/SoftBodySystem.cpp:815`, `deform/src/StrandSystem.cpp:396` | the same pattern; strands are solved on one thread (`:592`) `[C]` | S7 |
| K13 | device cloth | `ClothStage.cpp:380` in `render/src/compute`, `deform/src/ClothSystem.cpp:1035` | seconds by sheet, not by particle; refusals listed `[C]` | S2 |
| K14 | blend between ticks | `render/src/presentation/WorldPresentation.cpp:1590`, `PresentationSourceRows.cpp:105` | each moving part is blended, packed to 80 bytes and sent each frame `[C]` | S11 |
| K15 | ribbons | `effects/src/Ribbon.cpp:396`, `render/src/nodes/SurfaceNodes.cpp:839`, `:976` | the whole stream is copied and turned to each eye `[C]` | S8 |
| K16 | waves | `WaterSeconds` in `water/src/WaterField.cpp:864`, `WaterWaves` in `resources/shaders/engine-water.glsl:42` | a function of place and one clock, for floating and for drawing; the shader takes an offset `later` `[C]` | S6 |
| K17 | wind | `resources/shaders/wind-sway.glsl`, `render/src/foliage/FoliageDevice.cpp:2359` | place, one clock, and two sums that carry over when the wind changes, `GustsGone` and `ShakeGone` `[C]` | S6: both sums by volume |
| K18 | fog march | `resources/shaders/volume.frag`, `volume.glsl` | up to 8 volumes with shadows. No glow, no grid; 2 images and the shadow atlas bound `[C]` | S9 |
| K19 | light the fire throws | `render/src/presentation/LampGlowGpu.hpp` | a coarse grid of lamp light `[C]` | S9 feeds it |
| K20 | trodden plants | `render/src/foliage/TrampleWindow.hpp` | a window that follows the viewer, 0.25 m cells `[C]`: too coarse for a boot | S10 copies the pattern |
| K21 | sort on the card | `resources/shaders/body-file.comp`, `body-scan.comp`, `body-sort.comp`, `compute-scan.comp` | cells and prefix sums; one scan stops at 4 million entries `[A]` | S12 |
| K22 | slots | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 16 samplers, 4 uniform blocks, 8 storage buffers a stage. The water surface has all 16 and all 4 taken ([K15](water-look.md)); wooded ground has all 4 blocks (`render/src/terrain/TerrainDevice.cpp:243`) `[C]` | the time field is a storage buffer |
| K23 | second queue | `render.gpu-queues` in `render/src/RenderSettings.hpp:24` | off, serial or parallel; card times stop while on `[C]` | not used here |
| K24 | debris limits | `scene/include/engine/scene/BreakGroup.hpp:53` | `MaximumDebris`, `DebrisLifetime`; pieces past the limit vanish `[C]` | S8 |
| K25 | animators | `render/src/presentation/Animation.cpp:709` | one thread. 300 characters: 0.18 ms to evaluate, 0.35 to pose `[M]` | nothing here |
| K26 | kept impulses, springs | `physics/src/Solve.cpp:1100`, `:1053`, `physics/src/JointRows.cpp:352`, `deform/src/ParticleSystem.cpp:1313` | scaled by the step's length only; two still bodies are not solved, so theirs are lost; one `Delta` serves spring and damper; compliance over step squared `[C]` | S3, S5 |
| K27 | readers of `Motion` | `mono.client/src/Replicated.cpp:802`, `physics/include/engine/physics/OwnedState.hpp:36`, `scene/include/engine/scene/Wire.hpp:123`, `physics/src/Wormholes.cpp:613`, `effects/src/ParticleSystem.cpp:951` and more | all take it for the speed seen in the world. The guard refuses over 200 m/s, and a change over 250 m/s² `[C]` | nothing, if it stays that speed. The guard allows the change that a rate makes |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can touching bodies keep different rates? | without it whole heaps share one rate | `~/.cache/gpu-moves/rate_probe.py`: columns, bounces, 10 sweeps; `~/.cache/gpu-moves/rate_spring_probe.py`: springs, freezing | if not: one rate for each touching group | yes in one dimension: equal rates match slow motion with 0 difference, springs too; freezing changes nothing after release; a bounce keeps momentum; mixed columns sink 0 to 3.0 mm against 2.6 with one rate, **when last step's impulses are kept** `[M]` |
| U2 | and with friction, turning, joints, 15 sweeps of our solver? | S3 | the same scenes in `physics` tests, and a held body as a kinematic one, S3's first day | overlap over twice today's: rates under 1/16 count as 0 | open |
| U3 | what does the field step cost today, and after? | S1 | `just bench suite.engine.render.bench.gpu-particle-field` on a free card | gain under 0.1 ms at 1,048,576: only the memory is worth it, skip the second half | open |
| U4 | what does a second set of waves cost at the edge of a beam? | S6 | one body of water, 1 and 2 clocks, `[render][gpu]` | over 0.3 ms: narrower edge, fewer waves in the second set | open |
| U5 | does a cross-fade of two waves look right under a beam that sweeps? | S6 is seen by all | a film of the sweep, shown to you before S6 lands | no: the beam stops waves only by a volume that stands still | open |
| U6 | what does a gas of 1,048,576 cells cost? | S9 | the solver alone, 128x64x128, pressure at 20, 40 and 80 sweeps | over 2 ms: 96x64x96 and a finer picture from noise | open. 64x64x128 ran at 120 to 180 frames a second on a GeForce 8800 GTX `[W]` |
| U7 | how many free particles fit in 4 ms? | S12 and D5 | step only, at 125,000, 250,000, 500,000 and 1,000,000 | under 250,000: S12 is dropped and spray from the sea's crest stays | open, see Sources |
| U8 | is the frame shorter when the card blends moving parts? | S11 | the counter of S11's first part, on `demo.stressphysics` and `demo.island` | under 2 ms gained: not built | open |
| U9 | how far are owned bodies thrown back under a moving beam? | the owner sees the beam sooner than the server | S4 at 100 ms and 2 % loss | over 0.5 m: a body in a moving volume goes to the server | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | `TimeVolume` (new) rows | all readers | at most 8 rows of 64 bytes, and the clock of each | `scene` | start of the tick; drawn frames blend the last two places | rate 1 |
| join | time field | `LocalTime` of [game feel](game-feel.md) | one number by thing. The field gives the place's rate, `LocalTime` multiplies it; `LocalTime.Volumes` (new) off ignores the field, for the one who holds the light | row: game feel F2. Field: here | tick | S2 builds the row as F2 describes it, if F2 is not there |
| join | `BodyRate` (new) | gravity, solver, sweeps, owned step, float, vehicles, characters | rate of this tick, and the own speed of a body held at 0. One for an assembly, one for a character and its limbs | `physics`; saved, and sent with an owned body | before gravity | no row: 1, and the same bits as today |
| join | server | clients | the volumes as ordinary properties. Rates and clocks are worked out by each side | [replication](replication.md) | on change | the rate of the last volumes known |
| join | wormholes | `BodyRate` | a rider keeps the rate of the mouth it went in by, and asks the field again where it comes out | `physics` | tick | 1 |
| join | wave and wind clocks | floating, drawing, rays, mirrors | one clock by volume, from server ticks | `water`, `scene` | tick, plus the drawn part of it | the clock outside |
| join | stirred waves | time field | one rate a cell, the lower of two at a face | [water look](water-look.md) W4 | its step | world time |
| join | gusts and blasts on plants | time field | rate at the root | [foliage look](foliage-look.md) W2 | its step | world time |
| join | gas | fog march, `LampGlow`, `VisualEffect` | density and heat image; light by coarse cell; a named kind that a graph can place | S9, then [VFX](vfx-system.md) | after the step, before the march | sprites, as today |
| join | gas, particles | [live light](live-light.md) `LightAround` | light that reaches smoke | live light | frame | sun and lamps only |
| join | break group | device bodies | poses, sizes, colour, speed of the pieces let go, one command | `scene`, then `render` | the tick of the break | full bodies, as today |
| join | moving rows | [card scene](card-scene.md) lists | which buffer holds the frame of a row | card scene CS2 to CS4 | S11 comes after | rows are written by the processor |
| link | S7, S8, S11 | lanes of the bottleneck work on cloth, particles, bodies and store | the same files | those lanes | they land first | wait |

Not touched: traced bodies that are skinned again ([path light](path-light.md) H1, H2), lamps ([many lights](many-lights.md)), storm cells, navigation, sound, streaming, video colour.

## Model

**Rule:** a thing at rate `r` steps by `r` times the step and weighs `1/r` to all it touches; what decides does so in the tick on the processor, and what is only seen lives whole on the card, with nothing read back.

**The field.** A `TimeVolume` has `Shape` (Ball, Box, Cone, Everywhere), sizes, `Rate` 0 to 4, `Feather` in metres, `Priority`, `Enabled`. A place starts at rate 1, and each volume in order of priority pulls the rate towards its own by its weight there. So `Everywhere` at 0 with a cone at 1 above it is the flashlight world. A junk number is refused with its name; the ninth volume is not used, and said once. One function on the processor and one in `time-field.glsl` (new) give the same number.

**Why bodies can touch at two rates.** Written for world time, the motion of a body whose own time runs at `r` is that of a body with mass `m / r`. Its momentum is the same number in both, so one shared step exists. `Motion` **stays the speed seen in the world**, `w`, so its readers (K27) stay right; a body's own speed is `v = w / r`. When a rate changes, `w` is multiplied by new over old. At 0, `v` moves into `BodyRate`, `w` is 0 and the body stands like an anchored one; blows by script or strike add to the held `v`, at most 200 m/s. Rates under 1/64 count as 0.

| push in one world step `h` | at rate `r` |
|---|---|
| contact, friction, locked joint | only the mass, `m / r` |
| gravity, load, lift, motor's force | impulse times `r`, so speed times `r` twice |
| spring | stiffness times `r`; soft link: compliance over `r h²` |
| damper, linear drag | impulse as today, so a body's own damping is `exp(-d r h)`. Drag by speed squared: over `r` |
| motor's target speed | times `r` |
| limits: bounce, sleep, break | compare `w / r`, own seconds, impulse over `r h` |
| kept impulse after a change | times new over old, the lower of the two bodies; a pair at rest while held keeps its own |

A spring, motor or bounce between two moving bodies takes the **higher** of their rates: with the lower one, a crate hung from a frozen crate falls `[M]`.

Scripts read the world's speed in `AssemblyLinearVelocity`, 0 for a held body. `Workspace:GetTimeRate(position)` (new) asks the field. The mass that a script reads does not change.

**What a rate does, system by system.**

| system | how the rate enters | decides or shown |
|---|---|---|
| crates, assemblies, ragdolls, joints, vehicles, round gravity | `BodyRate`, by the table above | decides |
| characters | own walk, jump and fall by own time; carried by the ground in world time. Animation by game feel | decides |
| floating | force for own seconds, against waves of the same clock | decides |
| shallow water of the server | one rate a cell; a face takes the lower, so no water is lost. Above 1 counts as 1 | decides |
| cloth, soft bodies, strands, on both sides | by particle, by the table above. Sleep counts own seconds | as today |
| emitter particles, the particle field | by row, in the kernel. A birth never writes over a living row: it is refused and counted. A block that met a rate under 1 goes back only after `Lifetime` at rate 1 past its last meeting | shown |
| ribbons | each record ages by the rate where it was laid | shown |
| device bodies and debris | by the table above; life in own seconds | shown |
| waves, wind | **a clock for each volume**, and for wind its two sums (K17): the shape at the outside clock and at the volume's, blended by weight | waves decide, wind shown |
| gas | by cell: moves by `r` times the step; pressure is solved for `r` times the speed, so nothing piles up at the edge; a cell at 0 is a wall | shown |
| parts moved by a script, tweens, Studio while not playing | not at all: world time | - |
| prints | sand falls in and wind fills them by own seconds | shown |
| free water | by particle and by cell, as gas | shown |

**Use and avoid**

| use | pays when | avoid | because |
|---|---|---|---|
| multiply where mass is read (K4) | always | own speed in `Motion` | ten readers would be wrong by `1/r` (K27) |
| one rate a body | always | one rate by touching group | a player at rate 1 would slow with the crates on the ground, and a rate would jump along a heap |
| the last step's impulses | columns | starting cold | 59 mm of sinking in place of 0 with four times the rate on top `[M]` |
| a cone tested by numbers | 8 volumes | the lamp's shadow map | the server has no card |
| step on the card into the buffer that is drawn | shown things | reading back | it arrives frames late, and a tick may not read it |
| fixed-point sums to a grid ([MLS-MPM](https://tympanus.net/codrops/2025/02/26/webgpu-fluid-simulations-high-performance-real-time-rendering/)) | S12 | a neighbour list | more memory, and the sorter stops at 4 million entries (K21) |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| time volumes | store; a copy on the card | property set, or a carrier that moves | 512 | decides |
| body rates | column of the bodies that have one | the field's step | 0 | decides |
| particle rows, field rows | card | births | as today | shown |
| cloth and strand positions | processor, sent once a step | the solver | 16 bytes a particle; today 2 sheets of mesh streams | as today |
| debris | card | one command a break | 48 bytes a piece, once | shown |
| gas cells, 44 bytes each | card, 46 MB | sources, 32 bytes each | under 4 KB | shown |
| prints, 1,024 x 1,024 of 16 bits, 3 cm | card, 2 MB and a copy | steps, wheels, bodies: 32 bytes | under 8 KB | shown |
| free water | card | the wave's break line | under 1 KB | shown |
| two frames of a moving part | card | the tick | 80 bytes a moved row a tick, in place of a frame | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| rates of bodies | workers | the last tick's places | 256 bodies |
| solver, floating, characters | as today | rates | as today |
| particle, body, gas, print, water steps | graphics queue, before the first pass that draws them | the time field's copy | one dispatch a kind |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `time.volumes`, `time.bodies`, `time.held`, `particles.refused-births` (new) | the rate step, the birth kernel | count | nothing runs without a volume |
| `gpu-particle-field.stepped` beside `raster_instances` | the field's dispatch | rows | S1 |
| `deform.sheets.sent` (new) | upload of positions | bytes | S7 |
| spans `gas-step`, `gas-march`, `prints`, `free-water` (new) | their nodes | ms | budgets |
| `debris.device`, `debris.refused` (new) | the break command | count | S8 |
| `presentation.rows.blended` (new) | `WorldPresentation` | rows | S11 reads 0 |

Counters are always on, spans only while profiling. A demo's report is `just bottlenecks ID`; its times are `just bench demo.<id>`.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| step and memory of field rows that cannot be drawn; 12 draws | replace: one draw from lists by slice | P1, P2 | S1 |
| "a rigid body is never slowed" in game feel | replaced by this rule | D1 | this plan |
| processor sheets and normals (K11, K12) | keep for meshes that a script reads, and hosts without a card's compute; delete for all others | P13 | S7 |
| ribbon copies (K15) | delete | P16 | S8 |
| blend of rows on the processor (K14) | keep for rows with a processor reader: lamps, emitters and attachments on parts, ray rows. Delete for others | P23 | S11 |
| flame and smoke sprites | keep: small fires, and hosts without compute | - | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | the field steps and stores only rows that can be drawn, at least `splash.w` of them; then rows are filed by slice and drawn once | P1: at 1,048,576 asked, stepped rows are at most 80,000. P2: the picture differs from today's in under 0.1 % of pixels at a fixed seed | `just bench suite.engine.render.bench.gpu-particle-field` | 0 ms more at 262,144 | U3 says no |
| S2 | `TimeVolume`, both functions, rates for K2, K1, device bodies, device cloth, ribbons; K3 made right | P3: 10,000 random places give the same rate on both sides within 1e-5. P4: at rate 0 no living particle moves, dies or is written over in 60 s of world time, with its emitter outside at rate 1; refused births are counted. P5: no volume: frames equal to the byte, 0 bytes | `just render-check "[time]"` (new), `just test-pr` | 0.05 ms card with 8 volumes | a stage has no free slot (K22): that reader joins later, by name |
| S3 | crates, assemblies, joints, sweeps, sleep, riders; `BodyRate` saved | P6: no volume: hash of 10,000 ticks as before, at 1, 3 and all workers. P7: 200 crates and 20 springs all at 1/4 match a run at a quarter step within 1 mm. P8: a pile across the edge of a beam: none deeper than twice today's, none thrown over 0.1 m/s. P9: held 600 ticks in the air, then let go: lands within 1 cm of a crate never held; a held heap of 100 sinks under 1 cm when let go, and sleepers on it wake. P10: a ball at 150 m/s does not pass a held crate | `just sims-test` | 0.5 ms for 10,000 bodies | P8 fails with rates over 1/16: one rate by touching group, and D1 is asked again |
| S4 | characters, vehicles, owned step, prediction, the guard of K27; the push of a walker (`physics/src/MoveCharacter.cpp:954`) goes through `ApplyImpulse` each step, and is dropped against a held body | P28: a player at 1/4 on a train at rate 1 stays within 1 cm of its spot. P29: U9 under 0.5 m, and 0 refused claims from rates alone | `just sims-test`, `just test-e2e` | 0.05 ms for 300 characters | P29 fails: bodies in moving volumes go to the server |
| S5 | cloth, soft bodies, strands on the processor | P30: a flag all at 1/4 matches a quarter step within 1 mm; half in a beam, no link longer than twice today's worst | `just sims-test` | 1 % of `demo.clothbench` | links tear at the edge: one rate a sheet |
| S6 | clocks for waves and wind, floating and server water | P11: a boat in a stopped beam sits on the drawn water within 2 cm, and one at 1/4 floats as deep as one at 1 within 1 cm. P12: at the edge no wave is steeper than the steeper of the two alone, by 5 % | `just test-pr`, a film for U5 | 0.3 ms card | U5 says no |
| S7 | cloth, soft body and strand pictures from positions sent once | P13: normals and corners equal the processor's within 1e-3. P14: budget row 4 | `just bench demo.clothbench` | landscape 1 % | gain under 0.5 ms |
| S8 | debris on the card with the part's texture, floating, many poses a command; device particles that bounce off the world's depth; ribbons faced in `ribbon.vert` | P15: a wall of 20,000 pieces holds its budget; past 131,072 the oldest go, and are counted. P16: ribbon bytes do not grow with mirrors | `just bench suite.engine.render.bench.gpu-bodies` | budget row 6 | textures need a sampler that is not free: one atlas |
| S9 | gas: one kind `GasVolume` (new) with sources, heat, smoke, glow, drawn by the fog march, light into `LampGlow` | P17: smoke is conserved within 1 % over 10 s with no sink. P18: a ball at rate 0 in a plume leaks nothing through its edge. P19: off screen 0 dispatches | `just render-check "[gas]"` (new) | budget row 7; four volumes, 2 million cells in all | over 4 ms at 96x64x96 |
| S10 | prints: a fine window for feet, wheels, bodies on loose ground | P20: depth 1 to 6 cm, edges raised, one boot is over 8 cells long. P21: past the window they fade over 2 m | `just render-check "[prints]"` (new), `demo.island` | budget row 8 | wooded ground has no room for the window's numbers (K22): open ground only |
| S11 | moving parts blended on the card | P22: equal to the processor's within 0.1 mm, and motion for the upscaler too. P23: `presentation.rows.blended` is 0 for plain parts | `just bench demo.stressphysics` | landscape 1 % | U8 says no |
| S12 | free water where a wave breaks: born along the crest, falls back as foam and height | P24: water born minus water returned is under 1 %. P25: no hole at the join with the sea, in 10 frames looked at | `just render-check "[free-water]"` (new) | budget row 9 | U7 says no |
| S13 | the beach demo; three rounds of speed; this page cut down | P26: every budget row, before and after. P27: 5 minutes of walking with 0 script errors | `just bench demo.timebeach` (new), `just bench @big`, `just check-pr` | no world slower by 1 % | a round gains under 3 % |

S1, S7 and S11 need no other slice first; S8, S9, S10 and S12 read the field of S2; S4 to S6 stand on S3. S12 is the first to move to v0.30 if the version is full, then S9. S3 scales the lift of water like any load; until S6 its waves run on the outside clock.

**Walk, S13.** A beach at dusk, all still: a wave about to fall, a bonfire, palms, crates in the air. The player's light is a cone at rate 1. Turn it on a crate: it falls; turn away: it hangs. Hit a hanging crate, light it: it flies. Light half a flag, then the fire, then the wave. Walk on sand and look back at the prints. Set the world's rate to 1: all runs. A second player joins and sees the same crates in the same places.

Actors: player with a light, server, second client, Studio user who draws the volume's edge and its rate. Settings of a volume are in the model; 0 metres of feather is a hard edge and is allowed.

## Not doing

- Time that runs backwards, scripts and tweens at a local rate, sound that slows. Light that takes time to arrive.
- Walls that shade a time cone. Open again when a game needs it: one ray a body.
- Gameplay bodies on the card, or any read of the card by a tick.
- Animation poses on the card: K25 gains more from threads, and the card is the busier side.
- Fire that spreads, burns parts or hurts. Free water that pushes crates.
- The second queue (K23): no slice needs it, and its times cannot be read yet.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| 1. waves that keep their own past, a lag by place | 10 s of lag over 10 m bends a 4 m wave to 3.5 times its wave number, a 40 m wave to 8.9 times `[M]`, arithmetic | the edge tears, and stays torn after the beam is gone | waves come from a solved grid |
| 2. one rate for a touching group | - | see use and avoid | U2 fails |
| 2b. own speed kept in `Motion` | ten readers | this plan's first draft; a cold reader found them | - |
| 3. a rate that changes the world's tick for a cell | - | ticks are whole, and a beam is smaller than a cell | - |
| 4. server water on the card | 0.02 to 0.05 ms at 110x100 cells `[M]` | nothing to gain | - |
| 5. storm solver for fire | 65,536 cells at most, 128 pressure sweeps, 260 bytes a cell `[A]` | built for kilometres | - |
| 6. one more particle system for free water | - | rows, births and lists of K21 exist | S12 shows they do not fit |

## Sources

Web pages were read as search summaries only; read them in full before S9 and S12.

- Free water: [Fei, Huang and Gao, 2021](https://arxiv.org/abs/2111.00699), 1.33 million particles at about 68 frames a second on four V100 cards. [Implicit position-based fluids, 2025](https://dl.acm.org/doi/10.1145/3757377.3764005), 1 million at 159 ms a frame on an RTX 4090. [Matsuoka, WebGPU](https://tympanus.net/codrops/2025/02/26/webgpu-fluid-simulations-high-performance-real-time-rendering/), up to 300,000 on a mid-range card.
- Gas: [GPU Gems 3, chapter 30](https://developer.nvidia.com/gpugems/gpugems3/part-v-physics-simulation/chapter-30-real-time-simulation-and-rendering-3d-fluids); [Niagara Fluids](https://dev.epicgames.com/documentation/en-us/unreal-engine/niagara-fluids-reference-in-unreal-engine), which keeps live 3D gas for hero effects and bakes the rest.
- Measured here: `~/.cache/gpu-moves/FINDINGS.md` (all marks, and what was dropped), `~/.cache/gpu-moves/totals.py`, `~/.cache/gpu-moves/rate_probe.py`, `~/.cache/gpu-moves/rate_spring_probe.py`.
