# mono.complexsims - simulation suites and the cloth lab

Two things that share a folder and no code:

- `suites/`: the tests and benchmarks of `mono.engine/physics` and
  `mono.engine/deform`, run against the engine's own code. **A solver change is
  proved here.**
- Everything else: a standalone lab that steps an old copy of deform's cloth
  solvers against a toy rigid world. README.md has its scenarios, flags and
  measured numbers. **It proves nothing about the engine at HEAD.**

## The suites

- The solvers stay in `mono.engine`. Never copy one here to test it.
- `just sims-test` configures `physics`, `deform` and what they link, and nothing
  above them, then runs both suites. `--preset sims-bench` does the same for a
  benchmark, `just bench suite.engine.deform.* --preset sims-bench`. A new dependency of `deform` goes in the `MONO_SIMS_ONLY` list in
  `mono.engine/CMakeLists.txt`, or that configure stops.
- Every other preset with tests builds the same files as `test_physics` and
  `test_deform`, so `just test` and `check-pr` still run them.
- A suite may include the private headers of the module it tests (`PRIVATE_OF`
  in its CMakeLists.txt). A new header in `physics` or `deform` gets its suite
  here.
- A test that needs a script VM, a renderer, a demo scene or a program stays with
  that module: `examples/tests/e2e`, `scripthost/tests`, `render/tests`.
- `sims` compiles with -O3 and `dev` with -O0. A simulation test must pass on
  both.
- `ClothSystem.cpp` runs its cases at their whole size only when optimised
  (`WHOLE`): on `dev` a case has less cloth and fewer combinations of solver, tick
  rate and settings. Its long cases (`SIMS_CASE`) run in `just sims-test` alone, so
  run that before you commit a cloth change.

## What the lab is

- `deform/`, `core/`: a copy of mono.engine/deform's particle solvers, energy
  meter and lattice builder, and the core math they read, at commit `e5eed33a9`
  (deform unchanged since `e98dd47b2`). Copied from git, not from a working tree.
- `parallel/`: a serial stand-in for `parallel::Jobs`.
- `lab/`: a port of ClothSystem's group step onto plain `Body` structs
  (`Cloth.cpp`), the toy rigid world, the scenarios, the CLI and the viewer.
  `Pieces.cpp` is the cloth pieces plan's finder (PS1). It runs from outside
  the port, after each tick that tore, so it needs no hook in `Cloth.cpp`.
  `Ladder.cpp` is its weight ladder and Mend probe (PS2). The probe writes
  torn links whole through a `const_cast`, because the port has no Mend.
- `tests/`: a Catch2 suite of the scenarios.

## Rules for the lab

- Never add the lab to the root CMakeLists.txt, the Justfile or the engine
  presets; only `suites/` is there. The lab builds on its own and links nothing
  from mono.engine.
- Never edit mono.engine to suit the lab. Changes to the copy and the port are
  marked in a comment starting `Port:`, `Lab:` or `Lab only`; keep it that way.
- `Settings::CarryPushed` exists only here. Off, the copy gives the results the
  engine gave at the copied commit. HEAD has moved on: it has pieces, drops,
  sleep, fabrics and its own carry, which the copy lacks.
- The toy rigid world is NOT the engine's AVBD physics. Do not read rigid-side
  numbers (the "between" share, depth once through, floor bounce) as the
  engine's.
- Do not tune the lab to match an engine number. Report the difference.
- To refresh the copy, take files from a commit (`git show <hash>:path`), diff
  them against this copy, and update the hash here and in README.md.

## Build and run the lab

From the repo root, at low priority, into `.cache/build/complexsims` (never an
engine preset tree):

```
nice -n 19 ionice -c3 cmake -S mono.complexsims -B .cache/build/complexsims -G Ninja \
  -DCOMPLEXSIMS_VIEWER=ON -DCOMPLEXSIMS_TESTS=ON
nice -n 19 ionice -c3 cmake --build .cache/build/complexsims -j 4
.cache/build/complexsims/complexsims_tests
.cache/build/complexsims/complexsims_lab catch
.cache/build/complexsims/complexsims_lab --table
```

`--view` opens a window; ask before opening one. For screenshots without a
window: `SDL_VIDEODRIVER=offscreen complexsims_lab --shots DIR`.
