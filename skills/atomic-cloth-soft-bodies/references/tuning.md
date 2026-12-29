# Cloth settings

## Fabrics

`ClothLattice.Fabric` reads a preset in place of the lattice's own settings.

| `Enum.ClothFabric` | Behaviour |
|---|---|
| `Custom` | The lattice's own settings. |
| `RubberMat` | `Spring`, stretchy, bouncy, never tears. |
| `Net` | `Fixed`, a little elastic, never tears, catches without bounce. |
| `Canvas` | `Spring`, stiff, tears at 1.75 times rest. |
| `Silk` | `Fixed`, barely stretches, folds freely, never tears. |

## Stretch

- `StretchMode` `Fixed`: stiff links and tethers to pins. `Elasticity` 0 barely stretches.
- `Spring`: soft springs that grow to what anchors pull. `StretchStrength` (a sheet hung by one
  edge lengthens by about its inverse), `ShearStrength`, `BendStrength`, `SpringDamping`, `MaxStretch`.
- `Rigidity` 0 folds like silk, 1 barely folds. `UVMode` `Unrolled` keeps texels one size.
- `CollideParticles = false` lets parts pass through one lattice.

## Solver (`ClothGroup.Solver`, `MeshCloth.Solver`)

| `Enum.ClothSolver` | Use |
|---|---|
| `XPBD` (default) | Cheap. Stretches under many links in a line, keeps only particles apart. |
| `VBD` | Barely stretches, friction holds, with `SelfCollision` faces and edges stay apart. |

`Substeps` 1 to 64 (default 4), `Iterations` default 2. When something explodes or tunnels,
raise `Substeps` before softening it.

## Collision

- `CollideWithParts` pushes particles out of parts. `Thickness` is the distance kept.
- `CollisionMode` `Edge` also tests links, so a thin bar cannot slip between particles.
- `SelfCollision` is off by default. `Friction` 0 to 1.
- `ColliderGroup` adds that group's `DeformCollider`s.

## Wind and motion

- `Wind` is air velocity; `WindDrag` carries the cloth toward it per second. `MeshCloth.WindDrag`
  starts at 0, so set it or wind does nothing.
- `Damping` is velocity kept per second. `ClothGroup.Bounciness` (0 to 1) sets how fast a thrown
  thing comes back.
- A fast character: `WorldSpeedLimit`, `WorldRotationLimit`, `WorldInertia`, `LocalInertia`,
  `ParticleSpeedLimit`, `CentrifugalScale`. A teleport: `TeleportDistance`, `TeleportRotation`,
  `TeleportMode` (`None`, `Keep`, `Reset`).
- `MeshCloth` limits from the animated pose: `MaxDistance`, `BackstopDistance`,
  `BackstopRadius`, `WeightAttribute`. Layers: `Layer`, `LayerCoupling`.

## Seeing it

`ShowParticles` draws what the solver collides. `ShowStress` (group) paints strain, red at the
tear limit.

## Cost

A renderer may step a group on the GPU only when just the picture depends on it: `XPBD`, no
tearing, no self collision, no `PushParts`, no `ShowStress`, no pins and no script reading its
particles (other conditions in `DeviceMaySolve`, `mono.engine/deform/src/ClothSystem.cpp`).
Measured tick costs are in [cloth-performance.md](../../../docs/system-plans/cloth-performance.md).
