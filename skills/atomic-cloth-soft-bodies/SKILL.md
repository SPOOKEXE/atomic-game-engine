---
name: atomic-cloth-soft-bodies
description: Cloth, strands, soft bodies, soft tissue and mesh deformers in the Atomic engine - anchors, seams, tearing, wind, colliders, wrinkles, skin contact. Use when making or debugging anything that bends, flows, jiggles, dents or tears.
---

# Cloth and soft bodies

The `deform` module steps particle solvers for cloth, strands, soft bodies and soft tissue.
Rows are authored as instances. Particles live only in the running simulation: each side
simulates its own copy and nothing per tick is replicated.

## Capabilities

| You want | Use | Facts |
|---|---|---|
| A rectangular sheet, flag, net | `ClothLattice` under a `ClothGroup` | Grid in its `CFrame`'s XY plane. `Columns` and `Rows` 2 to 256, indices from 0. |
| Hold it | `ClothAnchor` under the lattice | `Region` `Point`, `Edge`, `Corner`, `All`. `Target` a part, attachment, bone or tracked point; none holds where built. `Strength` 1 pins. |
| Join two sheets | `ClothSeam` | `LatticeA`, `EdgeA`, `LatticeB`, `EdgeB`, `Reversed`, `CloseGap`. |
| Cloth of any mesh shape | `MeshCloth` under a part | Hangs free except where a `ClothPin` sphere (`Center`, `Radius`, part frame) holds it. `Body` keeps a garment outside a mesh. |
| Thread, strap, cable, fringe | `ClothStrand` under a part or bone | `SetPoints` (at most 64, parent frame), first `Held` follow the parent. |
| A soft copy of a mesh | `SoftBody` with `Mesh` | Pulled toward the posed mesh by `ShapeRetention`. `DeformInPlace` writes its `EditableMesh`. |
| Make a part itself soft | `MeshSoftBody` under it | Press or poke it; `Recovery` low is memory foam. `Resolution` 0 to 4 adds vertices. |
| Softer or creasing spot | `SoftBodyLayer` under a soft body | `Center`, `Radius`, `Softness`, `Crease`. |
| Flesh that jiggles on a rig | `SoftTissue` with `SoftTissueRegion` children | Follows the part by `Recovery`; regions lag. `Support` below 1 for a garment holding it. |
| A shape that is not a part | `DeformCollider` under a bone, attachment or part | `Sphere`, `Capsule`, `Box`, `Plane`. Met by deformables whose `ColliderGroup` is its `Group`, in the same model. |
| Points that ride a deforming mesh | `MeshTracker`, `TrackedVertex`, `TrackedTriangle` | `TrackVertex`, `TrackTriangle`, `TrackClosest`, `TrackSurface`, `RaycastMesh`. |
| Stretch, wrinkles, dents, custom deform | `Tension`, `WrinkleMesh`, `SkinContact`, `MeshDeformer` | GPU, after skinning. See [deformers.md](references/deformers.md). |

Settings, fabrics and solvers are in [tuning.md](references/tuning.md).

## Script calls

Here "body" means `SoftBody`, `MeshSoftBody` or `MeshCloth`.

| Call | On | Does |
|---|---|---|
| `GetParticle`, `GetParticleVelocity`, `PushParticle`, `PlaceParticle`, `PinParticle`, `FindNearestParticle` | lattice | By column and row. |
| `GetParticles` | lattice, strand | World positions. |
| `GetDeformedVertices`, `GetDisplacements`, `Poke`, `FindNearestVertex`, `PlaceVertex`, `PinVertex`, `GetVolumeRatio` | body | |
| `GetTornCount` | lattice, strand, body | |
| `Mend` | lattice, body | Skips links still too far apart to hold. |
| `GetPieces`, `DropPiece` | `ClothGroup` | Scraps after a tear. |
| `GetStretch`, `GetParticlePieces` | lattice | 1 is about to tear. |
| `Reset` | group, lattice, strand, body | Rebuild from the authored shape. |

## Rules that catch mistakes

- `ClothGroup`, `ClothStrand`, `MeshCloth`, `SoftBody` and `SoftTissue` `Gravity` start at (0, -9.81, 0), as parts
  fall. They do not follow a changed `workspace.Gravity`. `MeshSoftBody.Gravity` starts at zero.
- Particle reads are empty until the group has stepped.
- Changing an authored cloth row rebuilds that simulation from rest. Lattice tuning
  (`Fabric`, strengths, cell sizes, `StretchMode`) is read live and rebuilds nothing.
- `PushParticle`, `PinParticle`, `Mend`, `Reset` and the like change one side only. A tear the
  server and a client both see must be caused by shared state.
- Cloth pushes parts back only with `PushParts`. It is secondary motion: client and server drift.
- `TearStretch` 0 never tears. 1.5 is half again the rest length.
- A soft body moved through a part it cannot pass strikes it, dents and slips off. It is never
  drawn out in spikes, and torn ends stay near their part until `Mend`. Move it past the part's
  edge, not through its middle.
- Cost grows with particles and `Substeps`. `VBD` costs about four times `XPBD`.
- Substeps count per 1/60 s, so a 30 tick server does twice as many per tick.

## Examples

- [Flag.luau](examples/Flag.luau): anchored edge, wind, particle reads.
- [Tear.luau](examples/Tear.luau): anchors on moving parts, tearing, pieces and mending.
- [Jelly.luau](examples/Jelly.luau): a soft ball poked and recovering.
- [Garment.luau](examples/Garment.luau): mesh cloth with a pin, a strand and a collider.

## Read next

- Demos: `Cloth` (flags, seams, garments, tearing), `ClothBench` (one station per behaviour,
  each prints `PASS` or `FAIL`), `SoftBodies` (soft bodies, tissue, trackers), `SkinBench`
  (tension, wrinkles, skin contact), `RainYard` (water on surfaces).
- Source: `mono.engine/scene/include/engine/scene/deform` (every property with units),
  `mono.engine/deform/AGENTS.md` (the `deform` module). Spring bone chains are there too.
- Tests and benchmarks: `mono.complexsims/suites/deform`, `just sims-test deform`.
- Your own solver in script: `math.deform` in [MATH.md](../../docs/engine/MATH.md).
- Rigid bodies and colliders: `atomic-physics`.
