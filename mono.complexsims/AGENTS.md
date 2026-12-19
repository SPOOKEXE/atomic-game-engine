# mono.complexsims - cloth lab

A standalone lab that steps a copy of deform's cloth solvers against a toy rigid
world. README.md has the scenarios, flags and measured numbers.

## What it is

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

## Rules

- Never add this folder to the root CMakeLists.txt, the Justfile or the engine
  presets. It builds on its own and links nothing from mono.engine.
- Never edit mono.engine to suit the lab. Changes to the copy and the port are
  marked in a comment starting `Port:`, `Lab:` or `Lab only`; keep it that way.
- `Settings::CarryPushed` exists only here. Off, the copy gives the engine's
  results; the catch rows must keep matching the engine.
- The toy rigid world is NOT the engine's AVBD physics. Do not read rigid-side
  numbers (the "between" share, depth once through, floor bounce) as the
  engine's.
- Do not tune the lab to match an engine number. Report the difference.
- To refresh the copy, take files from a commit (`git show <hash>:path`), diff
  them against this copy, and update the hash here and in README.md.

## Build and run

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
