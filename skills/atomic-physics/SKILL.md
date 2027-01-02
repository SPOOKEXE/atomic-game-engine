---
name: atomic-physics
description: Rigid-body physics in the Atomic engine - forces, collision modes and groups, contact rules and events, queries, joints, breaking, debris and vehicles. Use when moving, colliding, querying, joining or destroying parts, or debugging physics.
---

# Physics

The engine's own solver, with no physics library behind it. The same binary on the same
platform gives the same result, and nothing more is promised. Units are metres, kilograms,
seconds and newtons. `workspace.Gravity` starts at 9.81 m/s².

## Capabilities

### Bodies and forces

| You want | Use | Facts |
|---|---|---|
| A body that moves | `Anchored = false` | `Kinematic`: scripts or animation move it; it pushes bodies and is not pushed. |
| A mass | `CustomPhysicalProperties = true`, then `Density` | Without it a part weighs 1 kg at any size. `Mass` is read-only, and 0 while anchored. |
| Feel | `Friction`, `Elasticity`, `LinearDamping`, `AngularDamping` | `Density`, `Friction` and `Elasticity` count only with `CustomPhysicalProperties`. A named surface is the other route. |
| A kick | `ApplyImpulse`, `ApplyImpulseAtPosition`, `ApplyAngularImpulse` | Impulse in newton seconds. |
| A steady push | `SetAppliedForce`, `GetAppliedForce`, `GetAppliedTorque` | World space, newtons. It stays until replaced. |
| What a joint carries | `GetConstraintForce`, `GetConstraintTorque` | Load over the last step, newtons and newton metres. |
| Velocity | `SetLinearVelocity`, `SetAngularVelocity` and the getters | Methods, not properties. |
| Who simulates | `SetNetworkOwner(player)`, `nil` for the server | Takes an unanchored part and its whole assembly. |
| A way down of its own | `GravityController` under a part, model or character: `Direction` or `Target`, `Strength` | Characters walk on walls and ceilings, turned smoothly. Up is not always +Y: ask `workspace:GetUpAt`, `part:GetGravityUp`. See [GRAVITY.md](../../docs/engine/GRAVITY.md). |
| Slow, stop or speed up time | `TimeVolume` (`Ball`, `Box`, `Cone`, `Everywhere`) with `Rate` 0 to 4; `LocalTime` under one thing | `workspace:GetTimeRate(position)` reads it. See [LOCAL_TIME.md](../../docs/engine/LOCAL_TIME.md). |
| Float or sink | `WaterBody` acts on every moving part; `Buoyancy` child changes it | `VolumeScale`, `DragScale`, `Enabled`. See [WATER.md](../../docs/engine/WATER.md). |

### Collision

| You want | Use | Facts |
|---|---|---|
| A fast body that does not tunnel | `CollisionDetection` | `Swept` (default): stops at the first hit and goes on next step. `Discrete`: cheapest, passes thin walls. `Continuous`: bounces inside the step, for small fast bodies. |
| Another shape | `Part.Shape`, `CollisionShape`, `CollisionGeometry` | `Box`, `Sphere`, `Cylinder`, `Capsule`, `Hull`, `Mesh`, `PreciseConvexDecomposition`. `Mesh` has no inside, so keep it static. |
| Groups that ignore each other | `PhysicsService:RegisterCollisionGroup`, `CollisionGroupSetCollidable`, `CollisionGroup` | |
| Two parts that never meet | `PhysicsService:SetPartsCollidable(a, b, false)` | `GetPairFilter` says which filter decides. |
| A trigger | `CanCollide = false` | Reports contacts, pushes nothing. |
| A conveyor | `PhysicsService:SetSurface(name, { SurfaceVelocity = ... })`, `SurfaceName` | The part stays still. Also `Friction` (0 to 100), `StaticFriction`, `Restitution`, `RollingResistance`, combine modes. |
| A one-way platform | `SetContactRule({ First = "Climber", Second = "Grate", OneWay = true })` | `First` passes `Second` from below. Names are surfaces, or groups with `Match = "CollisionGroup"`. |
| Contact events | `Touched`, `TouchEnded`, `PhysicsService.ContactBegan`, `ContactEnded`, `ContactPersisted`, `ContactImpact` | `SetContactEvents(part, { Persisted, ImpulseThreshold })`. `Persisted` is off and impact needs a threshold. |

### Queries

All are on `workspace` and take a `RaycastParams`.

| You want | Use | Facts |
|---|---|---|
| A ray | `Raycast`, `RaycastAll`, `RaycastThroughPortals` | The direction's length is the range. |
| A swept shape, first hit | `Blockcast`, `Spherecast`, `Capsulecast`, `Shapecast` | `BlockCast` and `SphereCast` (capital C) return every part met. |
| Parts in a volume | `OverlapBox`, `GetPartBoundsInBox`, `OverlapSphere`, `GetPartBoundsInRadius`, `OverlapCapsule`, `GetPartsInPart` | `MaxParts` caps them; `Truncated` says more were there. |
| Thousands at once | `RaycastBatch`, `SpherecastBatch`, `OverlapSphereBatch` | Up to 4096 queries, over every core. A miss is `false`. |
| Nearest surface | `GetClosestPoint`, `GetMaterialAt` | |
| Filters | `FilterType`, `FilterDescendantsInstances`, `CollisionGroup`, `Triggers`, `Purpose` | `CanQuery = false` hides a part. `SetQueryPassThrough` lets `Camera` or `Aim` queries through one. |

### Joints

A `Constraint` joins `Attachment0` to `Attachment1`; with no `Attachment1` it is pinned to
the world. The joint axis is the X axis of `Attachment0`.

| You want | Use | Facts |
|---|---|---|
| Ball, hinge, slider, both | `BallSocketConstraint`, `HingeConstraint`, `PrismaticConstraint`, `CylindricalConstraint` | |
| A maximum length | `RopeConstraint.UpperLimit` | A `LowerLimit` above 0 sets a minimum. |
| A spring | `SpringConstraint`, `Stiffness` (N/m), `Damping` | Rest length is `Target.Position.Magnitude`, 0 until you set it. |
| Stops | `LimitsEnabled` with `LowerLimit`, `UpperLimit` (m) or `LowerAngle`, `UpperAngle` (degrees) | |
| Motor or servo | `AngularActuator`, `LinearActuator` (`Enum.ActuatorType`) | `Motor` holds `AngularVelocity` (rad/s) or `LinearVelocity` (m/s). `Servo` goes to `Target` at most that fast. Caps: `MaxForce`, `MaxTorque`. |
| A weld that keeps the present pose | `WeldConstraint.Part0`, `Part1` | Welded parts are solved as one body. |
| A weld with authored frames | `Weld` (a `JointInstance`): `C0`, `C1` | `Part0 * C0 == Part1 * C1`. |
| An animated rig joint | `Motor6D.Transform` | A `JointInstance`. |
| Joined parts that overlap | `DisableCollisions` | |

At most 4096 joints and welds are solved; past that the newest sit out and `Active` is false.

### Breaking, debris, vehicles

| You want | Use | Facts |
|---|---|---|
| A joint that snaps | `BreakForce` (N), `BreakTorque` (N m) | Sets `Broken`, clears `Enabled`, fires `ConstraintBroke`. Set `Enabled` to repair. |
| A part that reports damage | `BreakImpulse`, or `BreakStress` for `BreakStressTime` | Fires `PartStruck`, `PartStressed`, once. |
| A structure that falls apart | `BreakGroup` | See [breaking.md](references/breaking.md). |
| Thousands of cosmetic bodies | `GpuBodyField` | See [debris.md](references/debris.md). |
| A car | `VehicleController`, `WheelConstraint`, `Seat` | See [vehicles.md](references/vehicles.md). |

## Rules that catch mistakes

- Weight is 1 kg by default. A heavy thing needs `CustomPhysicalProperties`.
- A new part is found by queries only after the next physics step. Query from `Heartbeat`.
- A world steps at its tick rate (60 by default) unless its settings give physics its own
  rate. At most 8 steps run per tick; more are dropped.
- Writing the value a property has does nothing: `Anchored = false` on a loose part keeps its speed.
- A new `Friction`, `Density` or `Material` of a part wakes the bodies asleep on it.
- A crowded 64 m region moves only 4096 bodies per tick, in turns. Sleeping bodies cost no step.
- Physics belongs to the server. A client steps only what `SetNetworkOwner` gave its player.
- A `ViewportFrame` with `PhysicsEnabled` is its own world. No joint crosses worlds.
- `FallenPartsDestroyHeight` on `workspace` removes what falls out of the world.

## Not in the engine

`VectorForce`, `AlignPosition` and other mover classes. Use `SetAppliedForce`, or a constraint
with `Stiffness`, `Target` and an actuator. There is no `NoCollisionConstraint`: use
`SetPartsCollidable`.

## Examples

- [Queries.luau](examples/Queries.luau): ray, swept ball, overlap and batch.
- [Contacts.luau](examples/Contacts.luau): conveyor, trigger, contact event, collision groups.
- [Joints.luau](examples/Joints.luau): motor, spring rest length, rope that snaps.
- [Destruction.luau](examples/Destruction.luau): bake a wall and knock out its base.
- [Car.luau](examples/Car.luau): four wheels driven by a script.

## Read next

- Demos: `ContactRules`, `CollisionModes`, `MidairCollision` (accuracy of each mode),
  `Demolition`, `Rubble`, `DrivingRange`, `Rally` (a script-made car on raycasts),
  `Arena` (raycast weapon), `Playground`, `Slide` (welded movers), `JointChainStress`,
  `StressPhysics` (100 000 loose blocks).
- Modules: `physics` (solver, queries), `collision` (hulls, compounds, meshes), `spatial`
  (indexes). Each has an `AGENTS.md` under `mono.engine/`.
- Test bench: `mono.complexsims/suites/physics` holds the tests and benchmarks.
  `just sims-test physics` runs the tests; a solver change is proved there.
- Cloth and soft bodies: `atomic-cloth-soft-bodies`.
- [PHYSICS.md](../../docs/engine/PHYSICS.md): how the solver works, where its time goes, what was tried and refused.
