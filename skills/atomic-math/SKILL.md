---
name: atomic-math
description: Math and value types in the Atomic engine - vectors, CFrame, colours, sequences, splines, tweens, Random, and the math.* geometry library over lists or buffers. Use when doing geometry, raycasts on triangles, mesh building, curves, easing or bulk number work in a script.
---

# Math and value types

Value types are copied, not instances. `math` holds the language's functions plus the engine's
geometry, all pure: arguments in, answer out, no world.

## Capabilities

### Value types

| You want | Use | Facts |
|---|---|---|
| 3D point or direction | `Vector3` | Luau's native vector: `type(v)` is `"vector"`, `typeof` is `"Vector3"`. Compared by value as a table key. |
| 2D point | `Vector2` | `zero`, `one`, `xAxis`, `yAxis`. |
| Place and turn | `CFrame` (`new`, `lookAt`, `lookAlong`, `fromAxisAngle`, `fromMatrix`, `fromRotationBetweenVectors`, `Angles`) | Radians. `Angles` turns X, then Y, then Z. |
| Ray as a value | `Ray` | The direction is made unit, so its length is lost. `PointAt(distance)`. |
| A box of space | `Region3` (`CFrame`, `Size`), `Rect` (2D, `Width`, `Height`) | Values only. |
| Interface sizes | `UDim`, `UDim2` (`new`, `fromScale`, `fromOffset`) | Scale plus offset in pixels. |
| Colour | `Color3` (`new`, `fromRGB`, `fromHSV`, `fromHex`, `toHSV`) | `Lerp`, `ToHex` (no `#`). |
| A range or a curve over 0 to 1 | `NumberRange`, `NumberSequence`, `ColorSequence`, `NumberSequenceKeypoint`, `ColorSequenceKeypoint` | `NumberSequence:Evaluate(t)`. Only number keypoints have an `Envelope`. |
| Seeded numbers | `Random.new(seed)` | No seed means seed 0. `NextNumber`, `NextInteger` (both ends), `NextUnitVector2/3`, `NextNumbers(n)` gives a buffer of f32, up to a million. |

### Curves and motion

| You want | Use | Facts |
|---|---|---|
| A curve through points | `Spline.new(points, kind, closed)` | Up to 128 points, immutable. `Enum.SplineKind`: `Linear`, `CatmullRom` (default, centripetal), `Bezier`, `BSpline`. |
| Constant speed on it | `ParameterAtDistance`, `PositionAtDistance`, `Length` | `t` gives each segment an equal share, not equal length. |
| Orient along it | `FrameAt(t, up)`, `Tangent` | Look vector is the tangent. |
| Points, nearest point | `Sample(count)`, `ClosestParameter(point)`, `DistanceAtParameter` | Samples are evenly spaced by arc length. |
| Animate properties | `TweenService:Create(instance, info, goals)` gives a `Tween` | `Play`, `Pause`, `Cancel`, `Completed`. Steps on the tick. |
| Shape and repeat it | `TweenInfo.new(time, style, direction, repeatCount, reverses, delay)` | `repeatCount` is extra runs, negative is endless. |
| Easing alone | `TweenService:GetValue(alpha, style, direction)`, `TweenInfo:Evaluate(seconds)` | `Enum.EasingStyle`: `Linear`, `Quad`, `Cubic`, `Quart`, `Quint`, `Sine`, `Exponential`, `Circular`, `Back`, `Elastic`, `Bounce`. Direction `In`, `Out`, `InOut`. |

### The `math` geometry groups

Full signatures and byte layouts: [MATH.md](../../docs/engine/MATH.md).

| Group | What it is for |
|---|---|
| `math.raycast` | Ray against triangle, quad, box, sphere, plane, or a whole mesh (`nearest`, `all`). |
| `math.triangles` | Closest point, barycentric weights, normal, area, nearest on packed rows. |
| `math.quads` | Closest point and u, v on a four-corner patch. |
| `math.segments` | Closest point on a segment, or between two. |
| `math.boxes` | Contains, closest, distance and bounds of a turned box. |
| `math.planes` | Project onto a plane, signed distance. |
| `math.mesh` | Build (`tube`, `lathe`, `cap`, `stitch`, `merge`, `subdivide`, `mirror`, `weld`), query (`buildTree`, `closestTo`, `normals`, `scatter`), and `*Into` kernels (skin, smooth, depth). |
| `math.streams` | Bulk `axpy`, `gather`, `scatter`, `interleave` over packed f32 and u32. |
| `math.deform` | Inner loops for your own cloth or soft bones: `solveLinks`, `shapeMatch`, `dualQuaternionSkin`. |
| `math.raster` | Paint capsules near a mesh surface into a UDIM tile (`capsules`). |
| `math.kinematics` | Bone chains: `forward`, `toLocal`, `twoBone`, `fabrik`, `ccd`, `aim`. |

Draw a result with `EditableMesh:SetGeometryFromMesh` or `SetGeometryFromBuffer`
(see `atomic-parts-meshes-materials`).

### Measured deformation

| You want | Use | Facts |
|---|---|---|
| Stretch and squash of a drawn mesh each frame | a `Tension` instance under the part | Writes (compression, tension, cos 2phi, sin 2phi) into vertex attribute `OutputAttribute`. `Source` is `Rest` or `Attribute`. See `atomic-cloth-soft-bodies`. |

## Lists or buffers

- A mesh is `{ Positions, Indices }` as tables, or as buffers with offsets and strides. A
  function returns the kind it was given. `math.mesh.isBufferCompatible` and `validate` check one.
- Lists are copied on each call. Past a few hundred vertices, or work every frame, use buffers
  and the `*Into` functions, which write to buffers you own and allocate nothing.
- Buffers are little-endian. In JavaScript a buffer is an `ArrayBuffer` or typed array.
- `*Into` and `streams` return `false` and write nothing on a short buffer or bad index.

## Rules that catch mistakes

- Triangle and vertex numbers count from 0, also in Luau. Luau lists count from 1.
- A miss is `nil` (`null` in JavaScript). Several results are several values in Luau, one array in
  JavaScript. JavaScript's `math` is the engine's, `Math` the language's.
- `math.raycast` distances are multiples of the direction. Pass a segment and limit 1 to test it.
  It hits only what you pass; for the world use `workspace:Raycast` (`atomic-physics`).
- A `buildTree` result is a copy of the corners. Build it again after vertices move.
- `tubeInto`, `latheInto`, `capInto` use f64 positions and do not place vertices where `tube`,
  `lathe`, `cap` do.
- `Random` is a pure function of seed and draw count, so it replays. `math.random` is seeded
  per world instead.
- A tween takes its start values when played, and refuses a property with no midpoint (a boolean).
- `TweenService` clamps alpha to 0 to 1.
- The old `Triangle`, `MeshKernels`, `GeometryService` and `KinematicsService` globals are gone.
  The map to `math.*` is in MATH.md.

## Examples

- [Values.luau](examples/Values.luau): frames, rays, colours, sequences and interface sizes.
- [Geometry.luau](examples/Geometry.luau): a tube mesh, rays on its tree, a buffer stream.
- [Motion.luau](examples/Motion.luau): a part on a spline, a tween with easing, seeded random.

## Read next

- Source: `mono.engine/core/include/engine/core/types`, `mono.engine/core/include/engine/core/math`,
  `mono.engine/script/include/engine/script/MathLibrary.hpp`.
- Skills: `atomic-scripting` (member lookup), `atomic-cpp-engine`.
