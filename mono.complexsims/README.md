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
  anchors change.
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

## Scenarios

| name | what |
|---|---|
| catch | the engine's catch net (ThrowIntoNet): a ball of mass 1 thrown at 15 (or `--speed`) into a Fixed net |
| fling | P14's sheet: Spring, strength 1, mass 1, SpringDamping 0, held on four sides, closed, weightless, no floor |
| trampoline | a 10 x 10 Spring sheet at y = 5, ball thrown down at 40 from y = 8 |
| slingshot | a Spring band; a handle pulls the pouch `--pull` x (default 3) back, then the pouch anchors let go |
| tear | the engine's tear test: TearStretch 1.35, an anchored ball driven at 80 |
| free | an unanchored Fixed 4 x 4 sheet (mass 2.89), weightless, a ball of mass 5 at 10, 8 substeps |
| swing | a held sheet swinging with no ball, closed, for 600 ticks |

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
- Ball: `--speed`, `--spawn D` (how far in front of the net it is made).
- Output: `--every N` (a row every N ticks), `--csv FILE` (every tick),
  `--table` (all the tables below, about 50 s).

The default output gives the ball's speed in and out and the rebound ratio,
the depth, the most stretched link, anchor drift, links torn, the hit's energy
split (R, contact and free R, between, damping, air, springs, place), the
meter's worst remainder, and momentum at the end.

### Viewer

`--view` opens an SDL window with an ImGui panel: scenario, solver, coupling,
sliders, play, pause, step and reset. Links are drawn grey to amber by stretch,
anchors in cyan.

`--shots DIR` renders the viewer offscreen into PNGs, one per scene, at the tick
of most stretch after the throw. It opens no window:

```
SDL_VIDEODRIVER=offscreen .cache/build/complexsims/complexsims_lab \
  --shots .cache/complexsims-shots --shot-scenes catch,fling,slingshot
```

The window itself has not been opened in testing; only the offscreen path has
been checked.

## Tests

`tests/Scenarios.cpp` (Catch2) checks:

- The catch: anchors hold, the ball does not go through, and the rebound is
  within 0.01 of the engine's 2.33 (15) and 2.38 (40).
- The closed catch: R and back each within 0.002 of the engine's -0.969 and
  0.125 (XPBD) and -0.919 and 0.263 (VBD).
- The closed swing: every step judged after the first, and no step makes more
  than 2e-4 of the scale, both solvers, both rates.
- The meter only reads: a metered and an unmetered run are byte-equal.
- The fling (ball made 3.2 out): today makes energy (R > 5 for XPBD); carried
  makes none (R at most 0.01), comes back at least 0.7, stretches, holds the
  ball and the anchors.
- The free sheet probe: today within 0.06 of the engine's 51.9, 69.0, 74.7 and
  78.5; carried within 0.5 of the 50 thrown, except at 1 substep where carried
  and today are the same step.
- Every scenario runs finite; the tear tears; the slingshot launches.

## Measured

All numbers here are measured with this lab at commit `3a29f4b93` (Release with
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

### Other scenarios (defaults, XPBD, 60 ticks, today unless said)

| scenario | measured |
|---|---|
| trampoline | back 5.27 of 40 (0.132), stretch 1.93, R +0.016; VBD back 0.260; XPBD carried back 0.689, R -0.064 |
| slingshot, pull 3 | launch 17.17 (stretch 4.87); VBD 23.72 (4.27); XPBD carried 31.28 (3.46). 103 of 135 steps judged: anchor work and the release are not metered |
| tear at 80 | 166 links torn, first at tick 14, most stretch 1.334; VBD 154 torn |
| free, defaults (stretch limit on) | 11.9 of 50 momentum at the end; carried 3.48 |
| free, `--no-limit` | 76.5 at the end; carried 50.08 (R -0.33) |
| swing | 599 of 600 steps judged, worst summed remainder -3.98e-3 of 392.4, worst step +1.49e-3; VBD -4.16e-3 and +3.5e-2 |

The free sheet rows show that the stretch limit's stops lose momentum on an
unanchored sheet, with or without the carried coupling.

## Open

- VBD's momentum and energy errors are not fixed by carrying the ball (U20).
- The stretch limit loses momentum on unanchored sheets.
- The 30 tick, 40 studs/s fling rows in the engine likely include the spawn
  effect above.
- The between share and the depth once through depend on the toy rigid world.
- With `CarryPushed`, VBD ends with the carried speed instead of `Told / dt`,
  which also changes its result; that is a choice made here, not the engine's.
