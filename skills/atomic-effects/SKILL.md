---
name: atomic-effects
description: Particles, beams, trails, effect timelines and particle fields in the Atomic engine. Use when making, choosing, timing or debugging sparks, smoke, debris, interface confetti, VisualEffect bursts, GPU specks or colliding hail.
---

# Effects

Effects are for the eye. Only `PhysicalParticleField` hits the world. Nothing in game rules may
read any other particle.

## Which particle system

| You want | Use | Facts |
|---|---|---|
| Sparks, smoke, dust, rain at a spot | `ParticleEmitter` | Flat pictures, or a `Mesh` per particle. No collision. |
| Debris, shards, coins, leaves | `ParticleEmitter` with `Mesh` | Lit, shadowed solids in the same pool. |
| Confetti, glows, trails on UI | `ParticleEmitter2D` | Pixels, under a GUI element. |
| Stars, snow or storm specks, up to millions | `GpuParticleField` | Lives on the GPU. Not saved, no collision. |
| Hail or rubble that bounces and is heard | `PhysicalParticleField` | Server and client step the same particles. Collides with anchored parts. |
| Lightning, lasers, a rope of light | `Beam` | Between two `Attachment`s. |
| The path of a sword or a projectile | `Trail` | Two `Attachment`s, history over `Lifetime`. |
| Several parts timed together | `VisualEffect` with `EffectEvent`s | No script needed. Plays replicate. |

## Emitter capabilities

| You want | Use | Facts |
|---|---|---|
| Stream or burst | `Rate`, `Enabled`, `Emit(count)` | `TimeScale` multiplies `Rate`. |
| Moving source | `RateOverDistance`, `VelocityInheritance`, `LockedToPart` | Per metre moved, 0 to 1 share, follow after birth. |
| Lifetime and launch | `Lifetime`, `Speed`, `SpreadAngle`, `EmissionDirection` | Seconds, metres per second, degrees. |
| Shape of birth | `Shape` (`Box`, `Sphere`, `Cylinder`, `Disc`), `ShapeInOut`, `ShapeStyle` (`Volume`, `Surface`), `ShapePartial` | `ShapePartial` is the share that does not emit. |
| Forces | `Acceleration`, `Drag`, `MaxSpeed`, `RadialAcceleration`, `TangentialAcceleration`, `NoiseStrength`, `NoiseFrequency`, `NoiseScrollSpeed` | `Drag` is the share of speed lost per second. |
| Look over life | `Size`, `Color`, `Transparency`, `Squash` | Sequences. `Size` in metres, at most 64. |
| Glow and light | `LightEmission`, `LightInfluence`, `Brightness`, `Additive`, `HaloSize`, `HaloStrength` | `LightInfluence` 0 is fullbright, 1 takes world light. A halo is a glow in the same draw, for bright stars and not for masses. |
| Soft edges | `DepthFade` (metres), `SoftParticles` | `DepthFade` fades into ground and water. `SoftParticles` only rounds an untextured square. |
| Flipbook | `FlipbookLayout` (`Grid2x2` to `Grid64x64`), `FlipbookMode` (`Loop`, `OneShot`, `PingPong`, `Random`) | `FlipbookFramerate`, `FlipbookFrames`, `FlipbookStartRandom`. |
| Facing | `Orientation`: `FacingCamera`, `FacingCameraWorldUp`, `VelocityParallel`, `VelocityPerpendicular` | Paint darts and drops pointing up. |
| Meshes | `Mesh`, `MeshRoughness`, `MeshMetalness`, `MeshCastShadow`, `MeshSpinAxis`, `FarMesh`, `MeshFarDistance`, `MeshMaxDistance` | `Mesh` is an engine mesh, asset or `EditableMesh` content. `Size` is then the longest side. |
| Built-in splash picture | `Texture = "engine.Spray"` with `Grid4x4`, `OneShot` | No upload. |
| Screen effects on the picture | `Effect` (`Enum.SurfaceEffect`), `ContentShader` | Pictures only, not meshes. |

## Interface particles

`ParticleEmitter2D` shares `Rate`, `Lifetime`, curves, flipbook and noise with the 3D one, and has:

| You want | Use | Facts |
|---|---|---|
| Where born | `Position`, `EmitterSize` (UDim2), `Shape`: `Point`, `Line`, `Rectangle`, `Circle`, `Ring`, `Border` | `Border` follows the parent's `UICorner`. |
| Which way | `EmissionMode` (`Angle`, `Outward`, `Inward`), `EmissionAngle`, `Spread` | Degrees clockwise, 0 is up. Y is down: gravity is positive. |
| Blend and order | `BlendMode` (`Normal`, `Additive`, `Multiply`), `ZIndex` | Ordered among the parent's siblings, over the parent. |
| Follow the element | `LockedToParent`, `AlignToVelocity`, `RateOverDistance` (per pixel) | Lengths in pixels, speeds in pixels per second. |

## Timelines

A `VisualEffect` is an `Attachment` whose parts sit under it, authored `Enabled = false`.
Each `EffectEvent` says what happens to one `Target`: an emitter bursts `Count` (or runs its
`Rate` for `Duration`), a `Beam`, `Trail` or light is on for `Duration` then fades over
`FadeTime`, a `ProjectedDecal` stamps, a `Sound` plays, a nested `VisualEffect` plays.
`Trigger` is `Time`, `ParticleBorn`, `ParticleLived` (at `LifeShare`) or `ParticleDied` (with
`Source`), and `Time`, `Repeat`, `Interval`, `Chance`, `Every`, `Skip` set when. A particle's
event may target a whole `VisualEffect`: it plays at the particle, so effects form a graph
(1 to 5 to 25). `Scale` multiplies along it, `MaxDepth` ends a loop, `FollowParticle` makes a
light, sound or effect ride along. `Play`, `Stop(clear)`, `AutoPlay`, `Looped`, `Duration`,
`TimeScale`; read `Playing`, `TimePosition`, `TimeLength`.

## Fields

| You want | Use | Facts |
|---|---|---|
| Wind, vortex, pull on emitters and GPU fields | `VectorField3D` or `VectorField2D` as an ancestor | `Vector` + `Radial` + `Tangential` (by distance), `Axis` (3D), `Bounds` (half size, 0 unbounded), `Falloff`. Added as acceleration to emitters. 2D is XZ. |
| GPU population | `GpuParticleField`: `Bounds` (half size), `RequestedCount`, `Layers` (mask 0 to 7), `SetLayer(index, colour, alpha, size, acceleration)`, `SetSpawnSamples(buffer)`, `VelocityResponse` | Index 0 to 2. At most 8192 samples of 32 bytes. Count rounds to a preset, up to 50 million. |
| Precipitation look | `Source` = `WeatherCompute`, `SourceScale` | Draws rain, snow, hail. A `WeatherVortex` source orbits the field's offset from its foot. |
| Colliding particles | `PhysicalParticleField`: `Bounds` (spawn box half size, top face), `Velocity`, `Acceleration`, `Jitter`, `Rate`, `Lifetime`, `Radius`, `Restitution`, `Response` (`Bounce`, `Stick`, `Die`) | At most 4096 live, 30 s life. Water counts as a hit. |
| Hits | `OnParticleCollision` | Table: `Position`, `Velocity`, `Direction`, `Normal`, `Speed`, `Age`, `ParticleId`, `Instance`, `Field`, `ParticleComponents`. Logged at most `MaxEventsPerStep` (max 256). |
| Weather-driven hail | `Source` = `WeatherCompute` or vortex, `SourceChannel` (`Rain`, `Snow`, `Hail`, `All`, `Debris`), `WindResponse` | Unsourced, machines step on their own ticks and may disagree. |

## Beams and trails

`Beam`: `Attachment0`, `Attachment1`, `Width0`, `Width1`, `CurveSize0`, `CurveSize1`, `Color`,
`Transparency`, `Texture`, `TextureLength`, `TextureSpeed`, `FaceCamera`, `Additive`, `ZOffset`.
`Trail`: the two attachments plus `Lifetime` and `MinLength`. It is sampled at the tick.

## Budgets and limits

| Limit | Value |
|---|---|
| Emitter particles drawn over each other | 256 screens, then thinned (`render.particles.thinned`) |
| Mesh particle triangles per picture | 4 million, then `FarMesh`, then dropped (`render.particles.mesh_made_far`, `mesh_cut`) |
| Interface particles | 4096 per emitter, 32768 per world, in powers of two |
| One effect event / events in one effect | 1000 particles / 1024 |
| Followed particles / bursts at particles in one frame | 4096 / 4096 per world |
| At particles: lights / sounds / effects | 32 / 32 / 2048 per world |
| Nested effects | 8, or the `MaxDepth` of the event |

Over a limit, particles are left out, never queued. Pools are per machine. `MaxParticles` 0
derives the size from rates and lifetime.

## Rules that catch mistakes

- `LightInfluence` 0 is the default: particles glow in the dark until you set it.
- A 3D emitter has no collision, and no `WindAffectsDrag`: use a vector field ancestor for wind.
- An emitter under a `VisualEffect` must be off, or it runs by itself. Do not give a followed `Source` a `Rate`.
- Playing an effect on the server shows on every client; a client `Play` shows only there. A headless server does no effect work.
- Particles of one look (texture, blend) draw as one group and are not sorted within it. Use a second look for separate depths.
- A moved emitter lags the drawn part by up to one tick. `Beam`, `Trail` end and lights do not.
- `ParticleEmitter2D` does nothing under a `UIVirtualCollection` template or in a `NodeCanvas`, and particles die after the element is hidden 0.25 s.

## Examples

- [Burst.luau](examples/Burst.luau): a timeline with a flash, a burst and a chained dust puff.
- [Hail.luau](examples/Hail.luau): colliding particles that report what they hit.
- [Confetti.luau](examples/Confetti.luau): a panel that bursts interface particles.
- [Vortex.luau](examples/Vortex.luau): a vector field bending an emitter, a beam and a trail.

## Read next

- [EFFECTS.md](../../docs/engine/EFFECTS.md), [INTERFACE_PARTICLES.md](../../docs/engine/INTERFACE_PARTICLES.md).
- Demos: `Effects` (timelines, mesh particles), `Particles` (flipbooks, beam, trail, emitters seen through doorways), `Fireworks` (graphs of effects, one star into 625), `Concert` (flames, sparks and rockets drawn from a clock), `Magic` and `MagicTests` (spell presets, scripted bursts), `Orrery` (ten spells, each a film of effects), `Bellbreaker` (a drawn-looking duel: ink and stroke passes, shock waves, all from one clock), `InterfaceEffects`, `StressParticles` (every emitter property, load).
- Source: `mono.engine/effects`, `mono.engine/scene/include/engine/scene/environment` (`PhysicalParticleField.hpp`, `GpuParticleField.hpp`, `VectorField.hpp`).
