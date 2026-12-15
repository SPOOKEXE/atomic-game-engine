# Device debris

`GpuBodyField` is a placed `PVInstance` full of rigid debris that is simulated
and drawn on the viewer's GPU. The component holds what was asked for: eight
shapes and a short list of recent commands. It is saved and replicated. The
bodies themselves are neither, so two viewers see the same burst and not the
same resting place of every piece.

**A field decides nothing in gameplay.** No tick can read a body back, gameplay
bodies do not feel debris, and a replay is byte-identical with or without it.
Use an ordinary part for anything a player can stand on, pick up or be blocked
by.

## Scripts

```luau
local debris = Instance.new("GpuBodyField")
debris.Bounds = Vector3.new(60, 30, 60)
debris.MaxBodies = 50000
debris.Parent = workspace

debris:SetShape(0, "Box", Vector3.new(0.4, 0.2, 0.3), { Color = Color3.new(0.5, 0.3, 0.2) })
debris:SetShape(1, "Sphere", Vector3.one * 0.3, { MinimumScale = 0.5 })
debris:SetHull(2, { Vector3.new(0, 0.4, 0), Vector3.new(0.3, 0, 0), Vector3.new(-0.2, 0, 0.3), Vector3.new(-0.2, 0, -0.3) })

debris:Burst(5000, CFrame.new(0, 10, 0), Vector3.new(4, 4, 4), { Spread = 6, Lifetime = 60 })
debris:Impulse(Vector3.new(0, 1, 0), 8, 12)
```

| Method | What it does |
| --- | --- |
| `SetShape(index, kind, size, options?)` | Makes slot 0 to 7 a `Sphere`, `Box` or `Capsule` of a full size, or `None` |
| `SetHull(index, points, options?)` | Makes the slot the convex hull of 4 to 24 points, 64 m across at most |
| `Spawn(index, frame, velocity?, angularVelocity?, lifetime?)` | Makes one body |
| `Burst(count, frame, size, options?)` | Fills a box with bodies. More than fit are stacked above it |
| `Impulse(position, radius, speed)` | Pushes bodies away from a point, less with distance |
| `ClearBodies()` | Removes every body |

Shape options are `Color`, `Density` (kg/m³), `MinimumScale` (each body gets a
size between this share and the whole), and the contact reports below. Burst
options are `Shape` (otherwise each body takes any shape the field has),
`Velocity`, `AngularVelocity`, `Spread`, `Lifetime` in seconds and `Seed`.

Each method returns `false` and changes nothing for a value out of range. A
client may change only fields it made itself.

## Limits

- `MaxBodies` is at most 1,048,576. Past it the oldest bodies make room.
- A field keeps 64 commands. One asked for while all 64 are under a second old
  is refused and counted in `RefusedCommands`.
- A body that leaves `Bounds` is removed, unless `SolidBounds` makes the sides
  walls.
- A viewer that joins late makes the bodies of the bursts still listed. It does
  not replay the pushes.

## Contact reports

`Events` on a shape asks for reports when its bodies touch something: 1 for the
start of a contact, 2 for every step it lasts, 4 for its end, or a sum.
`Layer` (0 to 31) is the layer the shape is in, `EventMask` the layers it
reports touching, and `ImpulseThreshold` the least push worth a report. Host
code reads them for sound and effects through `render::GpuBodyEventsOf`; scripts
and ticks cannot, because they arrive late and differ between machines.

A touch starts when two surfaces are within 1 mm and have pushed as hard as was
asked, and ends when they are 5 mm apart or one of them is gone. A mesh is one
touch however many of its triangles are under the body. The walls of a field
with `SolidBounds` are in layer 0.

- Two bodies that fall asleep touching still touch. They report nothing more
  until one wakes and leaves.
- What holds a sleeping body up may vanish. The body wakes and falls, and that
  one ending is not reported.
- `ClearBodies` ends every touch without a report.
- The device lists 4,096 reports between two readbacks. More than that are
  dropped and counted in `GpuBodyReport::LostEvents`, so ask for hard knocks
  rather than for every step of every contact.
