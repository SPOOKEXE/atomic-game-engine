# wormhole - module invariants

L2, `shared` tier. This module links only `Engine::core`, and uses nothing from
it but the build. It is the CPU reference for wormhole light and riders
(`docs/system-plans/wormholes.md`); the lens shader and physics riders are
checked against it, so a test failure points at one layer.

## What may go in, and what may not

- The 4D mouth surface, the geodesic step and march, the sphere lens table and
  rider stepping, all in mouth-local doubles.
- No world, scene, ECS, physics or render type. Mouth transforms, authority
  transfer and drawing are the caller's. Side B maps into its world through
  `destination * source^-1`, the `SeamTransform` convention, outside here.
- No float. The reference is doubles; the GPU's halves are checked against it,
  never the other way round.
- No glm or `core::Vector3` in the interface. `Double3` and `Double4` are the
  value types, because `Vector3` is float.

## The step is reversible; keep it that way

`Step` rotates a fixed-length chord from the velocity toward the normal until
its end is on the surface, then takes the chord's tangent part as the new
velocity. That is exactly time-reversible for any deterministic normal field.
Replacing it with "step along the velocity, then Newton along the gradient"
looks equivalent and loses reversibility, which the A to B to A test (measured
at about 1e-12) would catch. The root find must converge to rounding, not to a
tolerance, for the same reason.

Only fixed-step marches are reversible. The adaptive step depends on where a
step starts, so a reversed adaptive march takes different steps. With
`FixedStep`, `March` also stops a whole number of steps short of the lens so a
reversed ray retraces the same points.

## Steps and tolerances scale with the throat

Every step bound and tolerance is a fraction of `FeatureLength` (depth, thinnest
shape dimension, squashed waist). Doubles are scale-invariant, so that, not a
change of units, is what keeps a 1 mm throat as resolved as a 1 m one. A
constant in metres anywhere in the march is a bug.

Riders substep by the same step length, never by frame time. A 100 m/s body
through a 1 mm throat takes about 60 substeps and cannot skip it.

## Lengths are floored at 1 mm; softness is capped at depth

`Depth`, every shape size and `FeatureLength` are at least `MINIMUM_LENGTH`.
`Softness` above `Depth` would make the two rims' blends overlap and crease the
throat at w = 0; it is clamped instead.

## The lens table is sphere-only and its axes are warped

Only a sphere mouth is a surface of revolution, so only it gets a table; every
other shape marches. The table's l axis covers only the curved part, because a
flat-sheet eye runs straight to it, and its angle axis packs samples toward the
critical angle where the exit angle diverges. Changing either warp without the
other side (the shader) using the same `AngleFromCoordinate` breaks parity.

## Not here yet

- The shader integrator and the RGBA16F upload of `LensTable` (phase 2 and 3).
  Integrated angles grow to several turns; check half precision before
  uploading them raw.
- Throat length `L` as a separate flat stretch: open in the plan. `Depth` is
  the only length along w.
- Rider-rider contact: not supported by design.
