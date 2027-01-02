# complexsims

`suites/` holds the tests and benchmarks of the engine's physics and deform
modules. They run against the engine's own solvers:

```
just sims-test                     # both suites, without [slow] cases
just sims-test deform "[tear]"     # one suite, any Catch2 filter
just sims-test deform "[sims]"     # the long cloth cases, which no `dev` test runs
just bench suite.engine.deform.bench.cloth-solvers --preset sims-bench
```

The rest of this file is about the lab, which steps a copy.

# The cloth lab

A standalone cloth lab. It steps a copy of deform's particle solvers (XPBD and
VBD), energy meter and lattice builder against a toy rigid world, so that cloth
questions can be asked and measured without building the engine.

The lab is not part of the engine build. The root CMakeLists.txt, the Justfile
and the engine presets know only `suites/`.

**The toy rigid world is not the engine's AVBD physics.** It is gravity,
semi-implicit Euler, quaternion turns and a sphere or box against a ground plane
with Coulomb friction. Numbers that depend on how the rigid side moves between
cloth steps (the "between" share, how deep a ball goes once it is through, the
floor bounce) are expected to differ from the engine. Numbers decided inside the
cloth step (the solvers, the stretch limit, the coupling, the meter) are the
engine's code.

## What is copied

From commit `e5eed33a9` (deform's `src` and `include` are unchanged since
`e98dd47b2`):

- `deform/`: ParticleSystem (XPBD), VertexBlockDescent, OffsetContact,
  StepEnergy, Lattice, LinkBatches, NearLists, SelfGrid, ShapeCodes, and the
  headers they pull in. Verbatim, except:
  - `Bounciness.hpp` takes `SolverKind` instead of `scene::ClothSolver`.
  - `ParticleSystem.hpp` adds `Settings::CarryPushed` (lab only, default off).
  - `ParticleSystem.cpp` reads `CarryPushed` (see "Coupling modes").
- `core/`: the math and types they read (Segments, Triangles, Shapes, Four,
  Vector3, Vector2, CFrame, AABB, Ray), verbatim.
- `core/include/engine/core/Assert.hpp`: a local `ENGINE_ASSERT`.
- `parallel/include/engine/parallel/Jobs.hpp`: a serial stand-in with the same
  call shape. `Jobs::For(count, grain, body)` calls `body(0, count)`.

With `CarryPushed` off, the copied code gives the results the engine gave at that
commit, and the catch rows below match it to the printed digits. The engine has
changed since: do not read a lab number as the engine's at HEAD.

## The port of ClothSystem (lab/Cloth.cpp)

`Cloth` ports ClothSystem's group step (gather colliders, step, apply impulses,
meter energy as an island) onto plain `Body` structs. Each change is marked
`Port:` in the code:

- Every body is a gather candidate; there is no physics index. The bound is
  `|Half|`.
- No assemblies, so every pushed body turns on its own.
- `ApplyImpulse` becomes a plain change of velocity and spin.
- `Release(index)` frees one anchor in place. The engine rebuilds the group when
  anchors change. The meter reads the next step's start again (the freed
  particles now hold energy) and judges it unless tethers moved. A Spring sheet
  still goes unjudged on that step when its pins change its tuning
  (`PinnedStretch`), as the slingshot's does.
- One lattice per cloth, no seams.
- Left out: islands, the device path, the inertia block, DeformColliders, script
  pins and drawing.

The energy island (`EnergyIsland`) keeps the engine's terms, including the
overlap place, and judges a step as the engine does (metered, counted, weighed).
The hit window is the engine's: Rate + 1 steps from the first step that tells
the ball something.

Rigid gravity is 9.81 (the engine's `scene::Gravity` for parts) and cloth
gravity is 196.2, which was the engine's default when the lab was made. The
engine gives new cloth 9.81 since v0.28. The numbers here, and the suites through
`suites/deform/tests/HeavyCloth.hpp`, stay at 196.2.

## Coupling modes (`--coupling`)

- `today`: the engine as committed. Pushed bodies hold still through the
  substeps, and each step tells them `Told x m / dt` once.
- `carried`: `Settings::CarryPushed`. XPBD moves and turns each pushed body by
  what it was told so far before each substep, takes overlaps only on the first
  substep, and ends with the impulse `ShoveDrift x m / h`. VBD already carries
  its shoves; with the flag it also ends with the carried speed rather than
  `Told / dt`.
- `subticks`: today's code, stepped one substep per call with the rigid world
  stepped between them. It is the reference the carried mode should match.

## Pieces (`lab/Pieces.cpp`)

See "Pieces" in `docs/engine/CLOTH.md`. A piece is a set of particles that
whole links still join, named by its lowest particle index. `FindPieces` is a
union-find over the links in link order that keeps the lower root, then one
pass that gives each particle its root, so the labels depend only on which
links are whole. Two rules:

- `Holds`: whole Stretch, Shear and Seam links, the engine's `Holds` in
  `ParticleSystem.cpp`.
- `StretchSeam`: whole Stretch and Seam links only. A tear leaves a Shear link
  whole only when a way round it over cell sides is whole (`TearAcrossCuts`),
  so the pieces are the same. The tests measure this on every tear tick (U1),
  so this is the rule the lab uses.

The lab cannot hook `ParticleSystem::Step`, so `PieceWatch` runs the finder
after a tick in which `Cloth::TornLinks()` changed, and once as built. The lab
has no Mend. A piece is held when an anchor or a zero inverse mass holds one of
its particles. This is read when asked (`ListPieces`), because the lab's
anchors get to the system only when each step starts.

A run that tears prints one line for each tick that tore, and a line at the
end: the piece count, how many are held, and the eight largest pieces with
their size, held or free, and id.


| name | what |
|---|---|
| catch | the engine's catch net (ThrowIntoNet): a ball of mass 1 thrown at 15 (or `--speed`) into a Fixed net |
| fling | P14's sheet: Spring, strength 1, mass 1, SpringDamping 0, held on four sides, closed, weightless, no floor |
| trampoline | a 10 x 10 Spring sheet at y = 15, ball thrown down at 40 from y = 18, ground at 0 |
| ladder | the trampoline's sheet at StretchStrength 20 and TearStretch 3.55, over a floor the cloth meets; a ball of `--ball-mass` (1) let go at rest 20 studs over it; see "Weight ladder" |
| slingshot | a Spring band 4 x 1.6 (mass 1) held at both ends; a handle pulls the pouch until each side is `--pull` x (default 3) its rest, a 1 stud ball (mass 1) is seated in the V at rest, a quarter second later the pouch lets go |
| tear | the engine's tear test: TearStretch 1.35, an anchored ball driven at 80 |
| free | an unanchored Fixed 4 x 4 sheet (mass 2.89), weightless, a ball of mass 5 at 10, 8 substeps; also prints the engine's bare-particle free sheet probe |
| swing | a held sheet swinging with no ball, closed, for 600 ticks |

Every scenario has an energy window and a scale for its split:

| name | window from | scale |
|---|---|---|
| catch, fling, trampoline, free | the throw | the ball's kinetic energy as thrown |
| ladder | the drop | the ball's drop, m x 9.81 x 20 |
| slingshot | the release | the band's elastic energy at the start of the release step |
| tear | the drive | what the driven ball put in: the remainders of the steps the meter cannot judge, by difference |
| swing | tick 0 | the sheet's mass x 196.2 x the 2 studs its centre can fall (392.4) |

## Build and run

Builds go in `.cache/build/complexsims`, never in the engine's preset trees. Run
from the repo root at low priority:

```
nice -n 19 ionice -c3 cmake -S mono.complexsims -B .cache/build/complexsims -G Ninja \
  -DCOMPLEXSIMS_VIEWER=ON -DCOMPLEXSIMS_TESTS=ON
nice -n 19 ionice -c3 cmake --build .cache/build/complexsims -j 4
.cache/build/complexsims/complexsims_tests
.cache/build/complexsims/complexsims_lab catch --solver vbd --rate 30
.cache/build/complexsims/complexsims_lab fling --coupling carried --speed 40
.cache/build/complexsims/complexsims_lab --table
```

`complexsims_lab --help` lists the flags. The main ones:

- `--solver xpbd|vbd`, `--rate 60|30`, `--ticks N`, `--substeps N`,
  `--iterations N`, `--coupling today|carried|subticks`.
- Material: `--mode fixed|spring`, `--strength`, `--mass`, `--spring-damping`,
  `--elasticity`, `--damping`, `--winddrag`, `--friction`, `--bounciness`,
  `--tear`, `--thickness`.
- Stage toggles: `--no-limit` (no stretch limit), `--no-tethers`, `--closed`,
  `--weightless`, `--floor`, `--held-below`, `--unmetered`.
- Ball: `--speed`, `--spawn D` (how far in front of the net it is made),
  `--pull P` (slingshot), `--ghost-ball` (the ball passes through the cloth),
  `--ball-mass M` (trampoline, ladder), `--drop-at Z` (the ladder's ball let
  go Z studs along z from the sheet's middle, toward a held edge at 5).
- S20's elastic cap (see "Elastic cap"): `--max-stretch M`,
  `--cap-knee K` (0.5), `--cap-ratio R` (0.03).
- Output: `--every N` (a row every N ticks, marked "not judged" where the meter
  could not judge it), `--csv FILE` (every tick), `--table` (all the tables
  below, about a minute), `--sling-table` (only the slingshot's, about 5 s).
  A run that tears always prints its pieces (see "Pieces").

The default output gives:

- the ball's speed in and out and the rebound ratio, and the depth;
- the most stretched link, anchor drift, links torn, and the stretch limit the
  cloth ran with ("no stretch limit" on Spring sheets and on sheets that tear or
  do not push: the engine sets one only on a Fixed sheet that pushes and cannot
  tear, and `--no-limit` only takes it away);
- for a thrown ball, the engine's hit split (R, contact and free R, between,
  damping, air, springs, place);
- for every scenario, a split over its window as shares of its scale: R over
  the judged steps, the unjudged steps' remainder and why they were unjudged,
  between (the rigid world's own steps), damping, air, springs, max speed,
  torn (what links held as they tore) and place;
- for the slingshot, the launch: energy stored at release, the ball's exit
  speed and kinetic energy (its fastest after release), efficiency (exit over
  stored), where the stored energy was at exit (ball, ball rise, band kinetic,
  band elastic, band rise) and the split up to exit;
- the meter's worst running remainder as a share of the scale, momentum at the
  end, and for `free` the engine's free sheet probe.

### Viewer

`--view` opens an SDL window with an ImGui panel: scenario, solver, coupling,
sliders, play, pause, step and reset. Links are drawn grey to amber by stretch,
anchors in cyan. When a cloth tears into more than one piece, each piece but
the largest gets its own colour, and the panel shows the piece count and the
finder's last time ("colour pieces" turns the colours off).

The panel also shows "fabric stretch: % of tear limit" (the video's HUD, from
`PeakLink`) on a cloth that can tear, and the ball's mass.

`--shots DIR` renders the viewer offscreen into PNGs, one per scene, at the tick
of most stretch after the throw, and for the slingshot also at its exit tick. A
scene that tears is also saved as `NAME-pieces`, a sixth of a second after its
last tear, and as `NAME-end`, at its last tick. Free scraps fall with nothing
under them, so by the end they can be off screen. It opens no window:

```
SDL_VIDEODRIVER=offscreen .cache/build/complexsims/complexsims_lab \
  --shots .cache/complexsims-shots --shot-scenes catch,fling,slingshot
```

A ladder rung is saved as `ladder-massM` (with `-vbd` or `-30` when so) at its
peak, `-apex` at the top of its first bounce, and, when it tears, `-through`
on the tick the ball is 5 studs under every held particle, then `-pieces` and
`-end` as above.

The window itself has not been opened in testing; only the offscreen path has
been checked.

## Weight ladder (`lab/Ladder.cpp`)

See "The weight ladder" in `docs/engine/CLOTH.md`. `complexsims_lab ladder` prints
the ladder's table under XPBD and VBD at 60 and 30 ticks (about a minute);
`complexsims_lab ladder --ball-mass 16` runs one rung and prints its row. The
ladder takes the carried coupling unless `--coupling` says otherwise (P7 is
judged carried).

The user's video drops 1, 2, 4, 8, 16 and 32 kg onto a round trampoline and
only the 32 tears. The plan's ladder is masses 1 to 16 with only the 16
tearing, so a rung's mass is the video's kg / 2: 0.5, 1, 2, 4, 8, 16. The
sheet is square and held on all four edges. The lattice builder makes only
rectangular grids (`Lattice.hpp`), so a round rim is not possible without a
change to the builder.

`RunRung` runs a scene with a `PieceWatch` on and reads:

- peak: the longest link of any kind a tear reads (all but tethers) over its
  rest, among links that were whole as the tick began. So the tick that tears
  still shows the links it tore (`Sample::PeakLink`).
- of tear limit: peak / TearStretch, the plan's `StretchShare` (K22). A slack
  sheet reads 1 / TearStretch on this scale.
- strain share: (peak - 1) / (TearStretch - 1), which reads 0 at rest. The
  video's HUD shows 8% for its lightest ball, so it most likely uses this
  form. This is a guess from one number.
- apexes: each top of the ball's rise after a bounce, as its centre's height
  over the sheet's plane over the 20 studs it was let go from. A turn inside
  the dip is not counted.
- 5 under after: the time from the first tear until the ball's centre is 5
  studs under every particle of every held piece. The plan's "5 studs below
  the sheet plane" alone is met inside the dip, because the mass 16 ball
  sinks 6 studs into an untorn sheet.
- rim whole: every anchored particle is in one piece, and that piece is held.
- specks: free single particles (every link round them torn). Each one's
  speed as it came free, the fastest it went after, and how far it was from
  where it came free at the end.

`ProbeMend` is U4: it tears, waits, sets every torn link whole as the
engine's Mend does, steps once, and reads the kick (the most a particle's
speed changed) and how far a particle moved in that step. With `nearOnly` it
skips links longer than Rest x TearStretch, as PS9 would. Lab: the port has
no Mend, so the probe writes the links through a `const_cast`. The proper
hook is a `Cloth::Mend` in `lab/Cloth.cpp`.

## Elastic cap (S20)

`ParticleSystem::LinkCaps`, as in the engine, where a Spring lattice's
`MaxStretch` sets it with `K` 0.5 and `R` 0.03: with
`--max-stretch M` above 1, each Stretch, Shear and Bend link of a Spring
lattice stiffens past a knee `K` of the way from rest to `M` by a second
spring of `R` times its compliance that only pulls (a tether with a
compliance), so the link's energy is piecewise quadratic and what a load puts
in past the knee is stored and given back. XPBD solves it in a pass of its
own after the links each iteration (`PullCaps`); VBD adds it to each
particle's Newton step as an energy beside the link's dual; the meter counts
it with the link's kind. The tests' pick is `M` 3, `K` 0.5, `R` 0.03.

Ladder, never tearing, `--tear 0`, the 16 at the middle, carried (peak x
rest, first apex as a share of the drop, R over the window as a share of the
drop) [M]:

| cap | XPBD 60 | XPBD 30 | VBD 60 | VBD 30 |
|---|---|---|---|---|
| none | 3.865, 0.88, -0.101 | 3.824, 0.88, -0.101 | 5.423, 0.44, -0.858 | 4.245, 0.41, -0.844 |
| M 3, K 0.5, R 0.01 | 2.587, 0.93 | 2.590, 0.93 | 2.074, 0.41 | 2.059, 0.47 |
| M 3, K 0.5, R 0.03 | 2.606, 0.94, -0.072 | 2.608, 0.94, -0.074 | 2.240, 0.36, -0.616 | 2.247, 0.39, -0.649 |
| M 3, K 0.5, R 0.1 | 2.666, 0.93 | 2.642, 0.92 | 2.601, 0.36 | 2.571, 0.37 |
| M 3, K 0.75, R 0.03 | 3.175, 0.89 | 3.168, 0.89 | 2.733, 0.46 | 2.703, 0.45 |
| M 3, K 0.75, R 0.1 | 3.197, 0.89 | 3.187, 0.89 | 2.956, 0.46 | 2.960, 0.46 |

At K 0.75 XPBD passes `M`. With `R` 0.03 every rung 0.5 to 16 stays under 3
(XPBD 1.279 to 2.606, VBD 1.318 to 2.247) and XPBD's first apexes are 0.69 to
0.94 [M]. Off the middle the cap gives less back: dropped 3 studs toward a
held edge the 16 comes back to 0.54 (XPBD) and 0.22 (VBD) capped against 0.64
and 0.36 uncapped, 4 studs 0.33 and 0.14 against 0.46 and 0.27 [M]. Dropped on
the held edge itself (z 5) XPBD throws the ball out at about 500 studs/s with
`R` +1000 of the drop, capped or not [M]: a fault of the carry against a held
edge, not the cap's. The cap's one step remainder reaches +0.04 (60 ticks) and
+0.07 (30) of the drop under XPBD where uncapped it reaches +0.03 and +0.014;
summed over the window it is a loss.

## Spring trampoline bricks (`lab/Bricks.cpp`, S19)

`complexsims_bricks` fires the engine's `FireAtTrampoline` bricks (0.6 x 0.3
x 0.4, 10 to 120 studs/s, one every quarter second for 8 s) at a taut Spring
sheet (30 x 30 over 10 studs, `StretchStrength` 1000, Edge, 12 substeps, 3
iterations, thickness 0.08), carried, then lays a heap of up to six bricks.
The toy world has no contact between bricks, so the heap is one layer.
`--table` runs XPBD and VBD at 60 and 30 ticks. `--trace --only K` follows
brick K tick by tick and substep by substep (the cell under its centre, the
particles inside it); `--stages FROM TO` prints, after each stage of each
substep (links, faces, edges, particles, carry), the face cutting deepest
into it. `--fast-share`, `--contact-bounce`, `--rest-speed` and the three
`--face-*` flags switch what was tried against it (`ClothSettings`,
`deform::Settings`, lab only). What came of it is in `docs/engine/CLOTH.md`,
"Fast parts on a stiff sheet" and "Tried and refused".

## Tests

`tests/Ladder.cpp` checks P7 of the pieces plan, XPBD and VBD, 60 and 30
ticks, carried:

- Peaks rise with mass. Every rung keeps the rim whole and leaves no specks.
- Rungs 0.5 to 8 never tear and stay one piece. The ball comes back to half
  its drop or more under XPBD. Under VBD it only has to bounce above the
  plane: VBD comes back to 0.31 to 0.39, so P7's rebound fails there (see
  "Weight ladder" under "Measured").
- The 16 tears, never comes back up, and is 5 studs under every held particle
  within 2 s of the first tear.
- U2: the untorn 16 peaks at least 3% past the 8, and `LADDER_TEAR` lies
  between them.
- S20 (`[cap]`): the 16 untorn peaks over 3 uncapped and under 3 with the
  cap at 3 (K 0.5, R 0.03), never tears, keeps the rim, and comes back to
  half its drop or more under XPBD (above 0.3 under VBD).
- U4 (`[mend]`), on `tear` run for 3 s: a Mend of every link 1 s after the
  tear moves a particle faster than 50 studs/s over the step and joins one
  piece. A Mend that skips links past Rest x TearStretch skips some, changes
  no speed by more than 50 studs/s, and nothing tears again.

`tests/Pieces.cpp` checks P1 of the pieces plan:

- A 32 x 32 sheet with a ring torn round its middle half has two pieces under
  both rules: 768 particles with id 0 and 256 with id 264.
- `tear` and `trampoline --coupling carried --tear 1.5 --speed 30`, XPBD and
  VBD, 60 and 30 ticks: on every tick that tore, both rules give the same
  labels. The finder runs once as built and once for each tick whose torn
  count changed, and no more. A second run gives the same tear ticks and the
  same labels.
- The catch net, which does not tear, is found once, as one held piece of 768.
- Cost (`[cost]`): `StretchSeam` on the ring sheet at 32, 64, 128 and 256
  squared, best of 50, is at most twice the plan's scratch numbers.

`tests/Scenarios.cpp` (Catch2) checks:

- The catch: anchors hold, the ball does not go through, and the rebound is
  within 0.01 of the engine's 2.33 (15) and 2.38 (40).
- The closed catch: R and back each within 0.002 of the engine's -0.969 and
  0.125 (XPBD) and -0.919 and 0.263 (VBD).
- The closed swing: every step judged after the first, and the judged steps'
  running remainder never above 2e-4 of the scale, both solvers, both rates. It
  does not hold that energy is kept: the swing loses almost all of it (below).
- The meter only reads: a metered and an unmetered run are byte-equal.
- The fling (ball made 3.2 out): today makes energy (R > 5 for XPBD); carried
  makes none (R at most 0.01), comes back at least 0.7, stretches, holds the
  ball and the anchors.
- The free sheet probe: today within 0.06 of the engine's 51.9, 69.0, 74.7 and
  78.5; carried within 0.5 of the 50 thrown, except at 1 substep where carried
  and today are the same step.
- The slingshot at 2, 3 and 4 x pull, both solvers, both rates, today and
  carried: it stores energy, the ball leaves after release, efficiency is
  between 0 and 1, the band stretches at least the pull, and the ball, band and
  split account for the stored energy to within 0.02. Carried launches better
  than today, and XPBD carried at 0.3 or more.
- Every scenario runs finite and has a split with steps, a scale above 0 and a
  scale name; the tear tears, with torn energy as its own term and its judged R
  within 0.2 of its scale; the slingshot launches; the trampoline's between
  stays above -0.01 (the ball is caught before the ground).

`tests/Bricks.cpp` checks S19 under XPBD, carried: the firing passes bricks
at 60 and 30 ticks, and none with `FastShare` 0.25; `ContactBounce` 0 brings
P14's ball back at 0.05 or less from 15 and 40 studs/s, and `ContactBounce` 1
or `RestSpeed` 1 back as without them, to the bit.

## Measured

All numbers here are measured with this lab at commit `b3b649242` (Release with
debug info). "Engine" columns are the engine's readings at `e5eed33a9`, not run
here. Back is the ball's speed out over its speed in. R and the other shares are
of the ball's kinetic energy at entry, summed over the hit window.

### Catch rebound

| case | lab | engine |
|---|---|---|
| XPBD, 60 ticks, 15 studs/s | back 2.3331 (15.55%) | 2.33 (15.6%) |
| XPBD, 60 ticks, 40 studs/s | back 2.3777 | 2.38 |
| VBD, 60 ticks, 15 studs/s | back 3.9989 (26.7%) | not quoted |

XPBD at 15: R -0.938 (contact -0.934, free -0.004), between -0.303, air
-0.0315, damping 0.0006. The ball never passes the net's plane, so the toy
floor plays no part.

### Stage table, 15 studs/s unless said

| stage | how | solver | lab | engine |
|---|---|---|---|---|
| the catch, closed | catch, today | XPBD | R -0.969, back 0.125, stretch 1.02 | R -0.969, back 0.125 |
| stretch limit | catch closed, TearStretch 50 | XPBD | R -0.331, back 0.791, stretch 2.96 | R -0.334, back 0.791 |
| stretch limit | catch closed, `--no-limit` | XPBD | R -0.331, back 0.791, stretch 2.96 | not run |
| stretch limit at 40 | catch closed, TearStretch 50 | XPBD | R -0.814, back 0.000, stretch 7.03, through, depth 13.31 | through, depth 18.97 |
| the catch, closed | catch, today | VBD | R -0.919, back 0.263, stretch 1.02 | R -0.919, back 0.263 |
| stretch limit | catch closed, TearStretch 50 | VBD | R -0.750, back 0.486, stretch 1.30 | R -0.750, back 0.486 |
| stretch limit | catch closed, `--no-limit` | VBD | R -0.750, back 0.486, stretch 1.30 | not run |
| stretch limit at 40 | catch closed, TearStretch 50 | VBD | R -0.757, back 0.457, stretch 1.95, depth 0.88 | not given |
| hard links and tethers | Fixed 0.15, no limit, four sides, subticks | XPBD | R -0.367, back 0.740, stretch 1.55 | R -0.367 |
| hard links and tethers | the same, `--no-tethers` | XPBD | R -0.316, back 0.810, stretch 1.11 | not run |
| hard links and tethers | Spring 10, four sides, subticks | XPBD | R -0.253, back 0.833, stretch 1.35 | R -0.253 |
| heavy sheet | Spring 10, mass 1, subticks | XPBD | R -0.253, back 0.833, stretch 1.35 | R -0.253, back 0.833 |
| light sheet | Spring 10, mass 0.1, subticks | XPBD | R -0.045, back 0.972, stretch 3.26 | R -0.045, back 0.972 |
| heavy sheet | Spring 10, mass 1, subticks | VBD | R -0.629, back 0.589, stretch 1.42 | R -0.629 |
| light sheet | Spring 10, mass 0.1, subticks | VBD | R -0.417, back 0.752, stretch 3.41 | R -0.417 |
| integrator | Spring 10, mass 1, 4 substeps, today | VBD | R -0.714, back 0.509, stretch 1.78 | back 0.509 |
| integrator | Spring 10, mass 1, 12 substeps, today | VBD | R -0.623, back 0.587, stretch 1.62 | back 0.587 |
| integrator | Spring 10, mass 1, 48 substeps, today | VBD | R -0.375, back 0.741, stretch 1.75 | back 0.741 |
| coupling as stepped | Spring 1, mass 1, 60 ticks, today | XPBD | R +10.422, back 0.933, stretch 10.95 | +10.4 made |
| coupling as stepped | Spring 1, mass 1, 30 ticks, today | XPBD | R +16.245, back 0.497, stretch 15.18 | +16.2 made |
| coupling as stepped | Spring 1, mass 1, 60 ticks, today | VBD | R +0.472, back 0.715, stretch 6.06 | +0.47 made |
| coupling as stepped | Spring 1, mass 1, 30 ticks, today | VBD | R +0.581, back 0.713, stretch 5.96 | +0.58 made |
| Damping, WindDrag | catch at the defaults | XPBD | air -0.032, damping 0.0006 | air -0.032 to -0.041, damping under 0.001 |
| Damping, WindDrag | catch at the defaults | VBD | air -0.039, damping 0.0008 | air -0.039 to -0.041 |
| rigid steps between | catch closed, 15 studs/s | XPBD | between -0.294 | -0.283 |
| rigid steps between | catch closed, 40 studs/s | XPBD | between -0.001 | 0.000 to -0.001 |
| rigid steps between | catch closed, 15 studs/s | VBD | between -0.346 | -0.297 |
| rigid steps between | catch closed, 40 studs/s | VBD | between -0.001 | -0.001 |
| all-soft baseline | Spring 1, mass 1, subticks, 15 | XPBD | R -0.187, back 0.843, stretch 2.37 | back 0.84, stretch 2.37 |
| all-soft baseline | Spring 1, mass 1, subticks, 40 | XPBD | R -0.174, back 0.841, stretch 6.87 | back 0.84, stretch 6.89 |
| all-soft baseline | Spring 1, mass 1, subticks, 15 | VBD | R -0.469, back 0.659, stretch 2.93 | back 0.54 to 0.76 over four sheets |
| all-soft baseline | Spring 1, mass 1, subticks, 40 | VBD | R -0.522, back 0.659, stretch 8.61 | back 0.54 to 0.76 over four sheets |
| Bounciness 0 floor | Spring 10, Damping 0, subticks, 15 | XPBD | R -0.491, back 0.124, stretch 1.27 | back 0.124 |
| Bounciness 0 floor | Spring 10, SpringDamping 1000, subticks, 15 | XPBD | R -0.129, back 0.695, stretch 1.32 | back 0.695 |
| Bounciness 0 floor | Spring 10, Damping 0, subticks, 40 | XPBD | R -0.471, back 0.229, stretch 2.17 | back 0.229 |
| Bounciness 0 floor | Spring 10, SpringDamping 1000, subticks, 40 | XPBD | R -0.148, back 0.636, stretch 1.97 | back 0.636 |

The "between" rows and the depth once through are where the toy rigid world
shows. The rest are decided inside the cloth step.

### Fling (P14's sheet) by coupling

Anchor drift is 0 and the ball is held in every row.

| solver | ticks | studs/s | coupling | back | R | contact R | most stretch | momentum z at end |
|---|---|---|---|---|---|---|---|---|
| XPBD | 60 | 15 | today | 0.933 | +10.422 | +10.422 | 10.95 | 17.022 |
| XPBD | 60 | 15 | carried | 0.843 | -0.186 | -0.179 | 2.45 | 14.507 |
| XPBD | 60 | 15 | subticks | 0.843 | -0.187 | -0.175 | 2.37 | 14.488 |
| XPBD | 60 | 40 | today | 0.954 | +10.467 | +10.467 | 36.98 | 43.155 |
| XPBD | 60 | 40 | carried | 0.839 | -0.177 | -0.129 | 6.87 | 29.842 |
| XPBD | 60 | 40 | subticks | 0.841 | -0.174 | -0.135 | 6.87 | 29.795 |
| XPBD | 30 | 15 | today | 0.497 | +16.245 | +16.245 | 15.18 | 10.373 |
| XPBD | 30 | 15 | carried | 0.843 | -0.186 | -0.180 | 2.45 | 14.507 |
| XPBD | 30 | 15 | subticks | 0.843 | -0.187 | -0.175 | 2.37 | 14.488 |
| XPBD | 30 | 40 | today | 0.516 | +17.178 | +17.178 | 54.72 | 23.068 |
| XPBD | 30 | 40 | carried | 0.861 | -0.990 | -0.956 | 6.98 | 34.248 |
| XPBD | 30 | 40 | subticks | 0.841 | -0.174 | -0.135 | 6.86 | 29.795 |
| VBD | 60 | 15 | today | 0.715 | +0.472 | +0.472 | 6.06 | 8.701 |
| VBD | 60 | 15 | carried | 0.659 | -0.477 | -0.477 | 2.94 | 7.940 |
| VBD | 60 | 15 | subticks | 0.659 | -0.469 | -0.469 | 2.93 | 7.938 |
| VBD | 60 | 40 | today | 0.714 | -0.253 | -0.253 | 12.67 | 25.714 |
| VBD | 60 | 40 | carried | 0.660 | -0.521 | -0.501 | 8.64 | 29.125 |
| VBD | 60 | 40 | subticks | 0.659 | -0.522 | -0.473 | 8.61 | 29.074 |
| VBD | 30 | 15 | today | 0.713 | +0.581 | +0.581 | 5.96 | 9.117 |
| VBD | 30 | 15 | carried | 0.659 | -0.476 | -0.476 | 2.95 | 7.939 |
| VBD | 30 | 15 | subticks | 0.659 | -0.469 | -0.469 | 2.93 | 7.938 |
| VBD | 30 | 40 | today | 0.701 | -0.218 | -0.218 | 12.75 | 24.692 |
| VBD | 30 | 40 | carried | 0.668 | -0.509 | -0.496 | 8.69 | 29.481 |
| VBD | 30 | 40 | subticks | 0.659 | -0.522 | -0.473 | 8.59 | 29.074 |

Carried XPBD makes no energy and matches subticks to about 0.01 in R. The XPBD
30 tick, 40 studs/s carried row (R -0.990) is a spawn effect, not the coupling:
the ball is made 1.6 studs out and moves 1.33 in its first tick with no previous
frame, so it is not swept and starts 0.53 inside the sheet. That step makes
energy before the ball's speed changes, so the hit window opens a step late.
Made 3.2 out, the first tick is swept:

| solver | ticks | studs/s | coupling | back | R | most stretch |
|---|---|---|---|---|---|---|
| XPBD | 30 | 40 | today | 0.479 | +17.291 | 54.70 |
| XPBD | 30 | 40 | carried | 0.845 | -0.173 | 6.83 |
| VBD | 30 | 40 | today | 0.706 | -0.189 | 12.82 |
| VBD | 30 | 40 | carried | 0.671 | -0.503 | 9.02 |

The engine's ThrowIntoNet makes the ball the same way, so its 30 tick,
40 studs/s rows likely carry the same effect. This is deduced from the code; it
has not been run in the engine.

### VBD substeps on the fling sheet (Spring 1, mass 1, 60 ticks)

| substeps | coupling | studs/s | back | R | most stretch |
|---|---|---|---|---|---|
| 4 | today | 15 | 0.582 | -0.366 | 3.86 |
| 4 | today | 40 | 0.585 | -0.598 | 11.10 |
| 4 | carried | 15 | 0.579 | -0.607 | 2.64 |
| 4 | carried | 40 | 0.595 | -0.618 | 7.68 |
| 12 | today | 15 | 0.715 | +0.472 | 6.06 |
| 12 | today | 40 | 0.714 | -0.253 | 12.67 |
| 12 | carried | 15 | 0.659 | -0.477 | 2.94 |
| 12 | carried | 40 | 0.660 | -0.521 | 8.64 |
| 48 | today | 15 | 0.845 | +1.090 | 7.05 |
| 48 | today | 40 | 0.851 | +0.158 | 14.79 |
| 48 | carried | 15 | 0.792 | -0.255 | 3.25 |
| 48 | carried | 40 | 0.802 | -0.278 | 9.80 |

VBD comes back further with more substeps under either coupling. At 48 substeps
today's coupling makes energy again; carried does not.

### Free sheet probe: momentum after 30 steps (50 thrown), 1 iteration

| solver | substeps | today | carried | subticks | engine today |
|---|---|---|---|---|---|
| XPBD | 1 | 51.87 (ball 31.19) | 51.87 (ball 31.19) | 51.87 (ball 31.19) | 51.9 |
| XPBD | 2 | 67.46 (ball 38.92) | 50.17 (ball 28.75) | 50.17 (ball 28.75) | |
| XPBD | 4 | 69.04 (ball 43.63) | 50.18 (ball 30.89) | 50.18 (ball 30.89) | 69.0 |
| XPBD | 8 | 74.70 (ball 46.50) | 49.90 (ball 31.18) | 49.90 (ball 31.18) | 74.7 |
| XPBD | 16 | 77.21 (ball 48.21) | 49.94 (ball 31.25) | 49.94 (ball 31.25) | |
| XPBD | 32 | 78.50 (ball 49.07) | 49.82 (ball 31.19) | 49.82 (ball 31.19) | 78.5 |
| VBD | 1 | 83.78 (ball 50.00) | 83.78 (ball 50.00) | 83.78 (ball 50.00) | 59.2 to 83.8 over the counts |
| VBD | 2 | 62.94 (ball 39.11) | 53.27 (ball 33.17) | 81.24 (ball 49.99) | |
| VBD | 4 | 65.07 (ball 38.46) | 54.29 (ball 32.48) | 85.26 (ball 49.98) | |
| VBD | 8 | 64.12 (ball 40.18) | 58.23 (ball 33.20) | 78.48 (ball 49.82) | |
| VBD | 16 | 65.22 (ball 41.15) | 58.06 (ball 36.75) | 47.60 (ball 30.22) | |
| VBD | 32 | 67.93 (ball 42.53) | 62.76 (ball 39.44) | 48.17 (ball 30.27) | |

Carried XPBD keeps momentum to within 0.2. VBD gains momentum under all three,
so VBD's error is not only the coupling.

### Slingshot

Shares are of the energy stored at release, read at the ball's exit (its
fastest after release). Band rise and ball rise are their gains in potential
since release. Each row's columns account for the stored energy to within 0.02
(a test holds this).

| pull | solver | ticks | coupling | stored | out studs/s | efficiency | most stretch | band kinetic | band elastic | band rise | ball rise | R | unjudged | damping | springs | air | between |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 2 | XPBD | 60 | today | 1493.5 | 8.99 | 0.027 | 2.52 | 0.009 | 0.060 | +0.122 | +0.010 | -0.607 | -0.144 | 0.000 | 0.012 | -0.011 | -0.000 |
| 2 | XPBD | 60 | carried | 1486.3 | 35.66 | 0.428 | 2.17 | 0.090 | 0.044 | +0.135 | +0.012 | -0.101 | -0.162 | 0.000 | 0.013 | -0.017 | -0.000 |
| 2 | XPBD | 60 | subticks | 1485.7 | 35.45 | 0.423 | 2.19 | 0.091 | 0.045 | +0.134 | +0.012 | -0.250 | -0.016 | 0.000 | 0.013 | -0.016 | -0.000 |
| 2 | XPBD | 30 | today | 1491.9 | 5.15 | 0.009 | 2.42 | 0.002 | 0.107 | +0.106 | +0.009 | -0.554 | -0.194 | 0.000 | 0.012 | -0.010 | -0.000 |
| 2 | XPBD | 30 | carried | 1486.3 | 35.63 | 0.427 | 2.14 | 0.087 | 0.009 | +0.165 | +0.016 | -0.053 | -0.213 | 0.000 | 0.013 | -0.020 | -0.000 |
| 2 | XPBD | 30 | subticks | 1487.5 | 35.53 | 0.424 | 2.31 | 0.087 | 0.010 | +0.164 | +0.016 | -0.251 | -0.016 | 0.000 | 0.013 | -0.019 | -0.000 |
| 2 | VBD | 60 | today | 1493.9 | 12.50 | 0.052 | 2.18 | 0.015 | 0.160 | +0.089 | +0.007 | -0.478 | -0.192 | 0.000 | 0.004 | -0.005 | -0.000 |
| 2 | VBD | 60 | carried | 1492.9 | 17.46 | 0.102 | 2.18 | 0.022 | 0.279 | +0.064 | +0.005 | -0.329 | -0.193 | 0.000 | 0.004 | -0.004 | -0.000 |
| 2 | VBD | 60 | subticks | 1491.9 | 16.50 | 0.091 | 2.21 | 0.021 | 0.311 | +0.059 | +0.005 | -0.482 | -0.024 | 0.000 | 0.004 | -0.004 | -0.000 |
| 2 | VBD | 30 | today | 1493.8 | 11.75 | 0.046 | 2.17 | 0.014 | 0.157 | +0.090 | +0.007 | -0.371 | -0.310 | 0.000 | 0.004 | -0.005 | -0.000 |
| 2 | VBD | 30 | carried | 1493.3 | 16.99 | 0.097 | 2.17 | 0.026 | 0.189 | +0.081 | +0.007 | -0.294 | -0.299 | 0.000 | 0.004 | -0.005 | -0.000 |
| 2 | VBD | 30 | subticks | 1491.4 | 16.63 | 0.093 | 2.31 | 0.028 | 0.196 | +0.080 | +0.007 | -0.566 | -0.024 | 0.000 | 0.004 | -0.005 | -0.000 |
| 3 | XPBD | 60 | today | 6205.9 | 19.89 | 0.032 | 5.12 | 0.011 | 0.029 | +0.057 | +0.005 | -0.632 | -0.196 | 0.000 | 0.022 | -0.017 | -0.000 |
| 3 | XPBD | 60 | carried | 6202.5 | 77.40 | 0.484 | 3.51 | 0.068 | 0.044 | +0.057 | +0.004 | -0.109 | -0.202 | 0.000 | 0.017 | -0.016 | -0.000 |
| 3 | XPBD | 60 | subticks | 6201.4 | 77.50 | 0.485 | 3.55 | 0.069 | 0.043 | +0.057 | +0.004 | -0.286 | -0.022 | 0.000 | 0.018 | -0.016 | -0.000 |
| 3 | XPBD | 30 | today | 6203.0 | 12.34 | 0.012 | 4.98 | 0.004 | 0.020 | +0.060 | +0.005 | -0.595 | -0.265 | 0.000 | 0.023 | -0.017 | -0.000 |
| 3 | XPBD | 30 | carried | 6200.7 | 77.83 | 0.490 | 3.48 | 0.071 | 0.043 | +0.057 | +0.004 | -0.049 | -0.256 | 0.000 | 0.017 | -0.016 | -0.000 |
| 3 | XPBD | 30 | subticks | 6204.2 | 77.70 | 0.487 | 3.53 | 0.068 | 0.044 | +0.056 | +0.004 | -0.286 | -0.021 | 0.000 | 0.018 | -0.016 | -0.000 |
| 3 | VBD | 60 | today | 6208.0 | 25.36 | 0.052 | 3.34 | 0.014 | 0.070 | +0.049 | +0.004 | -0.537 | -0.264 | 0.000 | 0.006 | -0.006 | -0.000 |
| 3 | VBD | 60 | carried | 6207.5 | 37.72 | 0.115 | 3.25 | 0.018 | 0.162 | +0.037 | +0.003 | -0.389 | -0.266 | 0.000 | 0.006 | -0.005 | -0.000 |
| 3 | VBD | 60 | subticks | 6206.7 | 35.99 | 0.104 | 3.29 | 0.019 | 0.180 | +0.035 | +0.003 | -0.616 | -0.033 | 0.000 | 0.006 | -0.005 | -0.000 |
| 3 | VBD | 30 | today | 6204.5 | 24.10 | 0.047 | 3.21 | 0.012 | 0.063 | +0.050 | +0.004 | -0.394 | -0.419 | 0.000 | 0.006 | -0.006 | -0.000 |
| 3 | VBD | 30 | carried | 6204.3 | 38.12 | 0.117 | 3.21 | 0.018 | 0.093 | +0.045 | +0.004 | -0.314 | -0.399 | 0.000 | 0.006 | -0.006 | -0.000 |
| 3 | VBD | 30 | subticks | 6206.2 | 36.45 | 0.107 | 3.48 | 0.013 | 0.264 | +0.030 | +0.002 | -0.542 | -0.033 | 0.000 | 0.006 | -0.005 | -0.000 |
| 4 | XPBD | 60 | today | 14287.8 | 30.11 | 0.032 | 7.44 | 0.019 | 0.016 | +0.039 | +0.003 | -0.637 | -0.208 | 0.000 | 0.026 | -0.020 | -0.000 |
| 4 | XPBD | 60 | carried | 14286.2 | 118.78 | 0.494 | 5.19 | 0.068 | 0.034 | +0.037 | +0.003 | -0.121 | -0.204 | 0.000 | 0.021 | -0.017 | -0.000 |
| 4 | XPBD | 60 | subticks | 14284.4 | 118.87 | 0.495 | 4.84 | 0.072 | 0.032 | +0.037 | +0.003 | -0.300 | -0.024 | 0.000 | 0.021 | -0.016 | -0.000 |
| 4 | XPBD | 30 | today | 14285.2 | 19.30 | 0.013 | 6.75 | 0.008 | 0.012 | +0.040 | +0.003 | -0.604 | -0.276 | 0.000 | 0.025 | -0.019 | -0.000 |
| 4 | XPBD | 30 | carried | 14284.0 | 119.82 | 0.503 | 5.53 | 0.067 | 0.032 | +0.038 | +0.003 | -0.076 | -0.245 | 0.000 | 0.021 | -0.017 | -0.000 |
| 4 | XPBD | 30 | subticks | 14289.1 | 119.42 | 0.500 | 5.01 | 0.073 | 0.033 | +0.037 | +0.003 | -0.293 | -0.023 | 0.000 | 0.021 | -0.017 | -0.000 |
| 4 | VBD | 60 | today | 14288.5 | 39.18 | 0.054 | 4.31 | 0.012 | 0.036 | +0.034 | +0.003 | -0.559 | -0.289 | 0.000 | 0.007 | -0.007 | -0.000 |
| 4 | VBD | 60 | carried | 14288.2 | 60.01 | 0.126 | 4.31 | 0.013 | 0.209 | +0.021 | +0.001 | -0.330 | -0.289 | 0.000 | 0.007 | -0.005 | -0.000 |
| 4 | VBD | 60 | subticks | 14287.2 | 57.29 | 0.115 | 4.36 | 0.012 | 0.226 | +0.020 | +0.001 | -0.578 | -0.036 | 0.000 | 0.007 | -0.005 | -0.000 |
| 4 | VBD | 30 | today | 14285.9 | 37.43 | 0.049 | 4.25 | 0.011 | 0.034 | +0.034 | +0.003 | -0.398 | -0.458 | 0.000 | 0.008 | -0.007 | -0.000 |
| 4 | VBD | 30 | carried | 14285.7 | 61.49 | 0.132 | 4.25 | 0.012 | 0.207 | +0.021 | +0.001 | -0.179 | -0.436 | 0.000 | 0.007 | -0.005 | -0.000 |
| 4 | VBD | 30 | subticks | 14288.7 | 56.19 | 0.110 | 4.65 | 0.009 | 0.239 | +0.020 | +0.001 | -0.572 | -0.036 | 0.000 | 0.007 | -0.005 | -0.000 |

- The ball leaves with 1 to 3 % of the stored energy under today's coupling
  (XPBD; VBD 5 %) and with 42 to 50 % carried or in subticks (XPBD). VBD
  carried gets 10 to 13 %. The band is as heavy as the ball (mass 1 each), so
  some of the energy stays in the band (band kinetic, elastic and rise above)
  whatever the coupling.
- Today, the ball waits out each step's substeps while the snapping band runs
  into it, and contact stops the band's particles every substep, so the ball
  gets little and leaves late (tick 58 at pull 3, XPBD 60), while the band
  loses energy on its own as in the ghost-ball runs below. Carried, the ball
  moves with the pouch and leaves at tick 48, three ticks after release. How
  much of today's R is the contact and how much the band's own loss is not
  split out.
- The stretch limit does nothing on this band. The engine sets one only on a
  Fixed sheet that pushes bodies and cannot tear; a Spring sheet never gets
  one, and the lab's toggle can only take a limit away. The summary now says
  "no stretch limit". The most stretch is above the pull because the links
  next to the pouch stretch more than the band does on average, and more today,
  when the band wraps round a ball that is not moving.
- The band also loses energy with no ball in it. With `--ghost-ball --damping 1
  --winddrag 0 --spring-damping 0`, nothing counted takes energy, yet over the
  1.5 s after release the judged R is -0.768 of the stored and the release step
  -0.122 (12 substeps, XPBD). At 64 substeps: -0.816 and -0.035. With strength 1
  instead of 10: -0.261 and -0.018. VBD: -0.644 and -0.282. `--iterations` 4,
  16 and 32 give the same digits, which is odd in itself. A guess: the solvers' own
  damping of the fast modes of a stiff band snapping back, which an implicit
  step takes out. It gets less with stiffness and the release step's share
  gets less with substeps, which fits. It does not explain why, at the same
  1/3840 s substep, 960 ticks of 4 substeps lose -0.480 where 60 ticks of 64
  lose -0.816. That is open.
- The release step goes unjudged ("written between steps") because the Spring
  band's tuning follows its pins, and letting go of the pouch pins retunes it.

#### Why the old slingshot read "R this tick" -550 at tick 48

The ball used to be laid 0.57 studs over the V's point. The V's arms rise 2.83
studs a stud at a pull of 3, so a ball of radius 0.5 needs 1.65 to touch them
from inside. Laid lower, it overlapped them and was pushed out at about 4
studs/s. It floated over the pouch, and after release (tick 45) the band hit it
from below at ticks 46 to 48, while today's coupling held it still through each
step's 12 substeps. The steps after release read -620, -550 and -529: the band
running into a ball that did not move, plus the band's own loss above. The
ball is now seated at `pull x (0.5 + thickness) + 0.05` over the point and lies
still until release.

### Tear

The tick that read "R this tick +4814" (tick 14, XPBD) is a step the meter does
not judge: the driven ball is an anchored shape that moves, so its work on the
cloth is an input the meter cannot count (`MovingShape`). The torn links were
already their own term: `StepEnergy::Torn`, 3758 on tick 14 and 211 on tick 15.
The +4814 is that step's remainder, which holds the driven ball's work. Rows
now say "(not judged)", and the split takes those remainders as its scale:

| solver | driven ball put in | torn | judged R | air | damping | links torn |
|---|---|---|---|---|---|---|
| XPBD | 4485 | 0.885 | -0.075 | -0.035 | 0.0007 | 166, first at tick 14 |
| VBD | 3137 | 0.857 | -0.108 | -0.031 | 0.0006 | 154, first at tick 14 |

### Trampoline

At 5 studs up, a ball at 40 studs/s went 4.19 under the sheet, which put its
bottom on the toy ground (radius 0.8, ground at 0). The toy ground takes a
body's speed into it, so "between" read -0.985: the ground took it, not the
cloth. That was the scenario, not a solver bug. The sheet is now held at 15:

| solver | coupling | back | depth | most stretch | hit R | between |
|---|---|---|---|---|---|---|
| XPBD | today | 0.932 | 12.41 | 8.46 | -0.057 | -0.004 |
| XPBD | carried | 0.921 | 4.97 | 2.14 | | |
| XPBD | subticks | 0.918 | 4.96 | | | |
| VBD | today | 0.598 | 6.93 | 3.40 | -0.652 | -0.001 |
| VBD | carried | 0.624 | 5.59 | | | |
| VBD | subticks | 0.625 | 5.59 | | | |

Today's XPBD row comes back well, but only after today's coupling made energy
and lost it again: the judged remainders summed from the throw peak at +9285
(11.6 x the 800 thrown) as the ball stops at the bottom, with the sheet's
elastic energy at 10621, and come back to -71 by the end. Carried, the running
sum never goes above 0 and the elastic energy peaks at 996.

### Pieces

Measured with this lab at the PS1 commit (RelWithDebInfo, -O2). The working
tree also held another agent's uncommitted S14 probes in `deform/` and
`lab/Cloth.cpp`. They are off unless their environment variables are set.

| run | torn | ticks that tore | pieces at the end |
|---|---|---|---|
| tear, XPBD, 60 | 166 | 14, 15 | 11: 758 held, 10 free single particles |
| tear, XPBD, 30 | 168 | 12, 13, 15 | 12: 757 held, 11 free single particles |
| tear, VBD, 60 | 154 | 14, 15 | 3: 766 held, 2 free single particles |
| tear, VBD, 30 | 120 | 12 | 4: 765 held, 3 free single particles |
| trampoline carried, tear 1.5, 30 studs/s, XPBD, 60 | 89 | 71, 72 | 4: 887 held, an 11 particle scrap, 2 single particles |
| the same, XPBD, 30 | 114 | 35, 36, 37 | 7: 885 held, a 10 particle scrap, 5 single particles |
| the same, VBD, 60 | 73 | 72, 73 | 3: 898 held, 2 single particles |
| the same, VBD, 30 | 76 | 36 | 5: 896 held, 4 single particles |

The two rules gave the same labels on every one of these ticks (U1).

The finder's cost on a ring sheet, best of 50, in us. The plan's scratch
union-find saw only row and column links. This lattice has six links a
particle, 20 bytes each. Ranges are over three runs at load 4 to 16:

| particles | StretchSeam | Holds | scratch (plan) | only scanning the links |
|---|---|---|---|---|
| 32 x 32 | 3.3 to 3.5 | 5.0 to 5.3 | 2.5 | 1.34 |
| 64 x 64 | 13.1 to 15.5 | 21.2 to 21.4 | 10.3 | 6.15 |
| 128 x 128 | 52.4 to 56.6 | 84.8 to 88.4 | 44 | 23.05 |
| 256 x 256 | 208 to 214 | 338 to 341 | 175 | 85.66 |

`StretchSeam` is 1.2 to 1.5 x the scratch numbers. Take away the scan and
2.0, 7 to 9, 29 to 34 and 122 to 128 us are left, each below the scratch's
total. So the extra cost is the longer link list, not the unions. This is
deduced from two separate bests. At 128 x 128 it is over the engine's 50 us
budget (P2, PS3). In the tear and
trampoline runs above, one find took 4 to 28 us.

### Weight ladder

Measured with this lab at the PS2 commit (RelWithDebInfo). The lab's copies
of deform and `Cloth.cpp` were HEAD's. Dropped 20 studs, carried, TearStretch
3.55, StretchStrength 20. Shares are of the tear limit. Apexes are shares of
the drop.

| solver | ticks | mass (video kg) | peak x rest | of tear limit | strain share | apexes | torn | 5 under after | pieces at the end |
|---|---|---|---|---|---|---|---|---|---|
| XPBD | 60 | 0.5 (1) | 1.279 | 36.0% | 10.9% | 0.69, 0.45 | 0 | | 1 |
| XPBD | 60 | 1 (2) | 1.408 | 39.7% | 16.0% | 0.80, 0.50 | 0 | | 1 |
| XPBD | 60 | 2 (4) | 1.611 | 45.4% | 24.0% | 0.85, 0.42 | 0 | | 1 |
| XPBD | 60 | 4 (8) | 1.995 | 56.2% | 39.0% | 0.89, 0.27 | 0 | | 1 |
| XPBD | 60 | 8 (16) | 2.374 | 66.9% | 53.9% | 0.88 | 0 | | 1 |
| XPBD | 60 | 16 (32) | 3.871 | 109.0% | 112.6% | none | 17, first at tick 204 | 0.08 s | 1 (a slit) |
| XPBD | 30 | 0.5 (1) | 1.278 | 36.0% | 10.9% | 0.69, 0.46 | 0 | | 1 |
| XPBD | 30 | 1 (2) | 1.392 | 39.2% | 15.4% | 0.81, 0.51 | 0 | | 1 |
| XPBD | 30 | 2 (4) | 1.596 | 45.0% | 23.4% | 0.85, 0.42 | 0 | | 1 |
| XPBD | 30 | 4 (8) | 1.995 | 56.2% | 39.0% | 0.89, 0.27 | 0 | | 1 |
| XPBD | 30 | 8 (16) | 2.377 | 67.0% | 54.0% | 0.89 | 0 | | 1 |
| XPBD | 30 | 16 (32) | 3.783 | 106.6% | 109.1% | none | 24, first at tick 102 | 0.10 s | 1 (a slit) |
| VBD | 60 | 0.5 (1) | 1.318 | 37.1% | 12.5% | 0.31, 0.09, 0.01 | 0 | | 1 |
| VBD | 60 | 1 (2) | 1.471 | 41.4% | 18.5% | 0.35, 0.11, 0.01 | 0 | | 1 |
| VBD | 60 | 2 (4) | 1.729 | 48.7% | 28.6% | 0.35, 0.10, 0.00 | 0 | | 1 |
| VBD | 60 | 4 (8) | 2.223 | 62.6% | 48.0% | 0.36, 0.10 | 0 | | 1 |
| VBD | 60 | 8 (16) | 3.329 | 93.8% | 91.3% | 0.36, 0.10 | 0 | | 1 |
| VBD | 60 | 16 (32) | 4.338 | 122.2% | 130.9% | none | 37, first at tick 202 | 0.07 s | 2: 896 held, 4 free |
| VBD | 30 | 0.5 (1) | 1.336 | 37.6% | 13.2% | 0.31, 0.09, 0.01 | 0 | | 1 |
| VBD | 30 | 1 (2) | 1.456 | 41.0% | 17.9% | 0.34, 0.10, 0.01 | 0 | | 1 |
| VBD | 30 | 2 (4) | 1.713 | 48.3% | 28.0% | 0.34, 0.10, 0.00 | 0 | | 1 |
| VBD | 30 | 4 (8) | 2.275 | 64.1% | 50.0% | 0.36, 0.10 | 0 | | 1 |
| VBD | 30 | 8 (16) | 3.075 | 86.6% | 81.4% | 0.39, 0.11 | 0 | | 1 |
| VBD | 30 | 16 (32) | 4.790 | 134.9% | 148.6% | none | 37, first at tick 102 | 0.07 s | 2: 896 held, 4 free |

The rim stayed whole and no rung left a speck. The ball is let go at tick 60
(30 at 30 ticks), so the top rung tears 2.4 s after it is let go.

- Peaks rise with mass on every row. The video's HUD read 8, 9, 20, 23 and 73%
  for 1 to 16 kg. The lab's strain share for the same rungs is 10.9 to 53.9%
  under XPBD and 12.5 to 91.3% under VBD. The lab was not tuned to the video.
- XPBD comes back to 0.69 to 0.89 of the drop on the first bounce. VBD comes
  back to 0.31 to 0.39 on every rung, so P7's "light balls come back to most
  of their drop" fails under VBD. The README's catch and fling rows show VBD
  losing more energy in other scenes too (U20).
- The tear is small: 17 to 37 links. Once a few links tear, the ball slips
  through and the sheet lets go of its stretch. XPBD leaves a slit and one
  piece, VBD a hole and one free 4 particle scrap, which lands on the floor.
  Neither leaves a flap hanging below the rim: in the XPBD 60 shots the sheet
  springs back up past its plane within 4 ticks of the tear, then settles
  nearly flat. TearStretch 3.4, 3.0 and
  2.6 gave 14 to 31 torn links, and no larger hole.

U2, the untorn peaks of the two top rungs:

| solver | ticks | 8 peak | 16 untorn peak | gap |
|---|---|---|---|---|
| XPBD | 60 | 2.374 | 3.865 | 62.8% |
| XPBD | 30 | 2.377 | 3.824 | 60.9% |
| VBD | 60 | 3.329 | 5.423 | 62.9% |
| VBD | 30 | 3.075 | 4.245 | 38.0% |

At the trampoline's StretchStrength 10, each solver had a gap (XPBD 3.496 to
5.341, VBD 5.734 to 7.156), but no TearStretch was in all four, because
VBD's 8 at 30 ticks (5.734) peaked above XPBD's 16 at 30 ticks (5.341).
StretchStrength 20 (the first try) gives one common gap, 3.329 (VBD 60, mass
8) to 3.824 (XPBD 30, mass 16). 3.55 is near its middle, 6.6% over the one
and 7.7% under the other. StretchStrength 40 closed the gap again (VBD 8 at
2.747, XPBD 16 at 2.743, 30 ticks).

U4, Mend 1 s after the first tear, then one step. Moved is the furthest a
particle went in that step; kick is the most its speed changed:

| scene | solver | ticks | mend | mended | longest x rest | moved | kick | torn again |
|---|---|---|---|---|---|---|---|---|
| ladder 16 | XPBD | 60 | all | 17 | 1.65 | 0.39 | 19.6 | 0 |
| ladder 16 | XPBD | 30 | all | 24 | 1.20 | 0.38 | 18.9 | 0 |
| ladder 16 | VBD | 60 | all | 37 | 38.78 | 11.32 | 12.8 | 0 |
| ladder 16 | VBD | 60 | near only | 1 (36 skipped) | 0.00 | 0.16 | 2.6 | 0 |
| ladder 16 | VBD | 30 | all | 37 | 38.84 | 12.07 | 10.7 | 0 |
| ladder 16 | VBD | 30 | near only | 1 (36 skipped) | 0.00 | 0.35 | 4.3 | 0 |
| tear (3 s) | XPBD | 60 | all | 166 | 423.51 | 109.38 | 202.3 | 39 |
| tear (3 s) | XPBD | 60 | near only | 20 (146 skipped) | 1.35 | 2.24 | 11.8 | 0 |
| tear (3 s) | XPBD | 30 | all | 168 | 445.28 | 115.20 | 140.6 | 29 |
| tear (3 s) | XPBD | 30 | near only | 14 (154 skipped) | 1.34 | 4.52 | 9.1 | 0 |
| tear (3 s) | VBD | 60 | all | 154 | 302.82 | 77.34 | 121.8 | 80 |
| tear (3 s) | VBD | 60 | near only | 63 (91 skipped) | 1.33 | 1.98 | 5.3 | 0 |
| tear (3 s) | VBD | 30 | all | 120 | 353.72 | 90.61 | 141.8 | 23 |
| tear (3 s) | VBD | 30 | near only | 69 (51 skipped) | 1.35 | 4.33 | 7.8 | 0 |

XPBD's ladder tear is a slit with no far link, so its two mends are the same.
A Mend of every link pulls far cloth across in one step: 77 to 115 studs on
`tear` (2700 to 6600 studs/s over the step) and the VBD scrap 11 to 12 studs
up off the floor. On `tear` 23 to 80 of the links tear again, and VBD at 60
ends with 7 pieces where it had 3. The VBD scrap ends its step at only 10.7
to 12.8 studs/s, so a speed read at the step's end misses the yank. Skipping
links past Rest x TearStretch changes no speed by more than 11.8 studs/s and
nothing tears again. The near-only moved column is mostly the specks' own
fall (135 studs/s x 1/30 s is 4.5 studs). The "0.00 x rest" link is one
whose two ends lay on top of each other in the scrap on the floor.

Specks the `tear` scenario leaves (its own 48 or 29 ticks, today's coupling):

| solver | ticks | specks | speed as freed, median (most) | fastest after | furthest flown |
|---|---|---|---|---|---|
| XPBD | 60 | 10 | 79.0 (119.4) | 119.4 | 57.8 |
| XPBD | 30 | 11 | 87.1 (134.1) | 134.1 | 61.2 |
| VBD | 60 | 2 | 89.7 (89.7) | 89.7 | 38.7 |
| VBD | 30 | 3 | 84.9 (88.4) | 96.0 | 41.4 |

They come free at about the driven ball's 80 studs/s and then fall at the
cloth's 196.2. The ladder leaves none at TearStretch 3.55. At 3.0 and at 2.6, VBD's
16 (60 ticks) left 2 specks, freed at a median 13.9 and 16.4 studs/s.

The plan's rule for scraps is D4: a script calls `DropPiece`, and the engine
has no limits of its own. The lab cannot apply it: a drop needs the
collision mask that `Cloth::Step` rebuilds each step and inverse masses that
`ListPieces` would then read as held, both in `lab/Cloth.cpp`. In the
engine, a speck draws nothing, because every triangle round it has a torn
edge (K11, deduced). It still costs its solve and widens the gather box
(K14). The plan's D7 proposes dropping such pieces at the tear.

### Free sheet

The `free` scenario is ClothSystem's view of a free Fixed sheet: a lattice that
pushes the ball, so the engine sets a stretch limit on it. The engine's 74.7 is
its bare-particle probe (mono.complexsims/suites/deform/tests/ParticleSystem.cpp), with no lattice and
no limit. `free` now prints both:

| run | momentum of 50 at the end |
|---|---|
| `free`, XPBD today, lattice with the limit | 11.9 |
| `free --coupling carried` | 3.48 |
| `free --no-limit` | 76.5 |
| `free --no-limit --coupling carried` | 50.08 |
| the probe line of `free` (8 substeps, 1 iteration, XPBD today) | 74.70, engine 74.7 |

`--substeps` and `--iterations` set the probe's counts too, so `free --substeps
4` prints the probe's 69.04 beside the engine's 69.0.

### Swing and the others (defaults, XPBD, 60 ticks, today unless said)

| scenario | measured |
|---|---|
| swing | judged R -0.986 of 392.4 over 600 ticks; VBD -0.982. The running remainder never goes above -3.98e-3 (VBD -4.16e-3), so it makes none, but it loses nearly all its drop in 10 s with Damping 1 and WindDrag 0 |
| catch split | from the throw: R -0.941, between -0.304, air -0.035, damping 0.0007, place +0.002 of 112.5 |
| fling split | from the throw: R +1.072 over the run (the hit's +10.42 made, then mostly lost) |

The free sheet rows show that the stretch limit's stops lose momentum on an
unanchored sheet, with or without the carried coupling.

## Open

- The lab's VBD is the copy's (S12 era, before the engine's S13 carry), so
  its brick and heap readings under VBD are not the engine's.
- VBD's momentum and energy errors are not fixed by carrying the ball (U20).
- The stretch limit loses momentum on unanchored sheets.
- A stiff Spring band snapping back loses most of its energy with no counted
  term, and less in longer runs of shorter steps at the same substep. Not
  isolated.
- The closed swing keeps no energy: it loses 98 % of its drop in 10 s under
  both solvers. The engine's closed test only holds that none is made.
- The 30 tick, 40 studs/s fling rows in the engine likely include the spawn
  effect above.
- The between share and the depth once through depend on the toy rigid world.
- With `CarryPushed`, VBD ends with the carried speed instead of `Told / dt`,
  which also changes its result; that is a choice made here, not the engine's.
- The ladder under VBD comes back to only 0.31 to 0.39 of its drop (P7).
- The ladder's tear is a slit or a small hole, and no flap hangs below the
  rim as in the video.
- The lab has no `Cloth::Mend` or `Cloth::DropPiece`. The Mend probe writes
  the links through a `const_cast`, and specks cannot be dropped.
