# deform - module invariants

L9, `shared` tier. Deformable bodies: XPBD particle solvers for cloth lattices
and soft bodies, and the scene systems that step them. Server and client run
the same code from the same inputs.

## What it does not depend on, and why

- **No `script`, no VM.** Script methods for cloth and soft bodies live in
  `script` and call down into this module. A solver that called up into a VM
  could not be stepped by a server with scripting disabled.
- **No `render`.** This module writes particle positions into scene rows; the
  renderer reads them like any other mesh data. A solver that uploaded its own
  buffers would need a GPU to run on a server.
- **No `assets`.** A lattice is built from numbers and scene rows. Anything
  that needs a decoded mesh gets it through `scene`'s catalogue.

## What a reviewer should refuse

- **Wall-clock time in a step.** The solver advances in fixed substeps from the
  tick's delta. Two machines given the same inputs must produce the same
  particles, so no `Clock`, no thread-order-dependent accumulation, and no
  unordered container iterated into a result.
- **A constraint solved in an order that depends on memory layout.** Constraint
  lists are built in a fixed order and kept in it; a parallel solve must colour
  constraints first, never race on shared particles.
- **Pinning by overwriting `previous` only.** An anchored particle must have
  both its position and its previous position set, or it gains velocity the
  frame it is released.
- **Raising compliance to hide instability.** Explosions come from too few
  substeps or a degenerate rest length; fix those.
