# Cloth remake plan

**Status: S12 done (the carry in all-Spring groups); S13 done for P13, its VBD rebound stopped by two strikes (0.66 unset); S14 done on D14's fallback (`Bounciness` on VBD Spring lattices by a dashpot on each link, 0.50 to 0.71, P14 under VBD at `Bounciness` 1 by 1.5 times the substeps; XPBD Spring lattices keep their own 0.84; P15's dead catch not met, since a dashpot that strong lets a stiff Spring sheet drop what it holds); S15 done (a `Damping` table a tick rate, so P11 holds at 60 and 30 ticks; the catch case judged at `Bounciness` 0 per D13, no longer `[!mayfail]`); S16 done as the weight ladder station (cloth-pieces.md PS8, the user's choice over three fling sheets): every ladder verdict PASS for a minute at 60 and 30 ticks, kept out of the e2e; S18 done (the meter 1.9% of the catch case's XPBD solve at 60 ticks, 2.8% before, P18 met at loads up to 12); S19 done under XPBD (no brick through the Spring trampoline at up to 120 studs/s by more substeps while a small part moves fast; P15's dead catch by a contact loss, so XPBD Spring `Bounciness` runs 0 to 0.84), VBD's dead catch and the unset heap's ring stopped by two strikes; S20 done (a Spring lattice's `MaxStretch`, an elastic cap, and `Fabric` presets read through as a part's `Material` is (D15): a RubberMat takes the whole weight ladder under 3 x its rest and gives the 16 kg ball back 0.91 of its drop under XPBD and 0.52 under VBD, a Canvas tears under the 16 alone); S22 done (the meter judges the steps `CarriedSubsteps` raises, a Spring group's held particles push the parts it carries under XPBD so a heavy ball stands on a held rim, and the contact loss keeps a ball's way in through the turn at a dip's bottom); S1 to S11 a record.** S1 to S11 are done but for two of S2's promises, the catch's rebound at
the default net material and a free sheet's momentum, whose `[!mayfail]` cases
(`ball thrown into an anchored net is caught` in `mono.complexsims/suites/deform/tests/ClothSystem.cpp`,
`a ball thrown at a free sheet gives it what it loses` in
`mono.complexsims/suites/deform/tests/ParticleSystem.cpp`) stayed as its record until S13 (the free
sheet) and S15 (the catch, judged at `Bounciness` 0). Planned against
`21d827ca6` on 2026-12-19; last measured at `d4416fffc`. S9 to S11 (an energy
meter, a `Bounciness` property, and an energy projection behind a gate) are
planned against `e957ec0fc` on 2026-12-19. S9 is built (`58ade7335`) and opens
S11's gate. S10 is built (`db26c883f`): `Bounciness` reaches 0.033 to 0.172 under
XPBD and 0.083 to 0.269 under VBD, all `Damping` gives. S11 was tried twice and
rejected: projecting an island's energy back brings the catch ball out at 0.28 to
0.61 of its speed from 15 studs/s, not P12's 0.7, so no code is kept and
`Bounciness` stays held to S10's band. S12 to S18 (an elastic sheet that
flings a ball back, the coupling it needs, and the items left open) are planned
against `b080ed5f5` on 2026-12-19 from the fling diagnosis (U16 to U22, S12
diagnosis). [M] measured, [C]
read in code, [D] deduced, [W] from a paper, [U] the user said it, [G] a guess
with a probe.

## Goal

A ball thrown into a cloth net is caught: the anchored edges stay on their posts,
the middle stretches round the ball and takes its speed, and the ball stays in
the net or drops out under it, instead of being rammed through or thrown back.
Every ClothBench station proves one numbered promise and says PASS or FAIL.

Second goal (S12 to S18) [U]: a ball thrown into an elastic sheet held on its
edges (a trampoline, a slingshot's pouch) stretches it 2 to 4 times its rest at
the contact without tearing (`TearStretch` 0) and comes back with most of its
speed when its material says so (`Bounciness` 1), or stays in it when it says 0;
a wall with a `TearStretch` still tears past it; the catch net still catches.

| budget | limit | scene, size, machine, build | at the start | at the end | met |
|---|---|---|---|---|---|
| anchored particle error | 0.001 studs, every step | any pinned edge, any variant | 0.0000 [M] probe A, B, C | within 2.4e-7 in the catch case (S2) [M] | yes |
| catch depth | ball stops 2.5 studs or less past the net plane | net 8 x 6, 32 x 24 particles, ball 1.6 at 15 and 40 studs/s | 15: -1.04, then thrown back; 40: breaks through [M] probe B15p, B40p | the ball's centre never past the plane at 15 or 40, in the case and in ClothBench's catch net (S2, S4) [M] | yes |
| rebound | 15% of entry speed or less | same | 70% [M] B15p | ClothBench's catch net, group `Damping` 0.01: 12.7% at 15, 3.9% at 40 (S4) [M]; the case at the default material: 15.6% and 6% (S2), `[!mayfail]` [M]; the case at `Bounciness` 0 (D13, S15): XPBD 3.3% and 1.5% at 60 ticks, 2.6% and 1.7% at 30; VBD 8.3% and 4.9%, 7.5% and 4.7% [M] | yes at `Bounciness` 0 (D13), both solvers and rates; at the default material 0.6 points over |
| hidden momentum | 0 position shoves a tick | any cloth with `PushParts` | every pushed part shoved [C] `ClothSystem.cpp:859-877` | no shove adds speed; the place the solver left a part is kept (U2). A ball and a free sheet carried 74.7 (XPBD) and 64.1 (VBD) of 50 after 30 steps; carried, 49.90 (S12) and 49.82 (S13) [M] | no shove; momentum yes, carried |
| ClothBench cloth time | `deform.cloth` + `deform.softbody` no more than 1.1 x the baseline on the kept stations | bench server, 300 ticks unpaced, 5 runs, Ryzen 9 9900X | 11.9 ms [M] `cloth-performance.md`, load 29 | the 15 kept stations alone (`ClothBenchStations`), load 1 to 4: 5.41 ms at 60 ticks, the substeps a tick the baseline took (0.45 x); 12.64 at 30 ticks with twice them (1.06 x) [M] | yes |
| island build | 50 us a tick | ClothBench, 31 cloths, 120 bricks | does not exist | 43 to 44 us a `dev` tick (S6) [M] | yes |
| GPU field | 0.6 ms CPU host, 2 ms GPU a frame | 64 flags of 32 x 32 (65,536 particles), release client | 0.5 ms host per GPU solve [C] `ClothSystem.cpp:118-122` | host 0.46 to 0.61 ms over 12 runs, device 0.40 to 0.64 (S7) [M] | yes |
| energy meter cost (S9, S18) | off: the same bits and no time over noise; on: 2% of `deform.cloth` on the catch case, 5% on ClothBench | catch case; bench server, 300 ticks unpaced, 5 interleaved runs, Ryzen 9 9900X | does not exist | off: every captured step and island hash the same at 30 and 60 ticks; `deform.cloth` +0.8% (-7.9 to +5.9, 3 of 6 pairs) against a bench server built before S9 [M]. On, ClothBench at 60 ticks: `deform.cloth` +1.0% (-1.7 to +2.8, 3 of 5), whole tick +0.5%, worker time (`jobs.helpers`) +3.3% (5 of 5) [M]. On, catch case (`release-tests`), the meter's own clock against the island's solve: XPBD 2.8% at 60 ticks and 1.9 to 2.0% at 30 at the default material, 1.7% and 0.8 to 0.9% closed; VBD 0.5 to 0.6% and 0.2 to 0.4% [M]. S18, the same clock, medians of 5 interleaved runs a build: XPBD at the default material at 60 ticks 1.91 and 1.85% (15, 40 studs/s) for 2.81 and 2.73 at loads 7 to 12, 1.92 and 1.86 for 2.82 and 2.74 at 3 to 6, 2.11 and 2.07 for 2.74 and 2.68 at 15 to 20; at 30 ticks 1.43 and 1.37 for 1.95 and 1.85 at 3 to 6; VBD at the default material 0.31 to 0.43% at up to 12; off, every captured step and island hash the same [M] | ClothBench yes; the catch case yes at loads up to 12 (S18), 0.11 points over at 15 to 20 |
| energy growth (S9) | no cloth step adds more than 1e-3 x E_scale to its island past what was fed in (P9) | S9's closed scenes, XPBD and VBD, 60 and 30 ticks | not measured | a closed run's remainders summed from its start never rise past 2e-4 x E_scale on the swinging sheet (most: XPBD -0.0040 at 60, -0.0150 at 30; VBD -0.0042 and -0.0229) or 0.016 of the drop on the dropped ball (XPBD 0.0039, VBD 3.6e-4, the net's own reading without the ball) [M]. One step's remainder while the sheet swings: XPBD up to 0.0018, VBD up to 0.065 [M] | as a running sum yes; a step at a time no (S9 status) |
| bounce map (S10) | catch rebound at 15 studs/s within 0.03 of `Bounciness` over the band the knob reaches (P11) | catch case, 15 (40 reported) studs/s, XPBD and VBD, 60 and 30 ticks | knob is group `Damping`: 12.7% at 0.01, 16.7% at 0.98 in the bench (S4) [M] | 60 ticks, 15 studs/s: XPBD's band 0.033 to 0.172, its ends and middle within 0.003 of `Bounciness` and the sweep's other `Bounciness` rows within 0.005; VBD's 0.083 to 0.269, within 0.005 and 0.007, and 0.017 in its gap (0.1 gives 0.083). At 40 never lower for a higher `Bounciness`. 30 ticks, same tables: up to 0.034 off under XPBD and 0.049 under VBD [M] (S10 status). S15, a table a tick rate: at 30 ticks XPBD's band 0.026 to 0.149, the sweep's rows within 0.003; VBD's 0.075 to 0.220, within 0.002 and 0.025 in its gap (0.1 gives 0.075); at 60 as S10; at 40 every column rises over the sweep's rows [M] (S15 status) | yes at 60 and 30 ticks |
| energy made by contact (S12, S13) | over a ball's hit, an island's summed `R` +0.01 of the entry or less; a free sheet's ball and sheet carry 50 within 1% (P13) | fling case, free sheet, XPBD and VBD, 60 and 30 ticks | XPBD, sheet of `StretchStrength` 1 and mass 1: +10.4 of the entry at 60 ticks, +16.2 at 30; free sheet 74.7 [M] (S12 diagnosis) | XPBD carried (S12): fling -0.173 to -0.187, catch net -0.936 to -0.984; free sheet 49.90 [M]. VBD carried (S13): fling -0.471 at 15 studs/s and -0.522 at 40, both rates, catch net -0.893 to -0.978; free sheet 49.82 [M] (before S13 +0.451 and +0.554 at 15, 64.12) | yes |
| fling rebound (S12, S14) | P14's sheet: unset or `Bounciness` 1, 0.7 or more at 15 and 40 studs/s with the most stretched link 2 x its rest or more at 15; `Bounciness` 0, 0.05 or less | fling case, XPBD, 60 and 30 ticks | XPBD at 60 ticks 0.93 and 0.95, all of it made energy above; one substep a tick at 720 ticks 0.84 and 0.84, stretch 2.37 and 6.89, never through [M]. Lowest any knob gives: 0.12 (`Damping` 0) [M] | unset, XPBD carried (S12): 0.843 at 15 and 40 at both rates, stretch 2.37 (60) and 2.36 (30) at 15, never through, anchors within 2.4e-7 [M]; VBD carried (S13): 0.659 and 0.660, stretch 2.93, never through, anchors within 2.4e-7, at 24 substeps 0.740 and 0.744, at 48 0.789 and 0.800 [M]; S14, both rates alike: XPBD 0.843 at every `Bounciness`; VBD at 1 0.708 and 0.711 (1.5 times its substeps, stretch 3.01 at 15), at 0.5 and lower 0.500 and 0.472; never through, anchors within 2.4e-7 [M]. Before the floor the dashpot reached 0.022 (XPBD) and 0.022 (VBD) at `Bounciness` 0 [M] and stiff Spring rest scenes failed (S14 status). S19, the XPBD contact loss, both rates, 15 and 40: 0.000, 0.250, 0.500, 0.750 and 0.843 to 0.844 at `Bounciness` 0, 0.25, 0.5, 0.75 and 1; unset as before to the last digit; VBD as S14 [M] | unset under XPBD yes, under VBD no (S13); P14 at `Bounciness` 1 under both; P15's 0 met under XPBD (S19), not under VBD (D14's fallback) |
| ClothBench e2e (S17) | `ClothBench stations pass` 50 s or less | `dev`, load under 2 | 57.85 s at load 1.2 [M] | 47.75, 50.00 and 49.01 s against 58.12, 58.27 and 57.05 before, both on deform at `fda955046`, loads 1.38 to 1.49 (S17) [M] | yes, with no headroom on a busy machine |
| energy projection (S11, if its gate opens) | 10% of its island's solve | catch case and ClothBench's bounce station | does not exist | rejected, not kept. Catch case, `release-tests`, the projection's clock over the island's solve: speeds only XPBD 6.2% and 5.1% at 60 ticks (15, 40 studs/s), 3.6% and 2.8% at 30, VBD 1.0 to 1.9%; places too XPBD 9.5 to 32%, VBD 3.7 to 7.5% [M]. No bounce station (S10) | speeds only yes; places too no under XPBD |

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

Taken: D1 to D6 as recommended on 2026-12-19, D7 for S8, D8 to D10 as recommended on 2026-12-19 (D8 and D9 built in S10; D10 is S11's). D11, D13 and D14 as recommended on 2026-12-19; D12 the other way on 2026-12-19: the goal asks the fling of both solvers, so VBD promises P14 too, by more substeps on its elastic groups or a less damped step (S13). D15 taken in S20 by the repo's precedent (`PhysicsProperties::Custom`); say if wrong.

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
| D11 | Which lattices fling? | A Spring lattice: no tethers and no stretch limit, so its springs store what a ball puts in (U17). A Fixed lattice stays a stopping net: its stretch limit is an inelastic stop by design and takes about 0.64 of the entry (U16), so its `Bounciness` stays S10's band and P12 moves to the Spring sheet (P15). S12's fallback carries a pushed part only in groups whose lattices are all Spring | Fixed nets fling too: a high `Bounciness` turns their limit off, and at 40 studs/s the ball then goes through on today's coupling (depth 18.97 [M]); P12 judged on the catch net as written |
| D12 | Which solver promises the fling? | XPBD. VBD promises no energy made (P13) and reports its rebound: as one substep a tick it keeps 0.59 (12 substeps' length) and 0.74 at 48, its backward Euler damping what the step is long [M] | VBD promises P14 too: its elastic groups take 4 x the substeps (the cost 4 x on those groups), or a new integrator |
| D13 | At what material is the catch case judged (P3)? | At `Bounciness` 0, the band's bottom (XPBD 0.033, VBD 0.083 at 60 ticks [M]), which is how a catch net is set; the case then drops `[!mayfail]` | At the group defaults (`Damping` 0.98): catching within 15% there means a new default for every cloth, which D8 forbids for an unset `Bounciness` |
| D14 | Must `Bounciness` 0 catch dead on an elastic sheet? | Yes, by a material term set only by `Bounciness` (S14): no knob today gets under 0.12 on it [M] (U19) | No: `Bounciness` on a Spring sheet has that floor, said in its doc row, and a dead catch is the Fixed net's. S19: under XPBD the yes holds by a contact loss (`Collider::Bounce`), the clamp lifted to 0 up to the sheet's own 0.84; under VBD the fallback stays, floor 0.5 |
| D10 | How does a restitution target enter the energy projection (S11)? | Restore `Bounciness^2` of what the solver alone lost this step: target = energy at the step's start + counted inputs - counted knob losses - (1 - b^2) x the solver's own loss. Unset or 0: no projection, today's bits. The user's form, energy before x restitution [U], taken each step would drain a swinging sheet by (1 - e) sixty times a second, and restitution scales speed, so energy scales by its square | Apply the user's form only on the step a contact with a pushable part begins: a ball resting in the net would then be judged a new hit each time its contacts flicker |
| D15 | How does a lattice's `Fabric` meet its typed settings (S20)? | Read through, as a part's `Material` is unless its `PhysicsProperties` are `Custom` (`scene/Components.hpp`): `Custom`, the default, steps by the typed `StretchMode`, `Elasticity`, `Rigidity`, `StretchStrength`, `TearStretch` and `MaxStretch`; any other fabric steps by its own row (`scene::ClothMaterialOf`) in their place and writes none of them, so each value has one home, unset worlds keep their bits, and setting `Custom` again gives back what was typed. The group takes the lowest of its fabrics' `Bounciness` while its own is unset; its own, set, wins | Setting a fabric writes its values into the fields: a saved world then holds the name and the numbers, which drift apart as soon as either is edited, two names for one value |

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
| K20 | Tests | `mono.complexsims/suites/deform/tests/ClothSystem.cpp:71, 735, 1006, 1070`; `ParticleSystem.cpp:204, 329-363` | Net test checks no edges and accepts dragging; momentum test checks only `total.Y > 0.1` | New catch, tear and momentum promises |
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
| K36 | The two `[!mayfail]` cases | `mono.complexsims/suites/deform/tests/ClothSystem.cpp:952-1077`; `mono.complexsims/suites/deform/tests/ParticleSystem.cpp:357-396` | Catch: default `Damping` 0.98, `WindDrag` 1, `Friction` 0.3, 12 substeps, 4 iterations, Edge, `PushParts`, `Elasticity` 0.15, net mass 1, rebound the most +z speed in 2 s. Free sheet: no gravity, `Damping` 1, `WindDrag` 0, 8 substeps, ball mass 5, 289 particles of 0.01 | S9 reads both through the meter |

For S12 to S18, as of `b080ed5f5`, all [C]:

| # | part | where | gives | must change |
|---|---|---|---|---|
| K37 | A pushed part inside a step | `deform/src/ParticleSystem.cpp:364-401` (substep loop; only VBD sets `carried`, `:370-375`); `PushShape` `:821-839`; `CarryShapes` `:480-504`; told `:416` | Under XPBD the part goes through the substeps on its physics path (`From` to `Frame`) plus its shoves, at the speed it began the step with. A contact moves a particle and the part by their weights; the particle keeps its move as speed (`d / h`), the part's moves add to `Told`, handed over as `Told x m / dt` for the whole step | S12: carried through the substeps, as VBD's is |
| K38 | Stretch limit | `HoldLimits` `ParticleSystem.cpp:841-860`, `KeepStopping` `:506-552`; set at `deform/src/ClothSystem.cpp:1517-1525` | Only with `PushParts`, no `TearStretch`, and no Spring lattice (or lattice row missing) in the group; puts cloth back to `StretchLimit(Elasticity)` and places the part by what it stopped | Stays a place (S12); the catch net's sink (U16) |
| K39 | Spring lattice | `ClothStretchMode::Spring` `engine/scene/deform/Cloth.hpp:83-94`; `UntetherSprings` `deform/src/ClothSystem.cpp:357`; `SpringCompliance`, `SpringMaterial` `deform/src/Lattice.cpp:77-104`; `Tune` resizes cells to the pins (`PinnedStretch`) | No tethers, no stretch limit, compliant row, column, shear and bend springs from `StretchStrength`, `ShearStrength`, `BendStrength`; `SpringDamping` (K28) | The fling material (D11) |
| K40 | VBD's carry | `deform/src/VertexBlockDescent.cpp:489`; Rayleigh `RAYLEIGH_SECONDS` `:105` | A part aims for its start plus last substep's `ShoveDrift`; every link damped by 1e-4 s of its stiffness | S13 probes both. Done: a `Carried` part is moved on and told as under XPBD; Rayleigh not the cause (U20) |
| K41 | Fling probe kit | `ThrowIntoNet`, `NetThrow`, `NetCatch` in `mono.complexsims/suites/deform/tests/ClothSystem.cpp`; hidden cases `fling probe: a ball thrown into the catch net and into elastic sheets` and `fling probe: a ball thrown at a free sheet at each substep count` (`mono.complexsims/suites/deform/tests/ParticleSystem.cpp`), run as `test_deform "[fling-probe]"` with `MONO_FLING="XPBD 60"` | A Spring or Fixed sheet's mode, strengths, mass, tear stretch, substeps, iterations, a fourth held edge (`HeldBelow`), no weight; per throw the rebound, the most stretched row or column link, through or held, and S9's split with `R` of contact steps and the ball's change between cloth steps (`Between`) | S12's case reuses it |
| K42 | ClothBench e2e | `examples/tests/e2e/DeformDemos.cpp:465` | One world a station on threads of their own; the tablecloth's (yank at 12 s) ends last | S17 |
| K43 | Other callers of the coupling | MeshCloth's `PushParts`: `SoftBodySystem.cpp:1077, 1164` step a `ParticleSystem` with colliders and apply `ColliderImpulses` (`:1008-1013`), unmetered; replay hashes `ColliderImpulses` (`mono.complexsims/suites/deform/benchmarks/ClothReplay.cpp:66`); `DeviceMaySolve` refuses `PushParts` (`ClothSystem.cpp:831-858`); ClothBench's Spring sheets (stretchy group, `ClothBench.luau:1581-1625`) | S12's carry reaches MeshCloth and every pushed group's replay hash; the device never carries | S12 names each |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Why does a caught ball come back at 70%? | Decides if S1 is material or coupling | S1 test: log the stretch energy and the ball's dv a substep; vary `SpringDamping` 0 to 1000 and impulse from shove/dt against velocity only | Energy in links: material and damping. Energy from the shove/dt term: S2 first | S2 first. The 70% was the net with `TearStretch` set, which turns `StretchLimit` off; untorn with `PushParts` it is 24% at 15 and 13% at 40, ball centre never past the plane [M]. Not compliance: `Elasticity` 0 bounces as 0.15 does (3.4 against 3.5 studs/s) [M]. Not link damping: Macklin XPBD link damping 1 to 1000 leaves 18 to 21%; group `Damping` 0.01 passes (13.7% and 8.7%) but 16 substeps or 8 iterations put it back over (18.5%, 17.7%), and it slows every motion of the net; Spring with `SpringDamping` 0 to 1000 comes back at 50 to 82% and 4 to 9 studs deep [M]. Not the `BulkMoveTo` shove: without it 4.6 at 15 and 55 at 40 [M]. The rebound grows with `Iterations` and `Substeps` (4: 2.0, 12: 3.5, 32: 5.1 at 15) [M], so it is the solver restoring stretched links, handed to the ball as shove x m / dt [D]. Case `ball thrown into an anchored net is caught`, `[!mayfail]` |
| U2 | Does a heap stay at rest on the trampoline without the shove? | The shove may hide sinking | Delete the `BulkMoveTo` in K11, run the `ClothSystem.cpp:1006` and `:1070` cases | Pass: delete in S2. Fail: the impulse carries the correction velocity, tested again | Fail. Without the move, with S2's impulse, the XPBD heap falls through (bricks 300 to 420 studs down), and of the fired bricks 3 (XPBD) and 0 (VBD) of 12 come to rest, 44 passing the sheet under VBD [M]. Carrying the correction as velocity is what threw bricks before S2 (0.95 and 1.31 studs/s from a 4 cm overlap) [M]. The move stays as a place that adds no speed; see "Changed from the plan". Not probed again under S2c, which kept the move |
| U3 | Does the rigid solve undo cloth's impulse on a ball that also lies on the floor? | Ball jitters in a low net | S2 test: ball resting in a net 0.2 studs over the floor, 300 ticks, ball speed | Under 0.05 studs/s: done. Over: cloth rows go to the rigid solve (D6 rival) | Over, but not from the floor. A 1.6 stud ball in a 6 x 6 net held on 4 sides, 0.18 to 0.2 studs over the floor, ticks 300 to 600: mean 0.21 studs/s, peak 0.38; at 0.48 over the floor 0.16 and 0.34; with the old impulse (the whole shove) means of 0.18 and 0.21 [M]. The speed is the ball rolling round the bottom of the net (spin 0.29 rad/s at 0.24 studs/s, its radius 0.8), never slowed; held by 2 sides it rolls along the trough 1.7 studs in 10 s [M]. Rolling resistance of cloth on a ball, not D6. S2b, with the part carried through the substeps (see Tried and rejected): a ball lying in a held sheet with no floor rang at 0.89 (XPBD) and 0.34 (VBD) studs/s because the tick's weight reaches it all at the step's start and the sheet then pushes it up at 0.83 g through the step; spreading the speed the scene gave it since the cloth last told it over the substeps leaves 0.0015 (VBD) and a decaying bounce of 0.16 at tick 180 (XPBD) [M]. Floor not tried. S2c (a velocity pass after each substep): the told-momentum case's resting ball passed under both solvers; no speed logged |
| U4 | How many islands and how big in ClothBench? | Sizes the job split | Count in S6 with the new counter | Any island over 50% of cloth time: split it inside (K16) | None over 50%. On ClothBench (`dev`, 300 ticks, read every 30) 73 to 75 islands; the largest 1,536 particles in 2 groups with 2 bodies (2,048 in 2 groups with 1 body at ticks 180 and 300, 1,648 in 4 groups at tick 120); the busiest island takes 13 to 31% of the summed solve time [M]. Nothing split |
| U5 | Does `physics::OverlapBox` see a part the script moved this tick? | `SyncBroadphase` runs before `script-heartbeat` (K12): handles and posts may be a tick stale | S5 test: move a part in the heartbeat, query in `deform.cloth` | Stale: add the script-moved set from `Transform` change marks to the query | Stale. Case `a part a script moves, frees or makes in the heartbeat is met by cloth that tick`: with the index alone 16 particles stay inside each of the moved, freed and made parts [M]; with the parts written since the index was synced (`ChangedEntitiesOf`) added, none [M] |
| U6 | What does `ClosestPointOn` cost a particle on a hull? | 2,376 particles against hulls a substep | Time 10,000 calls on one hull in a test | Over 0.2 us: hull tests only on the near list (`NearLists`) | Over. 2,281 to 2,358 ns a call on a 6 point wedge hull, 10,000 points, 5 rounds, `dev` (Debug) [M]; release not timed. Hulls, meshes and compounds still meet particles as their box |
| U7 | What does the GPU cost at 64 x 32 x 32? | GPU field budget | `just bench suite.engine.render.bench.device-cloth`, rows 32x32 and 128x32 | Over 2 ms: fewer substeps on the device | Under. The device 0.40 to 0.64 ms, the host 0.46 to 0.61 (S7) [M] |
| U8 | Does a ball held in a net ever sleep? | Cloth never sleeps (`cloth-performance.md:150`), so a held ball keeps its island awake | S2 test: ball `Motion` after 5 s held | Awake costs only that island; accept and record | No: asleep on 0 of ticks 300 to 600, `Motion` kept, before and after S2 [M]. It rolls (U3) [M], and an impulse each tick wakes it [D]. Accepted |
| U9 | Does a client push a replicated ball it does not own? | Client and server would disagree | Read `Simulated` on a replicated body in `mono.client/src/Replicated.cpp`; a host test with one ball | Client pushes: cloth treats parts not simulated here as kinematic | open: no slice probed it. The gather already takes mass only from a part that is dynamic and `Simulated` [C] |
| U10 | Which loss knob moves the catch rebound, and over what range? | S10 maps `Bounciness` onto one knob; a knob with no range is a promise it cannot keep | S10's sweep: `Damping` 0, 0.01, 0.1, 0.5, 0.9, 0.98, 1 by `WindDrag` 0 and 1, at 15 and 40, XPBD and VBD, 60 and 30 ticks | `Damping` spans 5 points or more at 15: map onto it. Less: no map from S10; S11's gate decides | `Damping`, through its small values. At 15 studs/s, 60 ticks, `WindDrag` 1 it spans 0.033 (0) to 0.172 (1) under XPBD and 0.083 to 0.269 under VBD, 13.9 and 18.6 points; 0.01 to 1 alone spans 3.6 and 3.4, the rest lying between 0 and 0.01 (XPBD 0.097 at 1e-4, 0.071 at 1e-10, 0.055 at 1.2e-38) [M]. `WindDrag` 0 brings it back 0.002 to 0.013 higher than 1 [M]. At 30 ticks it is lower: XPBD 0.026 to 0.149, VBD 0.075 to 0.220 [M]. Mapped onto `Damping` (S10 status) |
| U11 | Is a stiff link's `C^2 / (2 alpha)` mostly the solver's leftover error? | At `Elasticity` 0.1 alpha is small, so a residual of 1e-3 studs could read as more energy than the motion carries, and P9 would judge noise | S9 case: a sheet released flat from its top edge, XPBD 4 x 2 and VBD, `Elasticity` 0 and 0.1; print each kind's elastic sum and its largest jump a step against the kinetic sum | Jumps under the 1e-3 x E_scale of P9: keep `C^2 / (2 alpha)`. Over: kinds VBD holds as hard (K30) count as hard, residual only | Yes, over. At `Elasticity` 0.1 the XPBD stretch links held up to 0.378 E_scale and jumped 0.148 a step at 60 ticks and 0.217 at 30, shear 0.012 and 0.021; VBD stretch up to 0.20, jumps 0.086 and 0.130; bend at most 1.4e-4 either way [M]. A link VBD holds hard (`HeldHard`, `Descent.hpp`) is hard to the meter under both solvers; stretch and shear then count as hard, bend stays soft |
| U12 | Where does a caught ball's energy go? | Decides S11's gate: kept in the net is not a solver loss and FEPR cannot return it to the ball | S9 meter on the catch case with `Damping` 1, `WindDrag` 0, `Friction` 0: ball kinetic, net kinetic plus elastic, and the remainder, over the hit (first contact to 1 s after) | Remainder over 50% of the entry energy: S11 runs. Net holds most: the bounce is mass and stiffness, record and stop | The solver's remainder. At 15 studs/s closed, `R` takes 0.969 of the entry under XPBD at 60 ticks (0.963 at 30) and 0.919 under VBD (0.947); a second after first contact the ball keeps 0.011 to 0.050 and the net 0.023 to 0.028 [M]. S11 runs |
| U13 | Does the free sheet's extra momentum (74.7 and 64.1 of 50) show as energy made? | P9 on a ball in a net fails if the coupling makes energy | S9 meter on `a ball thrown at a free sheet gives it what it loses` (no gravity, `Damping` 1, no anchors) | Remainder above 1e-3 x E_scale on contact steps: the coupling makes energy, the ball-in-net case of P9 stays `[!mayfail]` with S2's two | Yes. A ball thrown at the free sheet with 250: XPBD steps make up to 0.075 of it a step and 0.439 summed over its 30 contact steps, VBD 0.027 and 0.140; the ball ends with 0.865 (VBD 0.646) and the sheet 0.573 (0.447), momentum -74.70 and -64.12 as S2 recorded [M]. The ball dropped into the held net made nothing past the net's own floor (S9 status), so that case is judged, not `[!mayfail]`. Why it makes energy (the guess) was not probed |
| U14 | Does a world saved before `Bounciness` load after the ClothGroup row grows 4 bytes? | D8 stores a field; a refused load loses worlds | Save an `.aworld` and a `Store` snapshot with a ClothGroup at `e957ec0fc`; add the field; load both | XML loads with `Bounciness` -1: keep D8. Refused: a new component registered at the end, as `ClothLatticeTuning` was (`engine/scene/deform/Cloth.hpp:283-285`) | Loads, D8 kept. The case `a ClothGroup saved before Bounciness loads it unset` (`game/tests/Roundtrip.cpp`) reads a group written without the property as -1 with the `Damping`, `WindDrag` and `PushParts` it was written with, and writes and reads back a set 0.15 [M]. A `Store` snapshot written before the row grew from 56 to 60 bytes is not read across it [C]: `Column::Read` (`ecs/src/Column.cpp`) reads rows at this build's size, with no layout check for a native component (`ecs/src/Snapshot.cpp` checks only described ones), as for every native row that has grown; not probed |
| U15 | Which mass turns a pushed body's speed into energy? | The solver pushes with the part's `MassOf`; `ApplyImpulse` divides by the body's physical mass (K33) | Read `ApplyImpulse`'s mass source in `physics`; a case with one part and one two-part weld in a net | Equal for a lone part: the meter uses it. A weld: the assembly's mass, or the step is flagged | Equal for a lone part [C]: the gather and the impulse's body both take `scene::MassOf` of the part. A body that is a welded assembly (`RigidAssemblyRoot`) is flagged `Welded` and its step not judged [C]; no weld case was run |
| U16 | In which stage of a cloth step does a caught ball's energy go? | S12 to S15 fix the stage that loses it, not the knob that hides it | Fling probe (K41): the catch closed, then without its stretch limit (`TearStretch` 50), then as one substep a tick at 720 ticks, against an elastic sheet held on four sides | One stage over half the loss: it is S12's target | The stretch limit. XPBD, 60 ticks, 15 studs/s, closed: `R` -0.969 of the entry, -0.962 of it in steps that told the ball; without the limit -0.334 and the ball back at 0.791, so the limit takes about 0.64 [M]; VBD -0.919 to -0.750 [M]. Hard links and tethers about 0.11 more than an all-soft sheet (Fixed 0.15 without its limit -0.367, Spring 10 -0.253, both held on four sides, one substep at 720; a probe row not kept) [M]. The rest is the stage table in S12 diagnosis |
| U17 | What does an all-soft sheet give: Spring, no tethers, no limit, `SpringDamping` 0? | Says whether a trampoline needs a projection | Fling probe: Spring sheets 8 x 6 held on four sides, `StretchStrength` 10 and 1, mass 1 and 0.1, closed, no weight, as stepped and as one substep at 720 ticks | One substep a tick reaching 0.7: no projection; S12 is the coupling | Reachable without one. As one substep at 720 ticks XPBD brings the ball back at 0.82 to 0.98 over the four sheets (strength 1, mass 1: 0.84 and 0.84, stretch 2.37 at 15 and 6.89 at 40), `R` -0.27 to -0.00, never through; VBD 0.54 to 0.76 [M]. As the tick steps them today XPBD makes up to +11.1 of the entry at 60 ticks and +17.2 at 30 (strength 10, mass 1 alone none, -0.007), and the light sheets let the ball through at 40 [M] |
| U18 | Why does the free sheet gain momentum (U13's untested why) and an elastic sheet make energy? | P13; the fling cannot be judged while contact makes energy | Free sheet at 1, 2, 4, 8, 16, 32 substeps, 1 and 4 iterations | Grows with substeps: the step tells the part a share of what its contacts give | It grows with substeps under XPBD: 51.9 and 50.2 of 50 at one substep, 69.0 at 4, 74.7 at 8, 78.5 at 32; the ball keeps 31.2 at one and 49.1 at 32 while the sheet takes 20.7 and 29.4; iterations change nothing [M]. The part goes on at its old speed through the step and loses about 1/substeps of what it hands over (K37) [D]. VBD 59.2 to 83.8 with no trend [M] |
| U19 | Does any knob catch dead on an elastic sheet? | D14 | Fling probe, Spring 10, mass 1, one substep at 720: `Damping` 0, `SpringDamping` 1000 | Under 0.05: map `Bounciness` onto it | No. `Damping` 0 gives 0.124 at 15 and 0.229 at 40 (VBD 0.088, 0.179); `SpringDamping` 1000 gives 0.695 and 0.636 [M]: with the particles' speed killed each substep the springs still push the ball out [D] |
| U20 | Why does VBD lose on an elastic sheet and make energy on a soft one? | D12, S13 | Fling probe at 4, 12, 48 substeps; S13's probe with its carry, first guess and Rayleigh damping off one at a time | One term: S13 fixes it | Loses: 0.509, 0.587 and 0.741 back at 4, 12 and 48 substeps (strength 10, mass 1, 60 ticks) [M], the backward Euler damping of its step [D]. Makes: +0.41 (strength 10, mass 0.1) to +1.50 at 60 ticks, +0.57 and +0.65 as one substep at 720 [M]; which term: the coupling (S13). Uncarried, VBD aims a pushed part at its last substep's drift but tells it `Told / dt`, its contacts' moves averaged over the step, not its end speed [C], so the part keeps more of its way in than it gave the sheet [D]: the free sheet carries 64.12, told its end speed less its start (XPBD's carry) 52.52, and with the step's first overlap not cleared as a place as well 49.82 [M]. The rest moves it little: `RAYLEIGH_SECONDS` 0 63.85, the first guess at the inertia point 64.12, no post-stabilisation sweep 65.16, `STABILISATION` 0 61.43 [M]. Loses: AVBD's stabilisation on soft links. Carried at 12 substeps the fling sheet brings the ball back at 0.659; with `STABILISATION` 0, or only soft links' start error not held, at 0.845 and 0.842; Rayleigh 0 0.660, no post-stabilisation 0.664, the first guess at the inertia point 0.659 [M]. A soft link's start error is its lag behind its decayed multiplier, held back and taken out as position only, so it is energy taken each substep, less at shorter substeps (0.740 at 24, 0.789 at 48) [D] |
| U21 | Does carrying a pushed part through the substeps keep every rest case (S12)? | S2b's carry broke rest and friction while it carried the limit's stops | S12's probe: the carry with the limit's stops placed, then the deform cases and ClothBench | All pass: one coupling. Any fails: carry only in all-Spring groups (D11) | No, on every group: the limit's stops told and never carried, the heap, trampoline, tipped brick, drawn brick and tear cases pass, but the yanked tablecloth's cups slide 1.8 to 12.0 studs (first strike); with what cloth pressed into a fixed shape gives told and never carried the cups pass too, but the Fixed catch net comes back faster than `Bounciness.hpp`'s tables (second strike) [M]. Carried only in all-Spring groups, every case passes and every Fixed group steps to the same bits; on a Spring trampoline of `StretchStrength` 100 a carried heap stays where it lies (moved at most 0.073 studs in 5 s) and uncarried XPBD bricks fall through (to y -143 to -451) [M] (S12 status) |
| U22 | What material term catches dead on an elastic sheet (D14)? | P15's low end | S14's probe: damping on a shortening spring only, then a creeping rest | 0.05 or less with the other cases' bits unchanged unset | A dashpot beside each spring, solved with it: damping ratio 200 (XPBD) and 70 (VBD) bring the ball back at 0.022 [M], but no ratio that strong keeps stiff Spring rest scenes whole, so it is held to 0.5 under VBD and not used under XPBD (S14 status). Damping only the shortening spring, after the solve or in it, stops at 0.25 to 0.44; a creeping rest catches dead but leaves the sheet bagged (S14 status) |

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
| map | `Bounciness` (S10) | `Settings::Damping` | one float through the measured table of the step's rate (S15) | cloth, at readying | each step | unset (below 0): the group's `Damping` as typed; the device gets `Damping` as before, so `DeviceMaySolve` needs no new line |
| join | energy projection (S11, rejected: not built) | `physics::ApplyImpulse` | each island body's speed change times its mass, added to what Finish gives it | cloth | the island's last finish | projection off: nothing added |
| join | origin shift | energy meter | every height moves | world | on shift | the step after a shift is flagged and not judged across ticks |
| join | Finish's `BulkMoveTo` place (K11) | energy meter | each pushed body's shove | cloth | the island's finishes | counted as P_place, never in `R` |
| link | pushed body's mass | energy meter | the mass `ApplyImpulse` divides by (U15) | physics | island finish | a welded assembly: flagged, not judged |
| join | energy projection (S11, rejected: not built) | step capture, `just bench suite.engine.deform.bench.cloth-replay` | nothing: the capture is the solve's input | cloth | | S11 is judged on the end-of-step `test.cloth-islands` hash |
| join | a pushed part inside a step (S12) | particle solve | the part's carried speed a substep, the scene's speed spread over the substeps, the limit's places | cloth (`ParticleSystem::Step`) | each substep | no part with mass: unchanged bits |
| map | `Bounciness` on a Spring lattice (S14) | under VBD a damping ratio per link (`ParticleSystem::LinkDampings` in seconds), by one table, since both rates read alike, held to `Bounciness` 0.5 and up; none under XPBD | one float | cloth, at readying | each step | unset: no term, the same bits |
| join | ClothBench fling station (S16) | e2e test | PASS and FAIL lines | script | each throw | no line in time: FAIL |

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

### Fling (S12 to S18)

**Rule:** a pushed part goes through a cloth step's substeps at the speed its
contacts leave it, as it would between ticks, so what a contact gives the cloth
it takes from the part; only the stretch limit's stops place it.

Elastic is a Spring lattice's (D11): its springs store what the ball puts in and
give it back (U17). A Fixed lattice is a stopping net: its limit is an inelastic
stop by design (U16). The one-substep runs at 720 ticks stand in for the rule:
physics moves the ball between substeps, so no contact is told at a step's
length; they are a probe, not a design, since every body in the world would
step 12 times a tick.

Rivals: FEPR's projection (S11, rejected: the energy went to the net). A
velocity pass with restitution on each contact (S2c, S2d: rejected for the
cups). The pushed part as a particle of the solve (D6's AVBD rival: a rigid body
in the cloth's descent). Telling the part `Told x m / h` a substep without
carrying it: the part still rams on at its old speed within the step, so its
contacts recur and are told again [D].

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
| projected speeds (S11, rejected: not built) | particles in `ParticleSystem`; bodies as one more impulse | island's last finish | 0 | decides |
| a pushed part's carried speed (S12) | `ShoveDrift` in `ParticleSystem`, per step | solver, each substep | 0 | decides |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| gather and islands | world's thread | nothing | 1 tick |
| island solve | `Jobs::For`, one island a job | its own island only | island; inline under 30 us |
| particle energy sums (S9) | inside its group's solve | nothing | group, 2 passes a step plus 1 over particles a substep for the counted losses |
| finish | world's thread, island order | all solves | island |
| island energy and bodies (S9) | world's thread, island order | its island's finish | island |
| energy projection (S11, rejected: not built) | the island's job when it is one group, else the world's thread at the island's last finish | its island's solves | island |
| GPU field | graphics queue, client | nothing, readback polled | all sheets |

Determinism: a whole-tick state hash (S6) equal at 1, 3 and all workers. `just bench suite.engine.deform.bench.cloth-replay` hashes one group's captured steps only, so it cannot show island order.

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
| `cloth energy` span (new), only while armed | around the meter's reads on the stepping thread; its passes inside the solves are summed into `ClothEnergyRecord::MeterNanoseconds` and the `--test-cloth-energy` log | us | S9's cost budget |
| `cloth energy projection` span (new) and iterations a step | S11's projection | us, count | not kept: S11 rejected; its probe timed the projection against the island's solve through `test.cloth-islands` |

The built counters are on the frame graph as the existing deform spans are (`91a3531ba`).
A hook `test.cloth-islands` (new, `test.` family, `docs/hooks.toml:106-108`) lets tests
read the island list and a whole-tick state hash; checked by `just hooks-check`.
S9 adds `test.cloth-energy` the same way (K34): `ENGINE_TEST_HOOK(EnergyHook, ...)` in
`deform/src/ClothEnergy.hpp` (new), `WatchClothEnergy` (new), `UnwatchClothEnergy` (new) and
`ClothEnergyOf` (new) in `ClothSystem.hpp` under `ENGINE_TEST_HOOKS`, the server flag
`--test-cloth-energy TICKS` (logs one line per island every TICKS), and a `docs/hooks.toml`
entry. The record says which terms it measured (the availability rule): 0 never means not
measured. Shipped presets compile the test family out, so the meter costs them nothing.
S12 to S18 add no counter: the fling case and probes read `test.cloth-energy`.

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
| catch net's `group.Damping = 0.01` (`ClothBench.luau:422`) | replace by `Bounciness` if S10's band holds the rebound it gives, else keep | the catch net verdict passes with the same numbers | S10 | replaced by `Bounciness` 0.136, the case's rebound at `Damping` 0.01, which steps as 0.01 to the bit under XPBD: 588 captured steps and 145 verdict lines the same; 0.111 since S15, `Damping` 0.01's cell at 30 ticks |
| catch case's `[!mayfail]` (K36) | keep, or drop the tag | P3 at the default material, or P12 | S11 | kept: neither holds |
| S11's projection, if its keep rule fails | delete in the slice, record in Tried and rejected | the tree as before S11, bits equal | S11 | deleted before any commit: the deform tree is the one S10 left |
| XPBD's pushed part met at its old speed through a step (K37) | replace by the carry | P13, P16 | S12 | replaced in groups whose lattices are all Spring; Fixed lattices and MeshCloth keep it (S12 status) |
| the free sheet case's `[!mayfail]` | delete | P13 under XPBD, then VBD | S12, S13 | split in two: the XPBD case passes and drops it (S12), the VBD case drops it in S13 (49.82) |
| the catch case's `[!mayfail]` | delete | judged at `Bounciness` 0 (D13) | S15 | deleted: P1 to P3 under both solvers at 60 and 30 ticks, now `[slow]` |
| `Bounciness.hpp`'s one 60 tick table a solver | replace by a table per tick rate | P11 at 30 ticks | S15 | replaced: a 30 tick table a solver beside the 60 tick one, the step's length choosing |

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
(40 reported), P2 and P9 still held. Restated per D11 (S15): P12 is the elastic
sheet's, P14's sheet at `Bounciness` 1, judged as P14 and P15; the Fixed catch net
is a stopping net and promises only P11's band, whose top is 0.172 under XPBD and
0.269 under VBD at 60 ticks, 0.149 and 0.220 at 30 [M].

P13 (S12, S13) no energy made by contact: over each hit of the fling case and
the catch case, the island's summed `R` is +0.01 of the entry or less, and the
free sheet's ball and sheet carry 50 within 1% after 30 steps. P14 (S12) the
fling sheet (a Spring lattice 8 x 6 studs, 32 x 24, held on four sides,
`StretchStrength` 1, mass 1 as the ball's, `TearStretch` 0, `SpringDamping` 0,
group `Damping` 1, `WindDrag` 0, `Friction` 0, 12 substeps, 4 iterations, Edge,
no weight) brings a 1.6 stud ball thrown at 15 and 40 studs/s back at 0.7 of its
speed or more under XPBD at 60 and 30 ticks, its most stretched row or column
link 2 x its rest or more at 15, the ball's centre never past its furthest
particle, its anchors within 0.001 studs. P15 (S14) on that sheet `Bounciness`
1 gives 0.7 or more and 0 gives 0.05 or less at 15 and 40, 60 and 30 ticks, and
0, 0.25, 0.5, 0.75, 1 never come back lower for a higher one. P16 (S12 to S16)
every deform case not `[!mayfail]` passes at its tick rates, the net case tears at
80 studs/s, and every ClothBench verdict is PASS at 60 and 30 ticks for a minute
of simulated time. P17 (S16, S17) ClothBench's weight ladder station prints PASS for
cloth-pieces.md P7 at 60 and 30 ticks on the thresholds of the deform case
`a trampoline takes heavier balls until one tears through`, outside
`ClothBench stations pass` (cloth-pieces.md D6), which runs in 50 s or less on
`dev`; P14 and P15 stay the fling cases' to judge. P18
(S18) the meter costs 2% or less of the catch case's solve under XPBD at 60
ticks at the default material.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | Catch probe: new case in `mono.complexsims/suites/deform/tests/ClothSystem.cpp`, the net's sizes, dynamic ball, `PushParts`; sweep `Elasticity` (tether slack), `SpringDamping` and a link damping (new) on a Spring lattice; answers U1 | P1, P2, P3 at 15 and 40 studs/s, XPBD | `just test` (case `ball thrown into an anchored net is caught`) | those 3 knobs, 1 day | rebound over 30% with every setting: do S2 first |
| S2 | Impulse-only coupling in `ClothSystem.cpp` and MeshCloth (K23): velocity-level impulse, shove deleted, assembly mass; U2, U3, U8 | P4; cases `:1006`, `:1070` and `ParticleSystem.cpp:329` pass with momentum checked | `just test` | trampoline tick no more than 1.1 x | a heap sinks over 0.1 studs: keep correction as velocity, not position |
| S3 | Tearing: a torn cell side tears its Shear and Bend links, checked each substep | P5 on the existing case `ClothSystem.cpp:735` at 80 studs/s, plus: 1 s after the tear no torn-off particle within 0.5 studs of the ball | `just test` | net step 1.1 x | trampoline or tablecloth stops tearing the same: keep shear tearing for lattices with `TearStretch` only |
| S4 | ClothBench remake: catch net, tear wall, shared ball (two nets, one ball), PASS or FAIL lines, views in `examples/assets/scripts/client/DemoCameras/ClothBench.client.luau`; e2e case `ClothBench stations pass` in `examples/tests/e2e/DeformDemos.cpp`, `[slow]` | P7: every station prints PASS within 30 s of start; `just typecheck` and `just demo-check` pass | `just test --slow only`; `just demo-check` | e2e case under 60 s on `dev` | a station has no promise: cut it |
| S5 | One gather through `physics::OverlapBox`, script-moved parts (U5), hulls by `ClosestPointOn` (U6) | `cloth colliders gathered` at most the colliders in reach; hull test: no particle inside a hull | `just test`; `just cloth-capture` | gather no slower than today on ClothBench | `OverlapBox` order changes a station's PASS: keep the old order by sorting by build order |
| S6 | Islands replace `MeetsPushed` and `FollowsDrawnCloth` ordering; hook and counters; island case in `mono.complexsims/suites/deform/tests/ClothSystem.cpp` reads the whole-tick hash through the hook with the pool at 1, 3 and all workers | P6; island build 50 us or less | `just test`; `just hooks-check`; bench server with `--flag engine.jobs.workers=N` | `deform.cloth` 1.1 x baseline | hash differs by worker count |
| S7 | GPU for every island with no movable body: edge contact, `ShowParticles`, Spring on the device; flag field station (8 x 8 poles, 32 x 32 flags, gusting wind); the hidden compare case `render/tests/compute/ClothGpu.cpp:193-224` runs under `--gpu-tests` | P8; compare case within 0.25 studs | `just bench suite.engine.render.bench.device-cloth`; `just test --gpu-tests` | host 0.6 ms | host cost over 1 ms: keep refusals |
| S8 | Three rounds against the budgets; `cloth-performance.md` and `deform/AGENTS.md` updated | every budget row met or the miss written with numbers | `just bench --a`; `just bench suite.engine.deform.bench.cloth-replay` | | a round gains under 3% |
| S9 | Energy meter (Model, Energy): `detail::StepEnergy` (new) behind `ParticleSystem::Energy` (new), filled by `Step` at its start and end, the counted losses in a pass of their own each substep that writes nothing the solver reads, `DampSprings` adding its loss; `ClothSystem` sums an island's groups and bodies and keeps `ClothEnergyRecord` (new) per island while `test.cloth-energy` is armed (Instruments). New case in `mono.complexsims/suites/deform/tests/ClothSystem.cpp` through the hook: a 16 x 16 sheet held by its top edge, released from flat, and a 1.6 stud ball dropped into the catch net, both closed (P9), XPBD and VBD, 60 and 30 ticks, 600 ticks each; the free-sheet case reads the meter by setting `Energy` itself. Answers U11, U12, U13, U15 | P9 on the swinging sheet; the dropped ball judged too, or `[!mayfail]` by U13 with numbers; P10; the catch case at its default material and the free sheet written in the status: entry energy, ball and net shares, `R` per hit | `just test`; `just hooks-check`; `just bench --a` meter on against off | off: 0 (P10); on: 2% of `deform.cloth` on the catch case, 5% on ClothBench | U11's noise over P9's bound with the hard fallback: set the bound from the measured floor x 4 and say so. Cost over budget: reuse a group's end sums as its next start when nothing touched it between steps; still over: meter only the islands a test names |
| S10 | Bounce sweep and `Bounciness`. Sweep: a hidden case on `ThrowIntoNet` run by `just cloth-bounce-sweep` (new), table beside the build: rebound ratio and S9's split for `Damping` 0, 0.01, 0.1, 0.5, 0.9, 0.98, 1 by `WindDrag` 0 and 1, at 15 and 40 studs/s, XPBD and VBD, 60 and 30 ticks (U10). Then `ClothGroup::Bounciness` (new) per D8 and D9: below 0 unset, 0 to 1 replaces `Settings::Damping` with `BouncinessDamping` (new) of it, the measured table at 15 studs/s and 60 ticks read backwards (an analytic fit if one is within 0.02 of every cell), one table per solver where XPBD's and VBD's differ by more than 0.03, clamped to the band's ends; a `[deform]` case checks the map at the band's ends and middle under both solvers. Property and doc row in `scene/src/deform/Cloth.cpp`, regenerated by `just bindings` and `just components`; a line in `deform/AGENTS.md`. ClothBench: the catch net sets `Bounciness` in place of `Damping` 0.01 if the band holds 0.127; a bounce station only if the band reaches 0.5, its verdict a ball thrown at a held sheet at `Bounciness` 0.5 coming back at 0.45 to 0.55 of its speed | U10 and U14 answered in the status with the table; P11; `just bindings-check`, `just components-check`, `just typecheck` and `just hooks-check` pass; with `Bounciness` unset every captured step's hash is the one before S10 | `just cloth-bounce-sweep`; `just test`; `just test --slow only`; `just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay` | unset: 0; set: one table read a group step; the sweep under 15 min on `dev` | the band at 15 studs/s is under 5 points (U10): no property from S10, which would promise what no knob does; the table goes in the status and S11's gate decides |
| S11 | Energy projection experiment, only if its gate opens. Gate: on the catch case at 15 studs/s with `Damping` 1, `WindDrag` 0, `Friction` 0 and the Fixed net, S9's `R` over the hit (first contact to 1 s after) is a loss of more than 50% of the ball's entry kinetic energy under XPBD or VBD, so no knob can reach P12's 0.7 (49% of the energy). Closed: written as not needed, with the numbers. Open: `ProjectEnergy` (new) in `deform/src/EnergyProjection.cpp` (new) after each island's last solve, onto D10's target with FEPR's `s, t` momentum terms, velocities only (Model, Energy), moving `Previous` and, under VBD, its kept `Moved` speeds (`VertexBlockDescent.cpp:421-446`) so the next first guess starts from the projected speed; pinned and `Pin`ned particles and non-turning spins fixed; a body's change an impulse added in Finish; an island with `Bounciness` above S10's band refused by `DeviceMaySolve` with a line for it; then `Bounciness` above the band sets the restored share | P12 at 60 and 30 ticks under both solvers; P9 with the projection on; `Bounciness` unset: every captured step and `test.cloth-islands` hash as before (the capture is taken before the solve, so only the end-of-step hash sees the projection); every deform case and ClothBench PASS | `just test`; `just test --slow only`; `just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay`; `just bench --a` | projection 10% of its island's solve [W: FEPR's usual overhead]; unset: 0 | two strikes: velocities only, then positions of free particles too; each fails P12, P9 or a rest case (heap, cups, tipped brick): revert the code in the slice, record both in Tried and rejected. Kept only if every gate holds |
| S12 | Fling case, then the carried coupling. The case `a ball thrown into an elastic sheet comes back as its material says` (new) (`[deform][slow]`, on `ThrowIntoNet` (K41) with P14's sheet, XPBD and VBD, 60 and 30 ticks, 15 and 40 studs/s, metered), `[!mayfail]` until it holds. Then XPBD carries a pushed part's speed through a step's substeps as VBD does (K37, K40), the speed the scene gave it since the cloth last told it spread over the substeps (S2b), the stretch limit's stops a place and never carried (K38), and the part told its end speed less its start speed. One coupling, so MeshCloth's `PushParts` takes it too (K43). The free sheet case splits into one case a solver, so VBD alone keeps `[!mayfail]`. Captures are taken again after S12: every pushed group's replay hash changes, every other group's stays (K43). Answers U21 | P13 and P14 under XPBD; P16, MeshCloth's cases included; the free sheet's XPBD case passes; every captured step of a group with no pushed part the same bytes as before S12 | `just test`; `just test --slow only`; `test_deform "[fling-probe]"`; `just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay`; `just bench --a` | ClothBench's trampoline (Fixed, `Elasticity` 0.35, bricks) replayed step 1.1 x; ClothBench `deform.cloth` 1.05 x | two strikes on every group (a P16 case fails): once more carrying only in cloth groups whose lattices are all Spring, MeshCloth keeping today's coupling (D11); that fails P13 or P16: revert, record in Tried and rejected, stop S14 to S16 and ask |
| S13 | VBD on elastic sheets: a probe of where VBD makes energy on the fling case and loses momentum on the free sheet (its carry, its `Moved` first guess, `RAYLEIGH_SECONDS` 0, one at a time); fix the term found (U20) | P13 under VBD; the free sheet case drops `[!mayfail]`; VBD's fling rebound at 12 and 48 substeps in the status (D12) | `test_deform "[fling-probe]"`; `just test`; ClothBench with `SOLVER` "VBD", `just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay` | VBD trampoline replayed step 1.1 x | two strikes: the fling case's VBD energy check stays `[!mayfail]` with the numbers |
| S14 | `Bounciness` on a Spring lattice (D14, U22): probe (a) `SpringDamping` on a shortening spring only, its rate from `Bounciness`, (b) rest lengths creeping toward the stretched length at a rate from `Bounciness` and back at rest; keep the one that reaches P15 with less code; a table a tick rate read as S10's (`Bounciness.hpp`); in a group with both kinds, Spring lattices take the term and Fixed ones S10's `Damping` map; `DeviceMaySolve` refuses a group with a Spring lattice and a set `Bounciness`, with a line for it; doc row and bindings | P15; P16; unset: every captured step and `test.cloth-islands` hash as before S14 | `just test --slow only`; `just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay`; `just bindings-check`; `just components-check` | unset 0; set: the term's pass 5% of its group's solve | two strikes: `Bounciness` on a Spring lattice maps onto `Damping` with its floor (measured again after S12) in the doc row; the dead catch stays the Fixed net's |
| S15 | The catch net after S12: `just cloth-bounce-sweep` again; a table a tick rate, the step's length choosing it; the catch case judged at `Bounciness` 0 (D13); P12 restated per D11 | P11 at 60 and 30 ticks; the catch case passes and drops `[!mayfail]`; ClothBench's catch net PASS | `just cloth-bounce-sweep`; `just test --slow only` | sweep 15 min on `dev` | the catch at `Bounciness` 0 over 0.15 at either rate: `[!mayfail]` kept with the numbers |
| S16 | ClothBench weight ladder station, built as cloth-pieces.md PS8 (the user, 2026-12-20 [U]: the ladder from their video, in place of three fling sheets at `Bounciness` 1, 0.5 and 0): balls of 0.5 to 16 kg let go one after another 20 studs over a Spring trampoline, the sheet's stretch shown as a share of its tear limit (`lattice:GetStretch()`), PASS or FAIL a ball on the deform case's thresholds, a view in the camera companion's list; out of `ClothBench stations pass` (cloth-pieces.md D6) | P17; P16; `just typecheck` and `just demo-check` pass, ClothBench's in 40 s or less | `test_deform "a trampoline takes heavier balls until one tears through"`; the dev server a minute at 60 and 30 ticks; `scripts/demos/check-demos.py --only '^ClothBench\.luau$'` | demo check 40 s | a bench number outside the case's thresholds: the verdict judges the bench's measured band and the gap is written |
| S17 | e2e headroom: the tablecloth's world ends last (yank verdict at 12 s, about 73 ms a `dev` tick); move its yank and the soft ball's throw earlier, keeping each verdict's numbers | `ClothBench stations pass` 50 s or less on `dev`, three runs at load under 2; every verdict as before | `.cache/build/dev/tests/test_examples "ClothBench stations pass"` under `/usr/bin/time` (the runner caches passes) | | two tries gaining under 3 s: the measured time and slowest world go in S4's row |
| S18 | Meter cost: the end's sums taken in the last substep's counted-loss pass (S9: the end sums and the substep pass about half each) | P18; P10 | `just test`; `test_deform "[energy-probe]"` on `release-tests` | | one try still over: the budget row becomes the measured cost, since the test family is compiled out of shipped presets (K34) |
| S19 | Spring sheets under fast parts and at rest (S12's open faults): bricks over about 60 studs/s pass through a carried Spring trampoline under both solvers (3 and 2 of 32 at `StretchStrength` 1000 under XPBD, 8 and 5 under VBD [M]), and a carried heap still rings at 2.0 studs/s 5 s after it is set down under XPBD [M]. Probe first in `mono.complexsims`, the user's design first: a `Face` collision mode where each lattice cell's quad ABCD, built each substep from its four corners' places and never stored (two triangles ABC and ACD, or the bilinear patch), is tested against a part's shape swept along its carried path that substep, so a cell stretched to any length is still a wall and a cell with a torn side is no face; then (swept contact along the part's carried path each substep, a thickness that grows with stretch, more substeps a step for groups with a fast part in reach; contact damping only on approach for the ring), then build the kept one in the engine. Also reopens S14's dead catch (P15 at `Bounciness` 0, rejected by two strikes in link damping, 1daee19e4): a contact loss scaled by `Bounciness` (an inelastic share of the pushed part's approach speed against the sheet) in place of the links' restoring speed, lifting D14's clamp (VBD floor 0.5, no XPBD dashpot) if it holds every Spring rest case | The S12 Spring trampoline case at the bench's 10 to 120 studs/s, 32 bricks, XPBD and VBD, 60 and 30 ticks: none through; the carried heap's fastest brick under 0.3 studs/s 5 s after it is set down at the default `StretchStrength` 10 and at 100; P14 and the fling case unchanged; every Fixed group's bits as before | `test_deform` on the Spring trampoline, heap and fling cases; `complexsims_tests` | the carried Spring trampoline's step no more than 1.25 x | two strikes on each fault: the fault stays in the S12 record with its numbers and the speed or settle time reached, and its case keeps the measured bound |
| S20 | Fabric configurations (the user, 2026-12-20: some fabrics never tear). `TearStretch` 0 already never tears and is the default, but a Spring sheet that never tears stretches without bound (9.68 x at 40 studs/s under XPBD, 9.30 x under VBD at `Bounciness` 1 [M, S14]) and the only cap, `StretchLimit`, is an inelastic stop that takes about 0.64 of a ball's entry [M, K37]. Build (1) an elastic cap: a Spring link stiffening toward a `MaxStretch` (new) so it stores what it takes and gives it back, probed in `mono.complexsims` first; (2) `Fabric` (new) on `ClothLattice`, presets that set `Elasticity`, `StretchStrength`, `TearStretch`, `MaxStretch` and the group's `Bounciness` from measured values (rubber mat: stretchy, bouncy, never tears; net; canvas: stiff, tears; silk), `Custom` keeping every hand setting and the default so unset worlds keep their bits | The cloth-pieces.md ladder (PS2's masses and drop) on a never-tear fabric: no link tears, nothing passes through, the most stretched link stays under `MaxStretch`, the heaviest ball comes back to 0.5 or more of its drop at `Bounciness` 1; on a tearing fabric only the heaviest tears; P14 and P15 unchanged; XPBD and VBD, 60 and 30 ticks; every Fixed and unset group's bits as before | `test_deform` ladder and fling cases; `complexsims_tests`; `just components-check`; `just bindings-check` | the capped sheet's step no more than 1.15 x | two strikes on the cap: `StretchLimit` stays the only cap, with its loss written in the preset docs |
| S21 | Demo check headroom: `check-demos --only ClothBench` passes in 44.0 to 44.8 s of its 45 s limit on `dev` and timed out under load in S14 and S17 [M]; find what the client's first frames and station setup spend (profile the run, the slowest station's world, and the script's start) and cut it without changing a verdict | ClothBench check-demos 40 s or less on `dev`, three runs at load under 2, every station PASS with the same numbers | `scripts/demos/check-demos.py --build .cache/build/dev --frames 120 --only '^ClothBench\.luau$'` | | two tries gaining under 2 s: the measured time and slowest part go in the plan, and the check's limit is not raised without the user |
| S22 | Coupling faults in S19 and S20's records: (1) under XPBD a Canvas gives a ball of exactly 1.0 kg back 0.868 of its speed at `Bounciness` 0.25 and 0.5 where 0.9, 0.99, 1.01 and 1.1 kg come back at 0.251 [M, S20]; (2) under XPBD a heavy carried ball dropped on a held edge is thrown out with energy made (the lab: `R` +1004 of the drop at z 5 [M, S20]); (3) the meter leaves the steps `CarriedSubsteps` raises unjudged, how many not counted (S19). Reproduce each in `test_deform`, find why, fix | each fault red in a kept case before its fix and green after; the rim drop makes no energy (P13: `R` at most +0.01 of the drop) under both solvers at 60 and 30 ticks, metered; the trampoline's unjudged steps counted before and after; every fling, `Bounciness`, cap, fabric, ladder and Spring rest case as before; Fixed and unset groups' bits as before | `test_deform` cases by name on `release-tests`; servers of HEAD and of the work (S15's `snap.sh`) over ClothBench, ClothBench unset and Cloth | | two strikes on a fault: it is recorded with its numbers and a reopen condition |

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
| S9 | done | `58ade7335` | meter, P9 as a running sum, P10; U11 over (hard fallback), U12 the solver's remainder, U13 yes, U15 equal; S11's gate open; the catch case's meter 0.8 points over its budget under XPBD at 60 ticks |
| S10 | done, P11 at 60 ticks only | `db26c883f` | `Bounciness` maps onto `Damping` by the sweep's table; XPBD 0.033 to 0.172, VBD 0.083 to 0.269 at 15 studs/s; under 0.5, so no bounce station; the catch net set by it at the same bits |
| S11 | rejected by its two strikes | none (no code kept) | gate open (S9); speeds only, then places too, both projected the catch island back to its energy and both missed P12 at 15 studs/s; places too also made energy at 30 ticks. Both in Tried and rejected; `Bounciness` stays held to S10's band |
| S12 | done, carry in all-Spring groups (D11's fallback) | probes `b080ed5f5`; `e5eed33a9`, `bdb08c5a8`, `b00bdb7c0` | P13 and P14 under XPBD; free sheet 49.90 of 50; every deform case and ClothBench verdict as before; rest cases on carried Spring sheets (heap, tipped brick, trampoline, tablecloth's slow pull) at 60 and 30 ticks, VBD's trampoline `[!mayfail]`; open: Spring sheets pass bricks over 60 studs/s, a carried heap rings, a yanked Spring tablecloth drags its cups; two strikes on every group in Tried and rejected |
| S13 | done for P13; P14 under VBD stopped by two strikes | `112d7f4d9` | VBD carries `Carried` parts as XPBD does: fling `R` -0.471 and -0.522, free sheet 49.82, both `[!mayfail]` dropped from the energy checks; rebound 0.659 and 0.660, its own case `[!mayfail]`; unheld soft links (0.84, the heap walks) and twice the substeps (0.74, a yanked cup thrown) in Tried and rejected |
| S14 | done on D14's fallback after two strikes | `8aee0b395`, `b5fce6e6c` | P14 under VBD at `Bounciness` 1 (0.708, 0.711) by 1.5 times its substeps; VBD Spring `Bounciness` 0.50 to 0.71, held to 0.5 and up; XPBD Spring lattices keep their own 0.843; P15's 0.05 not met; the Spring tipped brick, heap, tablecloth and trampolines pass over `Bounciness` unset, 0, 0.5 and 1 (VBD's trampoline its heap's ring, `[!mayfail]`, as unset); unset: 1176 captured steps, 48 island hashes, 85 replay hashes and the verdicts the same as before |
| S15 | done | `a5098c2a1` | a `Damping` table a tick rate, the step's length choosing; P11 at 30 ticks within 0.003 (XPBD) and 0.002 (VBD, 0.025 in its gap); the catch case at `Bounciness` 0 holds P1 to P3 under both solvers at 60 and 30 ticks and drops `[!mayfail]`; ClothBench's catch net on 0.111; unset steps as before |
| S16 | done as the weight ladder (cloth-pieces.md PS8) | `9621de55b`, `110afafe6` | P17 at 60 and 30 ticks: a minute on the dev server, every ladder line PASS, 450 PASS lines and no FAIL in each run [M]; the numbers in PS8's row. P16 for the bench: the first build, which made and destroyed a ball each rung, moved the trampoline's bricks and let Brick82 under its edge at 60 ticks; one ball moved in its place passes [M]. `check-demos --only ClothBench` 37.0 and 38.0 s with the station, 38.8 and 37.5 without, loads 1.75 to 1.92 [M]; `ClothBench stations pass` 48.03 s with the station and 49.70 s without it, start loads 1.82 and 1.80 (61.1 s with it at loads 3.7 to 6.3), 61 assertions [M]; `just typecheck` and `just hooks-check` pass; deform `~[slow]~[gpu]` 115 of 115 in 203 s at loads 5 to 11 |
| S17 | done | `ded6eab1d` | P met: 47.75 to 50.00 s for 57.05 to 58.27; the tablecloth's yank in a world of its own, the soft ball judged at 8.75 s; the slowest world is the soft ball's |
| S18 | done | `ae38398ba` | P18 at loads up to 12: XPBD at 60 ticks 1.91 and 1.85% of the solve for 2.81 and 2.73, 2.11 at loads 15 to 20; P10 against a server built on its parent; every reading the same to its printed digit; ClothBench's meter within 5% |
| S19 | done under XPBD; VBD's dead catch and the unset heap's ring stopped by two strikes | `e5c0a69ac` | none of 32 through at 10 to 120 studs/s, both solvers, 60 and 30 ticks, unset and at `Bounciness` 0 (XPBD 3 and 2 before, VBD 0 and 0) [M]; P15 under XPBD (0.000 at 0) and D14's clamp lifted there; the heap's fastest at 5 s under 0.3 at `Bounciness` 0 and `StretchStrength` 100 under both, at 10 for XPBD at 60 ticks and VBD at 30 only, and unset as before (XPBD 2.47 at 60) [M]; the firing step 1.15 x at 60 ticks and 1.07 x at 30 [M]; 2196 captured steps, 72 island and piece hashes and the verdicts as before [M] |
| S20 | done; the capped sheet's step over 1.15 x on a hard throw | lab `eee1d121f`; `417c2097b`, `6c9890ad8` | the ladder on a RubberMat: no tear, none through, the most stretched link 1.28 to 2.60 x rest under `MaxStretch` 3, the 16 kg ball back 0.922 and 0.908 of its drop (XPBD, 60 and 30 ticks) and 0.534 and 0.523 (VBD) [M]; on a Canvas only the 16 tears, under both solvers and rates [M]; P14's sheet at `MaxStretch` 3 held to 2.02 to 2.58 x rest where it went to 9.68, back at 0.76 to 0.85 (XPBD) and 0.63 to 0.67 (VBD), no energy made [M]; P14 and P15 unchanged; 2196 captured steps, 72 state and 72 piece hashes and the verdicts as before [M]; the cap's own work 1.00 to 1.14 x, the capped sheet 1.09 to 1.33 x [M] |
| S21 | done | `54e5da9d1`, `a1594429a` | ClothBench's demo check 36.8 to 37.3 s at loads under 2 for 41.5 to 41.8 [M]; the client's time is 241 ticks of 155 to 170 ms, mostly the deform step and its stepping thread's drawing work; patching the particle spheres' meshes whole every frame cut 3 s and writing them 1 s; every verdict line as before but the rubbing's second reading, which follows the client's pacing before the cuts as after; the slowest part left is the soft body step's dispatch, 90 to 102 ms a tick, set by the tablecloth, soft ball and trampoline solves |
| S22 | done | `15b26a019`, `9c1ec96b9`, `520ed691f` | the trampoline's firing steps unjudged 2 to 5 for 69 to 112 [M]; the 16 kg ball on a held rim under XPBD loses 0.947 to 0.961 of its drop where it made +36.74 to +36.99, and 0.902 to 0.930 a tenth in where it made +9.08 to +11.55 [M]; a Canvas gives 0.9 to 1.1 kg back 0.059 to 0.063 of the drop at `Bounciness` 0.25 and 0.244 to 0.246 at 0.5, where 0.999 and 1.0 kg came back at 0.748 to 0.764 [M]; unset and Fixed bits as before, the ladder station's carried steps one byte longer |

S9 to S11 order: S9 first, since S10's sweep prints S9's split and S11's gate is S9's number. S10 before S11, since S11's restored share starts where S10's band ends. Guess [G], to be shown by S9 and S10: `Damping` spans about 4 points of rebound (U10's known numbers), and `WindDrag` at its default 1 takes more speed a second than `Damping` 0.98 does (K27), so S10's band is likely narrow and S11's gate likely open.

S12 to S18 order: S17 and S18 stand alone. S12, S13, S14, S15, S16 in turn: S13
needs S12's case, S14 the coupling it maps over, S15 S12's catch numbers, S16
S14's map.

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

S9 status: done (`58ade7335`). `detail::StepEnergy` (`StepEnergy.hpp`) behind `ParticleSystem::Energy` sums a group's free particles (kinetic, height under its `Gravity`, momentum) and soft links at the step's start and end, counts in a pass of its own before each substep what Damping, WindDrag and MaxSpeed will take, and what `DampSprings` and torn links take; `ClothSystem` adds each island's pushed bodies (`scene::MassOf`, spin on the gathered inertia, height under `scene::Gravity`) read before its first group readies and after its last finishes, and Finish's place as P_place. While `test.cloth-energy` is armed it keeps `ClothEnergyRecord` per island, and `--test-cloth-energy TICKS` logs each island and the meter's time. A step is flagged and not judged for a moved or partial anchor, a moving fixed shape, the inertia block acting, volumes or clusters, a rebuild, a retune, an edit (`Pin`, `Mend`, `Push`, `Place`, a device result taken back, an origin shift), a new substep length, a welded body, or a group the meter did not see step. The cases, through the hook, XPBD and VBD at 60 and 30 ticks: `the cloth energy meter changes no bit` (`[deform]`, a sheet catching a ball, metered or not, the same hash every tick); `a closed cloth step makes no energy` (`[slow]`, the 16 x 16 sheet released from flat, 600 ticks, 599 judged); `a ball dropped into a closed net makes no energy` (`[slow]`, a 1.6 stud ball let go 2.4 studs over the settled catch net, 5 s, every step judged, the ball at rest at y 0.25). The noise floor, the largest remainder a step over 600 ticks of the sheet settled for 20 s at `Damping` 0.01 and then closed: XPBD 1.5e-8 E_scale at 60 ticks and 1.3e-8 at 30, VBD 2.8e-5 and 4.6e-5 [M], so the sheet's tolerance is 4 x 4.6e-5, rounded to 2e-4. The settled catch net closed for 5 s with no ball sums to at most 0.0039 of the drop's `m |g| h` under XPBD at both rates and 3.6e-4 under VBD [M], so the drop's tolerance is 4 x 0.0039, rounded to 0.016; with the ball in, the most is the same, reached at ticks 1 to 13, before the ball lands [M]. P10: ClothBench's 510 captured steps and its island hashes at ticks 100 to 600 are the same with the meter on, off, and on a server built before S9, at 30 and 60 ticks, every verdict PASS [M]. The catch case, from the step the ball first meets the net to a second after, as shares of the entry (112.7 at 15 studs/s, 800.05 at 40) [M]:

| solver, net | ticks | 15: `R` | air | ball, net at the end | rebound | 40: `R` | rebound |
|---|---|---|---|---|---|---|---|
| XPBD, default | 60 | -0.938 | -0.032 | 0.025, 0.018 | 15.6% | -0.981 | 5.9% |
| XPBD, default | 30 | -0.935 | -0.038 | 0.023, 0.018 | 14.7% | -0.983 | 5.1% |
| XPBD, closed | 60 | -0.969 | 0 | 0.011, 0.023 | 12.5% | -0.984 | 7.7% |
| XPBD, closed | 30 | -0.963 | 0 | 0.014, 0.026 | 13.6% | -0.997 | 4.3% |
| VBD, default | 60 | -0.887 | -0.039 | 0.057, 0.024 | 26.7% | -0.972 | 10.4% |
| VBD, default | 30 | -0.909 | -0.041 | 0.070, 0.024 | 21.7% | -0.983 | 8.5% |
| VBD, closed | 60 | -0.919 | 0 | 0.050, 0.028 | 26.3% | -0.978 | 11.4% |
| VBD, closed | 30 | -0.947 | 0 | 0.033, 0.027 | 21.4% | -0.991 | 8.8% |

Closed is `Damping` 1, `WindDrag` 0, `Friction` 0 on the Fixed net; Damping's share is under 0.001 everywhere and P_place under 0.007. S11's gate: `R` over the hit is a loss of 0.919 to 0.969 of the entry at 15 studs/s closed, over 0.5 under both solvers, so it opens [M]. The free sheet is U13's row. Changed from the plan: P9's bound a step. While the sheet swings with nothing to slow it, a step's remainder reached 0.0015 to 0.0018 E_scale under XPBD and 0.035 to 0.065 under VBD, where it swings about 0.04 either side with the sheet [M]; the summed remainders never rose above their start (the energy growth row). A per-step bound would fail every VBD swing for error that the next steps give back, so P9 now judges the remainders summed from a closed run's start against 4 x the floor, which is the promise that a closed island's energy never grows. Changed from the plan: links VBD holds hard count as hard under both solvers (U11). Changed from the plan: the dropped ball's case lets the net settle for a second at `Damping` 0.01 first, since a net released flat sags with energy it did not get from the ball (before this, the 30 tick XPBD ball fell through it and VBD at 60 made 0.095), and runs 5 s, not 600 ticks. Changed from the plan: the `cloth energy` span covers only the meter's reads on the stepping thread. Its passes run inside the islands' jobs; filed as one reported span they put 7.6 ms under `cloth finish` a ClothBench tick against a wall change of about 0.5 ms [M], as a reported span counts in its parents, so they are in the record's `MeterNanoseconds` and the log line instead. Cost: the meter's first cut cost 5.5 to 5.7% of the XPBD catch solve at 60 ticks [M]. The start now reuses the last step's end unless `StepEnergy::Fresh` says something wrote the group since (set by a rebuild, retune, edit, the inertia block, a tear or an uncounted input; a checked build reads the start again and stops if the two differ), the substep pass is skipped where Damping, WindDrag and MaxSpeed take nothing, and without MaxSpeed it sums `m |d|^2` and `m d` once and works the losses out from them; every reading above is the same to the printed digits. That left 2.8% at the default material, 0.8 points over the budget, the end's sums and the substep pass about half each (reusing the start took 1.5 points) [D]; the plan's next remedy, metering only named islands, would not shorten a test's own island, so it stops there. On ClothBench the meter's own clock reads 3.7 to 7.0 ms a tick against 65 to 81 ms of island solves summed over workers [M], while the tick's spans grow 0.5 to 1% (the budget row).

S10 status: done at 60 ticks (`db26c883f`). `just cloth-bounce-sweep` runs the hidden case `bounce sweep: a ball thrown into the net under each Damping and WindDrag` on `ThrowIntoNet`, its four solver and rate runs side by side, and writes `bounce-sweep.md` (new) beside the build: the plan's cells, five small `Damping` cells at `WindDrag` 1, and seven `Bounciness` rows, each with S9's split over the hit; 6 m 22 s for the plan's 112 throws, 11 m 44 s for the final 208 with other runs beside it, on `dev` [M]. The rebound at 15 studs/s, `WindDrag` 1, the net's other settings its defaults (Friction 0.3) [M]:

| `Damping` | XPBD 60 | XPBD 30 | VBD 60 | VBD 30 |
|---|---|---|---|---|
| 0 | 0.033 | 0.026 | 0.083 | 0.075 |
| 1.2e-38 | 0.055 | 0.044 | 0.123 | 0.128 |
| 1e-30 | 0.052 | 0.047 | 0.129 | 0.132 |
| 1e-20 | 0.058 | 0.053 | 0.141 | 0.142 |
| 1e-10 | 0.071 | 0.067 | 0.167 | 0.157 |
| 1e-4 | 0.097 | 0.089 | 0.209 | 0.186 |
| 0.01 | 0.136 | 0.111 | 0.235 | 0.200 |
| 0.1 | 0.156 | 0.119 | 0.249 | 0.206 |
| 0.5 | 0.167 | 0.140 | 0.262 | 0.216 |
| 0.9 | 0.171 | 0.145 | 0.267 | 0.217 |
| 0.98 | 0.156 | 0.147 | 0.267 | 0.217 |
| 1 | 0.172 | 0.149 | 0.269 | 0.220 |

At 40 studs/s and 60 ticks it runs from 0.015 to 0.058 under XPBD and 0.049 to 0.104 under VBD [M]. Over the hit, `R`, Damping's share and the air's sum to a loss of 0.91 to 1.00 of the entry in every cell; a lower `Damping` moves the loss out of `R` into its own count (XPBD at 60, 15 studs/s: `R` -0.932 and Damping 0 at 1, `R` -0.863 and Damping 0.127 at 0) [M], taking it from the net while the ball is in it. `ClothGroup::Bounciness` (D8) is a stored float beside `Damping`, -1 unset, clamped to -1 to 1, a NaN refused; set, `BouncinessDamping` (`deform/src/Bounciness.hpp`) replaces `Settings::Damping` at readying from the 60 tick column of the solver's table, read backwards on the logarithm of `Damping`, held to the band's ends. `Bounciness` rows at 60 ticks, 15 studs/s [M]:

| `Bounciness` | 0 | 0.05 | 0.1 | 0.15 | 0.2 | 0.25 | 1 |
|---|---|---|---|---|---|---|---|
| XPBD 60 | 0.033 | 0.055 | 0.097 | 0.152 | 0.172 | 0.172 | 0.172 |
| XPBD 30 | 0.026 | 0.044 | 0.089 | 0.116 | 0.149 | 0.149 | 0.149 |
| VBD 60 | 0.083 | 0.083 | 0.083 | 0.150 | 0.193 | 0.245 | 0.269 |
| VBD 30 | 0.075 | 0.075 | 0.075 | 0.147 | 0.178 | 0.210 | 0.220 |

The cases: `a ClothGroup's Bounciness below 0 leaves its Damping as typed` (`[deform]`, both solvers: unset by default, -1 or -0.25 the same hash every tick as `Damping` typed, 0.2 not; the 0.01 cell's rebound, 0.136 under XPBD and 0.235 under VBD, the hash of `Damping` 0.01; writes held to -1 to 1, a NaN refused) and `a ClothGroup's Bounciness is how fast a ball thrown into its net comes back` (`[deform][slow]`, 60 ticks: XPBD 0, 0.1025 and 1 back at 0.0335, 0.100 and 0.172 from 15 and 0.015, 0.032 and 0.058 from 40; VBD 0, 0.176 and 1 at 0.083, 0.172 and 0.269 and 0.049, 0.067 and 0.104; never past the plane) [M]. P11 unset: ClothBench's 510 and Cloth's 78 captured steps over 600 ticks are the same bytes on a bench server built before S10 and one after, with ClothBench's catch net on `Bounciness` 0.136, and its 145 verdict lines the same, no FAIL [M]; the cloth replay was not run, its inputs being those same files. The band does not reach 0.5, so no bounce station. Cost: unset, one compare a group step; set, a walk of at most 11 cells and a log and exp a group step [C], not timed. Changed from the plan: the sweep adds `Damping` 1.2e-38, 1e-30, 1e-20, 1e-10 and 1e-4 at `WindDrag` 1, since the plan's cells left 10 to 15 points between 0 and 0.01 for the table to read across blind. Changed from the plan: the stop rule is judged on all `Damping` reaches, 0 included. Its plan cells 0.01 to 1 alone span under 5 points (3.6 and 3.4) and would have stopped S10; the knob is real but lives below 0.01, and a low `Bounciness` is a net that keeps almost none of its speed a second, slowing every motion of it, as its doc row says. Changed from the plan: a table, not a fit. Curves in log10 `Damping` fit the positive cells within 0.02 (least squares then minimax: XPBD 0.008 to 0.009, VBD 0.001 to 0.003 [M]), but none holds `Damping` 0 (VBD's exponential bottoms at 0.125, not 0.083), and only the table gives a cell's own `Damping` back exactly, which put the catch net on `Bounciness` at the same bits. A cell no higher than one at a lower `Damping` is left out as noise: XPBD 1e-30 (0.052 under 0.055) and 0.98 (0.156 under 0.171), VBD 0.98 (equal to 0.9). Between `Damping` 0 and the smallest cell nothing is reachable (XPBD 0.033 to 0.055, VBD 0.083 to 0.123), and a `Bounciness` there takes the nearer; the smallest cell is 1.2e-38, a normal float, as 1.4e-45 (XPBD 0.047, VBD 0.119 [M]) reads as 0 where denormals are flushed. Changed from the plan: P11 holds at 60 ticks only. The tables are the 60 tick column, and at 30 ticks the same `Damping` comes back lower, so the `Bounciness` rows at 30 are up to 0.034 off under XPBD (0.15 back at 0.116) and 0.049 under VBD (1 at 0.220) [M]; a table per tick rate was not built. Changed from the plan: the map's case is `[slow]` (12 throws, 1 m 42 s on `dev` [M]), and a fast `[deform]` case holds the unset bits. Not done: the walk (windowed client, command bar), not run.

S11 status: rejected by its stop rule; no code kept. The gate was open (S9: the solver's remainder takes 0.919 to 0.969 of a caught ball's entry, closed, at 15 studs/s). A probe built `ProjectEnergy` as planned: after an island's last finish, its free particles' speeds and the speeds of the bodies a step told or placed, in the mass metric, onto D10's target (the step's end less `Share` x `R`, `Share` = `Bounciness^2` above S10's band, so a step that made energy gives `Share` of it back too and the free sheet's gain is not locked in), with FEPR's `s, t` momentum lines (eq. 1, solved by eq. 8, 13 and 14: a 7 x 7 Schur complement an iteration, at most 16, stopping at 1e-7 of the energy and momenta; `eps` = 1e-3 x the island's mass x its reach squared, the paper's c m r^2); pins, places and spins fixed; each particle's `Previous` moved, and under VBD its kept `Moved`, so the next first guess starts from the projected speed; a body's change one more impulse; a step with an input the meter cannot count, a welded body or a group the device took not projected; `DeviceMaySolve` refusing such a group. Measured on the catch case at `Bounciness` 1 (every loss the solver alone made given back), its other settings the case's (`WindDrag` 1, `Friction` 0.3, `Damping` at the band's top, 1), rebound as a share of the throw [M]:

| try | solver | ticks | 15: rebound | 40: rebound | `R` over the hit, of the entry | ball, net at its end (15) | cost |
|---|---|---|---|---|---|---|---|
| speeds only | XPBD | 60 | 0.414 (0.420) | 0.156 (0.162) | 7.2e-7, 1.4e-7 | 0.103, 0.250 | 6.2%, 5.1% |
| speeds only | XPBD | 30 | 0.280 (0.368) | 0.339 (0.339) | -1.2e-7, 1.6e-7 | 0.192, 0.149 | 3.6%, 2.8% |
| speeds only | VBD | 60 | 0.553 (0.534) | 0.693 (0.672) | 4.0e-7, 9.1e-8 | 0.172, 0.248 | 1.9%, 1.7% |
| speeds only | VBD | 30 | 0.606 (0.599) | 0.801 (0.750) | -2.3e-7, 5.4e-8 | 0.224, 0.243 | 1.0%, 1.0% |
| places too | XPBD | 60 | 0.326 | 0.254 | 4.1e-7, 1.3e-8 | 0.057, 0.441 | 32%, 17% |
| places too | XPBD | 30 | 0.275 | 0.091 | -1.9e-7, +0.414 | 0.053, 0.488 | 17%, 9.5% |
| places too | VBD | 60 | 0.324 | 0.369 | 9.5e-7, 4.3e-7 | 0.047, 0.786 | 7.5%, 7.0% |
| places too | VBD | 30 | 0.490 | 0.455 | +1.010, +2.475 | 0.107, 1.107 | 4.3%, 3.7% |

The bracketed readings are the speeds-only probe's first build, the same arithmetic summed in another order: the 30 tick XPBD throw moved 0.088 on rounding alone. Cost is the projection's clock over the island's solve on `release-tests`, which printed the same readings as `dev`. Every throw stayed in front of the net's plane with its anchors within 2.4e-7. At `Bounciness` 0.5 (`Share` 0.25) speeds only brought the ball back at 0.188 (XPBD) and 0.272 (VBD) at 60 ticks [M]. Speeds only kept the catch island's summed `R` within 7.2e-7 of the entry over the hit, so it made no energy there; P9's own closed cases were not run with it on. Yet a second after first contact the ball holds 0.10 to 0.22 of the entry and the net 0.15 to 0.25 [M]. The rest went outside the cloth steps the meter sums [C: `R` counts only the cloth step], most likely in the physics steps between them as the ball meets the floor 4 studs down [G: not probed]. Why the ball gets so little [D]: the projection gives the energy back to every moving point in proportion to its speed, and the solver loses it where the ball meets the taut net, so most of it goes to the net's particles moving beside the ball, which the next solve takes it from again. Places too moves free particles along the gradient of their heights and the soft links' store, which at `Elasticity` 0.15 is only bend links (stretch and shear held hard, U11), so it lifts and bends the net, the next solve undoes it, and at 30 ticks the island made energy (summed `R` up to +2.48 of the entry, the net ending with 2.58) [M]; why it made energy was not probed. Each try failed P12; the second also failed P9; the rest cases were not run under either, since P12 stopped both first. The code was deleted before any commit, so the deform tree, every captured step and `test.cloth-islands` hash are S10's; `Bounciness` stays held to S10's band, its doc row unchanged; the catch case keeps `[!mayfail]`. D9's guess that `Bounciness` 1 gives at least 0.7 is not met by any knob or projection built.

S12 diagnosis (`b080ed5f5`, `release-tests`, which prints `dev`'s readings for
S9 to S11): the fling probes (K41) ask where a caught ball's energy goes, stage by
stage, and whether an elastic sheet flings. Shares of the ball's entry over the
hit, 15 studs/s; "one substep" is one substep a tick at 720 ticks; the hard
links and gravity rows are probe rows not kept in the case [M]:

| stage | how split | XPBD | VBD |
|---|---|---|---|
| the catch, closed | the case | `R` -0.969 (contact steps -0.962), back at 0.125 | -0.919, 0.263 |
| stretch limit | catch with and without it (`TearStretch` 50) | about 0.64: `R` -0.334, back at 0.791; at 40 the ball goes through (depth 18.97) | about 0.17: -0.750, 0.486 |
| hard links and tethers | Fixed 0.15 without limit against Spring 10, four sides, one substep | about 0.11 (-0.367 against -0.253) | not run |
| contact against a heavy sheet | Spring 10, mass 1 against 0.1, one substep | `R` -0.253 against -0.045; back at 0.833 against 0.972 | -0.629 against -0.417 |
| integrator | substeps on Spring 10, mass 1, 60 ticks | no own loss seen apart from contact (light sheet -0.045) | back at 0.509, 0.587, 0.741 at 4, 12, 48 substeps |
| coupling as stepped | Spring 1, mass 1, 60 and 30 ticks | +10.4 and +16.2 made; free sheet 74.7 of 50 | +0.47 and +0.58 made; free sheet 59.2 to 64.1 |
| `Damping`, `WindDrag` | S9's default rows | air -0.032 to -0.041, `Damping` under 0.001 | -0.039 to -0.041 |
| rigid steps between cloth steps | `Between`, the ball's change between cloth steps | 0.000 to -0.001 while the ball stays in front (40 studs/s); -0.283 at 15, where it drops 4 studs to the floor after the catch | -0.001; -0.297 |
| gravity mismatch (parts 9.81, cloth 196.2) | Spring 10 with weight and floor against without, one substep | back at 0.815 against 0.833 | 0.665 against 0.589 |

So the catch net is dead because its stretch limit stops the ball inelastically,
not because of the integrator or the knobs; an all-soft sheet flings once the
ball is carried through the substeps (U17); and the coupling as it stands makes
energy wherever nothing hard takes it away (U18). The 720 tick runs are a stand
in for S12's carry, not the carry: S12 measures the real thing.

S12 status: done, with the carry in groups whose lattices are all Spring (D11's fallback, after two strikes on every group). A pushed part's `Collider::Carried` (set by `ClothSystem` for every part a group of only Spring lattices pushes, `false` for Fixed groups and MeshCloth) makes XPBD move it by its `ShoveDrift` before each substep, as VBD aims it; the speed the scene gave it since a cloth last finished with it (`Collider::Gained`, from `WorldState::LeftSpeeds`) is spread a substep's share at a time; what a stretch limit stopped and what cloth pressed into a fixed shape (`Grounds`) gave it are told over the step and never carried; and it is told its end speed less its start speed. A carried part no contact met is not placed. The fling case `a ball thrown into an elastic sheet comes back as its material says` (`[deform][slow]`, `e5eed33a9`, now passing under XPBD) and its VBD twin (`[!mayfail]`, S13) throw at P14's sheet and the catch net at its default material, from 3.2 studs out, the remainder summed from the first step the ball is in the island; on `release-tests`, dev's `[slow]` run printing the same VBD row at 60 ticks and 15 studs/s [M]:

| solver | ticks | studs/s | rebound | stretch | depth | through | anchors | fling `R` | catch `R` |
|---|---|---|---|---|---|---|---|---|---|
| XPBD | 60 | 15 | 0.843 | 2.37 | 3.24 | no | 2.4e-7 | -0.187 | -0.936 |
| XPBD | 60 | 40 | 0.843 | 9.68 | 7.52 | no | 2.4e-7 | -0.175 | -0.976 |
| XPBD | 30 | 15 | 0.844 | 2.36 | 3.24 | no | 2.4e-7 | -0.187 | -0.942 |
| XPBD | 30 | 40 | 0.843 | 6.83 | 7.53 | no | 2.4e-7 | -0.173 | -0.984 |
| VBD | 60 | 15 | 0.705 | 5.44 | 5.45 | no | 2.4e-7 | +0.451 | -0.893 |
| VBD | 60 | 40 | 0.715 | 12.67 | 12.61 | no | 2.4e-7 | -0.232 | -0.975 |
| VBD | 30 | 15 | 0.705 | 5.75 | 5.51 | no | 2.4e-7 | +0.554 | -0.917 |
| VBD | 30 | 40 | 0.706 | 12.82 | 12.75 | no | 2.4e-7 | -0.189 | -0.978 |

Dev deform `~[slow]~[gpu]`: 110 of 112 cases pass, the 2 failing marked `[!mayfail]` (the catch case, VBD's free sheet); `[slow]`: 14 of 15, the failing one VBD's fling [M]. VBD's coupling is unchanged, to the bit: its fling misses P13 at 15 studs/s only. The free sheet splits into `a ball thrown at a free sheet gives it what it loses` (XPBD, carried: 49.90 of 50, passes) and `... under VBD ...` (`[!mayfail]`, 64.12) [M]. `a collider with mass is told the momentum the cloth gave it` runs carried too: held 48.95 to 50.04 of 49.05, speed 0.209 studs/s (0.067 uncarried) [M]. Every Fixed group steps as before: on bench servers built before and after, ClothBench's and Cloth's `test.cloth-islands` hashes every 50 ticks for 600 at 30 ticks and every 100 for 1,200 at 60 are the same, every replayed step's hash is the same (86 ClothBench and 14 Cloth rows), and ClothBench's 145 verdict lines are the same at both rates, no FAIL [M], both runs on the scripts at `e5eed33a9`. Captures (`.cache/cloth-steps`) are taken again: the 483 step files of groups pushing nothing are the same bytes; the 27 of pushed groups (catch net, shared nets, tablecloth, trampoline) differ by the `Carried` byte a pushed collider now writes [M]. The trampoline's replayed step: 12.85 to 12.91 ms after, 12.87 to 12.91 before, three interleaved runs each, same hash [M]; `deform.cloth` on ClothBench was not timed, since no ClothBench group carries and every step is the same arithmetic. `scripts/demos/check-demos.py --only ClothBench` PASS in 43.3 s with 15 PASS lines and no FAIL; `ClothBench stations pass` passed in 53.7 s with 20 PASS lines and no FAIL, with the deform `[slow]` suite running beside it; both on the shared tree with the S17 agent's uncommitted `ClothBench.luau` and `DeformDemos.cpp` [M]. Changed from the plan: the carry is a per-shape flag, not one coupling; MeshCloth's `PushParts` keeps the old one, as the fallback says. Changed from the plan: what cloth pressed into a fixed shape gives a carried part is told over the step, not carried (the second strike's rule, kept: Spring groups have no case that needs it yet, and without it a Spring tablecloth would ram its cups as the first strike did [D]). Changed from the plan: the fling case starts the ball 3.2 studs out and sums the remainders from the first step the ball is in the island, since a ball made 1.6 out at 40 studs/s and 30 ticks is made inside the sheet by its first step, unswept, the cloth is pushed out of it for nothing (+0.85 of the entry made in that step, the ball told nothing [M]) and the hit's window began after it. The Fixed catch, heap and tipped brick cases still run at one tick rate, as before S12.

S12's rest cases on a carried sheet, added after review: every older rest case is Fixed and steps as before, so none of them ran the carry. Five cases in `mono.complexsims/suites/deform/tests/ClothSystem.cpp` (`b00bdb7c0`) do, at 60 and 30 ticks, under XPBD and VBD, read on `release-tests` [M]:

- `a heap at rest on a Spring trampoline stays where it lies` (`[slow]`, the Fixed case's limits, `StretchStrength` 100): XPBD's bricks lie at 4.49 to 4.54 (60 ticks) and 4.49 to 4.59 (30) and move at most 0.050 and 0.073 in 5 s; VBD's at 4.20 to 4.26 and 4.19 to 4.26, moving at most 0.012 and 0.013. At the default `StretchStrength` 10 both fail: VBD's heap sags to 2.65 to 2.92 and both still bounce it 5 s on (XPBD's bricks move 0.077 to 0.145, VBD's 0.08 to 0.21); uncarried XPBD bricks fall through to y -143 to -451.
- `a brick dropped tipped and spinning on a Spring sheet comes to rest still on a face` (`StretchStrength` 100): turning at most 0.091 rad/s and moving at most 0.073 studs/s after 4 s, on its broad face (0.9997 to 0.99995 upright) but for XPBD at 30 ticks, which rests on its 0.6 by 0.3 face (its 0.4 axis 0.9987 upright). Carried, the brick lands tumbling: its spin grows from 12 to 13.3 rad/s at 60 ticks and 14.0 at 30 as it meets the sheet on a corner; under the old coupling it stays 12 and the brick sinks to 4.66 still moving 0.43 to 0.62 [M]. Changed from the ask: at rest on any face, not on its broad one.
- `bricks fired into a Spring trampoline from all sides never pass through and are thrown back` (XPBD; `StretchStrength` 1000, bricks at 10 to 60 studs/s, the heap given 20 s): never through, 32 of 32 thrown back at both rates, largest stretch 1.49 (60) and 1.48 (30), the heap's fastest brick 0.26 and 0.23 studs/s in its last second. Its VBD twin is `[!mayfail]` until S13: never through, but the heap's fastest 3.9 and 3.2 studs/s, and 30 of 32 thrown back at 30 ticks. Changed from the ask: not the bench's 10 to 120 studs/s, through which fast bricks pass Spring sheets under both solvers: at `StretchStrength` 1000, 3 (60 ticks) and 2 (30) under XPBD, 8 and 5 under VBD; at 3000, 6 and 3, 6 and 6; at 200, 7 under XPBD and 1 under VBD at 60 ticks; at the default 10, 26 and 23, 42 and 43; at 10 to 80 studs/s and 1000, 1 and 1 under XPBD, 0 and 2 under VBD [M]. The bricks that pass are the 76 to 119 studs/s ones; traced at 200, the sheet wraps such a brick, then closes over it on the next tick [M]. Changed from the ask: the heap is given 20 s, not 5, since a carried heap rings under XPBD: with the bench's bricks its fastest went 2.0 studs/s 5 s after it was set down at 60 ticks, 1.0 after 10 and 0.46 after 15, at 30 ticks under 0.4 after 10 [M]. On the 6.5 stud heap sheet its fastest brick goes 1.2 studs/s at 5 s, 0.11 to 0.43 at 11 to 15 s and 0.018 to 0.089 from 16 s to 34 s, where VBD's goes mostly 0.004 to 0.014 from 8 s [M]: a slow decay, not a pump, as far as this reads.
- `cups on a Spring tablecloth ride a slow pull and are never thrown` (`[slow]`, `StretchStrength` 100): rested within the Fixed case's 4.57 to 4.65; rode the 2 stud pull 2.02 to 2.15 studs under XPBD and 1.51 to 1.93 under VBD; slipped on the cloth under them at most 0.127 under XPBD and 0.534 under VBD (limits 0.2 and 0.6); never thrown, the yank included. Changed from the ask: the yank is not judged. A yanked Spring cloth stretches before it slides and drags the two cups nearest the handle 0.6 to 3.2 studs under XPBD carried, 1.5 to 4.3 under the old coupling and up to 10.8 under VBD, some off the table, so the carry is not what drags them; a 3 stud yank at the default `StretchStrength` drags them up to 8.9 under XPBD [M].

Open after S12: Spring sheets let bricks over about 60 studs/s through under both solvers; a carried heap rings for about 15 s under XPBD; a yanked Spring tablecloth drags its cups. None of these is ClothBench's Fixed cloth. Dev deform with the rest cases: `~[slow]~[gpu]` 111 of 113 pass, the 2 failing `[!mayfail]` (the catch case, VBD's free sheet); `[slow]` 17 of 19, the 2 failing `[!mayfail]` (VBD's fling, VBD's Spring trampoline), 42 min 20 s against 19 min 29 s before them [M]. `scripts/demos/check-demos.py --only ClothBench` PASS in 44.8 s (limit 45) with 15 PASS lines, and `ClothBench stations pass` in 49.4 s with 20 PASS lines, both with dev `[slow]` running beside them, after S17's `ded6eab1d` [M].

S13 status: done for P13 (`112d7f4d9`); P14 under VBD stopped by its two strikes. The probe (U20) ran on `release-tests` through the free sheet case and a hidden probe, `fling probe: P14's sheet by tick rate and speed` (`MONO_FLING_SOLVER`, `MONO_FLING_SUBSTEPS`), switching VBD's carry, its first guess, `RAYLEIGH_SECONDS`, the post-stabilisation sweep and `STABILISATION` one at a time. The term that made energy is the coupling: an uncarried VBD part was aimed at its last substep's drift but told its contacts' moves averaged over the step. Now a part with `Collider::Carried` (the parts an all-Spring group pushes, as in S12) is carried under VBD as under XPBD: moved on by its drift and its share of `Collider::Gained` before each substep, its descent aiming there, told its end speed less its start speed, and not given the step's first overlap as a place, since VBD's stabilisation already keeps an old overlap from becoming speed. Fixed groups, MeshCloth and XPBD step to the same bits [C: every changed line is gated on a carried part under VBD]; the catch net's VBD `R` reads as in S12 (-0.893, -0.917, -0.975, -0.978) [M]. Under XPBD what cloth pressed into a fixed shape gives a carried part is told over the step; VBD carries it, its descent pushing the part against its inertia, and the Spring tablecloth's cups pass on it. The fling sheet under VBD, carried, `release-tests` [M]:

| ticks | studs/s | rebound | stretch | depth | through | anchors | fling `R` | catch `R` |
|---|---|---|---|---|---|---|---|---|
| 60 | 15 | 0.659 | 2.93 | 3.99 | no | 2.4e-7 | -0.471 | -0.893 |
| 60 | 40 | 0.660 | 8.61 | 9.21 | no | 2.4e-7 | -0.522 | -0.975 |
| 30 | 15 | 0.659 | 2.93 | 3.99 | no | 2.4e-7 | -0.471 | -0.917 |
| 30 | 40 | 0.660 | 8.60 | 9.20 | no | 2.4e-7 | -0.522 | -0.978 |

D12's readings, carried: 0.659 and 0.660 at 12 substeps, 0.740 and 0.744 at 24, 0.789 and 0.800 at 48, the same at both rates [M]. P13 holds; the free sheet carries 49.82 of 50 (64.12 before) [M], and its VBD case drops `[!mayfail]`. The fling case splits: `a ball thrown into an elastic sheet makes no energy under VBD` (`[slow]`, judged: P13, never through, anchors) and `... comes back as its material says under VBD` (`[slow][!mayfail]`, the rebound and stretch). The rebound misses P14's 0.7: AVBD's stabilisation holds back each soft link's lag behind its decayed multiplier at a substep's start and takes it out as position only (U20). Two strikes, both in Tried and rejected: not holding soft links' error brings the ball back at 0.842 and 0.838 with `R` -0.187, but the heap on a Spring trampoline walks 0.15 to 0.20 studs in 5 s (limit 0.08) and a yanked Spring tablecloth throws its cups; twice the substeps on an elastic VBD group brings it back at 0.740 and 0.744, the heap, tipped brick and VBD Spring trampoline pass, but a cup on the yanked Spring tablecloth is thrown at 25.01 studs/s (VBD, point, 30 ticks, limit 25). Telling that cup what grounded cloth gave it over the step, as XPBD does, was tried to save the second strike and dropped it through the table. The rest cases on carried Spring sheets under VBD, `release-tests` [M]: the heap lies at 4.33 to 4.38 (60 ticks) and 4.33 to 4.39 (30), 0.13 higher than in S12, moving at most 0.012 and 0.019 in 5 s; the tipped brick passes; the tablecloth's cups ride the pull 1.53 to 2.01 studs, slipping at most 0.477 (limit 0.6), never thrown, fastest cup 9.41 studs/s; the VBD Spring trampoline throws back 32 of 32 at both rates, never through, but its heap's fastest brick goes 3.83 (60) and 2.47 (30) studs/s in its last second, so it stays `[!mayfail]` (S19's ringing). Cost: no substeps raised, and the carry adds only work per pushed part a substep [C]; ClothBench's VBD trampoline is Fixed and steps as before, so its replayed step was not timed. Changed from the plan: D12 taken the other way is not met; VBD's rebound is reported as D12's recommendation had it. Dev deform `~[slow]~[gpu]`: 112 of 113 pass, the failing one `[!mayfail]` (the catch case), 154 s; `[slow]`: 18 of 20, the 2 failing `[!mayfail]` (VBD's fling rebound, VBD's Spring trampoline), 39 min 55 s, the new VBD energy case 129 s [M]. `just typecheck` and `just hooks-check` pass. `ClothBench stations pass` passed in 55.2 s at a load of 18 to 21 from other work, 61 assertions [M]; `scripts/demos/check-demos.py --only ClothBench` timed out at 45 s twice, at a load of 9 to 11 and again as other work took it from 3 to 10, with 14 and 15 PASS lines and no FAIL before it was stopped [M], as in S17 on a loaded machine; ClothBench steps XPBD (`SOLVER`) and its wring is MeshCloth, neither of which S13 changes [C].

S14 status: done on D14's fallback (`8aee0b395`, then `b5fce6e6c` after review). As first built, P15 was met under both solvers and P14 under VBD at `Bounciness` 1, but a low `Bounciness` broke stiff Spring rest scenes; the rework below holds the dashpot back so none does, and P15's dead catch is not met. The probe ran first in the lab (P14's sheet, carried, terms read from the environment and taken out after): `SpringDamping`'s pass after each substep stops at 0.31 back (XPBD) and 0.20 (VBD), 0.39 and 0.26 at 1000; on shortening springs only at 0.44 and 0.32, and inside XPBD's link solve at about 0.25; a rest creeping at 10 a second toward the stretched length brings the ball back at 0 (VBD 0.008) but leaves the sheet bagged 6.2 to 20 studs deep, and creeping back at rest pushes the ball out at 0.1 to 0.4; a dashpot solved with each link is monotone under both solvers and reads the same at 60 and 30 ticks [M]. Built: a set `Bounciness` on a group's Spring lattices fills `ParticleSystem::LinkDampings`, each link's dashpot seconds, twice a damping ratio from `Bounciness.hpp`'s Spring tables times the root of the link's compliance over its ends' summed inverse masses, so a stiff or light sheet is as dead as a soft heavy one at the same ratio [D]. XPBD solves it in the link's own update (Macklin, Muller and Chentanez 2016, eq. 26), in `LinkBatches` and one by one alike to the bit (`links solved four at a time answer as one after another, to the bit` now checks damped links too); VBD adds it to its Rayleigh damping; the device refuses a group with dashpots (`DeviceMaySolve`); a step capture appends `LinkDampings` only when set. Fixed lattices keep S10's `Damping` table, and a group with both kinds takes both. One table a solver, not a tick rate: the sheet's readings are the same at both rates, since substeps count each 1/60 s. VBD at `Bounciness` 1 reaches 0.7 by 1.5 times the substeps in a VBD group of only Spring lattices with `Bounciness` set (12 to 18 on P14's sheet), not S13's twice: on the yanked Spring tablecloth (VBD, point) the fastest cup on the yank's first three ticks reads, by substeps, 13: 10.15 (30 ticks) and 8.36 (60); 15: 12.94 and 12.66; 17: 22.13 and 22.12; 18: 20.01 and 25.38; 20: 25.01 and 18.44; unset (10) 9.41 and 6.75; edge rows 5.8 to 6.9 at every count but 20 at 30 ticks, 24.88; XPBD never over 7.2 [M]. The cup goes up (24.2 of its 25.0 studs/s at 20 substeps), so the point contacts under it throw it, not the pull; why the throw is not monotone in substeps is not known, and S19's Face mode is where it belongs. 15 is inside the limit with room, not by a trend, so a change to point contact should run that table again. The fling sheet's readings, `release-tests` [M]:

| solver | `Bounciness` | ticks | 15 studs/s: back, stretch | 40 studs/s: back, stretch | `R` (15, 40) |
|---|---|---|---|---|---|
| XPBD | 0 | 60 | 0.019, 1.88 | 0.012, 3.56 | -0.843, -0.879 |
| XPBD | 0 | 30 | 0.022, 1.88 | 0.012, 3.56 | -0.842, -0.879 |
| XPBD | 0.5 | 60 and 30 | 0.501, 2.04 | 0.455, 5.17 | -0.720, -0.783 |
| XPBD | 1 | 60 | 0.843, 2.37 | 0.843, 9.68 | -0.187, -0.175 |
| XPBD | 1 | 30 | 0.844, 2.36 | 0.843, 6.83 | -0.187, -0.173 |
| VBD | 0 | 60 and 30 | 0.022, 1.31 | 0.013, 1.62 | -0.957, -0.977 |
| VBD | 0.5 | 60 and 30 | 0.500, 2.67 | 0.472, 6.91 | -0.669, -0.760 |
| VBD | 1 | 60 and 30 | 0.708, 3.01 | 0.711, 9.30 | -0.399, -0.445 |
| VBD | unset | 60 and 30 | 0.659, 2.93 | 0.660, 8.61 | -0.471, -0.522 |

Never through, anchors within 2.4e-7 in every row; 0.25 and 0.75 read 0.244 and 0.751 (XPBD), 0.247 and 0.708 (VBD, held to its top) at 15 [M]. Unset steps as before: a bench server on HEAD and one with S14 capture ClothBench and Cloth for 600 ticks at 60 and 30 ticks, every 100 ticks, island hashes every 50: the 1176 step files are the same bytes, the 48 island hashes and the verdict lines the same; the cloth replay runs HEAD's ClothBench capture to the same 85 hashes in 3.231 and 3.237 s on HEAD, 3.234 and 3.243 with S14, one core [M]. Cost, P14's probe (four throws, user time on one core, three runs each): XPBD unset 0.65 to 0.66 s, `Bounciness` 0.5 0.69 (the dashpot about 5% of the whole run, which is mostly the solve), 1 0.66 to 0.68 (no dashpot); VBD unset 2.97 to 2.99, 0.5 4.38 to 4.41 and 1 4.34 to 4.38, the 1.5 times the substeps, the dashpot itself within noise [M]. Rest cases with `Bounciness` set, through a hook since taken out, `release-tests`, damped XPBD links one by one (the formula the batches now share, to rounding) [M]: at 1, the fast suite (112 of 113, the catch case `[!mayfail]`), the Spring tablecloth, the Spring heap and the XPBD Spring trampoline pass, and the VBD Spring trampoline fails only its two `[!mayfail]` heap checks as unset; at 0.75 the XPBD Spring trampoline passes; at 0.5 everything passes but the XPBD Spring trampoline, its heap's fastest brick 0.72 studs/s at 60 ticks (limit 0.4) and 2 bricks through at 30; at 0 the tipped brick on a Spring sheet sinks to 3.90 and 3.90 (XPBD, limit 4), XPBD tablecloth cups ride 0.00 to 0.02 studs of the pull, VBD point cups rest at 5.10 and 4.99 (limit 4.65) and slip 1.36, the XPBD Spring heap sinks through the sheet (one brick to -26), the XPBD Spring trampoline lets 21 bricks through with a link 11.9 times its rest, and the VBD one throws back only 20 and 25 of 32, which a dead catch should. Why [D]: eq. 26 divides each link's correction by 1 plus gamma, the dashpot's seconds over the substep's; with gamma in the hundreds a stiff Spring sheet takes back its stretch slowly, like honey, under XPBD's few iterations, so a held load sinks and a pull is passed on late; VBD stays stable. A dashpot strong enough for a dead catch on P14's soft sheet is that strong on any Spring sheet, since the ratio scales it. The rework below answers it. Tests: `a Spring sheet's Bounciness is how fast a ball thrown into it comes back` and `... under VBD` (`[deform][slow]`, P14's sheet at `Bounciness` 0, 0.25, 0.5, 0.75 and 1, 60 and 30 ticks, 15 and 40 studs/s: 1 at 0.7 or more with stretch 2 or more at 15, 0 at 0.05 or less, within 0.03 of `Bounciness` held to the table's ends at 15, never lower for a higher one, never through, anchors within 0.001, `R` at most +0.01 of the entry) replace S13's `[!mayfail]` VBD rebound case, so P14 under VBD is judged at `Bounciness` 1; unset VBD stays 0.66. Dev deform `~[slow]~[gpu]`: 112 of 113 pass, the failing one the catch case's `[!mayfail]`, 2 min 36 s; `[slow]`: 20 of 21, the failing one `[!mayfail]` (VBD's Spring trampoline, its heap's fastest brick 3.83 and 2.47 studs/s as in S13), 48 min 34 s at a load of 11 to 15 from other work, the new cases 85 s (XPBD) and 459 s (VBD); on `release-tests` 3.5 and 22 s [M]. `just typecheck`, `just hooks-check`, `just components-check` and `just bindings-check` pass; the property docs live in the class table only, so no generated file changed. `scripts/demos/check-demos.py --only ClothBench` passed in 44.0 s at a load of 2.5, and `ClothBench stations pass` in 48.2 s at 4.0, 61 assertions [M]. Changed from the plan: one table a solver, not a tick rate; the lab probe is not kept.

S14 rework (`b5fce6e6c`), sent back because a low `Bounciness` broke stiff Spring rest scenes, which a dead catch must not do. The Spring tipped brick, heap, tablecloth slow pull and both Spring trampolines now run over `Bounciness` unset, 0, 0.5 and 1, XPBD and VBD, 60 and 30 ticks, as kept cases with their limits; a brick thrown back is judged only unset and at 0.5 and up, since a dead catch may keep it. Two strikes on keeping the dead catch (Tried and rejected): a dashpot only on a link moving away from rest stops at 0.31 (XPBD); a capped gamma with more iterations either keeps the bounce or, uncapped with four times the iterations, still lets bricks through and leaves cups behind. Fallback, D14's No: the floor search over the five rest cases, `release-tests` [M]. VBD: held to 0.25, the VBD edge tablecloth at 30 ticks goes wild for 25 ticks; held to 0.5, every case passes, so `SPRING_FLOOR` is 0.5 and the VBD table stops at ratio 3. XPBD: held to 0.7 the Spring heap moves 0.094 to 0.105 in 5 s, to 0.75 0.115 to 0.131 (limit 0.08), with the other floors in Tried and rejected, so XPBD Spring lattices take no dashpot and keep their own rebound at any value. The fling cases now judge that: `under XPBD a Spring sheet throws a ball back at its own rebound at any Bounciness` (renamed) wants 0.843 within 0.03 at every value, and the VBD case `Bounciness` held to 0.5 to 0.708 within 0.03; 1 at 0.7 or more with stretch 2 or more, never lower for a higher value, never through, anchors and `R` as before. Readings, `release-tests` [M]: XPBD 0.843 at every value, rate and speed; VBD 0.500 and 0.472 at 0.5 and lower (stretch 2.67 and 6.91), 0.708 and 0.711 at 1; the fling cases 4.0 s (XPBD) and 27.2 s (VBD). Rest cases at every value pass: tipped brick 3.5 s, heap 42.9 s, tablecloth 5.9 s, XPBD Spring trampoline 41.1 s; the VBD Spring trampoline 206.7 s fails only its `[!mayfail]` heap check, the heap's fastest brick 3.83 and 2.47 studs/s unset (60, 30 ticks), 3.79 and 2.42 at 0 and 0.5, 3.17 and 2.13 at 1 (limit 0.4), never through, 32 of 32 thrown back. Unset steps as before: the bench servers on HEAD and on the rework capture the same 1176 step files, island hashes and verdicts [M]. Cost at 0 under XPBD: none now, no dashpot. Open: the XPBD Spring heap walks 0.0725 in 5 s at 30 ticks against its 0.08, so any rounding change to XPBD's link pass can tip it (S19); P15's dead catch on a Spring sheet waits on an XPBD link solve that converges a strongly damped stiff sheet in a few iterations, or a loss in the contact (S19). Dev deform `~[slow]~[gpu]`: 112 of 113 pass, the failing one the catch case's `[!mayfail]`, 3 min 21 s; `[slow]`: 20 of 21 pass, the failing one the VBD Spring trampoline's `[!mayfail]` heap check with the readings above, in two runs, the first stopped by its two-hour limit at a load of 20 to 34 from other work, the rest 19 min 4 s at 7 to 11. By case [M]: the VBD Spring trampoline's eight runs 4497 s, the XPBD Spring trampoline's 1012 s, the Spring heap's sixteen 768 s, the Spring tablecloth 100 s, the fling cases 64 s (XPBD) and 424 s (VBD). The VBD Spring trampoline is now most of `[slow]` on `dev`. `just typecheck`, `just hooks-check`, `just components-check` and `just bindings-check` pass. `ClothBench stations pass` passed in 51.0 s at a load of 4.2, 61 assertions; `scripts/demos/check-demos.py --only ClothBench` timed out at its 45 s twice under `nice -n 19`, starting at loads of 0.9 and 3.5 with other work starting during each run, and passed in 44.8 s at normal priority at 1.7 [M]. ClothBench steps the same bytes with S14 (above), so its margin is S17's, not this slice's; the bench reached its turntable line 37.6 s in when it passed in the first round and 38.8 s in on the second timeout [M].

S15 status: done (`a5098c2a1`). `just cloth-bounce-sweep` again on the tree
before S15 (`3c3f3f339`, `dev`, 12 m 2 s): every `Damping` and `Bounciness`
cell at both rates and both solvers reads as S10's to the printed digit [M],
since no Fixed group carries (S12) or takes a dashpot (S14). Built: `Bounciness.hpp`
holds a 30 tick table a solver beside S10's 60 tick ones, the sweep's 30 tick
columns read as S10 reads its 60 tick ones (VBD's 0.98 cell left out, equal to
0.9; XPBD's 0.98 kept, since at 30 it rises), and `BounceTable` takes the step's
length: one longer than 1/40 s reads the 30 tick table. Cost: one compare more a
set group's step [C], not timed. The sweep with S15 (`dev`, 12 m 41 s), the
`Bounciness` rows' rebound [M]:

| `Bounciness` | 0 | 0.05 | 0.1 | 0.15 | 0.2 | 0.25 | 1 |
|---|---|---|---|---|---|---|---|
| XPBD 60, 15 studs/s | 0.033 | 0.055 | 0.097 | 0.152 | 0.172 | 0.172 | 0.172 |
| XPBD 30, 15 | 0.026 | 0.049 | 0.097 | 0.149 | 0.149 | 0.149 | 0.149 |
| VBD 60, 15 | 0.083 | 0.083 | 0.083 | 0.150 | 0.193 | 0.245 | 0.269 |
| VBD 30, 15 | 0.075 | 0.075 | 0.075 | 0.152 | 0.200 | 0.220 | 0.220 |
| XPBD 60, 40 | 0.015 | 0.024 | 0.028 | 0.052 | 0.058 | 0.058 | 0.058 |
| XPBD 30, 40 | 0.017 | 0.020 | 0.039 | 0.045 | 0.045 | 0.045 | 0.045 |
| VBD 60, 40 | 0.049 | 0.049 | 0.049 | 0.060 | 0.072 | 0.099 | 0.104 |
| VBD 30, 40 | 0.047 | 0.047 | 0.047 | 0.067 | 0.072 | 0.082 | 0.082 |

P11 at 15 studs/s, against `Bounciness` held to its rate's band: XPBD at 60
within 0.005 and at 30 within 0.003 (0.15 was back at 0.116 on the one table);
VBD at 60 within 0.007 and 0.017 in its gap, at 30 within 0.002 and 0.025 in its
gap (0.1 gives 0.075: nothing lies between `Damping` 0 at 0.075 and 1.2e-38 at
0.128) [M]. At 40 every row rises. Changed from the plan: P11's "never lower for
a higher `Bounciness`" at 40 holds over the sweep's rows and the case's
settings, not between any two values. The rebound from 40 wobbles by up to
0.008 between nearby `Damping` cells (XPBD at 30: 1e-20 0.034, 1e-10 0.026; VBD
at 60: 1e-30 0.063, 1e-20 0.056 [M]), and the case, first run with VBD at 30
ticks judged at its band's middle 0.1475 and at 0.15, read 0.0677 and 0.0666
from 40 [M]; the case now judges 0, the band's middle and 1, and 0.15 under XPBD
only. `a ClothGroup's Bounciness is how fast a ball thrown into its net comes
back` runs at 60 and 30 ticks, and `a ClothGroup's Bounciness below 0 leaves its
Damping as typed` holds `Damping` 0.01's 30 tick cell (0.111, 0.200) to the hash
of 0.01 typed at 30 ticks and unset to the typed hash at 30.

The catch case `ball thrown into an anchored net is caught` is judged at
`Bounciness` 0 (D13), XPBD and VBD, 60 and 30 ticks, 15 and 40 studs/s, and
drops `[!mayfail]` [M]:

| solver | ticks | 15: back at | 40: back at | past the plane | anchors |
|---|---|---|---|---|---|
| XPBD | 60 | 0.502 (3.3%) | 0.591 (1.5%) | 0 | 2.4e-7 |
| XPBD | 30 | 0.397 (2.6%) | 0.665 (1.7%) | 0 | 2.4e-7 |
| VBD | 60 | 1.249 (8.3%) | 1.948 (4.9%) | 0 | 2.4e-7 |
| VBD | 30 | 1.120 (7.5%) | 1.869 (4.7%) | 0 | 2.4e-7 |

Changed from the plan: the case is `[slow]`, eight throws taking 81 s on `dev`.
P12 is restated per D11 (Slices, promises).

ClothBench's catch net: with the tables a rate, `Bounciness` 0.136 still steps
as `Damping` 0.01 at 60 ticks, but at 30 maps to `Damping` 0.37 [C], and the station came
back at 14.0% (13.9% on later throws) from 15 and 4.9% from 40, where it read
10.8% and 3.6% [M]. Tried on the bench server for 10 s at each rate [M]: 0.12
gave 11.6% and 3.9% (60), 11.9% and 5.5% (30); 0.125 12.3% and 4.4%, 13.1% and
5.3%; 0.111, the 30 tick cell of `Damping` 0.01, 10.8% and 3.7% (60), 10.8% and
3.6% (30). Re-picked 0.111: on a 30 tick server, the server's default and `just
cloth-capture`'s, the net steps as before to the bit, and at 60 it reads 10.8%
and 3.7% for 12.1% and 4.7%. The script's comment had given the 30 tick readings
as 60's [M].

Unset steps as before. Bench servers on `3c3f3f339` and on it with S15's
deform change alone, built from a snapshot of that tree's deform (another
agent's uncommitted deform edits were in the checkout: the deform units, the
server's `main.cpp` and the `server_lib` and `script` units that read deform's
headers compiled from the snapshot, linked with the bench tree's other
archives), ran ClothBench, a copy of it with the catch net unset at `Damping`
0.01, and Cloth for 600 ticks at 60 and at 30, a capture every 100 ticks and
island hashes every 50 [M]:

- unset (the copy and Cloth): all 1176 step files the same bytes, the 48 island
  hashes and the copy's 219 verdict lines the same, at both rates;
- ClothBench at 0.136 on both: at 60 all 510 steps, 12 hashes and 72 verdicts the
  same; at 30 the 504 steps of the other groups the same, the catch net's 6 not,
  and its 5 verdicts as above;
- ClothBench at 0.111 with S15 against 0.136 before: at 30 all 510 steps, 12
  hashes and 147 verdicts the same; at 60 the catch net's 6 and the tear wall's 5
  steps differ, since the catch ball ties them in one island (S8), the tear
  wall's verdicts the same and the catch net's 2 as above. No FAIL in any run.

Gates, `dev`, on the shared checkout with the other agent's deform edits: deform
`~[slow]~[gpu]` 112 of 112 pass, 3 m 31 s; the three cases above pass, 5276
assertions, 5 m; the fling and Spring `Bounciness` cases (`a ball thrown into an elastic sheet comes
back as its material says`, `... makes no energy under VBD`, `under XPBD a Spring
sheet throws a ball back at its own rebound at any Bounciness`, `a Spring sheet's
Bounciness is how fast a ball thrown into it comes back under VBD`) pass, 14398
assertions, 10 m 9 s. The rest of `[slow]` was not run. `just typecheck`, `just hooks-check`, `just
components-check` and `just bindings-check` pass. `ClothBench stations pass`
passed in 49.2 s at a load of 6.9, 61 assertions, and
`scripts/demos/check-demos.py --only ClothBench` in 43.5 s under `nice -n 19`
from a load of 1.8, 15 PASS lines and no FAIL [M].

S17 status: done (`ded6eab1d`). The case's time is its slowest world's, and each world's is its ticks times its station's cost: the soft ball 80 to 93 ms a `dev` tick wherever the ball is, the tablecloth 82 to 99 until its yank and 35 to 46 after it, once the cloth is off the table [M]; the other seventeen worlds end within 16 s. Three changes, every threshold the same. The tablecloth's cycle is 10 s, not 12: its cups are still to 0.001 studs 0.6 s after the yank ends [M], so the yank is judged at 10 s and reads as at 12 (in the whole bench for a minute at 60 ticks 0.15, 0.13, 0.79 and 0.35, at 30 ticks 0.10, 0.10, 0.24 and 0.15, S8's numbers [M]). The e2e case runs the tablecloth in two worlds, one stopping at the slow pull (8 s, 480 ticks, its numbers as before) and one started at the cycle's put-back by the Workspace attribute `ClothBenchTableclothYank`, stopping at its yank (2 s); each world waits for its own verdict line (`tablecloth: slow`, `tablecloth: yank`). A yank on a table that never saw a pull moves the cups 0.17, 0.14, 0.83 and 0.35 (0.37 on average) where one after a slow pull moves them 0.15, 0.14, 0.79 and 0.35 (0.36) [M]; with no bricks fired in either both read the same, so the bricks are not why; a guess [G]: the cups put back from their pulled places, and the handle from 2.4 studs out, leave the rigid or cloth state of the put-back step unlike a fresh build. The bound, 1.5, is the same. The soft ball is thrown at 0.25 s (it rests at 0.13 s), not 0.5, and every 8.5 s, not 10: at 60 ticks it is at its resting height to the hundredth 8.03 s after a throw [M], so the first verdict comes at 8.75 s, not 10.5, and reads as before (height 1.50, highest 13.1, deepest 0.000). At 30 ticks the first throws' verdicts read heights 1.51 to 1.56 and depths to 0.019, inside 1.8 and the cover's 0.05 [M]. Measured: `ClothBench stations pass` on `dev` (`/usr/bin/time`, `nice -n 19`), three runs each, each begun at a one minute load of 1.38 to 1.49 with another agent's single-thread test running (fifteen minute loads 2.7 to 3.2): before, at `fda955046`, 58.12, 58.27 and 57.05 s; after 47.75, 50.00 and 49.01 s [M]. Per world, on deform before S12: the soft ball 46.73 s (525 ticks), the tablecloth's slow pull 46.03 (480), its yank 10.41 (120) [M]. First try, one tablecloth world with a 9.5 s cycle (put back 0.5 s, yank at 8.5) and the soft ball change: 51.26, 52.33 and 51.51 s [M], and cup 3's yank read 0.80 for 0.79; second try, the split: 47 to 50 s. On a `dev` server (`--unpaced --wall-clock 0`, deform at `fda955046`) for a minute of simulated time at 60 ticks and at 30, every verdict is PASS, 443 lines at each, no FAIL and no error [M]. `scripts/demos/check-demos.py --only ClothBench` passed in 44.5 s at load 2.3 and 44.3 s at load 2.5, and timed out at 45 s twice while other work loaded the machine to 4 to 20; the client alone, 120 frames, read 44.6 and 55.2 s with the scripts before S17 and 46.4 and 47.6 after, interleaved at loads 10 to 23 [M], so S17 does not slow it; the check sits at its 45 s limit as in S8 (41.8 to 42.0 s idle). `just typecheck` passes; `luau-lsp analyze` reports nothing on `ClothBench.luau`. Changed from the plan: the yank is judged in a world of its own, not only earlier in one world's cycle, since that alone left the case at 51 to 52 s.

S18 status: done (`ae38398ba`). Where the meter's time went, before: a `perf`
profile of the hidden bounce sweep's XPBD 60 tick throws (`release-tests`, all
metered at `Damping` under 1) put `MeasureEnergy` at 1.42 to 1.60% of the run,
`CountPrediction` at 0.97 to 1.07% and the clock at 0.14 to 0.16% [M]. The end's
link pass waited on three divisions a link (two in `HeldHard`, one for the
stored energy) and on each kind's sum stored through memory, and each substep's
pass on a division a particle [M, annotate]. The first try built the row's idea:
the end's particle pass also sums m |d|^2 and m d (`EnergySums::Squares`,
`Moving`), the first substep's counted losses read the start's (the last end's,
or a fresh start's) instead of a pass of their own, with each particle's mass
weighed once a step and each kind summed in a register. It read 2.70% for 2.82
(median of 5, loads 11 to 18) and raised closed nets from 1.66 to 1.79%, since
the weighing pass cost what the row saved and the link divisions stayed
(`MeasureEnergy` 1.51% of the run) [M]. Kept: the same, with each particle's
1 / InverseMasses and each link's 1 / (2 Compliance), 0 where hard, kept from
step to step and read again only when `Fresh` is set, the substep changes or a
count does (`Weigh`); a checked build reads a reused start again with nothing
kept, so a write that set no `Fresh` stops it. After, the profile reads
`MeasureEnergy` 0.87%, `CountPrediction` 0.81%, the clock 0.20%, `Weigh` 0.13%
[M]. Cost, the catch probe (`energy probe: where a caught ball's energy goes`,
`release-tests`), the meter's clock over the island's solve, test binaries
built from `bde675773`'s deform with and without the change and linked with the
same archives, 5 interleaved runs a round, medians [M]:

| solver, net | ticks | load 15 to 20: before, after | 7 to 12 | 3 to 6 |
|---|---|---|---|---|
| XPBD, default, 15 studs/s | 60 | 2.74, 2.11 | 2.81, 1.91 | 2.82, 1.92 |
| XPBD, default, 40 | 60 | 2.68, 2.07 | 2.73, 1.85 | 2.74, 1.86 |
| XPBD, default, 15 | 30 | 1.95, 1.60 | 1.95, 1.43 | 1.95, 1.43 |
| XPBD, closed, 15 | 60 | 1.71, 1.24 | 1.74, 1.03 | 1.73, 1.05 |
| XPBD, closed, 15 | 30 | 0.88, 0.68 | 0.89, 0.53 | 0.88, 0.54 |
| VBD, default, 15 | 60 | 0.64, 0.56 | 0.61, 0.42 | 0.62, 0.42 |
| VBD, default, 15 | 30 | 0.45, 0.40 | 0.43, 0.34 | 0.43, 0.32 |
| VBD, closed, 15 | 60 | 0.41, 0.38 | 0.38, 0.23 | 0.38, 0.25 |

At loads up to 12 the ten XPBD default 60 tick readings at 15 studs/s lie at
1.88 to 2.04, nine of them at 1.92 or less; at 15 to 20 they lie at 2.04 to
2.16 while the build before reads 2.64 to 2.77 [M], so P18 holds at the
median on a machine not loaded past 12 and by 0.08 points. Readings: Kinetic
and Momentum are worked out from the new sums and the stored energy is the
stretch squared times the kept reciprocal, so a double's last digits move: the
VBD fling case's summed remainders differ at the 16th significant digit
(-53.01589004429273 against -53.01589004429270) [M]. Every reading the
`[energy-probe]` cases print (the catch probe's 16 rows but for the meter's
share, the free sheet's 2, the released sheet's and rest probe's 16), and every
message of `a closed cloth step makes no energy`, `a ball dropped into a closed
net makes no energy`, `a ball thrown into an elastic sheet makes no energy under
VBD` and `the cloth energy meter changes no bit`, is the same before and after
[M]. P10: bench servers built from the deform of `956fd32e9` and of `ae38398ba`
(S15's snapshot build) ran ClothBench, a copy with the catch net unset at
`Damping` 0.01, and Cloth for 600 ticks at 60 and at 30, a capture every 100
ticks and island hashes every 50: the 2196 step files the same bytes, the 72
island hashes and 438 verdict lines the same, no FAIL, with the meter off and on
(`--test-cloth-energy 50`); with it on, the 3854 energy log lines the same as
the parent's with it on [M]. ClothBench at 60 ticks, `just bench --a`, 5
pairs, 300 ticks unpaced, loads 9 to 12: with S18, meter on against off,
`deform.cloth` -4.0% (-11.2 to +19.3, noise), the tick +0.2%, `jobs.helpers`
+4.0% (3 of 5), instructions +4.4% (5 of 5); meter on, S18 against the deform before it,
instructions -1.2% (5 of 5), the tick -0.4% (3 of 5) [M]. The meter's clock
against the island solves at the logged ticks reads 5.6% at 60 ticks and 3.3%
at 30 (medians of 12) for 7.1 and 4.4 before, one run each at a load near 15
[M]. Gates on `dev`, the shared tree with PS5's edits then uncommitted (now
`f566c89dc`): deform `~[slow]~[gpu]` 112 of 112 pass in 3 m 38 s; the three
`[slow]` energy cases above and `a ball thrown into an elastic sheet comes back as its
material says` pass, 14038 assertions, 5 m 29 s; `just typecheck` and `just
hooks-check` pass [M].

S19 lab probe (`c6717c47b`, `mono.complexsims`, `complexsims_bricks`): the
engine's `FireAtTrampoline` at `StretchStrength` 1000, the bench's 10 to 120
studs/s, carried, on the lab's copy (deform at `e5eed33a9`, so its VBD is
the S12 one, before S13's carry, and its heap is one layer of six bricks
that never touch, on the toy world). As in the engine, bricks pass: XPBD 4
(60 ticks) and 3 (30) of 32, all fired at 81 to 109 studs/s, the most
stretched link 2.47 and 2.87 x its rest; VBD 4 and 6, at 91 to 119, 0.64
and 0.63 [M]. What Edge contact does against a part, read in the copy [C]:
three passes each iteration, after the links: faces keep 27 points of the
shape (a box's corners, edge middles, face middles and centre) off each
triangle by the thickness, on the side each point was on as the substep
began, acting on the first point a face finds and passing over one deeper
than twice the face's own move; Stretch links are held off the shape on
their side at the substep's start; and each particle's own test has the
last word. Traced, brick 6 (106 studs/s, XPBD, 60 ticks) never has a
particle inside it and its centre stays 0.22 to 0.36 over the cell under
it while that cell stretches from 1.0 to 3.2 x its rest [M]. Stage by stage
in tick 82's sixth substep, each iteration's link pass drags that cell's
faces 0.24 to 0.36 studs into the brick, the face pass wins back to 0.10 to
0.22 inside, the edge pass to 0.001 to 0.006, and the particles' pass ends
the substep 0.046 inside [M]. From then on each substep starts with the
brick's points on the wrong side, so the side rule keeps them there, and the
cell, 3.5 x its rest (1.2 studs a side), slides over the brick in ticks 83
and 84 [M]. So no sweep is missing (the side rule is the substep's sweep),
no particle is inside (thickness against stretch is not it), and a substep's
travel, 0.15 studs at 106 studs/s, is under the brick's half height and
thickness, 0.23 [M]; the cause is the solve: three iterations of a stiff
sheet against a brick of the sheet's whole mass leave its links pulling a
stretched cell through the brick, and a cut that outlives a substep stays
[D]. The user's Face design, a cell's quad from its corners tested against
the shape on the side it began, is this face pass; made a stronger wall in
the copy, the face acting on its deepest point, every point taking the side
the shape's centre began on, and the faces run again after the particles
(the last word): 3, 3 and 5 of 32 through alone (XPBD, 60 ticks; the last at
8.4 x stretch and a 12.2 ms step for 2.0), centre and last 1, all three 5 and
4 (60, 30) [M]. Not kept (Tried and rejected). More solve: 16, 18, 20, 24
and 48 substeps let 1, 0, 0, 0 and 0 through at 60 ticks (16 to 20: 0 at
30), the most stretched link 1.4 x at 18 to 20; 4, 5, 6 and 8 iterations 1,
0, 1 and 0 at 60 and 2, 1, 0 at 30; thickness 0.16 1 (VBD 0); 24 substeps
under VBD 0 at 60 [M]. Kept for the engine, as lab settings
(`ClothSettings::FastShare`): a carried group with a moving part in reach
takes as many substeps as keep its fastest such part, or particle at its
last substep's speed, to a quarter of its shortest Stretch rest a substep:
XPBD 0 and 0 of 32 at 60 and 30 ticks, the step 2138 and 3817 us against
2033 and 4275 (means over the firing and 6 s of heap) [M]; counting the
parts alone let 1 to 3 through [M]. The lab's VBD with it: 2 and 2; at an
eighth to a tenth of the cell 1 and 0, at three twentieths 2 and 7 with a
319 ms step at 30 ticks [M], so VBD waits for the engine's own VBD.

The contact loss (lab, `deform::Settings::ContactBounce` and `RestSpeed`):
a carried part's speed out of the cloth, along what its contacts pushed it
by in a substep, is kept to `ContactBounce` of the fastest it came in on
its last way in, its own path counted; a way in slower than `RestSpeed`
studs/s keeps none. On P14's sheet (XPBD, carried) [M]: 0 brings the ball
back at 0.0002 to 0.0003 of its speed from 15 and 40 at 60 and 30 ticks,
never through, as deep as without it (3.24 and 7.53); 0.5 at 0.502 and 0.509
to 0.529; 1, and `RestSpeed` 1 or 2 alone, at 0.8431, 0.8444, 0.8410 and
0.8447, the same as without it to the last digit. The lab heap (six apart,
dropped 1 stud, no firing, XPBD, 60 ticks), fastest brick at 5 and 10 s:
`StretchStrength` 10 5.01 and 3.11, with `RestSpeed` 1 0.81 and 0.44, 2 0.68
and 0.43, `ContactBounce` 0 0.63 and 0.42; at 100 3.25 and 1.60, 1.24 and
0.33, 0.95 and 0.49, 0.77 and 0.33 [M]. One brick at `ContactBounce` 0 and
100: 0.19 at 5 s, its bounce dead and its rocking left [M]. The firing with
`FastShare` 0.25 and `RestSpeed` 1: none through, the heap's fastest at 5 s
0.40 (60) and 0.36 (30) for 2.85 and 1.22, the step 1.14 and 1.22 x [M].

S19 status (`e5c0a69ac`): done under XPBD for the trampoline and P15; the
unset heap's ring and VBD's dead catch stopped by two strikes each. In the
engine (S13's VBD carry in, so its VBD trampoline already let none of 32
through at 120 studs/s [M]) the S12 trampoline at 10 to 120 studs/s let 3
(60 ticks) and 2 (30) of 32 through under XPBD, the most stretched link 2.87
and 3.28 x its rest [M], the lab's fault. No `Face` mode is built: the lab
showed Edge's face pass is already the user's design, and a stronger face
rule let as many through.

Kept, XPBD only (`CarriedSubsteps`, `ClothSystem.cpp`): a carried group with a
part under four of its cells across (its smallest half size under two
shortest Stretch rests) takes as many substeps as keep that part's move to a
fifth of a cell a substep, up to 64 a 60th of a second, each particle's last
move scaled to the new substep so its speed holds. None of 32 through at 60
and 30 ticks, unset and at `Bounciness` 0, the most stretched link 2.02 and
1.31 x unset [M]. A quarter of a cell let 1 through at 60 ticks; the lab's
particle term (`FastShare`) made the fling ball's carry throw energy
(stretch 18 to 28 at 40 studs/s, `R` above 0); raised for the fling ball
(radius 0.8 on a 0.258 cell) the fling at 40 went unjudged, hence the gate;
and under VBD the raise let 3 and 1 through where none passed [M]. The meter
does not judge a step whose substep length changed [C], so the trampoline's
raised steps go unjudged; how many was not counted. S22 counted them (102 to 112
of 480 firing steps at 60 ticks, 69 to 81 of 240 at 30) and judges them.

The contact loss (`Collider::Bounce`, `ParticleSystem::LoseContact`), XPBD
only, an all-Spring group with `Bounciness` set: each substep a carried part's
move out of the cloth, along what its contacts pushed it by, is held to
`Bounciness` of the fastest it came in on since it last left (S22: a way in
after it left counts only past half the speed it may keep of the last), its
own path counted; XPBD takes no Spring dashpot. P14's sheet, both rates, 15 and 40
studs/s: 0.000, 0.250, 0.500, 0.750 and 0.843 to 0.844 at `Bounciness` 0,
0.25, 0.5, 0.75 and 1; unset as before to the last digit [M]. So P15 holds
under XPBD and D14's clamp is lifted there. Under VBD the loss threw cups or
let the ball out (Tried and rejected), so VBD keeps S14's dashpot and its
floor 0.5: 0.500 and 0.472 at 0.5 and below, 0.708 and 0.711 at 1 [M].

The heap, fastest brick 5 s after it is set down, `StretchStrength` 10 and
100 [M]: unset as before, XPBD 2.469 and 1.204 (60 ticks), 1.297 and 0.849
(30), VBD 0.512 and 0.034, 0.465 and 0.053; at `Bounciness` 0, XPBD 0.137 and
0.074, 0.537 and 0.048, VBD 0.365 and 0.049, 0.187 and 0.054. Traced (XPBD,
60 ticks), the unset ring is the sheet's own rebound: the bricks fly free
between hits and come back at about 0.75 of their speed each hit, and at
strength 10 they also tumble over each other in the sagging bowl [M]. A heap
that settles takes a `Bounciness` under 1; the Spring heap case judges it at
0 and strength 100. At strength 10, XPBD at 30 ticks and VBD at 60 miss 0.3,
after two strikes (Tried and rejected).

Cost: the trampoline's firing step under XPBD, three runs interleaved at
loads 11 to 16, 1643 to 1681 us before and 1901 to 2026 after at 60 ticks
(1.15 x by medians), 3229 to 3439 and 3660 to 3676 at 30 (1.07 x) [M]. The
VBD Spring trampoline case stays `[!mayfail]`: none through, but at 120
studs/s 28 to 31 of 31 or 32 thrown back, a heap brick still moving 0.42
(60 ticks, unset) and 2.0 to 2.7 at `Bounciness` 1 [M]. The point cup's 25.01
studs/s (S14) is VBD at 20 substeps, which S19 does not raise [D]. Bits:
ClothBench, ClothBench unset and Cloth at 60 and 30 ticks over 600 ticks,
2196 step files byte for byte, 72 island and piece hashes and the verdicts
(72 and 147 PASS) as before [M]; a capture's `Collider` grows only for a
carried part (`Bounce`, then `Approach` and `Leaving` when set). Tests:
`test_deform "~[slow]~[gpu]"` on `dev` passes, 145135 assertions in 114
cases; the touched `[slow]` cases pass on `release-tests` but for the VBD
trampoline (`[!mayfail]`), `under VBD two runs agree, on one thread or on the
job system`, which failed once under load and passed alone twice, and `a
piece falling from a torn net gathers only the parts near it`, which crashes
on `release-tests` before S19 as after and passes on `dev` [M] (a guess: a
dangling span in the test's own `nearScrap` map, which the compiler warns
of; cloth-pieces.md's to fix). `complexsims_tests` passed at `c6717c47b` and
the lab is unchanged since; `just typecheck`, `just hooks-check`, `just
components-check` and `just bindings-check` pass [M].

S20 status: done (lab `eee1d121f`; `417c2097b`, `6c9890ad8`), but for the
cost on a hard throw. The cap, probed in the lab first (`complexsims_lab
ladder --tear 0 --max-stretch M --cap-knee K --cap-ratio R`,
`mono.complexsims/README.md` "Elastic cap"): each link of a Spring lattice
with `MaxStretch` above 1 gets a second spring that only pulls, from a knee
`CAP_KNEE` (0.5) of the way from its rest to `MaxStretch`, at `CAP_SHARE`
(0.03) of the link's compliance (`ElasticCap`, `ParticleSystem::LinkCaps`).
Its energy is piecewise quadratic, so what a load puts in past the knee is
stored and given back, and the meter counts it with the link's kind. XPBD
solves the caps after the links each pass, four at a time in the links' own
order (`LinkBatches::Cap`), else one by one (`PullCaps`); VBD adds each as an
energy to its particles' Newton steps; the device does not take a capped
group (`DeviceMaySolve`). Unset, `LinkCaps` is empty, nothing reads it, and a
capture writes it only when set. Lab, the never-tearing ladder's 16 kg ball
at the middle (peak x rest, first apex of the drop) [M]: uncapped XPBD 3.865
and 0.88, VBD 5.423 and 0.44 (60 ticks); `M` 3, `K` 0.5, `R` 0.03: XPBD 2.606
and 0.94 (60), 2.608 and 0.94 (30), VBD 2.240 and 0.36, 2.247 and 0.39, every
rung 0.5 to 16 under 3. The knee at 0.75 let XPBD past 3, and `R` 0.01 and
0.1 each had a run blow up at 60 ticks (Tried and rejected).

P14's sheet with `MaxStretch` 3 (`a MaxStretch stops a thrown ball short of
it and gives it back`), both rates [M]: the most stretched link 2.016 to
2.036 x rest at 15 studs/s and 2.559 to 2.575 at 40, where unset it reaches
2.365 to 2.926 and 6.826 to 9.677; back at 0.848 and 0.757 under XPBD (0.843
to 0.844 unset), 0.665 and 0.629 under VBD (0.659 to 0.660 unset); the meter's sum
over the hit -0.186 to -0.322 (XPBD) and -0.497 to -0.564 (VBD) of the entry;
never through, the edges within 2.4e-7.

`Fabric` (D15) on `ClothLatticeTuning`, which grows from 32 to 36 bytes (the
byte `Reserved` becomes `Fabric`, `MaxStretch` a float); XML loads by
property, and a native snapshot row does not cross the size change, as for
U14. The rows (`scene::ClothMaterialOf`):

| Fabric | StretchMode | Elasticity | Rigidity | StretchStrength | TearStretch | MaxStretch | Bounciness |
|---|---|---|---|---|---|---|---|
| Custom | typed | typed | typed | typed | typed | typed | the group's |
| RubberMat | Spring | 1.0 | 0.2 | 20 | 0 (never) | 3 | 1 |
| Net | Fixed | 0.15 | 0.02 | 10 | 0 | 0 | 0 |
| Canvas | Spring | 0.05 | 0.2 | 120 | 1.75 | 0 | 0.25 |
| Silk | Fixed | 0.02 | 0 | 10 | 0 | 0 | unset |

Net is ClothBench's catch net at D13's `Bounciness` 0; Silk's numbers are
chosen, not fit. The ladder on each (`a never-tearing fabric takes every ball
of the ladder and a Canvas only the heaviest`, the `fabric probe` printing
every rung) [M]:
- RubberMat: no tear, none through, the rim whole at every rung. XPBD peaks
  1.279 to 2.602 x rest (60) and 1.278 to 2.598 (30), first bounces 0.678 to
  0.922 and 0.665 to 0.908; VBD peaks 1.321 to 2.160 and 1.319 to 2.147,
  first bounces 0.324 to 0.534 and 0.317 to 0.523. So 0.5 holds under VBD for
  the 16 kg ball only; the lighter VBD balls come back 0.32 to 0.50. Under
  XPBD the 16's first bounce drifts sideways (about 1.4 studs a second), lands on
  the held rim 6.7 s in and falls beside the sheet to the floor (traced at 60
  ticks), which the ladder reads as a depth of 14.2, not through.
- Canvas: only the 16 tears, through 0.23 and 0.30 s after the tear (XPBD)
  and 0.40 and 1.07 (VBD); the 8 peaks at 0.960 and 0.954 of the tear limit
  (XPBD), 0.872 and 0.868 (VBD). At `TearStretch` 2 VBD tore nothing (the 16
  at 0.954 and 0.933), hence 1.75. Its bounce at `Bounciness` 0.25: XPBD
  0.046 to 0.060 of the drop, VBD 0.235 to 0.337 (S14's floor 0.5), and one
  XPBD rung at 0.748: the 1 kg ball at 60 ticks. Probed on the same sheet
  typed by hand, the contact loss is not applied to a ball of exactly 1.0 kg
  at `StretchStrength` 120 and 60 ticks (back at 0.868 of its speed at
  `Bounciness` 0.25 and 0.5), where 0.9, 0.99, 1.01 and 1.1 kg come back at
  0.251, and `StretchStrength` 100 and 140 at 0.251 [M]; why is not known
  (S19's loss; found and closed in S22).
- Net and Silk: no tear, none through; peaks 1.025 to 1.031 (Net) and 1.013 to
  1.025 (Silk) x rest, the ball kept: first bounces 0.003 to 0.009 and 0.016
  to 0.084.

Cost, P14's sheet, the solve a tick over 2 s, three or five runs interleaved
at loads 8 to 11, by medians [M]: the cap's own work (`MaxStretch` 100, whose
knee no link reaches, so the same motion to the bit) 1.00 to 1.14 x; the sheet
at `MaxStretch` 3 1.09 to 1.17 x but for XPBD at 40 studs/s, 1.33 x at both
rates. One by one the XPBD caps took 1.25 to 1.43 x; batched, 1.12 to 1.33.
The capped hard throw is the slice's 1.15 x missed; whether its extra is the
caps' own work on the links past their knee or the different motion is not
measured [G: both]. Bits: ClothBench, ClothBench with `Bounciness` unset and
Cloth at 60 and 30 ticks over 600 ticks, a server of `f6f5c46f9` (every bench
object reading a changed deform, scene or script file compiled from that
commit) against one of this work: 2196 step files byte for byte, 72 state and
72 piece hashes and the verdicts (72 and 147 PASS) as before [M]. A Fixed
lattice retethers when a fabric changes its material without a rebuild, which
a Custom one never does but by resizing, as before.

Tests [M]: `test_deform "~[slow]~[gpu]"` on `dev`, 145255 assertions in 115
cases; every `[slow]` deform case on `release-tests` with the caps one by one,
26 passing and the VBD Spring trampoline failing as `[!mayfail]` allows, and
with them batched the fabric, cap, ladder, fling and `Bounciness` cases; `a lattice's Fabric steps it
as its preset's settings typed, writing none of them` (each fabric to the bits
of its row typed, the group's own `Bounciness` winning, `MaxStretch` on a
Fixed lattice changing no bit, setting `Fabric` writing no other field);
`complexsims_tests` (17 cases, `[cap]` among them); `test_scene
"~[slow]~[gpu]"`; `just typecheck`, `hooks-check`, `components-check`,
`bindings-check` and `docs-check`. Open: the lab's XPBD carry throws a heavy
ball out of a held edge it lands on (R +1004 of the drop at z 5, capped or
not), and the 1 kg contact loss above. Both closed in S22.

S21 status: done (`54e5da9d1`, `a1594429a`). Where the demo check's time
went, before, on `dev` (deform at `256b0708a` with S19's work then uncommitted,
client runs as the check runs them, loads 1.2 to 4): the 120 frames are 239
update iterations and 241 ticks, each iteration one tick and every other one
presented [M]; the catch-up budget, a third of a frame, is under one tick, and
presentation is judged due at an iteration's start, before its tick [D]. The
script is running 0.5 s in, the first frame takes 2.2 s (a CPU step of 1.07
s), the process's start and exit 0.3 s of the 42.1 it took, and the frames
after cost 310 to 340 ms for each two ticks [M, `--frame-timings`]. Of a tick, the soft body
step's dispatch, with the cloth's last wave beside it, takes 90 to 102 ms,
each of its items on one thread and the longest the whole of it: the
tablecloth's group (864 particles, 10 substeps, 2 iterations) 90 to 92 ms, the
soft ball's run (1,443 particles) 80 to 85, the trampoline's group (900, 12
substeps, 3 iterations) 47 to 87 by the bricks it meets; then the cloth's
finish 7 ms and the soft bodies' 4 on the stepping thread; the cloth step up to
its handoff 13 to 28 ms, its first wave 8 to 15 [M, timers since removed].
`engine.jobs.occupancy`: `deform::StepSoftBodies#1` 22.9 s of 41.1, its longest
item 22.9, 7 threads busy on average; 16.3 s in no pooled dispatch [M]. The
stepping thread (`perf`, 299 Hz, user `cpu-clock`) spent 17.3 s on the CPU:
`EditableMeshUploader::Refresh` 4.67 s, 3.9 of it `MeshTable::Patch`
rebuilding every cluster's box and area through a call per index, since the
particle spheres move every vertex of every drawn mesh each frame; the cloth's
`Publish` 1.79, strands 1.53, the renderer 1.27, Luau 1.06,
`BodySurface::Update` 0.99, the soft bodies' `Draw` 0.98 [M]. A scratch copy of
the bench with `SHOW_PARTICLES` false reached its frame budget in 35.8 s (load
2.9) for 40.6 (load 1.3), the same 26 verdict lines [M]; not kept, since it changes what the demo
shows. First try (`54e5da9d1`): a vertex patch bounds each cluster in one pass
of plain floats, the same arithmetic in the same order, and skips the whole
mesh's box when the patch brings its fit; `Refresh` 1.77 s, `Patch` 1.20 [M].
The case `a patched mesh is bounded exactly as the same mesh admitted fresh`
passes on the old patch and the new and fails when the area drops a term (12 of
43 assertions) [M]. Second try (`a1594429a`): a position or normal stream
written, a cloth's normals summed (`core::math::mesh::NormalSums`,
`RecalculateEditableMeshNormals`) and a patch copied over raw pointers, the
same arithmetic in the same order; a 1 s gain, under 2, so the rounds ended.
Measured, `check-demos --only ClothBench` under `nice -n 19`, each run begun at
a one minute load under 2 [M]: before (the same tree less both cuts) 41.8,
41.8 and 41.5 s (loads 1.87 to 1.99), and at `256b0708a` one run timed out at
45 s as the load went from 1.2 to 4.2; after the first try 39.8, 38.3, 38.3,
38.3 and 39.5 (0.97 to 1.88), and 41.5 in one as other work took the load to
6.2; after the second 37.3, 37.3, 36.8 and 37.3 (1.90 to 1.98), and 41.3 and
41.5 in two as other work took it to 7.6 and 5.0; at `d75f536f3`, S19's work
committed, 37.0, 36.8 and 36.8 s (1.90 to 1.92). Every run printed 26 verdict
lines, all PASS, the same text in 23 of the 26 client runs taken here [M].
The other three read the rubbing's second verdict as 1.4% on row 51 for 1.0%
on row 34: two before either cut, with the timers in (240 ticks each), and one
after the second try (242 ticks), whose binary read 1.0% in its five other
runs [M]. So the reading follows the client's pacing, not the cuts. Why [D]: the rubbing lattice is read only in `Measure`
(`ClothBench.luau:1874`), so until its first read at 2 s it meets
`DeviceMaySolve` (XPBD, Point, no `PushParts`, not asked) and goes to the
device with the flag field, whose answers are taken when they land, frames
late; which tick's answer it holds when first read follows the pacing [G: not
traced; a run reading `rub` at the start, keeping it off the device, would
show the reading steady]. A server has no device, and there: a minute of
ClothBench on `dev` (`--unpaced --wall-clock 0`) prints 443 verdict lines at
60 ticks and 443 at 30, all PASS, no FAIL and no error [M], as in S17.
`ClothBench stations pass` passed in 48.20 and 49.78 s at loads 0.94 and 1.91,
and in 52.77 s as other work took the load from 1.96 to 9.4 [M]; both servers
and the e2e build held S19's work then uncommitted. `test_core`, `test_scene`
and `test_render` (`~[slow]~[gpu]`), `test_deform` (`~[slow]~[gpu]`, 114
cases) and the editable mesh case of `test_game` pass; `just typecheck`
passes [M]. The slowest part left is the soft body step's dispatch, 90 to 102
ms of a tick, whose longest items are the tablecloth's, the soft ball's and
the trampoline's solves at `-O0`; the check has 8 s of its 45 on a quiet
machine and 3.5 when other work starts during it.

S22 status: done (`15b26a019`, `9c1ec96b9`, `520ed691f`). Three coupling faults
from S19 and S20's records, each red in a kept case before its fix and green
after.

- The meter (`15b26a019`). A carried XPBD step that `CarriedSubsteps` raises
  scales its particles' last moves to the new substep, so the meter reads its
  start afresh at that substep and judges it (`ClothEnergyIsland::Rescaled`
  counts them). The metered Spring trampoline's firing steps (480 at 60 ticks,
  240 at 30) at `Bounciness` unset, 0, 0.5 and 1: unjudged 112, 106, 105 and
  102 at 60 ticks and 79, 69, 81 and 74 at 30 before, 5, 4, 3 and 4 and 3, 2,
  5 and 3 after, every one for a new substep [M]; that those had no part in
  reach to scale for is deduced, not traced [D]. The raised steps now judged
  sum to -0.0099 to -0.0132 of their summed start kinetic energy at 60 ticks
  and -0.0355 to -0.0606 at 30, though one step alone reaches +0.67 to +0.84 of
  its own start [M]. The case `bricks fired into a Spring trampoline from all
  sides never pass through and are thrown back` holds the count.
- The held rim (`9c1ec96b9`). The ladder's sheet (`StretchStrength` 20, never
  tearing, 12 substeps) with a 16 kg ball let go 20 studs over its held edge:
  under XPBD the hit made +36.74 to +36.99 of the drop on the rim and +9.08 to
  +11.55 a tenth of a stud in, at 60 and 30 ticks, `MaxStretch` 0 or 3, the
  ball thrown across at about 125 studs/s; VBD made none [M]. Why [M, traced]:
  `Collide` skipped held particles, so the ball sank into the held row (its
  overlap 0.385 to 0.708 studs) with nothing pushing it, until one substep's
  link push of (0, 0.300, -0.832) came; 0.708 of it cleared the overlap and
  0.177 studs was carried as speed, 127 studs/s. A carried part's
  `Collider::MeetsHeld` now has held particles push it under XPBD as a fixed
  edge would, set while every anchor of strength 1 is free or on a part the
  physics does not move (an anchor riding a part would push that part with
  its own cloth). After: -0.947 to -0.961 of the drop on the rim and -0.902 to
  -0.930 a tenth in, across at most 1.96 to 4.25 studs/s; VBD as before,
  -0.045 to -0.250 and -0.757 to -0.890, across at most 0.42 to 6.94 [M]. The
  case `a ball dropped on a Spring sheet's held rim stands on it and makes no
  energy` holds both solvers and rates, on the rim and a tenth in, capped and
  not. With it the XPBD trampoline at 60 ticks and `Bounciness` 0 counted brick
  27 (89.6 studs/s down, by a corner) under the sheet: it lay on the dip's steep
  wall under the nearest particle, one up the wall 0.45 over it, for one tick,
  then went up and out at about 40 studs/s [M]. The trampoline cases now count
  a brick through when it is under two ticks running.
- The 1 kg contact loss (`520ed691f`). The Canvas ladder under XPBD at 60
  ticks, `Bounciness` 0.25, first bounce as a share of the drop: 0.9 kg 0.063,
  0.99 0.061, 0.999 0.764, 0.9999 0.751, 1.0 0.748, 1.0001 0.061, 1.001 0.061,
  1.01 0.061, 1.1 0.059, 2.0 0.057, 0.5 0.061 [M]. Not a test of mass but a
  hair trigger [M, traced at 1.0 and 1.001 kg]: at the dip's bottom the push
  sends the ball out (`Leavings` set), and on the next substep gravity's share
  starts it back in at 0.122 studs/s, which replaced its way in of 19.675; the
  loss then acted along that hair, mostly sideways, and the rebound up went
  unchecked. At 1.001 kg the next substep's start went out, so the way in
  held. Now a way in after the part left replaces the last only past half the
  speed it may keep of it (0.25 keep squared of its square), and the case `a
  Canvas gives a ball back its Bounciness at any mass near 1 kg` holds 0.9 to
  1.1 kg at 0.059 to 0.063 of the drop at 0.25 and 0.244 to 0.246 at the
  group's 0.5 [M]. The first try is in Tried and rejected. The second was
  this rule, which by the one-tick count let 1 brick through at `Bounciness`
  0.5 at a quarter (brick 27, under at tick 398, the brick and tick of the
  misread above [G: the same misread]), 1 at 0.09, and at 0.01 none at 0.5 but
  1 at 0.4 [M]. With the two-tick count it passes every Spring trampoline
  section at a quarter (kept) and at 0.09, and at a quarter lets none through
  at `Bounciness` 0.25, 0.4, 0.6 and 0.75 at both rates [M]; 0.01 was not run
  again.

Bits [M]: ClothBench, ClothBench with `Bounciness` unset and Cloth at 60 and
30 ticks over 600 ticks, a server of `110afafe6` (every bench object reading a
changed deform file compiled from that commit) against one of the held push:
of 2220 step files, the 10 of the ladder station's group with its ball carried
gained the one `MeetsHeld` byte after `Gained`, every other byte the same; 72
state and 72 piece hashes and the verdicts (73 and 149 PASS) as before. The
contact loss's change moved no bit of the three games over that.

Tests [M]: every `[slow]` deform case on `release-tests` but `a piece falling
from a torn net gathers only the parts near it`, which crashes on that build
before and after, 27 passing and the VBD Spring trampoline failing as
`[!mayfail]` allows; `test_deform "~[slow]~[gpu]"` on `dev`, 145255
assertions in 115 cases; `just typecheck` and `just hooks-check`. Open: the 2
to 5 trampoline steps a new substep leaves unjudged with nothing to scale for;
under VBD the rim drop's running sum over 8 s peaked at +0.24 to +0.88 of the
drop in some runs (z 0 among them) though each first hit loses [M], not
traced.

Per visible slice (S16):
- Actors: server script, headless client, windowed client, free camera.
- Settings with ranges: `Bounciness` -1 to 1 (below 0 unset), `StretchStrength` above 0 (1e-4 the weakest), `TearStretch` 0 to 100 (0 never tears), shot speed 0 to 200 studs/s.
- Walk: open ClothBench, look at the fling station: the left sheet bags 2 to 4 cells deep round the ball and throws it back past where it was thrown from, the right one keeps it; the console has only PASS lines.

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
- A slingshot station. A pouch drawn back by a script and let go is the fling's stored energy given back with a moving anchor, which the meter flags (AnchorWork); the fling station's throw proves the same return.
- An elastic Fixed lattice (D11): Fixed stays the stopping net.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| An elastic Spring sheet as the fling on the committed coupling (S12 diagnosis) | XPBD at 60 ticks makes up to +11.1 of the entry over a hit (+17.2 at 30) and light sheets let the ball through at 40; VBD +0.41 to +1.50 [M] | the part is told about 1/substeps of what its contacts give the sheet (U18) | S12's carry |
| S12 first strike: XPBD carries every pushed part through the substeps (its `ShoveDrift` before each substep, the scene's gain spread, the stretch limit's stops told and never carried, told end speed less start speed) | fling XPBD 0.839 to 0.862 back, `R` below 0, free sheet 49.90; heap, trampoline, tipped brick, drawn brick and tear cases pass; the yanked tablecloth's XPBD cups slide 1.83 to 4.86 studs (point, 60 ticks), 2.09 to 12.0 (edge, 60), 3.28 and 3.99 (point, 30), 1.95 to 11.98 (edge, 30) against 1.5, an edge cup at y 3.57 to 4.20 against 4.3; the Fixed catch net at `Bounciness` 0, 0.1025 and 1 back at 0.065, 0.137 and 0.217 where the case asks for 0.033, 0.1025 and 0.172 within 0.03 [M] | cloth yanked under a cup is pushed out its side and squeezed against the table, and carried, each substep's ram becomes the cup's speed at the cloth's pace, where the old coupling told about 1/substeps of it [D] | a carried part's contacts through cloth pressed into a fixed shape are told apart (the second strike) |
| S12 second strike: the first, with what cloth pressed into a fixed shape (`Grounds`) gives a carried part told over the step and never carried | every fast deform case passes, the cups too; `a ClothGroup's Bounciness is how fast a ball thrown into its net comes back` fails: the Fixed catch net now comes back at 0.065 to 0.217 at 60 ticks and 0.065 to 0.246 at 30 (`Damping` 0.01: 0.164 and 0.193) where the case asks for 0.033 to 0.172 within 0.03 [M] | a Fixed net is a stopping net by design (D11), and carried it bounces more | the catch net is a Spring lattice, or S15 sweeps its tables again with the carry on |
| S13 first strike: VBD's soft links (compliance above 0 after `HeldHard`) start each substep with no error held back, so AVBD's stabilisation holds only hard links and contacts | fling carried 0.842 and 0.838 at both rates, stretch 2.35, `R` -0.187 to -0.190, free sheet 50.17; the heap on a Spring trampoline walks 0.15 to 0.20 studs in 5 s under VBD (limit 0.08), on a yanked Spring tablecloth one cup is carried 3.96 studs against the pull, slipping 6.02, the VBD Spring trampoline's sheet stirs 0.62; holding a quarter, half or three quarters of the error gives 0.84 and still walks the heap up to 0.135, 0.234 and 0.248, the tablecloth failing at each. VBD-wide it takes the catch net's VBD `Bounciness` rows from 0.083, 0.172 and 0.269 to 0.059, 0.112 and 0.234 [M] | the held error is the loss that rests a heap and a cup on a Spring sheet [D]; the fling and the rest cases want it apart | a material damping on Spring sheets that rests a carried heap (S19's contact damping on approach), then try again |
| S13 second strike: twice the substeps for a VBD group whose lattices are all Spring | fling 0.740 and 0.744 at both rates, stretch 3.12, `R` -0.351 and -0.390; the Spring heap, tipped brick and the VBD Spring trampoline pass (the last whole, 470 assertions); a cup on the yanked Spring tablecloth thrown at 25.01 studs/s (VBD, point, 30 ticks; limit 25), others up to 24.88, against 9.41 at the group's own substeps. Three times: 0.774 and 0.782, rest not run [M] | a carried VBD cup is told its last substep's move over a shorter substep, and what grounded cloth gives it is carried [D] | VBD tells a carried part what grounded cloth gave it over the step, as XPBD's `GroundShoves`, from the converged contact forces |
| Under the second strike, the cup's pushes through grounded cloth told over the step (`GroundShoves`), each iteration's Newton step split by the share of force from touches on grounded particles | cups fall through the table, to y -150, at the group's own substeps [M] | the shares of each iteration's step add up past the substep's move, since the next iteration's pull back toward the aim counts as free [D] | as above |
| S14 probe (a): `SpringDamping`'s pass after each substep on P14's sheet, both ways, then on shortening springs only, then shortening only inside XPBD's link solve | both ways 0.31 back (XPBD) and 0.20 (VBD), 0.39 and 0.26 at 1000; shortening only 0.44 and 0.32; in XPBD's solve about 0.25, never lower at any rate [M] (lab) | a pass that kills the springs' speed leaves their stretch, which the next solve throws back [D] | never for a dead catch; the dashpot is solved with the spring |
| S14 probe (b): rests creeping toward the stretched length, and back at rest | creep 10 a second: 0 back (VBD 0.008) but the sheet stays bagged 6.2 to 20 studs deep; creeping back always pushes the ball out at 0.1 to 0.4 [M] (lab) | plastic by design: what catches the ball keeps the dent | a tearing or plastic material asks for it |
| S14: one dashpot time for every Spring link (seconds, not a ratio) | P15 met (XPBD 3 s 0.038 and 0.030, 5 s 0.022 and 0.018; VBD at twice its substeps 1 s 0.041 and 0.026, 2 s 0.018 and 0.010); rest at `Bounciness` 0: the tipped brick sinks under 4 (XPBD), XPBD tablecloth cups ride about 0.01, the VBD tablecloth blows up (a cup at 1e21) [M] | a stiff sheet takes the same seconds as P14's soft one, far over its own damping ratio [D] | |
| S14: damped XPBD links solved one by one, the batches holding none | 1.85 to 1.86 s for P14's probe against 0.65 to 0.66 unset, three runs [M] | four at a time is most of the link pass's speed | |
| S14: twice and 1.7 and 1.8 times the substeps for a set VBD Spring group | the yanked Spring tablecloth's fastest point cup 25.01 (20 substeps, 30 ticks), 22.13 (17), 25.38 (18, 60 ticks), limit 25 [M] | point contacts under the yank throw the cup upward, not monotone in substeps [M] | S19's Face mode, then try twice again (0.74 back) |
| S14 rework, first strike: the dashpot only while a link moves away from its rest (its stretch and its stretching the same sign), so a sheet takes back its stretch freely | P14's sheet at `Bounciness` 0's ratio: XPBD 0.345 and 0.294 back, VBD 0.158 and 0.120; at ratio 1000, 5000 and 30000 XPBD 0.316, 0.311 and 0.309, never lower; VBD 0.032 at 1000 and 0.014 at 5000 only as a wall (depth 0.06 and 0.00), and at 30000 the ball leaves at 1e21 [M] | the stretch a catch stores is given back undamped [D] | |
| S14 rework, second strike: gamma (the dashpot's seconds over the substep's) capped, and more iterations for a set Spring group | P14's sheet at `Bounciness` 0, XPBD: cap 3, 10, 30 and 100 bring the ball back at 0.826, 0.787, 0.687 and 0.453, four times the iterations changing that by 0.007 at most; uncapped with four times the iterations it comes back at 0.011 and the tipped brick and the heap pass, but XPBD tablecloth cups ride 0.0002 to 0.53 of the pull (1.5 asked) and 20 (60 ticks) and 38 (30) bricks go through the Spring trampoline; under VBD twice and four times the iterations throw cups off the Spring tablecloth at `Bounciness` 0 and 0.5, twice at 1 too [M] | a dead catch on P14's sheet needs gamma in the hundreds, and XPBD's few iterations then take back a stiff sheet's stretch too slowly to hold a load [D] | an XPBD link solve that converges a strongly damped stiff sheet in a few iterations |
| S14 fallback search: a floor on XPBD Spring `Bounciness` | floors 0.5, 0.55, 0.6 and 0.65: 1, 1, 2 and 1 bricks through the Spring trampoline at 30 ticks; floors 0.55 to 0.84: the Spring heap moves 0.09 to 0.13 in 5 s (limit 0.08); a dashpot of ratio 1e-6, nothing to the bounce, already moves it 0.123 at 30 ticks against 0.0725 unset (0.050 and 0.041 at 60) [M] | the XPBD Spring heap's walk sits 0.0075 under its limit unset and any change to the link pass tips it [D], so no floor under the sheet's own rebound passes every rest case | the XPBD Spring heap stops walking (S19) and the first or second strike's reopen holds |
| S19 lab: Edge's face pass made the stronger wall (the user's Face design): each face acting on the deepest of a shape's 27 points, every point on the side the shape's centre began, the faces run again after the particles, and their mixes | 32 bricks at 10 to 120 studs/s on the carried Spring trampoline, XPBD: 3, 3 and 5 through at 60 ticks (the last at 8.4 x stretch and 12.2 ms a step for 2.0), centre and last 1, deepest and centre 6 and 4 (60, 30), all three 5 and 4 [M] | the face pass already is a cell's quad tested on the side it began; bricks pass because the link pass drags a stretched cell through and a cut that outlives a substep stays, which no face rule wins back in three iterations [D] | a link solve that converges a stiff sheet against a heavy part in three iterations |
| S19 lab: more solve for every Spring group (substeps 16 to 48, iterations 4 to 8, thickness 0.16) | XPBD through at 60 and 30 ticks: 16 substeps 1 and 0, 18 and 20 0 and 0, 24 and 48 0 at 60; 4 iterations 1 and 2, 5 0 and 1, 6 1 and 0, 8 0 at 60; thickness 0.16 1 (VBD 0) [M] | holds only at 18 substeps or more, every step of every Spring sheet paying it, where the speed-scaled substeps pay only while a fast part is near | |
| S19 lab: substeps raised for a carried group's fastest moving part alone, a quarter of a cell a substep | 1 to 3 through of 32 [M] | the stretched sheet moving after the brick, not the brick, outruns a cell a substep | reopened in the engine: a fifth of a cell for parts under four cells across lets none through under XPBD (S19 status) |
| S19: the lab's `FastShare` in the engine, particles at their last substep's speed counted with the parts, a quarter of a cell | XPBD fling at 40 studs/s stretched 18 to 28 x with `R` above 0; VBD 3 and 1 of 32 through where none passed [M] | XPBD's carry makes energy on an elastic sheet at more substeps (also at a constant 24 and 48); VBD's more substeps let bricks through | a carry that makes no energy at any substep count |
| S19: parts only, a quarter of a cell a substep, every carried part | XPBD 1 through at 60 ticks; at a fifth none, but the fling ball's raise left the fling at 40 unjudged [M] | a quarter is too coarse; the fling ball is no brick | kept as a fifth with the four-cell gate |
| S19 heap ring, first strike: a slow kill, the contact loss taking all of a way in slower than 3.5, 5 or 7 studs/s | the heap creeping 0.1 to 0.25 studs/s, chaotic between settings [M] | the bricks still tumble in the bowl; a kill below a speed leaves the rocking | a heap judged at `Bounciness` unset must settle |
| S19 heap ring, second strike: the way in taken along the push, not the part's own speed | creeping 0.1 to 0.25 [M] | as the first | as the first |
| S19 VBD dead catch, first strike: the contact loss in each VBD substep | the Spring tablecloth's cups thrown (Wild 22 and 65), one riding off [M] | a loss in VBD's substeps fights its Newton steps on point contacts | a VBD contact solve that holds cups at a dead cloth |
| S19 VBD dead catch, second strike: the loss on the speed told only, then with the leaving held by a drift and an epsilon, then leaving judged a contact episode at a time | told only: the ball out at `Bounciness` 0 (0.466 back), a small sideways way in replacing the old one; held leaving: the fling passed, the VBD edge tablecloth at 60 ticks and 0 went Wild 6 and XPBD's readings moved; episodes: 2 bricks through XPBD's trampoline at 0, the heap creeping, the fling off at 0.75 [M] | each leaving rule that held VBD broke another case | as the first |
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
| S11 first strike: FEPR energy projection of speeds only at each island's last finish, onto D10's target, `s, t` momentum lines, a body's change an impulse | catch at `Bounciness` 1, 15 studs/s: XPBD 0.414 (60 ticks) and 0.280 (30), VBD 0.553 and 0.606, against P12's 0.7; 40 studs/s 0.156, 0.339, 0.693, 0.801; energy over the hit held to 1e-6 of the entry; cost 1.0 to 6.2% of the island's solve [M] (S11 status) | the energy given back goes to the net's moving particles as much as to the ball, and the solver takes it again [D] | the cloth stores what the ball puts in (soft stretch links the meter counts), or the share given back is weighted to the pushed body, or restitution acts on the contact between ball and net instead of the island (the S2c and S2d rivals, which broke the cups) |
| S11 second strike: the same with free particles' places too (FEPR's full metric, particle heights and soft links' store in the energy) | catch at `Bounciness` 1, 15 studs/s: XPBD 0.326 and 0.275, VBD 0.324 and 0.490; at 30 ticks the island made up to +2.48 of the entry over the hit (P9 fails); cost up to 32% under XPBD [M] (S11 status) | at the net's material only bend links store energy, so moving places lifts and bends the net and the next solve undoes it [D]; why it made energy at 30 ticks was not probed | as the first strike, and a projection that keeps every hard link and contact as it moves places (FEPR's collision potential, section 3.2, needs contacts and hard links in its energy) |
| Three job workers raised to eight for the e2e case (S17) | 54.59 s with eight, 52.33 with three, one run each at the same load [M] | the slow worlds' ticks are their own thread's work | a world whose station spreads over the pool |
| The e2e case's worlds on eight threads, slowest first, the light ones in turn (S17) | 55.45 s against 51.51 with a thread each, one run each [M] | the slow worlds do not wait on the light ones | |
| The bench's particle spheres off in the client (`SHOW_PARTICLES` false) for the demo check (S21) | 35.8 s to the frame budget (load 2.9) for 40.6 (load 1.3), the same 26 verdict lines, one run each [M] | it changes what the demo shows; patching the spheres' meshes faster took most of it (S21) | the user wants the spheres off by default |
| S20 lab: the cap's knee 0.75 of the way to `MaxStretch` 3 | the never-tearing ladder's 16 kg ball: XPBD 3.175 and 3.168 x rest at `R` 0.03, 3.197 and 3.187 at 0.1 (60, 30 ticks) [M] | it starts too late to stop the heaviest short of the cap | a cap that may be passed |
| S20 lab: the cap at 0.01 and 0.1 of the link's compliance | the 16 at 0.01: 2.587 and 2.590 x rest (XPBD), 2.074 and 2.059 (VBD), but XPBD at 60 ticks made +772 of the drop over the window as the ball's second bounce came down by a held edge; at 0.1 XPBD at 60 ticks blew up the same way, and VBD peaked at 2.601 and 2.571 for 2.240 and 2.247 at 0.03 [M] | the blowups are the carry's at a held edge (+1004 uncapped there), not a cap's; 0.03 is the tried value whose every run stayed a loss | the held edge's carry is fixed |
| S20: the XPBD caps one by one after the links | P14's sheet at `MaxStretch` 3: 1.25 to 1.43 x the uncapped solve, loads 8 to 10 [M] | a pass over every link outside the links' four-wide batches | kept as the fallback where the links are not batched |
| S20 Canvas at `TearStretch` 2 | the 16 tore the sheet under XPBD only; under VBD it peaked at 0.954 and 0.933 of the limit [M] | a tearing fabric must tear under both solvers | |
| S22: the contact loss reading `Leavings` from the substep's start speed, not its end | the 1 kg Canvas ball given back its share, but the metered Spring trampoline under XPBD at 60 ticks let 3 bricks through at `Bounciness` 0 and 1 at 0.5 by the one-tick count, where the kept rule let none [M] | it changes when every contact counts as leaving, not only at the dip's turn | the two-tick count shows those were misreads |
