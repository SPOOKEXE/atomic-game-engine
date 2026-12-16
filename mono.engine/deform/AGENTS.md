# deform - module invariants

L9, `shared` tier. Cloth, soft bodies and strands: particle solvers (XPBD and
VBD) and the scene systems that step them. Server and client run the same code
from the same inputs.

## Dependencies

- `physics`, for the colliders a particle is pushed out of and the bodies it
  pushes back.
- `assets`, only for the built-in primitive meshes. A published mesh arrives
  through `scene`.
- No script VM. `script` binds its methods and calls down, so a server without
  scripting can still step these.
- No `render`. Particles go into scene rows and the renderer reads them.

## What a reviewer should refuse

- Wall-clock time in a step, or an unordered container walked into a result. The
  solver takes fixed substeps of the tick's delta.
- An order that depends on memory layout or on workers. Constraints keep their
  built order, and a parallel pass colours them first so no two in a colour share
  a particle.
- Pinning a particle by its previous position only. Set both, or it gains speed
  when released.
- More compliance to hide an explosion. Look for too few substeps or a
  degenerate rest length.
- A setting the device's solver lacks, with no line for it in `DeviceMaySolve`
  (`ClothSystem.cpp`). The GPU would draw that cloth as if the setting were off.
- Anything in the simulation that reads what a device returned. It is frames old
  and serves only the drawn box and the hand back to the CPU.

Measure with `just cloth-solver-bench`, and the GPU with `just device-cloth-bench`.
