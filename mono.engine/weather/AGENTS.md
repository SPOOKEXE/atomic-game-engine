# weather - module invariants

L8, `shared` tier. Weather definitions, deterministic evaluation, time anchors,
assembly decisions, stateful evolution and checkpoint codecs.
[`docs/Design.md`](docs/Design.md) has the algorithm, the units and the encoding.

## Ownership

- It may link `core`, `ecs`, `parallel` and `scene`. Not `render`, `graph`,
  `replication`, `assets`, `effects` or `physics`. GPU resources and layouts are
  `render`'s, and network adapters carry copied values.
- `scene::WeatherCompute` is the authored definition, and the ECS owns it and the
  accepted timeline. A cache here holds derived keys and prepared arithmetic,
  never a second definition or a dirty flag.

## Samples do not depend on the viewer

- A sample is a pure function of the definition, the accepted weather time and
  the lattice coordinate. Allocation order, page slots, the camera and the frame
  count may not enter a seed.
- Overflow, signed conversion and rounding are written out, and the scalar and
  batched paths pass the same fixtures.
- Gameplay never reads GPU clouds back. It uses the shared fixed-tick arithmetic.
  Lighting may differ between backends; weather events may not.
- The eight-byte sample is a portable encoding, not a shader struct.

## Time

- A wind or rate change first resolves the old anchor at the change tick and then
  sets the new one. Changed in place, the field jumps.
- Never add up a client's frame deltas and never cast a full tick to float.
- Wrap a phase only where the field has that period.
- Stateful evolution needs its whole state and a compatible checkpoint. Do not
  replace lost history with a seed reset.
- Weight vapour mixing ratio by dry-air mass and condensate concentration by
  volume.

## Residency and assemblies

- Five seconds is how often pages are maintained. It is not a timestep. Motion
  and growth widen the bounds between passes, and a teleport or a new definition
  asks for maintenance early.
- Out of page budget, keep coarse coverage. Never publish missing children.
- Merging has an error bound and keeps enough to split again. Camera detail does
  not change the stateful evolution.

## Checks

Suites are `engine.weather.*`. `just weather-fuzz` covers the checkpoint parser,
and `just bench suite.engine.weather.*` and its neighbours the cost. Visual error thresholds and
performance budgets are conventions until a fixture measures them.
