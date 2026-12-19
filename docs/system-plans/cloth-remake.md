# Cloth remake plan

**Status: record.** Done but for two of S2's promises, the catch's rebound at
the default net material and a free sheet's momentum, whose `[!mayfail]` cases
(`ball thrown into an anchored net is caught` in `deform/tests/ClothSystem.cpp`,
`a ball thrown at a free sheet gives it what it loses` in
`deform/tests/ParticleSystem.cpp`) stay as its record. Planned against
`21d827ca6` on 2026-12-19; last measured at `d4416fffc`. S9 to S11 (an energy
meter, a `Bounciness` property, and an energy projection behind a gate) are
planned against `e957ec0fc` on 2026-12-19 and not built. [M] measured, [C]
read in code, [D] deduced, [W] from a paper, [U] the user said it, [G] a guess
with a probe.

## Goal

A ball thrown into a cloth net is caught: the anchored edges stay on their posts,
the middle stretches round the ball and takes its speed, and the ball stays in
the net or drops out under it, instead of being rammed through or thrown back.
Every ClothBench station proves one numbered promise and says PASS or FAIL.

| budget | limit | scene, size, machine, build | at the start | at the end | met |
|---|---|---|---|---|---|
| anchored particle error | 0.001 studs, every step | any pinned edge, any variant | 0.0000 [M] probe A, B, C | within 2.4e-7 in the catch case (S2) [M] | yes |
| catch depth | ball stops 2.5 studs or less past the net plane | net 8 x 6, 32 x 24 particles, ball 1.6 at 15 and 40 studs/s | 15: -1.04, then thrown back; 40: breaks through [M] probe B15p, B40p | the ball's centre never past the plane at 15 or 40, in the case and in ClothBench's catch net (S2, S4) [M] | yes |
| rebound | 15% of entry speed or less | same | 70% [M] B15p | ClothBench's catch net, group `Damping` 0.01: 12.7% at 15, 3.9% at 40 (S4) [M]; the case at the default material: 15.6% and 6% (S2), `[!mayfail]` [M] | in the bench; at the default material 0.6 points over |
| hidden momentum | 0 position shoves a tick | any cloth with `PushParts` | every pushed part shoved [C] `ClothSystem.cpp:859-877` | no shove adds speed; the place the solver left a part is kept (U2). A ball and a free sheet carry 74.7 (XPBD) and 64.1 (VBD) of 50 after 30 steps, `[!mayfail]` [M] | no shove; momentum no |
| ClothBench cloth time | `deform.cloth` + `deform.softbody` no more than 1.1 x the baseline on the kept stations | bench server, 300 ticks unpaced, 5 runs, Ryzen 9 9900X | 11.9 ms [M] `cloth-performance.md`, load 29 | the 15 kept stations alone (`ClothBenchStations`), load 1 to 4: 5.41 ms at 60 ticks, the substeps a tick the baseline took (0.45 x); 12.64 at 30 ticks with twice them (1.06 x) [M] | yes |
| island build | 50 us a tick | ClothBench, 31 cloths, 120 bricks | does not exist | 43 to 44 us a `dev` tick (S6) [M] | yes |
| GPU field | 0.6 ms CPU host, 2 ms GPU a frame | 64 flags of 32 x 32 (65,536 particles), release client | 0.5 ms host per GPU solve [C] `ClothSystem.cpp:118-122` | host 0.46 to 0.61 ms over 12 runs, device 0.40 to 0.64 (S7) [M] | yes |
| energy meter cost (S9) | off: the same bits and no time over noise; on: 2% of `deform.cloth` on the catch case, 5% on ClothBench | catch case; bench server, 300 ticks unpaced, 5 interleaved runs, Ryzen 9 9900X | does not exist | | |
| energy growth (S9) | no cloth step adds more than 1e-3 x E_scale to its island past what was fed in (P9) | S9's closed scenes, XPBD and VBD, 60 and 30 ticks | not measured | | |
| bounce map (S10) | catch rebound at 15 studs/s within 0.03 of `Bounciness` over the band the knob reaches (P11) | catch case, 15 (40 reported) studs/s, XPBD and VBD, 60 and 30 ticks | knob is group `Damping`: 12.7% at 0.01, 16.7% at 0.98 in the bench (S4) [M] | | |
| energy projection (S11, if its gate opens) | 10% of its island's solve | catch case and ClothBench's bounce station | does not exist | | |

Real uses:
1. A goal net or a cargo net that catches a thrown ball or crate and holds it.
2. A trampoline or awning that a heap of parts lands on and that throws them back
   only as much as its material says.
3. Many flags, banners and curtains that nothing touches: drawn, never decided.

References: Augmented VBD (Giles, Diaz, Yuksel, SIGGRAPH 2025) [W], which the
rigid solver already uses (`physics/include/engine/physics/Solver.hpp:12-18`); we
take "one descent can hold rigid and particle rows" as a rival, not the plan.
XPBD rigid bodies (Mueller et al. 2020) [W]: we take two-way coupling through
position corrections turned into velocities; we leave its rigid integrator.

## Decisions for you

Taken: D1 to D6 as recommended on 2026-12-19, D7 for S8. Open: D8 to D10, for S10 and S11.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Rewrite the particle solver from nothing, or remake what is broken? | Remake what is broken. The probe shows the pins hold to 0.0000 studs in six variants; the faults are the demo's kinematic ball, the coupling, the tear rule and the catch material. 13,378 lines of solver with bit-exact tests stay | A full rewrite adds about 10 slices and loses the measured speedups in `cloth-performance.md` (ClothBench tick 98.9 to 32.3 ms) until they are redone |
| D2 | What does the net do? | Two stations: a catch net (no tearing, holds the ball) and a tear wall (a fast ball cuts a clean hole, the scrap falls free) | One station that tears: a slow ball is caught, a fast ball tears through |
| D3 | GPU for cloth that pushes parts? | No. Cloth that touches a movable body decides the tick, and a server has no GPU (`placement` rule, `deform/AGENTS.md` last rule). The GPU gets every island with no movable body, and more settings than today | A client-only GPU cloth that pushes parts: client and server disagree on where the ball is |
| D4 | Keep ClothBench's other stations? | Keep all 15, replace the net, add catch net, tear wall, shared ball and flag field. Baseline once, then compare | A new bench from nothing: `cloth-performance.md` and `just cloth-capture` lose every comparison |
| D5 | Should ClothBench fail a run? | Yes: each station prints PASS or FAIL; a new `[slow]` e2e case loads it and fails on any FAIL | It stays a show piece, and nothing catches the next break |
| D6 | One solver for cloth and rigid bodies (cloth particles as AVBD blocks)? | Not now: VBD cloth costs 7 times XPBD on the CPU (64 x 64: 12.5 ms against 1.8 ms, `cloth-performance.md`) | Islands with a ball would run in the rigid solve; the 7 x lands on every caught ball |
| D7 | Does a 30 tick server step cloth as a 60 tick one does? | Yes: cloth, soft body and strand `Substeps` count each 1/60 s (`SubstepsForStep`), so a tick takes as many as keep each substep within 1/(60 x Substeps) s | 10 substeps a 30 tick let a cup squeeze the tablecloth onto the table with a whole tick's weight; its cups slip 1.2 studs on the slow pull |
| D8 | Where does `Bounciness` live, and what is it when nobody set it? | A stored float on the ClothGroup row beside `Damping` (K35), default -1, clamped to -1 to 1: below 0 is unset and the group's `Damping` is used as typed, so every existing world steps to the same bits. Set to 0 to 1 it replaces `Damping` in the step by the measured map (S10). A group, because `Damping` is one per `ParticleSystem` (K26) | A computed property over `Damping` with no storage: no format change, but it is a second spelling of `Damping`, which `scene/AGENTS.md` refuses. A per-lattice value: lattices of one group share one `Settings`, so they would have to be merged |
| D9 | What does `Bounciness` promise? | The rebound speed ratio of a ball thrown at the catch net at 15 studs/s: 0.4 means it comes back at 40% of its speed (16% of its energy). Bounciness 1 should give at least 0.7 [G: a target, not a measurement]; S11's gate is set from it | A promise in energy share: the numbers below change to their squares |
| D10 | How does a restitution target enter the energy projection (S11)? | Restore `Bounciness^2` of what the solver alone lost this step: target = energy at the step's start + counted inputs - counted knob losses - (1 - b^2) x the solver's own loss. Unset or 0: no projection, today's bits. The user's form, energy before x restitution [U], taken each step would drain a swinging sheet by (1 - e) sixty times a second, and restitution scales speed, so energy scales by its square | Apply the user's form only on the step a contact with a pushable part begins: a ball resting in the net would then be judged a new hit each time its contacts flicker |

Assumed, say if wrong:
- "The cloth wall" is the net station (`ClothBench.luau:281-302`). No station is named wall.
- The thrown ball is an unanchored part with a real mass, thrown by script velocity.
- Cloth stays simulated on both server and client from the same rows and is never sent (`cloth-performance.md:13-16`).
- Units are world units (studs); physics comments say metres for the same numbers.

## Known at the start

As of `21d827ca6`; line numbers are of that commit.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | Net station | `examples/assets/scripts/ClothBench.luau:281-302, 1447-1459` | Ball `Anchored = true` (`:113`), position set each heartbeat from z +18 to -18 at 15 or 80 studs/s, `PushParts` off, `TearStretch` 1.35, Fixed lattice | Replace (D2) |
| K2 | Hard pins | `deform/src/ParticleSystem.cpp:332-337, 376-383`; VBD `VertexBlockDescent.cpp:456-460` | Strength 1 puts the particle on its target with weight 0 and sets both positions | Keep; partial strength is a per-substep lerp, not a compliance |
| K3 | Probe runs | scratch `probe/*.luau` on the release client | Edges 0.0000 drift in all runs; kinematic ram carries 169 to 239 particles up to 18.8 studs behind the posts; a 13 stud snap back in one frame; dynamic ball with `PushParts` off is not slowed (15 stays 15, 40 stays 40) | Cause list, not code |
| K4 | Tear rule | `ParticleSystem.cpp:284-296` | Only Stretch and Seam links tear, once a step at its end | Shear and Bend links crossing a torn cell must tear too |
| K5 | Torn drawing | `ClothSystem.cpp:656-671` | A triangle with a torn edge is not drawn | Keep; with K4 fixed the scrap also falls away |
| K6 | Catch material | `deform/src/Lattice.cpp:34-71` | Fixed: tether slack `0.005 + 0.5 e^2` (1.6% at Elasticity 0.15), stretch limit `0.01 + 0.2 e^2` | The net cannot bag; a catch needs slack and damping |
| K7 | Two collider gathers | `ClothSystem.cpp:495-603`, `PartColliders.cpp:23-94` | Same logic twice; a whole `store.Query<Transform,Collider,Bounds>` walk per group per tick. `PartColliders` also serves strands (`deform/src/StrandSystem.cpp:502`) and soft bodies (`SoftBodySystem.cpp:9`); it reads `physics::LinearVelocity` (`:100`) | One gather through the physics index, for all three callers |
| K8 | Shapes cloth sees | `ClothSystem.cpp:551-567` | Sphere, cylinder as capsule, box; a hull, mesh or compound is its `Collider::Extent` box | Hulls by `physics::ClosestPointOn` (`physics/include/engine/physics/Query.hpp:478`, threadsafe) |
| K9 | Pushable mass | `ClothSystem.cpp:568-589` | Mass only if `PushParts`, Dynamic and `Simulated`; spin only for a Box or Sphere outside a weld | Keep the test; take mass and inertia of the assembly |
| K10 | Push inside cloth | `ParticleSystem.cpp:568-575, 860-876, 279-283` | Contact moves the shape by its inverse-mass share; impulse = shoves x m / dt | Velocity-level impulse; no position effect |
| K11 | Write back | `ClothSystem.cpp:843-880` | `physics::ApplyImpulse` and `ApplyAngularImpulse`, then `scene::BulkMoveTo` by the shove | Delete the shove; physics rule 7 says impulses only (`physics-expansion.md:163-165`) |
| K12 | Tick order | phases `ecs/include/engine/ecs/Scheduler.hpp:36-52`; edges `ClothSystem.cpp:1311`, `deform/src/SoftBodySystem.cpp:2133`, `deform/src/StrandSystem.cpp:608`; `physics/src/Pipeline.cpp:188-216` | `physics.simulation` (integrate, sweep, `SyncBroadphase`), then `script-heartbeat`, then `deform.cloth`, `deform.softbody`, `deform.strands` (each after only the first two; `ClothHandoff` orders cloth before soft bodies), then `physics.contacts` | Keep; the index is older than the script's moves (U5) |
| K13 | Push API | `physics/include/engine/physics/BodyMotion.hpp:49-100` | `ApplyImpulse`, `...AtPosition`, `...Angular`; refused for Static or Anchored | Use as is; no constraint rows API |
| K14 | Rigid islands | `physics/src/SolveOrder.cpp:73-123` | Union-find with path halving, canonical by lowest body, rebuilt each step; static and kinematic join nothing | Copy the pattern for cloth islands |
| K15 | Group barrier | `ClothSystem.cpp:793-837, 1085-1104, 1129` | `MeetsPushed` AABB test serialises groups that may meet one pushed part; others in `Jobs::For` | Replace by islands |
| K16 | Sheets in a group | `deform/src/LinkBatches.hpp:126` (`LinkOrder`), `ParticleSystem.cpp:391-411` | Union-find of a group's links into shares of 3,000 links or more, only with no colliders | Keep inside an island |
| K17 | Cloth beside soft bodies | `deform/src/ClothHandoff.hpp:1-17`; `SoftBodySystem.cpp:1280, 1547` | Last cloth solve overlaps the soft bodies while `ClothMayReach` finds no shared part | Keep; islands feed `ClothMayReach` |
| K18 | GPU cloth | `render/src/compute/ClothStage.cpp:379-413`; `ClothSystem.cpp:905-931` (`DeviceMaySolve`) | XPBD by colour, one-way colliders, readback frames late, client only; refused for edge contact, `ShowParticles`, Spring, self collision, tear, `PushParts`, pinned particles, non-default inertia, `UVMode` not Rest, VBD | Widen to every island with no movable body; each refusal kept or removed by name |
| K19 | GPU hysteresis | `ClothSystem.cpp:118-122, 1079-1080` | 1,024 eligible particles to enter, 512 to stay, counted per world | Keep |
| K20 | Tests | `deform/tests/ClothSystem.cpp:71, 735, 1006, 1070`; `ParticleSystem.cpp:204, 329-363` | Net test checks no edges and accepts dragging; momentum test checks only `total.Y > 0.1` | New catch, tear and momentum promises |
| K21 | No ClothBench test | `examples/tests/e2e/DeformDemos.cpp:149-284` | Covers Cloth and SoftBodies only | Add a ClothBench case (D5) |
| K23 | MeshCloth push | `SoftBodySystem.cpp:1018-1025, 1487` | MeshCloth's own `PushParts`: `ApplyImpulse`, then `BulkMoveTo` | Same change as K11 |
| K24 | Cloth ordering by drawn cloth | `ClothSystem.cpp:886-903` (`FollowsDrawnCloth`), `:803-805`, `:1203-1207` (deform colliders) | Groups whose anchors or colliders follow a lattice, tracked vertex or deform collider group run in order | Becomes an island edge |
| K25 | Worker count | flag `engine.jobs.workers` (`parallel/src/Settings.cpp:11`) | Sets the pool size | Used by the S6 hash check |
| K22 | Replication | `mono.server/src/Simulation.cpp:91-93`; `mono.client/src/Replicated.cpp:932-938` | Both sides step cloth; particles never sent | See U9 |

Counts: `wc -l mono.engine/deform/src/*` gives 13,378 lines in 43 files; `GetParticles()` on the net returns 768 [M]. ClothBench has 15 stations (`ClothBench.luau:2-58`, header).

For S9 to S11, as of `e957ec0fc`, all [C]:

| # | part | where | gives | must change |
|---|---|---|---|---|
| K26 | `Damping` | `engine/deform/ParticleSystem.hpp:213-214`; `deform/src/ParticleSystem.cpp:513, 526`; `VertexBlockDescent.cpp:417, 433`; group row `engine/scene/deform/Cloth.hpp:113-114`, property 0 to 1 `scene/src/deform/Cloth.cpp:139`, into `Settings` at `deform/src/ClothSystem.cpp:1374` | Each substep's velocity times `Damping^h`: the share of velocity kept per second, whatever the substeps or tick rate; kinetic energy keeps `Damping^2` a second. Default 0.98. Particles of inverse mass 0 (`Pin`) skip it; an XPBD particle held by a strength 1 anchor is damped, then put back on its target (`deform/src/ParticleSystem.cpp:541-545`). One per group | S10 maps `Bounciness` onto it |
| K27 | `WindDrag` | `deform/src/ParticleSystem.cpp:514, 527`; `VertexBlockDescent.cpp:418, 434`; group default 1 `engine/scene/deform/Cloth.hpp:111-112`; `deform/src/ClothSystem.cpp:1373` | Each substep moves velocity `1 - e^(-WindDrag h)` of the way to `Wind`. With `Wind` 0 a group at the default 1 keeps e^-1 of its speed a second, a loss rate 50 times that of `Damping` 0.98 (0.0202 a second) [D]. The catch case and catch net leave it at 1 (`ClothBench.luau:378-382` sets no `WindDrag`) | S10 sweeps it; S9 counts its work |
| K28 | `SpringDamping` | `engine/scene/deform/Cloth.hpp:172-174` (default 4); `deform/src/ClothSystem.cpp:465-503`, hook `:685-691` | Spring lattices only: after each substep takes `1 - e^(-rate h)` of each spring's stretching speed off its ends by weight, moving `Previous` only | S9 counts its loss |
| K29 | `Elasticity`, `Rigidity` | `deform/src/Lattice.cpp:34-57, 59-72, 77-104`; stretch limit `deform/src/ClothSystem.cpp:1390-1400` | Fixed stretch compliance `e^2 x 0.01` scaled per link by `SheetCompliance`; bend `(1 - r)^2 + 1e-6`; tether slack `0.005 + 0.5 e^2`; with `PushParts` and no tear a stretch limit `0.01 + 0.2 e^2`. Spring lattices take `SpringCompliance` from `StretchStrength`. A seam's compliance is `StretchCompliance(seam.Elasticity)`, unscaled, 0 at its default (`deform/src/ClothSystem.cpp:288-295`) | none |
| K30 | Links | `engine/deform/ParticleSystem.hpp:68-90, 284, 290-292`; `deform/src/Lattice.cpp:106-136`; tethers `deform/src/ParticleSystem.cpp:264`; XPBD `deform/src/ParticleSystem.cpp:641`; VBD hard rule `VertexBlockDescent.cpp:105, 552-554`, Rayleigh damping `:106-110, 1075` | `Link{A, B, Rest, Compliance, Kind, Torn}`. Kinds Stretch, Shear, Bend, Seam in `Links`; Tether in `Tethers`, compliance always 0. Spring is a lattice mode, not a kind (`engine/scene/deform/Cloth.hpp:83-94`). `Compliance` is XPBD's alpha, the inverse stiffness (the local `alpha` at `:641` is `Compliance / h^2`), so a link stores `U = C^2 / (2 Compliance)`. Hard (`Compliance` 0): tethers, Fixed Stretch and Shear at `Elasticity` 0, seams at 0, the stretch limit (an inequality) and pins; Bend never is (at least 1e-6). VBD holds a link as hard when `Compliance x m / h^2 x 10 < 1`, and damps every link's ends along it by `1e-4 s` times its stiffness (Rayleigh), a loss no author setting reaches | S9's elastic sums read `Compliance`, not VBD's hard rule (D in S9) |
| K31 | Particle mass and speed | `engine/deform/ParticleSystem.hpp:278-280`; `deform/src/Lattice.cpp:144`; pins `deform/src/ParticleSystem.cpp:540-545`, `VertexBlockDescent.cpp:409-411`; script `Pin` `deform/src/ClothSystem.cpp:1667-1681`; `GroupState::Substep` `deform/src/ClothSystem.cpp:100-103` | Inverse mass per particle, lattice `Columns x Rows / Mass`. An anchor of strength 1 zeroes the particle's weight for the substep only; its inverse mass stays. `Pin` sets it 0 and keeps the mass in `Pinned`. Speed is `(Positions - Previous) / h`, `h` the last substep | none |
| K32 | Gravity and inputs | particle gravity `deform/src/ParticleSystem.cpp:515, 533`, `VertexBlockDescent.cpp:441`, group default -196.2 `engine/scene/deform/Cloth.hpp:109`; parts `engine/scene/environment/Gravity.hpp:40-48` (default -9.81); inertia block `Accelerations` `engine/deform/ParticleSystem.hpp:297-299`, `deform/src/ClothSystem.cpp:1427-1446`; moving anchors `deform/src/ClothSystem.cpp:1355-1365`; origin shift `deform/src/ClothSystem.cpp:905, 1539` | A cloth and the ball it catches fall in different uniform fields, each with its own potential. Energy enters by wind, a moved or partial anchor, a moving fixed shape, the inertia block, a rebuild, `Pin`, `Mend`, a retune, and an origin shift moves every height | S9 counts or flags each |
| K33 | Pushed bodies | mass `PartColliders.cpp:181-198`; inverse inertia `ParticleGeometry.hpp:68-82`; impulses `deform/src/ClothSystem.cpp:733-759`; speeds `physics/include/engine/physics/BodyMotion.hpp:23-27`; `physics::InspectBodyMasses` `BodyInspection.hpp:24-42` | A pushed part has mass if dynamic and `Simulated`, its own `MassOf`, while `ApplyImpulse` divides by the body's physical mass, a welded assembly's whole (`BodyMotion.hpp:55-60`); it turns (and gets `ApplyAngularImpulse`) only as a Box or Sphere outside a weld, so the cloth step changes no other body's spin. `InspectBodyMasses` walks every body, for debug views | S9 reads island bodies at their first readying and last finish |
| K34 | Test hook pattern | `ClothIslands.hpp:36`; record `engine/deform/ClothSystem.hpp:113-143`; armed timing `deform/src/ClothSystem.cpp:693-707`; flag `mono.server/app/main.cpp:188, 483-484`; `docs/hooks.toml:107-118, 475-476`, rules `:478-524`; solver-side pointer `engine/deform/ParticleSystem.hpp:325-327` (`Profile`) | `ENGINE_TEST_HOOK`, a record behind `ENGINE_TEST_HOOKS`, a server flag, a hooks.toml entry. Rules: read to report, availability mask, an off family is one branch | S9 copies it |
| K35 | Property path | `engine/scene/deform/Cloth.hpp:107-135` (`Reserved[1]` last); `scene/src/deform/Cloth.cpp:127-160`, docs `:162-189` (the `Solver` row is there twice); generated by `just bindings` (`script/bindings/manifest.json`, `engine.d.luau`, `api-dump.json`) and `just components` (`docs/engine/ECS_COMPONENTS.md`); checked by `.githooks/pre-commit:109-123`; worlds saved as XML by property (`TornadoSim.aworld`, `<World format="3">`) | Where a ClothGroup property is declared, documented, typed for Luau and checked | S10 adds `Bounciness` there |
| K36 | The two `[!mayfail]` cases | `deform/tests/ClothSystem.cpp:952-1077`; `deform/tests/ParticleSystem.cpp:357-396` | Catch: default `Damping` 0.98, `WindDrag` 1, `Friction` 0.3, 12 substeps, 4 iterations, Edge, `PushParts`, `Elasticity` 0.15, net mass 1, rebound the most +z speed in 2 s. Free sheet: no gravity, `Damping` 1, `WindDrag` 0, 8 substeps, ball mass 5, 289 particles of 0.01 | S9 reads both through the meter |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Why does a caught ball come back at 70%? | Decides if S1 is material or coupling | S1 test: log the stretch energy and the ball's dv a substep; vary `SpringDamping` 0 to 1000 and impulse from shove/dt against velocity only | Energy in links: material and damping. Energy from the shove/dt term: S2 first | S2 first. The 70% was the net with `TearStretch` set, which turns `StretchLimit` off; untorn with `PushParts` it is 24% at 15 and 13% at 40, ball centre never past the plane [M]. Not compliance: `Elasticity` 0 bounces as 0.15 does (3.4 against 3.5 studs/s) [M]. Not link damping: Macklin XPBD link damping 1 to 1000 leaves 18 to 21%; group `Damping` 0.01 passes (13.7% and 8.7%) but 16 substeps or 8 iterations put it back over (18.5%, 17.7%), and it slows every motion of the net; Spring with `SpringDamping` 0 to 1000 comes back at 50 to 82% and 4 to 9 studs deep [M]. Not the `BulkMoveTo` shove: without it 4.6 at 15 and 55 at 40 [M]. The rebound grows with `Iterations` and `Substeps` (4: 2.0, 12: 3.5, 32: 5.1 at 15) [M], so it is the solver restoring stretched links, handed to the ball as shove x m / dt [D]. Case `ball thrown into an anchored net is caught`, `[!mayfail]` |
| U2 | Does a heap stay at rest on the trampoline without the shove? | The shove may hide sinking | Delete the `BulkMoveTo` in K11, run the `ClothSystem.cpp:1006` and `:1070` cases | Pass: delete in S2. Fail: the impulse carries the correction velocity, tested again | Fail. Without the move, with S2's impulse, the XPBD heap falls through (bricks 300 to 420 studs down), and of the fired bricks 3 (XPBD) and 0 (VBD) of 12 come to rest, 44 passing the sheet under VBD [M]. Carrying the correction as velocity is what threw bricks before S2 (0.95 and 1.31 studs/s from a 4 cm overlap) [M]. The move stays as a place that adds no speed; see "Changed from the plan". Not probed again under S2c, which kept the move |
| U3 | Does the rigid solve undo cloth's impulse on a ball that also lies on the floor? | Ball jitters in a low net | S2 test: ball resting in a net 0.2 studs over the floor, 300 ticks, ball speed | Under 0.05 studs/s: done. Over: cloth rows go to the rigid solve (D6 rival) | Over, but not from the floor. A 1.6 stud ball in a 6 x 6 net held on 4 sides, 0.18 to 0.2 studs over the floor, ticks 300 to 600: mean 0.21 studs/s, peak 0.38; at 0.48 over the floor 0.16 and 0.34; with the old impulse (the whole shove) means of 0.18 and 0.21 [M]. The speed is the ball rolling round the bottom of the net (spin 0.29 rad/s at 0.24 studs/s, its radius 0.8), never slowed; held by 2 sides it rolls along the trough 1.7 studs in 10 s [M]. Rolling resistance of cloth on a ball, not D6. S2b, with the part carried through the substeps (see Tried and rejected): a ball lying in a held sheet with no floor rang at 0.89 (XPBD) and 0.34 (VBD) studs/s because the tick's weight reaches it all at the step's start and the sheet then pushes it up at 0.83 g through the step; spreading the speed the scene gave it since the cloth last told it over the substeps leaves 0.0015 (VBD) and a decaying bounce of 0.16 at tick 180 (XPBD) [M]. Floor not tried. S2c (a velocity pass after each substep): the told-momentum case's resting ball passed under both solvers; no speed logged |
| U4 | How many islands and how big in ClothBench? | Sizes the job split | Count in S6 with the new counter | Any island over 50% of cloth time: split it inside (K16) | None over 50%. On ClothBench (`dev`, 300 ticks, read every 30) 73 to 75 islands; the largest 1,536 particles in 2 groups with 2 bodies (2,048 in 2 groups with 1 body at ticks 180 and 300, 1,648 in 4 groups at tick 120); the busiest island takes 13 to 31% of the summed solve time [M]. Nothing split |
| U5 | Does `physics::OverlapBox` see a part the script moved this tick? | `SyncBroadphase` runs before `script-heartbeat` (K12): handles and posts may be a tick stale | S5 test: move a part in the heartbeat, query in `deform.cloth` | Stale: add the script-moved set from `Transform` change marks to the query | Stale. Case `a part a script moves, frees or makes in the heartbeat is met by cloth that tick`: with the index alone 16 particles stay inside each of the moved, freed and made parts [M]; with the parts written since the index was synced (`ChangedEntitiesOf`) added, none [M] |
| U6 | What does `ClosestPointOn` cost a particle on a hull? | 2,376 particles against hulls a substep | Time 10,000 calls on one hull in a test | Over 0.2 us: hull tests only on the near list (`NearLists`) | Over. 2,281 to 2,358 ns a call on a 6 point wedge hull, 10,000 points, 5 rounds, `dev` (Debug) [M]; release not timed. Hulls, meshes and compounds still meet particles as their box |
| U7 | What does the GPU cost at 64 x 32 x 32? | GPU field budget | `just device-cloth-bench`, rows 32x32 and 128x32 | Over 2 ms: fewer substeps on the device | Under. The device 0.40 to 0.64 ms, the host 0.46 to 0.61 (S7) [M] |
| U8 | Does a ball held in a net ever sleep? | Cloth never sleeps (`cloth-performance.md:150`), so a held ball keeps its island awake | S2 test: ball `Motion` after 5 s held | Awake costs only that island; accept and record | No: asleep on 0 of ticks 300 to 600, `Motion` kept, before and after S2 [M]. It rolls (U3) [M], and an impulse each tick wakes it [D]. Accepted |
| U9 | Does a client push a replicated ball it does not own? | Client and server would disagree | Read `Simulated` on a replicated body in `mono.client/src/Replicated.cpp`; a host test with one ball | Client pushes: cloth treats parts not simulated here as kinematic | open: no slice probed it. The gather already takes mass only from a part that is dynamic and `Simulated` [C] |
| U10 | Which loss knob moves the catch rebound, and over what range? | S10 maps `Bounciness` onto one knob; a knob with no range is a promise it cannot keep | S10's sweep: `Damping` 0, 0.01, 0.1, 0.5, 0.9, 0.98, 1 by `WindDrag` 0 and 1, at 15 and 40, XPBD and VBD, 60 and 30 ticks | `Damping` spans 5 points or more at 15: map onto it. Less: no map from S10; S11's gate decides | open. Known: `Damping` 0.01 gives 12.7% and 0.98 gives 16.7% in the bench (S4) [M], so a span near 4 points [D]; link damping 1 to 1000 gave 18 to 21% and Spring with `SpringDamping` 4 to 1000 no better than 15.3% (U1, S4) [M]; the rebound grew with `Iterations` and `Substeps` (U1) [M]. `WindDrag` was never swept |
| U11 | Is a stiff link's `C^2 / (2 alpha)` mostly the solver's leftover error? | At `Elasticity` 0.1 alpha is small, so a residual of 1e-3 studs could read as more energy than the motion carries, and P9 would judge noise | S9 case: a sheet released flat from its top edge, XPBD 4 x 2 and VBD, `Elasticity` 0 and 0.1; print each kind's elastic sum and its largest jump a step against the kinetic sum | Jumps under the 1e-3 x E_scale of P9: keep `C^2 / (2 alpha)`. Over: kinds VBD holds as hard (K30) count as hard, residual only | open |
| U12 | Where does a caught ball's energy go? | Decides S11's gate: kept in the net is not a solver loss and FEPR cannot return it to the ball | S9 meter on the catch case with `Damping` 1, `WindDrag` 0, `Friction` 0: ball kinetic, net kinetic plus elastic, and the remainder, over the hit (first contact to 1 s after) | Remainder over 50% of the entry energy: S11 runs. Net holds most: the bounce is mass and stiffness, record and stop | open |
| U13 | Does the free sheet's extra momentum (74.7 and 64.1 of 50) show as energy made? | P9 on a ball in a net fails if the coupling makes energy | S9 meter on `a ball thrown at a free sheet gives it what it loses` (no gravity, `Damping` 1, no anchors) | Remainder above 1e-3 x E_scale on contact steps: the coupling makes energy, the ball-in-net case of P9 stays `[!mayfail]` with S2's two | open. Guess [G]: yes, since inside a step the solver meets the ball on its old path at its old speed (S2's record), so it pushes it more than once for one overlap |
| U14 | Does a world saved before `Bounciness` load after the ClothGroup row grows 4 bytes? | D8 stores a field; a refused load loses worlds | Save an `.aworld` and a `Store` snapshot with a ClothGroup at `e957ec0fc`; add the field; load both | XML loads with `Bounciness` -1: keep D8. Refused: a new component registered at the end, as `ClothLatticeTuning` was (`engine/scene/deform/Cloth.hpp:283-285`) | open. Deduced [D]: worlds are XML by property name (K35), so a missing property takes the row's default; a snapshot is read only by the same build |
| U15 | Which mass turns a pushed body's speed into energy? | The solver pushes with the part's `MassOf`; `ApplyImpulse` divides by the body's physical mass (K33) | Read `ApplyImpulse`'s mass source in `physics`; a case with one part and one two-part weld in a net | Equal for a lone part: the meter uses it. A weld: the assembly's mass, or the step is flagged | open. Guess [G]: equal for a lone part |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | physics index | cloth gather (`CollectPartColliders`, one path) | still colliders in a group's box, moving ones within 20 studs of it swept from their last frame | physics writes, cloth reads | `deform.cloth`, after `script-heartbeat` | U5: parts written since the index was synced added from change marks |
| join | cloth | `physics::ApplyImpulse` | linear and angular impulse a body a tick | cloth writes `Motion` | end of each island, in island order | body gone or Anchored: refused, counted |
| link | `ClothAnchor.Target` | Transform | entity handle | scene | each step | target gone: anchor dropped |
| link | anchor or collider on another cloth (K24) | that cloth's particles | lattice, tracked vertex or triangle | cloth | each step | both cloths in one island, in entity order |
| join | `DeformColliderGroup` | island | authored shapes (`DeformColliders.cpp:15-50`) | scene | each step | groups sharing one are one island |
| join | MeshCloth (K23) | `physics::ApplyImpulse` | as cloth | soft body step | its finish | same rules as cloth |
| map | GPU sheet | CPU `System` | `scene::TakeDeviceClothReturns`, `Device.Accept` (`ClothSystem.cpp:1081-1083`) | cloth | when an island gains a body | the CPU resumes from the last return; frames old, counted |
| join | world origin | particles | `world::RegisterOriginShift("deform.cloth")` (`ClothSystem.cpp:1304`) | world | on shift | unchanged |
| join | step capture | tests, replay bench | `test.cloth-step-capture` (`StepCapture.hpp`), per group | cloth | each step | captures stay per group |
| join | script | lattice | `GetTornCount`, `Reset`, `GetParticles` | script | heartbeat | the PASS checks read these |
| join | island | `ClothMayReach` | parts an island pushes | cloth | last solve | unchanged rule, island list as input |
| map | island without movable body | GPU sheet rows (K18) | positions, links, anchors, colliders | cloth | each frame on a client | GPU gone: CPU path; result only drawn |
| join | cloth | renderer | particle and mesh rows | cloth writes, render reads | after the step | unchanged |
| join | ClothBench | e2e test | printed PASS and FAIL lines | script | each promise window | no line in time: FAIL |
| map | `TearStretch` | torn links | Stretch, Shear and Bend of a cell side | solver | end of each step | old saves: same property, more torn links |
| join | `ParticleSystem::Step` | energy meter (S9) | particle sums at the step's start and end, counted losses and inputs, flags | solver writes `ParticleSystem::Energy` (new), as `Profile` | each step, inside the island's job | pointer null: nothing measured or allocated |
| join | island bodies | energy meter (S9) | mass, speed, spin of a turning body, height under `scene::Gravity` | cloth reads physics rows | before the island's first group readies, after its last finishes | no `Gravity` resource: body heights unmeasured, said in the record's mask |
| join | energy meter | tests, server log | `ClothEnergyRecord` (new) a tick per island | cloth writes, test copies after the tick | step end | hook off: none kept |
| map | `Bounciness` (S10) | `Settings::Damping` | one float through the measured table | cloth, at readying | each step | unset (below 0): the group's `Damping` as typed; the device gets `Damping` as before, so `DeviceMaySolve` needs no new line |
| join | energy projection (S11) | `physics::ApplyImpulse` | each island body's speed change times its mass, added to what Finish gives it | cloth | the island's last finish | projection off: nothing added |
| join | origin shift | energy meter | every height moves | world | on shift | the step after a shift is flagged and not judged across ticks |
| join | Finish's `BulkMoveTo` place (K11) | energy meter | each pushed body's shove | cloth | the island's finishes | counted as P_place, never in `R` |
| link | pushed body's mass | energy meter | the mass `ApplyImpulse` divides by (U15) | physics | island finish | a welded assembly: flagged, not judged |
| join | energy projection (S11) | step capture, `cloth-replay-bench` | nothing: the capture is the solve's input | cloth | | S11 is judged on the end-of-step `test.cloth-islands` hash |

Not touched: save format (no new properties beyond the D2 material, and S10's `Bounciness`, U14), wire format (cloth is not sent), Studio tools, audio, input, strands (they only read colliders, `PartColliders.cpp:23-103`), soft body solver. S9 to S11 leave soft bodies, MeshCloth and strands alone: their own `Damping` rows (`deform/src/SoftBodySystem.cpp:1443-1523`) are not metered or mapped.

## Model

**Rule:** Each tick every cloth belongs to one island, made of the cloths and movable bodies that may reach each other; an island with a movable body is solved on the CPU in the fixed tick and gives bodies only impulses, and an island without one may go to the GPU.

Shape:

```
physics.simulation -> script-heartbeat -> deform.cloth
  gather: box per group -> physics::CollidersInBox -> colliders (+ parts written since sync)
  islands: union(group, group) through a moving part either may reach, a part
           an anchor or deform collider rides, a shared DeformColliderGroup or
           cloth one follows; root = lowest group; static and anchored parts join nothing
  solve: waves, one group an island a wave in Jobs::For; every island's last
         group in the last wave; inside a group, LinkOrder shares as before
  finish: in island order, ApplyImpulse for speed, the solver's place for the rest
-> deform.softbody (ClothHandoff: the last wave beside the soft bodies) -> physics.contacts
```

A merge needs no state: islands are built fresh each tick, so two nets that catch
one ball join on the tick their boxes meet and part on the tick they do not.
The same unit is what a future shard would move whole (`distributed-world-sim.md:264-271`); not built here.

Rivals:
- Unified AVBD (D6): removes the need for cloth and rigid to agree. Loses on cost now; reopen when VBD cloth is under 2 x XPBD or the fixed tick may use a GPU.
- Keep `MeetsPushed` barriers: a chain of flushes, no merge, cost grows with groups x pushed parts. Islands give the same serial order where needed and parallel elsewhere.
- Cloth on the GPU with readback into the tick: breaks rule 5 in `AGENTS.md`; a server has no GPU.

Catch material: a net is a Spring lattice with tether slack from `Elasticity` and a
strain-rate damping on links, so stretch absorbs energy instead of storing it. The
gate is the behaviour (P2, P3); the damping form is chosen by S1.

### Energy (S9 to S11)

**Rule:** the meter only reads, so a run steps to the same bits with it on or
off, and an unset `Bounciness` changes no bit; only S11's projection, behind
its gate and a set `Bounciness`, may change a step.

An island's energy is, summed in double: each free particle's `m v^2 / 2`
(K31; pinned and `Pin`ned particles are its boundary, like a fixed part); each
island body's `m v^2 / 2`, plus `w . I w / 2` for one that turns (K33); each
soft link's `C^2 / (2 alpha)` by kind (K30); and `-m g . x` for every particle
and body in its own field (K32). Hard links store none: their largest `|C|` is
reported beside the sums, so a hard link that holds badly shows as error, not as
energy. A step's change splits as

```
E_end - E_start = W_air - L_damping - L_springs - L_maxspeed - U_torn + P_place + R
```

where the counted terms are worked out from the same arithmetic the step does
(K26 to K28): W_air is the one `WindDrag` line's change in kinetic energy,
signed (a loss with `Wind` 0, so it is not split into wind and drag), and
P_place the bodies' change of height from Finish's `BulkMoveTo` place (K11),
which moves them with no speed. `R`, the remainder, is everything else: contact,
friction, the stretch limit, hard projections, VBD's Rayleigh damping (K30), the
coupling and the solver's own error.
`R` above 0 is energy made; below 0, lost. An input the meter cannot count
(K32: a moved or partial anchor, a moving fixed shape, the inertia block, a
rebuild (`Signature`), a retune (`Tuned`), `Pin`, `Mend` or `ResetCloth` (which leave no mark today: S9 adds a change count to `GroupState` that each bumps), a body that is a welded assembly (K33), and a substep length other than the last
step's, since speed is `(Positions - Previous) / h` and a new `h` reads the same
displacement as a new speed) sets a flag, and P9 judges no flagged step. The
sums keep the last step's `h` for the start's speeds. An island's bodies are
read at the speed and place physics left them before its first group readies,
and after its last finish, so the island's change is the cloth step's alone;
what physics does to them between ticks is physics' and not judged here.
E_scale, P9's yardstick, is what a scene starts with above rest: a thrown
ball's entry kinetic energy, a dropped ball's `m |g|` times its height above
the net's plane at release, or a released sheet's potential above where it hangs.

S11, only if its gate opens: FEPR (Dinev, Liu, Li, Thomaszewski, Kavan, ACM TOG
37(4), SIGGRAPH 2018) takes the solver's result and finds the nearest state in
the mass metric with the step's starting energy and with linear and angular
momentum between the last step's and this one's (its `s, t` terms), so an
anchored or touching island, whose momentum is not kept, is still feasible; a
7 x 7 dense solve an iteration, typically about 10% over the step it corrects,
damping applied after it so it does not undo it [W, sections 3, 3.1, 3.2, 4].
Here the target is D10's, and the first form projects velocities only: the
particles stay where the solver left them, so contacts and pins stay solved,
and a body's change goes out as an impulse (rule 7). Positions join the
projection only as S11's second try.

Rivals: per-hit restitution in the contact itself (the velocity passes of S2c
and S2d): rejected twice in Tried and rejected for the cups. A `Bounciness`
that only rescales `Damping` with no meter: cannot tell a knob with no range
from a solver that loses the energy, which is the question.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `physics::CollidersInBox` | always: replaces two store walks | `store.Query` per group | O(all parts) per group (K7) |
| box for hulls, meshes and compounds | until a hull test is under 0.2 us | `physics::ClosestPointOn` per particle | 2.3 us a call on `dev` (U6) |
| union-find as in `SolveOrder.cpp` | any tick with cloth | AABB barriers (K15) | no merge, serial chains |
| `ApplyImpulse` for speed, `BulkMoveTo` only for a place that adds none | each pushed body | a shove turned into speed | rule 7, hidden momentum (K11, U2) |
| existing XPBD, `LinkBatches`, `SelfGrid` | always | a new solver core | D1 |
| `Profile`'s pointer pattern for the meter (K34) | S9: the solver writes, never reads | a meter that feeds a decision | rule "Read to report", `docs/hooks.toml:498-500` |
| deform's `InverseInertia` for turning island bodies | S9: the same inertia the solver pushes with | `physics::InspectBodyMasses` each tick | walks every body in the world, for debug views (K33) |
| FEPR's `s, t` momentum terms | S11: anchored and touching islands | momentum held exactly | an anchored net does not keep momentum; exact constraints make it infeasible [W section 3] |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| particles of an island with a body | CPU, `ParticleSystem` | solver | 0 to the GPU | decides |
| particles of an island without one | GPU `ClothStage` buffers, client | upload on rebuild only | step rows: 6 vec4 a sheet a round plus anchors and colliders (`cloth-common.glsl:22-78`) | only shown |
| island list | CPU, per tick, per world | built in `deform.cloth` | 0 | decides |
| impulses | `Motion` rows | cloth at finish | 0 | decides |
| a group's energy sums (S9) | `detail::StepEnergy` (new) in `GroupState`, only while the hook is armed | solver, each step | 0 | only shown |
| an island's energy record (S9) | `WorldState`, as `Record` (K34) | island finish | 0 | only shown |
| projected speeds (S11) | particles in `ParticleSystem`; bodies as one more impulse | island's last finish | 0 | decides |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| gather and islands | world's thread | nothing | 1 tick |
| island solve | `Jobs::For`, one island a job | its own island only | island; inline under 30 us |
| particle energy sums (S9) | inside its group's solve | nothing | group, 2 passes a step plus 1 over particles a substep for the counted losses |
| finish | world's thread, island order | all solves | island |
| island energy and bodies (S9) | world's thread, island order | its island's finish | island |
| energy projection (S11) | the island's job when it is one group, else the world's thread at the island's last finish | its island's solves | island |
| GPU field | graphics queue, client | nothing, readback polled | all sheets |

Determinism: a whole-tick state hash (S6) equal at 1, 3 and all workers. `just cloth-replay-bench` hashes one group's captured steps only, so it cannot show island order.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `cloth islands`, `cloth largest island` | island build in `deform.cloth` | count, particles | U4, S6 |
| `cloth island build` span | same | us | island budget |
| `cloth colliders gathered` | new gather | count a group | K7 gone |
| `cloth shoves` | finish | count | not built: the shove stays as a place (U2) |
| `cloth anchors dropped` | anchor step | count | not built |
| `cloth anchor error` | anchor step | studs, max | not built: P1 is held by the catch case |
| `test.cloth-energy` (new) record per island | island finish (S9) | energy by term, momentum, hard `|C|` max, flags, mask | P9, P10, U11 to U13, S11's gate |
| `cloth energy` span (new), only while armed | around the meter's own passes | us | S9's cost budget |
| `cloth energy projection` span (new) and iterations a step | S11's projection | us, count | S11's cost budget |

The built counters are on the frame graph as the existing deform spans are (`91a3531ba`).
A hook `test.cloth-islands` (new, `test.` family, `docs/hooks.toml:106-108`) lets tests
read the island list and a whole-tick state hash; checked by `just hooks-check`.
S9 adds `test.cloth-energy` the same way (K34): `ENGINE_TEST_HOOK(EnergyHook, ...)` in
`deform/src/ClothEnergy.hpp` (new), `WatchClothEnergy` (new), `UnwatchClothEnergy` (new) and
`ClothEnergyOf` (new) in `ClothSystem.hpp` under `ENGINE_TEST_HOOKS`, the server flag
`--test-cloth-energy TICKS` (logs one line per island every TICKS), and a `docs/hooks.toml`
entry. The record says which terms it measured (the availability rule): 0 never means not
measured. Shipped presets compile the test family out, so the meter costs them nothing.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice | done |
|---|---|---|---|---|
| net station, kinematic ram (K1) | replace | new stations print PASS | S4 | replaced |
| `BulkMoveTo` shove (K11) | delete | U2, trampoline tests pass | S2 | kept as a place that adds no speed (U2) |
| collider gather in `ClothSystem.cpp:495-603` (K7) | delete | one gather, callers listed | S5 | deleted |
| box fallback for hulls (K8) | replace | hull test | S5 | kept (U6) |
| `MeetsPushed` (K15) | replace by islands | hash equal at 1, 3, all workers | S6 | replaced: `MeetsPushed` (gone), `FollowsDrawnCloth` (gone) |
| tether-only Fixed net | modernise (material) | P2 | S1 | the catch net is the coupling's and `Damping`'s (S2, S4) |
| `cloth-performance.md` numbers | modernise | rebaselined | S8 | rebaselined |
| catch net's `group.Damping = 0.01` (`ClothBench.luau:422`) | replace by `Bounciness` if S10's band holds the rebound it gives, else keep | the catch net verdict passes with the same numbers | S10 | |
| catch case's `[!mayfail]` (K36) | keep, or drop the tag | P3 at the default material, or P12 | S11 | |
| S11's projection, if its keep rule fails | delete in the slice, record in Tried and rejected | the tree as before S11, bits equal | S11 | |

## Slices

Promises: P1 anchors within 0.001 studs. P2 ball at 15 and 40 studs/s stops 2.5 studs
or less past the plane. P3 rebound 15% or less. P4 0 shoves; ball dv x m equals the
handed impulse within 1%. P5 no surviving link longer than `TearStretch` x rest x 1.05
after a step; the torn scrap leaves the ball. P6 two nets that touch one ball are one
island; hash equal at 1, 3, all workers. P7 ClothBench prints PASS for every station.
P8 GPU field budget. P9 in a closed island (anchors fixed, no wind, `Damping` 1,
`WindDrag` 0, nothing flagged) no cloth step's remainder `R` is above 1e-3 x
E_scale [G: the bound, set again from S9's measured floor x 4 if float noise is
larger], and over 600 ticks the sum of the positive ones is under 1e-2 x E_scale;
with the knobs on, the counted losses take the energy down and `R` still holds the
bound. P10 the meter on or off gives the same `test.cloth-islands` hash and the same
captured steps. P11 `Bounciness` unset: every captured step and hash the same as
before S10; set within the band S10 measured: the catch rebound at 15 studs/s
within 0.03 of it, and at 15 and 40 never lower for a higher `Bounciness`. P12 (S11)
`Bounciness` 1 brings the catch ball back at 0.7 of its speed or more at 15 studs/s
(40 reported), P2 and P9 still held.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | Catch probe: new case in `deform/tests/ClothSystem.cpp`, the net's sizes, dynamic ball, `PushParts`; sweep `Elasticity` (tether slack), `SpringDamping` and a link damping (new) on a Spring lattice; answers U1 | P1, P2, P3 at 15 and 40 studs/s, XPBD | `just test` (case `ball thrown into an anchored net is caught`) | those 3 knobs, 1 day | rebound over 30% with every setting: do S2 first |
| S2 | Impulse-only coupling in `ClothSystem.cpp` and MeshCloth (K23): velocity-level impulse, shove deleted, assembly mass; U2, U3, U8 | P4; cases `:1006`, `:1070` and `ParticleSystem.cpp:329` pass with momentum checked | `just test` | trampoline tick no more than 1.1 x | a heap sinks over 0.1 studs: keep correction as velocity, not position |
| S3 | Tearing: a torn cell side tears its Shear and Bend links, checked each substep | P5 on the existing case `ClothSystem.cpp:735` at 80 studs/s, plus: 1 s after the tear no torn-off particle within 0.5 studs of the ball | `just test` | net step 1.1 x | trampoline or tablecloth stops tearing the same: keep shear tearing for lattices with `TearStretch` only |
| S4 | ClothBench remake: catch net, tear wall, shared ball (two nets, one ball), PASS or FAIL lines, views in `examples/assets/scripts/client/DemoCameras/ClothBench.client.luau`; e2e case `ClothBench stations pass` in `examples/tests/e2e/DeformDemos.cpp`, `[slow]` | P7: every station prints PASS within 30 s of start; `just typecheck` and `just demo-check` pass | `just test --slow only`; `just demo-check` | e2e case under 60 s on `dev` | a station has no promise: cut it |
| S5 | One gather through `physics::OverlapBox`, script-moved parts (U5), hulls by `ClosestPointOn` (U6) | `cloth colliders gathered` at most the colliders in reach; hull test: no particle inside a hull | `just test`; `just cloth-capture` | gather no slower than today on ClothBench | `OverlapBox` order changes a station's PASS: keep the old order by sorting by build order |
| S6 | Islands replace `MeetsPushed` and `FollowsDrawnCloth` ordering; hook and counters; island case in `deform/tests/ClothSystem.cpp` reads the whole-tick hash through the hook with the pool at 1, 3 and all workers | P6; island build 50 us or less | `just test`; `just hooks-check`; bench server with `--flag engine.jobs.workers=N` | `deform.cloth` 1.1 x baseline | hash differs by worker count |
| S7 | GPU for every island with no movable body: edge contact, `ShowParticles`, Spring on the device; flag field station (8 x 8 poles, 32 x 32 flags, gusting wind); the hidden compare case `render/tests/compute/ClothGpu.cpp:193-224` runs under `--gpu-tests` | P8; compare case within 0.25 studs | `just device-cloth-bench`; `just test --gpu-tests` | host 0.6 ms | host cost over 1 ms: keep refusals |
| S8 | Three rounds against the budgets; `cloth-performance.md` and `deform/AGENTS.md` updated | every budget row met or the miss written with numbers | `just ab-bench`; `just cloth-replay-bench` | | a round gains under 3% |
| S9 | Energy meter (Model, Energy): `detail::StepEnergy` (new) behind `ParticleSystem::Energy` (new), filled by `Step` at its start and end, the counted losses in a pass of their own each substep that writes nothing the solver reads, `DampSprings` adding its loss; `ClothSystem` sums an island's groups and bodies and keeps `ClothEnergyRecord` (new) per island while `test.cloth-energy` is armed (Instruments). New case in `deform/tests/ClothSystem.cpp` through the hook: a 16 x 16 sheet held by its top edge, released from flat, and a 1.6 stud ball dropped into the catch net, both closed (P9), XPBD and VBD, 60 and 30 ticks, 600 ticks each; the free-sheet case reads the meter by setting `Energy` itself. Answers U11, U12, U13, U15 | P9 on the swinging sheet; the dropped ball judged too, or `[!mayfail]` by U13 with numbers; P10; the catch case at its default material and the free sheet written in the status: entry energy, ball and net shares, `R` per hit | `just test`; `just hooks-check`; `just ab-bench` meter on against off | off: 0 (P10); on: 2% of `deform.cloth` on the catch case, 5% on ClothBench | U11's noise over P9's bound with the hard fallback: set the bound from the measured floor x 4 and say so. Cost over budget: reuse a group's end sums as its next start when nothing touched it between steps; still over: meter only the islands a test names |
| S10 | Bounce sweep and `Bounciness`. Sweep: a hidden case on `ThrowIntoNet` run by `just cloth-bounce-sweep` (new), table beside the build: rebound ratio and S9's split for `Damping` 0, 0.01, 0.1, 0.5, 0.9, 0.98, 1 by `WindDrag` 0 and 1, at 15 and 40 studs/s, XPBD and VBD, 60 and 30 ticks (U10). Then `ClothGroup::Bounciness` (new) per D8 and D9: below 0 unset, 0 to 1 replaces `Settings::Damping` with `BouncinessDamping` (new) of it, the measured table at 15 studs/s and 60 ticks read backwards (an analytic fit if one is within 0.02 of every cell), one table per solver where XPBD's and VBD's differ by more than 0.03, clamped to the band's ends; a `[deform]` case checks the map at the band's ends and middle under both solvers. Property and doc row in `scene/src/deform/Cloth.cpp`, regenerated by `just bindings` and `just components`; a line in `deform/AGENTS.md`. ClothBench: the catch net sets `Bounciness` in place of `Damping` 0.01 if the band holds 0.127; a bounce station only if the band reaches 0.5, its verdict a ball thrown at a held sheet at `Bounciness` 0.5 coming back at 0.45 to 0.55 of its speed | U10 and U14 answered in the status with the table; P11; `just bindings-check`, `just components-check`, `just typecheck` and `just hooks-check` pass; with `Bounciness` unset every captured step's hash is the one before S10 | `just cloth-bounce-sweep`; `just test`; `just test --slow only`; `just cloth-capture` then `just cloth-replay-bench` | unset: 0; set: one table read a group step; the sweep under 15 min on `dev` | the band at 15 studs/s is under 5 points (U10): no property from S10, which would promise what no knob does; the table goes in the status and S11's gate decides |
| S11 | Energy projection experiment, only if its gate opens. Gate: on the catch case at 15 studs/s with `Damping` 1, `WindDrag` 0, `Friction` 0 and the Fixed net, S9's `R` over the hit (first contact to 1 s after) is a loss of more than 50% of the ball's entry kinetic energy under XPBD or VBD, so no knob can reach P12's 0.7 (49% of the energy). Closed: written as not needed, with the numbers. Open: `ProjectEnergy` (new) in `deform/src/EnergyProjection.cpp` (new) after each island's last solve, onto D10's target with FEPR's `s, t` momentum terms, velocities only (Model, Energy), moving `Previous` and, under VBD, its kept `Moved` speeds (`VertexBlockDescent.cpp:421-446`) so the next first guess starts from the projected speed; pinned and `Pin`ned particles and non-turning spins fixed; a body's change an impulse added in Finish; an island with `Bounciness` above S10's band refused by `DeviceMaySolve` with a line for it; then `Bounciness` above the band sets the restored share | P12 at 60 and 30 ticks under both solvers; P9 with the projection on; `Bounciness` unset: every captured step and `test.cloth-islands` hash as before (the capture is taken before the solve, so only the end-of-step hash sees the projection); every deform case and ClothBench PASS | `just test`; `just test --slow only`; `just cloth-capture` then `just cloth-replay-bench`; `just ab-bench` | projection 10% of its island's solve [W: FEPR's usual overhead]; unset: 0 | two strikes: velocities only, then positions of free particles too; each fails P12, P9 or a rest case (heap, cups, tipped brick): revert the code in the slice, record both in Tried and rejected. Kept only if every gate holds |

| id | status | commits | result |
|---|---|---|---|
| S1 | done | `3a71213d6` | U1: the rebound is the coupling, not the material; the catch case, `[!mayfail]` |
| S2 | closed, two promises open | `6e767d54f`; probes `60db31a46`, `9faa7bed8`, `1ea45bb9b` | a part is told only the speed its contacts gave it; catch 15.6% and 6% at the default material; free-sheet momentum not held. The two `[!mayfail]` cases stay as its record; momentum-exact coupling is in Tried and rejected |
| S3 | done | `f3ebaca37` | P5; the scrap falls 43 studs in a second |
| S4 | done | `83fd19aaf`, `d28ddca14`, `307f36a55`; `9c4b0f60c`, `e4a71c943`, `d01633bb5` | 19 stations print PASS or FAIL; `ClothBench stations pass` judges the tablecloth's yank and a soft ball throw, 55 to 57 s on `dev`; the 30 tick tablecloth and the demo check closed in S8; a minute at 60 and at 30 ticks prints no FAIL |
| S5 | done | `14449c3d7`, `b67e23121`, `b3cf81c35` | one gather, 2.9 ms a `dev` tick for 4.2; U5 stale and fixed; U6 over, hulls stay boxes |
| S6 | done | `197803edf`, `ebeb22504` | islands; `deform.cloth` 0.38 x; build 43 to 44 us; hash equal at 1, 3, 23 workers |
| S7 | done | `11c1457a3`, `ca7e48f04` | P8 |
| S8 | done | `6d44f917b`, `d4416fffc`, `875f9f42d`, `6625a0d14` | D7; the tablecloth passes at 30 ticks; one optimisation round kept, the second under 3%; `cloth-performance.md` rebaselined |
| S9 | planned | | |
| S10 | planned, after S9 | | |
| S11 | planned, after S9 and S10, behind its gate | | |

S9 to S11 order: S9 first, since S10's sweep prints S9's split and S11's gate is S9's number. S10 before S11, since S11's restored share starts where S10's band ends. Guess [G], to be shown by S9 and S10: `Damping` spans about 4 points of rebound (U10's known numbers), and `WindDrag` at its default 1 takes more speed a second than `Damping` 0.98 does (K27), so S10's band is likely narrow and S11's gate likely open.

Per visible slice (S10):
- Actors: server script, headless client, windowed client.
- Settings with ranges: `Bounciness` clamped on write to -1 to 1, as `Damping` is to 0 to 1 by `ClampedProperty`; any value below 0 is unset, so a script can unset it again; a NaN write is refused, as for every `ClampedProperty` (`ecs/include/engine/ecs/Property.hpp:114-121`); 0 is the band's bottom (the most loss the knob gives), not "no change".
- Walk: open ClothBench, look at the catch net: with the bench's `Bounciness` the ball comes back as it did with `Damping` 0.01; set `Bounciness` 1 on it from the command bar: the ball comes back at the band's top; the console has only PASS lines.

Changed from the plan: S7's gate for edge contact on the device was "edge pass at most 1.5 x the point collide pass". It is now "device edge pass total under the CPU path and within P8's GPU budget". On 64 flags of 32 x 32, three runs, device solve 0.419/0.449/0.401 ms with no poles, 0.429/0.488/0.395 with point contact, 0.627/0.568/0.580 with edge contact: the edge pass is about 0.15 ms against about 0.01 for the point pass, because it is 4 coloured dispatches a substep against 1. The CPU tick for the same flags is 6.2/6.7/5.8 ms; with the device, the host tick is 0.46 to 0.61 ms over 12 runs (1.3 to 1.5 before `DeviceGroup::Send` stopped hashing every link each tick) and the device 0.51 to 0.64 ms. Reopen when edge contact has an unordered formulation of one dispatch a substep.

Changed from the plan: S3 checks the tear once a step, as the step ends, not each substep. Both pass P5 and free the scrap on the net case (`ClothSystem.cpp`, `a ball shot through a net tears it without throwing its particles`), but the substep check cost 1.03 ms a step on `dev` against 0.085 ms. A substep check would also have to drop tethers to cut-off cloth at once: kept to the step's end, they yanked the 80 studs/s XPBD scrap toward the bar and threw it 73 studs up. `GetTornCount` still counts torn cell sides only.

Changed from the plan: S2 keeps the `BulkMoveTo` (U2), so P4 reads "0 position shoves that add speed; ball dv x m equals the handed impulse within 1%". What the cloth tells a pushed part is now only the part of its moves that is speed: an overlap that was there as a substep began, and the stretch limit's putting back of cloth the solve let stretch, place the part and give it none, unless that move stopped the part's own way in. The part is still placed where the solver left it. Measured: the catch at 15 studs/s comes back at 2.33 (15.6%, was 3.53), at 40 at 2.38 (6%, was 5.25), never past the plane, anchors within 2.4e-7; a brick 4 cm inside a taut sheet is told 0 studs/s under XPBD and 0.10 under VBD (was 0.95 and 1.31). S2 does not reach P3 at 15: what is left is the links giving back the stretch the ball put in them, material for S4's net. Nor does momentum hold between a ball and a free sheet (`a ball thrown at a free sheet gives it what it loses`, `[!mayfail]`): 30 steps after 50 of momentum meets it, ball and sheet carry 74.7 (XPBD) and 64.1 (VBD), as before S2, because inside a step the solver meets the ball on its old path at its old speed. Assembly mass (K9) is not taken: `physics` has no public assembly mass, and an impulse on one member already moves the assembly.

S2 status after S2b: not done. Neither `[!mayfail]` case passes on the committed coupling, and S2b committed no coupling change. Carrying the part through the substeps (Tried and rejected) wins both gates but breaks rest on a sheet with a stretch limit, and no variant tried kept every other deform case green. The free-sheet case at `Iterations` 8 also shows VBD losing momentum on the committed code: 19.5 of 50 after 30 steps, against 64.1 at 1 [M].

S2 status after S2c: not done, coupling unchanged. A velocity pass after each substep (Mueller et al. 2020, section 3.6) wins the catch (6.9% and 3.2%) and free-sheet momentum under XPBD (49.86 of 50), but throws or drags the yanked tablecloth's cups under both solvers, the same cause in two fixes (Tried and rejected). Trampoline step time and the `[slow]` cases were not measured under it.

S2 status after S2d: not done, coupling unchanged; S2d hit its stop of two cup failures (Tried and rejected). The entry-face normal does not apply: on the first yank tick the presses that ram an XPBD point cup (19.9 studs/s in one tick, against Coulomb's 0.15) have the same side normals at the substep's start, (-0.94 to -0.96, -0.27 to -0.34), as where they end, because that cloth was beside the cup's trailing bottom edge, never under it [M], pressed into the cup's skin by its weight [D]. Edge rows fail another way: cloth under the cup rises into it at 4 to 10 studs/s and launches it 3 to 4.4 studs/s up in one substep [M], squeezed between face contacts and the table [D]. The catch, free sheet, other deform cases and trampoline time were not run under S2d's variants. The cup limit of 1.5 stays: Coulomb friction allows under 0.12 studs here (Tried and rejected), not the 2.5 S2c worked out at 196.2 studs/s², since the case's parts fall at 9.81.

S4 status: done; the demo check's 45 s and the tablecloth on a 30 tick server were closed in S8. ClothBench's 19 stations each print PASS or FAIL with their measures, every threshold's comment naming its source. `ClothBench stations pass` (`[slow]`, examples) steps each station at 60 ticks a second in a world of its own on a thread of its own, chosen by the Workspace attribute `ClothBenchStations`, which keeps every other station's cloth disabled and unjudged, and stops a world at its station's verdict: 48 s on `dev` (4 m 45 s as one world), the tablecloth's and soft ball's worlds the last. With deform at 9faa7bed8 every station passes; the catch net keeps 1% of its speed a second (group `Damping` 0.01) and comes back at 12.7% from 15 studs/s and 3.9% from 40 (16.7% and 5.9% at the default 0.98; `Elasticity` 0.05 to 1 and Spring with `SpringDamping` 4 to 1000 did no better than 15.3%). On a 30 tick server for 900 ticks all 15 trampoline verdicts pass: the brick read 1.07 under the sheet was read in the heartbeat, after physics moved it and before cloth met it (it bounced off over the rim the next ticks; the old bench on the pre-remake server read the same 1 in 28), so the bench judges a brick a tick of its speed back, and the deform case `bricks fired at a trampoline from all sides never pass through it` runs at 30 ticks as well as 60. The tablecloth's slow pull still FAILs at 30 ticks, slip about 1.2 against 0.03 to 0.05, as on the pre-remake server (average 3.2 both): with 10 substeps a tick and 2 iterations a cup squeezes the cloth onto the table with a whole tick's weight, so the table's grip holds the cloth under the near cups (cup 3 told -1e-5 studs along the pull a substep where following needs +7e-4); at 60 ticks, at 30 with 20 substeps or with 8 iterations the slip is 0.01, and table friction 0.05 lets the cups ride. The threshold stays, since the cups should ride; `Substeps` counting per 1/60 s rather than per tick (D7) makes 30 ticks step as 60 do, and S8 built it. `just demo-check` on `dev` times out at 45 s at this commit: 120 frames took 63 to 72 s through it (the old bench 37 s on the client alone). The resting balls' own work is small (Overlap 1.25% and KeepStopping 0.55% of client CPU); the cost was the flushes that readied, one after another inside `deform.cloth`, every group meeting a part another group pushes (lengths, glide, rubbing and catch 52 to 84 ms a step, tear and shared 30 to 44). On the client alone, against 54 s with all stations, it takes 34.7 s without catch, tear and shared, and 47 to 49 s without any one. With S6's islands, uncommitted when measured, the client takes 41 to 42 s and demo-check 45.5 to 45.8 s, still over: the catch ball, within the 20 stud reach of moving parts, ties the catch net and tear wall into one island (moving the tear wall out of reach measured 41.6 and 44.9 s, inside the noise). Changed from the plan: the wring steps VBD whatever `SOLVER` says, its promise (no crossing) being VBD's; the soft ball is thrown up at 15 studs/s (at 70 against gravity 9.8 it left the floor); the shared ball's nets are held on three sides with their inner edges free (on pinned rows the ball rolled off one net); the flag field is judged only where it is not drawn, since reading a group's particles keeps it off the device, and a standalone client (`IsClient` false, a local player) counts as drawn; the tablecloth's slow pull is judged by each cup's slip on the cloth under it (0.03 to 0.05), not against the handle, as the cloth runs 2.9 for the handle's 2.4 while more of it drapes over the table's edge.

S6 status: done. `ClothIslands.hpp` joins a step's cloth groups by union-find (`physics/src/SolveOrder.cpp`'s, lowest group the root), rebuilt each step: a moving part (dynamic and `Simulated`) that a group's gather may meet within `SHOVE_REACH` past its margin, swept from its last frame; the nearest part above an anchor's target or a deform collider of the group's DeformColliderGroup, when it moves; a shared DeformColliderGroup; and cloth an anchor or collider follows that another group draws (was `FollowsDrawnCloth`). Static and anchored parts tie nothing. `MeetsPushed` and `FollowsDrawnCloth` are gone. Islands step in waves: each wave readies one group per island in island order, solves them in `Jobs::For` and finishes them in order, and every island's last group is in the last wave, which is the one left beside the soft bodies (`ClothMayReach` reads its pushes as before). A group that waited regathers where the others left its parts, and is built again if it was built that step. Measured on `dev`, ClothBench (the bench as of b3cf81c35), ticks 20 to 300, 3 runs each, interleaved, load 0.8 to 5.6: `deform.cloth` 32.8 to 32.9 ms a tick against 84.1 to 92.0 (0.38 x), `deform.softbody` 162 to 163 against 161 to 163, `simulation` 205 to 206 against 257 to 265, and `cloth island build` 43 to 44 us [M]. The build was 141 us until the anchor walk stopped at the nearest part, the DeformColliderGroup was read once per group, the island lists became flat and kept between steps, and the counters moved to the step's end. Every captured step is the same to the bit: 510 ClothBench and 78 Cloth step files from 600 ticks, and ClothBench's 146 verdict lines [M]. `test.cloth-islands` (server flag `--test-cloth-islands TICKS`) keeps the islands and a hash of every particle and every island part's frame and speeds: on ClothBench at ticks 100, 200 and 300 the hash is the same with 1, 3 and 23 workers [M], and the case `cloths that may reach one moving part are one island, solved alike on any pool` holds the shared ball (one island while it may reach both nets, two once it is anchored or gone), far nets apart, the hash equal on no pool, 1, 3 and every worker. Changed from the plan: inside an island groups go in entity order, as before, not the followed group first, which kept every step the same; a group following another's cloth keeps its island off the device, not every group; captures stay per group; MeshCloth chains stay soft body chains (`SoftBodySystem.cpp`) outside cloth islands. Tried and rejected: every island's first group in the first wave left the last wave small and the soft bodies waiting, `deform.cloth` 166 to 181 ms [M].

S8 status: done. `SubstepsForStep` (`ParticleSystem.hpp`) gives cloth, soft bodies and strands as many substeps as keep each within 1/(60 x `Substeps`) s, never fewer than `Substeps`, with `Substeps` held to 1 to 64 and a step counted as at most 60 sixtieths; the device group takes the same count (`6d44f917b`). On a 30 tick server ClothBench's tablecloth cups slip 0.02 studs on the slow pull, not 1.12 [M]; at 60 ticks every deform case and all 588 captured steps (510 ClothBench, 78 Cloth, 600 ticks) are the same to the bit [M]. The deform case `cups on a tablecloth rest on it, ride a slow pull, stay for a yank and are never thrown` now builds ClothBench's table and runs at 30 ticks too: with a tick's substeps at 30, XPBD cups slipped 0.52 to 0.86 (limit 0.1) and a VBD edge cup moved up to 2.9 on the yank (limit 1.5) [M]; every table passes now. The wring judged at every tick counted 2 crossings on every other tick of a 30 tick server where every tick counted none, its stretch the same [M], so the bench now judges it every 1/30 s. `just demo-check` for ClothBench passes in 41.8, 42.0 and 42.0 s on `dev` (load 0.3 to 2.5, then 0.9 to 2.3 after round 1) [M]. Changed from the plan: the moving-part reach was not cut to a swept speed. The catch ball ties the catch net and tear wall because the torn wall's scraps fly far, its particle box x 1.6 to 22.9 and z -58.9 to 14.1, so the ball is inside it, not within 20 studs of it [M]; the joined island is about 6.5% of the solve and never the busiest (10 to 20%) [M], so parting it cannot shorten the tick, and a reach swept by speed could miss a part a script speeds up. Round 1 split the VBD offset self contact search into fixed shares of 32 particles or edges run side by side and joined in share order (`d4416fffc`): the wring 15.0 to 4.59 ms a replayed step; the bench server at 30 ticks, five interleaved pairs, tick 23.0 to 19.4 ms and `deform.softbody` 17.6 to 13.8, every replay hash and captured step at 30 and 60 ticks the same [M]. Shares of 16 gave 4.57, of 64 5.40 [M]. Each share first cleared a list of every face and edge, a cost of shares x features that took a plain 64 x 64 sheet's search on one thread from 59.8 to 70.4 ms a step; marking each item's features with a stamp on a list per thread and keeping each share's gaps as a list (`875f9f42d`) took it to 61.8, and side by side 18.0 to 15.2, the bits the same [M]. Round 2 profiled the trampoline, which the tick now waits for (12.4 ms a replayed step; without it the tick is 16.4 ms, not 19.4): its largest phase is the stretch limit, 2.5 ms, of whose batch visits 60% do work [M]; passing over a batch while none of its places moved kept the bits but took 2.59 ms for 2.53 [M], so the rounds ended. Found open, then closed: at 60 ticks a tablecloth yank moved a cup 2.54 studs (limit 1.5), on the commit before S8 too, and with `--wall-clock 3` the soft ball fell to Y -41.4 at 30 ticks (-38.2 at 60) [M]. Neither was cloth. In the full bench the first yank's cups moved 2.54, 0.13, 0.79 and 0.35, and with the tablecloth alone 0.15, 0.13, 0.79 and 0.35: Brick35, fired at the trampoline 22 studs away at 9.75 s, bounced over its rim and came to rest against cup 1 between 11.2 and 11.35 s, in the yank's window [M]. The bench now takes away a brick more than 12 studs out across the floor from the trampoline's middle (`9c4b0f60c`), and the full bench's yank moves the cups as the tablecloth alone does [M]. The soft ball did not pass through the floor: each random spin about a level axis rolled it about 3 studs a radian a second as it landed, never put back, and on the fourth throw at 30 ticks it went over the front floor's edge, 6 studs from the station (centre at z -21.3 falling at 37.4 s) [M]. It is now thrown half a second in and every ten seconds after, spun about the vertical from a fixed list, and stays within 0.00 studs of its station over six throws at 30 ticks [M] (`e4a71c943`). `ClothBench stations pass` now waits for the tablecloth's second verdict, the yank at 12 s, and the soft ball's first, of a throw, at 10.5 s; every other station still stops at its first. It took 55.0 and 56.7 s on `dev` at loads 0.1 and 2 (`d01633bb5`); the slowest world is the tablecloth's, whose cloth costs about 73 ms a tick on `dev` with deform built at -O0. It cannot see one station disturbing another, since each runs alone. On a `dev` server for a minute of simulated time (`--unpaced --wall-clock 0`) at 60 ticks (3,600) and at 30 (1,800) every verdict is PASS, 439 lines at each, no FAIL; the 30 tick yank moves the cups 0.10, 0.10, 0.24 and 0.15 [M]. `server.replication-players` fails in every `just test-pre-commit` (the client reads HipHeight 0.0 for 2.0), 3 runs of 3 alone, and as often with a server linked from S6's `main.cpp` less its `--test-cloth-islands` hunk [M], so not from that hunk; the runner's caches record it passing at 3,808 assertions on 2026-12-17 21:48 and failing at 3,807 on 2026-12-19 10:18. Left to its owners. The final gate found the `ci` preset failing on S5's gather call in `StrandSystem.cpp`, a designated initializer without `Friction` (`-Werror=missing-field-initializers`); strands and soft bodies now name every field (`6625a0d14`).

Per visible slice (S4, S7):
- Actors: server script, headless client, windowed client, free camera.
- Settings with ranges: shot speed 0 to 200 studs/s (0: ball drops into the net; junk clamps), `TearStretch` 0 to 100, `SpringDamping` 0 to 1000, flag count 0 to 256.
- Walk: open ClothBench in a client, look at the catch net: the ball sinks into the net, the edges stay on the posts, the ball rests or drops out below; the tear wall shows a hole and a falling scrap; the console has only PASS lines.

## Not doing

- Cloth across a shard border (`distributed-world-sim.md:278-279` refuses it); islands are the unit it would move.
- A GPU fixed tick, or GPU results read by the simulation (D3).
- Cloth sleep: refused with numbers in `cloth-performance.md` (Tried and refused).
- New script API beyond what the stations need, and beyond `Bounciness` (S10).
- Tearing by energy, Griffith style. Per link, `C^2 / (2 alpha)` past a limit is `C`
  past `sqrt(2 alpha U)`: for links of one stiffness and rest, the stretch rule
  `TearStretch` already is that test [D]. Tearing where an island's total stored energy
  passes a limit would, as a guess [G], tear much as the stretch rule does, since the
  energy sits in the most stretched links, which that rule tears first. Reopen when a
  material must tear by energy across stiffnesses (a stiff seam and a soft sheet giving
  at one energy); S9's per-kind sums are then the probe.
- Metering or mapping soft bodies, MeshCloth and strands (S9 to S11 are cloth groups only).

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| Kinematic ball through the net | 169 to 239 particles carried 18.8 studs; 13 stud snap [M] | infinite mass can only drag or tear | never for a catch |
| A pushed part carried at its solved speed through each substep (XPBD), told the last substep's speed | catch 12.9% and 6.2%, free-sheet momentum exact, but a ball at rest rang at 0.9 to 1.4 studs/s, cups slid 1.58 to 3.55 studs on the yanked tablecloth against 1.5, and a VBD brick drawn sideways fell 26 studs [M] | rest and friction break before the catch is won | a velocity-level contact solve that rests parts without a carry |
| S2b: the same carry under both solvers, the stretch limit's stops carried too, and the speed the scene gave the part since the cloth last told it spread over the substeps | catch 1.28 studs/s at 15 (8.5%) and 1.70 at 40 (4.3%); free-sheet momentum 49.9 (XPBD) and 56.9 (VBD, 1 iteration; 51.2 at 2); resting ball still (U3). But a brick let go touching a taut sheet (`StretchLimit` 0.02) lands at 1.85 studs/s and leaves the sheet at 2.15 with its energy kept to 0.1 J, where the committed coupling stops it dead in one tick, and it never settles in 480 ticks; turning off, `Damping` 0.01, it still flies from 0.24 to 1.30 studs, and with `StretchLimit` 0 it settles. Not carrying the limit's stops ends the flights but the catch at 15 comes back at 2.87 (19%). Bricks drawn sideways fell 21 to 70 studs, the tipped brick kept spinning at 1.4 rad/s, and the tablecloth cups passed or slid 5.5 to 16 studs as the variant changed [M] | the carried part keeps the energy the committed coupling throws away, and `KeepStopping`'s estimate of the limit's stop, carried as speed, adds energy | the stretch limit's push on a part is a velocity-level contact against cloth at its limit, and the rest cases' sheets have material damping |
| S2c: S2b's carry plus a velocity pass after each substep over that substep's contacts with a pushed part (relative normal speed set to 0, shared by inverse mass), the stretch limit's and a fixed shape's stops only stopping approach (inelastic), a part that begins a step inside the cloth's thickness placed clear first (XPBD), told end speed less start speed | catch 1.03 studs/s at 15 (6.9%) and 1.27 at 40 (3.2%), anchors within 2.4e-7, never through; free sheet 49.86 (XPBD) and 57.29 (VBD); tipped brick and XPBD drawn sideways pass. Tablecloth yank, the limit's rub counted as speed: XPBD point cups slide 4.2 to 9.8 studs and 3 drop under 4.3 (to 1.28), 28 wild ticks; VBD point cups slide 36.7 to 48.6, 66 wild ticks; edge rows 2.2 to 2.9 under both. Rub counted as place: bricks drawn sideways fall through (Y -38.7 XPBD, -48.3 VBD), XPBD point cups to 27.9. Skim test leaving out the carried speed: point cups to 31 (XPBD) and 49.5 (VBD). VBD alone also fails drawn sideways (3.77 off, Y -2.5) and a 4 cm overlap (told 0.237 studs/s, limit 0.15), its pre-clear dropped because soft contacts overlap at every step start and a resting ball sank [M] | Cloth yanked under a cup's bottom edge is pushed out its side with normals 0.7 to 0.96 horizontal, and the velocity pass gives the cup the cloth's speed along them; a faster cup skims less, so it is rammed harder. Edge rows slide about as far as full Coulomb friction over the yank would carry them (about 2.5 studs at 0.89 for 0.1 s [D]); the committed coupling tells only part of it [D] | a cup's side contacts with cloth sliding under it are told apart from a push (contact normal from the shape's face, or cloth under an edge kept skimming), and the 1.5 stud cup limit is checked against Coulomb friction at the yank's friction |
| S2d: S2c's coupling plus a skimming particle met on the face it slides along (normal square to its motion against the shape, the plane where the shape reaches furthest that way), XPBD and VBD point contacts; cloth held by a fixed shape taking back what its put back gave a part past how it left as the substep began; each part's slide in a substep capped by its friction times what the substep pressed it with | S2c base on this tree: XPBD point cups 4.6 to 31.1 studs off and one at Y 2.04, 65 wild ticks; XPBD edge 2.18 and 2.65; VBD point 38.6 to 49.5, 66 wild; VBD edge 2.54 to 2.98. First try, slide from any motion: rest broke (XPBD point Y 4.57 to 5.70, VBD up to 35.4), cups fell through (Y to -138), 246 to 372 wild ticks; one table at a time without the slide: XPBD point 2.83 and 10.2 with one cup down to Y 3.68, VBD point 13.3 to 23.6. Second try, slide only for a path longer than the thickness that the plane keeps clear of the shape: rest passes; yank XPBD point 5.6 to 26.3 (66 wild), XPBD edge 2.72 to 6.20, VBD point 20.2 to 30.3 (65 wild), VBD edge 8.1 to 13.1 (33 wild) [M]. Coulomb at the case's numbers: parts fall at 9.81 studs/s², cloth on cup sqrt(0.8 x 1) = 0.89, cup on table sqrt(1 x 0.25) = 0.5; the cloth leaves a cup after 2.4 or 5.4 of its 9 studs (0.027 or 0.06 s at 90 studs/s), so a cup leaves at no more than 8.77 x 0.06 = 0.53 studs/s and goes 0.016 + 0.53² / 9.81 = 0.05 studs; 0.12 if the cloth stayed under it all 0.1 s [D] | The ramming presses' normals were side normals as the substep began too, so no entry face gives the bottom's; the push and velocity pass then act on speed the solve made from cloth pressed 0.03 of its 0.05 thickness into a resting cup [D]. Under faces and links, and in VBD, a fixed shape's put back of squeezed cloth becomes cloth speed and part speed, which S2c's place rule covers only for point contacts held by `Grounds` [M for XPBD edge, D for VBD] | every contact kind under both solvers treats cloth squeezed between a pushable and a fixed shape as a place, and a probe of the first yank tick shows a cup gaining under 0.15 studs/s before any velocity pass |
| Clip what a part is told by the patch of cloth under it moving apart from it | fired on 1e-4 studs of noise; free-sheet momentum 62 against 50 [M] | noise reads as contact | |
| Stretch limit started from last substep's pulls | yanked cup 1.0 studs against 0.18 (`cloth-performance.md`) | drags parts | |
| Sleep for settled cloth | 3.3 of 30 ms (`cloth-performance.md`) | little to gain | more than half of cloths still |
| Moving parts' reach cut to their swept speed (S8) | not built: the catch ball lies inside the torn wall's particle box, and the joined island is 6.5% of the solve [M] | parting it cannot shorten the tick; a part a script speeds up could be missed | an island over half the solve is joined by a far part |
| Stretch limit batches passed over while none of their places moved (S8 round 2) | same bits; the trampoline's limit 2.59 ms a step for 2.53 [M] | 60% of batch visits do work | |
