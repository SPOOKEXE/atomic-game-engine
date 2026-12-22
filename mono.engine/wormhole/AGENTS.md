# wormhole - module invariants

L2, `shared` tier. The reference for wormhole light and riders
(`docs/system-plans/wormholes.md`): the 4D mouth surface, the geodesic step and
march, the sphere lens table and rider stepping. The shader and the physics
riders are checked against it, never the other way round.

## What may go in

- Only `Engine::core` is linked, and nothing from its headers is used.
- No world, scene, ECS, physics or render type. Placing a mouth, authority and
  drawing are the caller's.
- Doubles only, in mouth-local coordinates. `Double3` and `Double4` are the
  interface types; no glm and no `core::Vector3`, which is float.

## Side B's chart is reflected

Side B's chart is mouth B's frame reflected by `ChartReflection`, across the mouth
plane for every shape, so a trip is a proper rotation and up stays up. Swapping a
state's sides flips position and direction by that reflection, negates w, and
also scales each tangent axis by its own reflection sign. Skip the last and the
trip rotation changes at the swap. `SwapSides` in
`scene/src/portals/Wormhole.cpp` is the one implementation.

## The step is reversible

`Step` turns a fixed-length chord until its end is on the surface and keeps the
chord's tangent part as the velocity. Stepping along the velocity and then
correcting with Newton looks the same and is not reversible. The root find goes
to rounding, not to a tolerance, for the same reason. The A to B to A test
guards this. Only a `FixedStep` march retraces its points; an adaptive one does
not.

## Scale

- Every step bound and tolerance is a fraction of `FeatureLength`. A constant in
  metres in the march is a bug: a 1 mm throat must be as exact as a 1 m one.
- Riders substep by that length, never by frame time, so a fast body cannot skip
  a thin throat.
- A rider that walks along an opening takes long steps (`RiderStepLength`), and one
  that runs out of substeps is not lost. A character waiting in a 1 mm doorway
  strafes thousands of throat lengths a tick.
- Lengths are at least `MINIMUM_LENGTH`. `Softness` is capped at `Depth`, or the
  throat creases at w = 0.

## The lens table and the GPU

- Only a sphere has a table, because only it is a surface of revolution. Other
  shapes march.
- The table's axes are warped. Change a warp here and in the shader together
  (`AngleFromCoordinate`, `resources/shaders/wormhole-surface.glsl`).
- Exit angles grow to several turns, so the upload stays 32-bit float.

## Building

A helper two sources share goes in `src/Common.hpp`, never in an anonymous
namespace in each. Release and bench builds join the module into one source,
where two copies of a name do not compile.

Contact between two riders is not supported, by design.
