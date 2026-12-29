# GpuBodyField

Rigid debris simulated and drawn on each viewer's device. Nothing can read a body back, so it
decides no gameplay and gameplay bodies do not feel it.

| Call or property | Does |
|---|---|
| `Position`, `Bounds` | Where the bodies live. They move with the field. |
| `SolidBounds` | The sides are walls. Off, a body that leaves is removed. |
| `CollideWithWorld` | Bodies rest on colliding parts, meshes and terrain. |
| `MaxBodies` | At most 1048576. |
| `SetShape(slot, kind, size, options?)` | Slots 0 to 7. `Sphere`, `Box`, `Capsule`, `None`. Full sizes in metres. |
| `SetHull(slot, points, options?)` | A convex hull of at most 24 points. |
| `Spawn(slot, frame, velocity?, angular?, lifetime?)` | One body. |
| `Burst(count, frame, size, options?)` | Many, in a box. `Shape`, `Velocity`, `Spread`, `Lifetime`, `Seed`. |
| `Impulse(position, radius, speed)` | A blast, in metres per second, weaker further out. |
| `ClearBodies()` | Removes all. |

Also `GravityScale`, `Friction`, `Restitution`, `Iterations`, `CanSleep`, `CastShadow`,
`FullPrecision`. Shape `Density` is kg per cubic metre (1000 by default). A field keeps 64
commands; `RefusedCommands` counts the ones it turned away. To see it, run a headless
client with `--capture out.bmp`.

A script-made mesh stops bodies once `CollisionShape` is `Mesh` and `CollisionGeometry` is the
mesh's `ContentId`. Set both a tick after `SetGeometry`: until then it collides as its whole
box. An open sheet has nothing under it, so give it walls to the floor.

Working example: the `Rubble` demo, in `builtin_demos/Rubble/Rubble.luau`.
