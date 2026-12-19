# complexsims lab

A standalone cloth lab. It steps a copy of deform's particle solvers (XPBD and
VBD), energy meter and lattice builder against a toy rigid world, so that cloth
questions can be asked and measured without building the engine.

It is not part of the engine build. The root CMakeLists.txt, the Justfile and the
engine presets do not know it exists.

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

With `CarryPushed` off, the copied code gives the engine's results. The catch
rows below match the engine to the printed digits.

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
gravity is 196.2. The mismatch is the engine's own.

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

PS1 of `docs/system-plans/cloth-pieces.md`. A piece is a set of particles that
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
| slingshot | a Spring band 4 x 1.6 (mass 1) held at both ends; a handle pulls the pouch until each side is `--pull` x (default 3) its rest, a 1 stud ball (mass 1) is seated in the V at rest, a quarter second later the pouch lets go |
| tear | the engine's tear test: TearStretch 1.35, an anchored ball driven at 80 |
| free | an unanchored Fixed 4 x 4 sheet (mass 2.89), weightless, a ball of mass 5 at 10, 8 substeps; also prints the engine's bare-particle free sheet probe |
| swing | a held sheet swinging with no ball, closed, for 600 ticks |

Every scenario has an energy window and a scale for its split:

| name | window from | scale |
|---|---|---|
| catch, fling, trampoline, free | the throw | the ball's kinetic energy as thrown |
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
  `--pull P` (slingshot), `--ghost-ball` (the ball passes through the cloth).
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

`--shots DIR` renders the viewer offscreen into PNGs, one per scene, at the tick
of most stretch after the throw, and for the slingshot also at its exit tick. A
scene that tears is also saved as `NAME-pieces`, a sixth of a second after its
last tear, and as `NAME-end`, at its last tick. Free scraps fall with nothing
under them, so by the end they can be off screen. It opens no window:

```
SDL_VIDEODRIVER=offscreen .cache/build/complexsims/complexsims_lab \
  --shots .cache/complexsims-shots --shot-scenes catch,fling,slingshot
```

The window itself has not been opened in testing; only the offscreen path has
been checked.

## Tests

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

## Measured

All numbers here are measured with this lab at commit `b3b649242` (Release with
debug info). "Engine" columns are quoted from
`docs/system-plans/cloth-remake.md` at `e5eed33a9`, not run here. Back is the
ball's speed out over its speed in. R and the other shares are of the ball's
kinetic energy at entry, summed over the hit window.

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

### Free sheet

The `free` scenario is ClothSystem's view of a free Fixed sheet: a lattice that
pushes the ball, so the engine sets a stretch limit on it. The engine's 74.7 is
its bare-particle probe (deform/tests/ParticleSystem.cpp), with no lattice and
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
