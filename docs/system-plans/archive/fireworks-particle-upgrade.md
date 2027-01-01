# Fireworks particle upgrade: engine work for a parity port

**Status: done another way.** 3.1 became `ParticleEmitter.TrailOf`, 3.2 `EvenCount` and
`EvenTurned`, 3.3 the trigger `ParticleLived` with `LifeShare`, 3.4 a colour that may be brighter
than white, 3.5 `HaloSize` and `HaloStrength`, and 3.6 lights and sounds that play at a particle and
go along with it by `FollowParticle`. [The demo's own document](../fireworks-demo.md) says how each
gap was closed. What follows is the plan as it was, for its reading of the source.

Upgrade the particle system so the Godot FireHazardLabV2 burst player can be
ported at parity as a scriptless `VisualEffect`, then rewrite `Fireworks.luau`
on top of it. This supersedes section 3 and section 5 of
`fireworks-demo.md`, which recorded the gaps from the demo's point of view.
This document is written from the source's point of view: what the Godot
configuration actually asks for, field by field, and what the engine already
does about each ask.

No implementation in this document yet. Each work item names its module, the
files it touches, and the test that proves it. All items stay inside
`mono.engine` and the existing `effects` / `render` modules, so no new module
and no architecture graph change.

## 1. What the source configures

One `BurstPlayer` node carries one `BurstPreset` resource. The inspector
shows the shape of the whole feature: Effect, Main stars, Star Layers,
Crossette, Spark trail, Brightness and Glow, Star Lifetime, Spark Lifetime,
Smoke trail, Audio, Shell Launch. Every number below is a default from
`BurstPreset.gd` unless a preset overrides it; the six `.tres` presets are
the acceptance set.

### Main stars

- `star_count` 72, `speed` 15.5 +/- 0.16 variation, `vertical_spread` 0.96
  (a squash of the sphere), `gravity` 4.0, `drag` 0.70, `star_life` 1.66
  +/- 0.20, `star_size` 0.21, `star_color` (1, 0.72, 0.36), `preview_seed`
  719, `opposite_pairs` off, `randomize_burst_orientation` on.
- Up to 8 extra `BurstStarLayer` resources: an inner set of stars at the
  burst origin (speed, life, drag, gravity, size, brightness, glow, colour
  gradient), each with its own spark trail. `BurstStarLayer.apply_to` makes
  them visual only: audio off, light energy 0, smoke 0.
- Directions are a golden-angle Fibonacci sphere, optionally mirrored into
  opposite pairs, squashed by `vertical_spread`, with a per-star
  `angle_jitter`. Motion is exponential drag plus gravity, evaluated in
  closed form per star, so any age is exact.

### Trails

Trails are not live emitters. At play time `_make_trail` precomputes every
spark and smoke record along the star's analytic path: a budget-stretched
spacing, `budget_step = (parent_life - 0.02) / (limit * 0.82)`, first spawn
at 0.02 to 0.06 s, later spacing jittered by `randf_range(0.82, 1.18)`.
Sparks inherit `velocity_at(born) * spark_inherit_motion` plus scatter
times `spark_wander`, with horizontal and vertical spread multipliers.
Smoke uses `smoke_drift + scatter * smoke_wander` plus optional inherit.
Sparks fall with `spark_gravity` as `point.y -= 0.5 * spark_gravity * age^2`,
fade `0.92 * (1 - f)^1.6`, and shrink `size * (1 - 0.45 * f)`. Smoke fades
in over `smoke_fade_in` seconds, decays as `(1 - f)^fade_power`, and grows
`size * (0.52 + growth * f)`. Dense sparks above the legacy rate limit are
time-bucketed at 20 buckets per second and generated lazily.

### Crossette

At `crossette_split_time` 0.52 of the parent's life (plus/minus
`crossette_timing_variation` 0.05), each parent splits into
`stars_per_split` 4 children evenly spaced in a plane perpendicular to
flight (or a random plane when `randomize_each_split`). Child velocity is
parent velocity at the split times `child_inherit_motion` 0.30 plus the arm
direction times `child_speed` 6.0. Child diameter is
`star_size * (1 - 0.36 * split_fraction) * crossette_child_size` 0.60.
Children have their own life, gravity, drag, brightness, glow and colour
overrides, and their own trail budgets via `_make_crossette_trails`.

### Brightness, glow, colour over life

`star_brightness_over_life`, `star_size_over_life`, `star_color_over_life`
(Gradient), and the spark equivalents plus child equivalents. The effective
multiplier is clamped to `MAX_LIFETIME_MULTIPLIER` 4.0. Because instance
alpha tops out at one, the player boosts the material albedo by the peak
gain and normalizes instance alpha by it, so brightness above 1 is drawn
without ever writing an alpha above 1. Halos are a separate MultiMesh layer
per role: same particle, `glow_size` 3 multiplier, strength-clamped alpha.
Without a gradient, colour lerps hot-white to the preset colour over the
first 0.36 of life. Star fade runs from `star_fade_start` 0.57 to 1.

### Lights and smoke

Exactly `MAX_STAR_LIGHTS` 8 `OmniLight3D`s, sampled evenly across the burst,
energy split evenly, alternating sides for opposite pairs; after a split,
one child per sampled parent at 0.55 energy. Smoke is lit by a custom
`SmokeLighting.gdshader` reading those 8 positions and colours with
`inverse_range_squared` and `light_falloff`, scaled by
`smoke_light_response`.

### Audio and launch

Positional `AudioStreamPlayer3D`, burst clip at `burst_volume_db`, tail
delayed by `tail_delay` 0.45 s, split pops throttled to at most
`MAX_SPLIT_POP_VOICES` 2, `SPLIT_POP_INTERVAL` 0.085 s. Launch is a
`ShellFlightPath` (tilt, heading, speed range, gravity, drag, wobble,
`time_to_burst`) with ascent spark and smoke trails, a ground flash and
puff. A comet preset is the same flight with no burst.

### Budgets

Per-role caps, not per world: legacy vs extended `MAX_PARENT_SPARKS`
9216 / 11264, `EXTRA_PARENT_SPARKS` 14336, `MAX_PARENT_SMOKE` 4096,
`MAX_CROSSETTE_STARS` 4096, `MAX_CROSSETTE_SPARKS` 6144,
`MAX_CROSSETTE_SMOKE` 4096, `MAX_SPARKS_PER_SECOND` 2048,
`LEGACY_SPARK_RATE_LIMIT` 256.

## 2. What the engine already does about each ask

| Source ask | Engine today |
| --- | --- |
| Star motion: drag + gravity | `ParticleEmitter.Drag` + `Acceleration`, semi-implicit Euler in `particle-step.comp` and in the host step. |
| Follow a particle to place things on it | `VisualEffects` follows births and deaths on the host: `FollowBirth` / `FollowStep` in `ParticleSystem.cpp`, `ParticleBirths` / `ParticleStart` (`Placed`, `Velocity`, `Follower`). `FollowStep` runs the same `Integrate` as the host step, so event positions agree with drawn particles. |
| Spark / smoke trails along a star | Only at birth or death: `ParticleBorn` / `ParticleDied` fire once. No periodic emission while a particle lives. |
| Golden-angle sphere, opposite pairs, planar rings | Nothing. `SpawnDirection` is a random cone around `EmissionDirection`, plus shape-based directions. |
| Split at a life fraction | `ParticleDied` only. Split time and parent life are the same knob. |
| Brightness over life above 1 | `Brightness` is one scalar, folded into the sampled colour table and clamped to [0, 1] by `PackRgb`. The instance stream is 28 bytes with an RGBA8 colour, so nothing HDR can ride on it. |
| Halo layer per particle | Two emitters (core + halo), as the demo does. |
| Smoke lit by 8 sampled star lights | `particle.frag` already samples real local lights (`MediumLocalLight`) scaled by `LightInfluence`. The engine has no equivalent of the Godot custom smoke shader, and does not need one: it needs 8 real lights placed at followed particles. |
| Sound at the split position | `Happen` plays the sound at its own place. |
| Launch with ascent trails | `RateOverDistance` on a shell-parented emitter, as the demo does. No engine work. |

Two source mechanisms do not need porting at all, and the plan should not
recreate them:

- **Closed-form exponential drag.** The engine integrates semi-implicit
  Euler everywhere, and the host follow uses the same `Integrate`, so event
  positions and drawn positions agree. The closed form was a Godot
  convenience for evaluating any age analytically; it is not a visual
  difference worth a second integration model.
- **Dense-spark time bucketing and trail precomputation.** These are CPU
  artifacts of generating thousands of dictionaries up front. The engine's
  fractional `Pending` accumulator plus GPU emission handles high rates
  naturally. Trail *spacing* (budget stretch, first spawn, jitter) is a
  real behavior and is ported as an interval rule, not as precomputation.

## 3. The upgrade, in dependency order

### 3.1 Trail events: emit along a followed particle

New trigger `EffectTrigger::ParticleTrail` on `EffectEvent`, with an
`Interval` (seconds between emissions, already present on the row) and a
`Count` budget per parent. While `StepFollowed` steps a followed particle,
each interval asks the target emitter for one burst at the particle's
current followed position and velocity, using the existing `ParticleStart`
machinery (`Placed`, `Velocity` scaled by `VelocityInheritance`). This is
the one mechanism the demo's per-star parts and emitters exist to fake.

Budget stretching ports as an interval rule, not precomputation: when a
star is born, its trail interval is derived from the parent's lifetime and
the `Count` budget, `interval = (lifetime - 0.02) / (count * 0.82)`, first
spawn delayed 0.02 to 0.06 s, later spacing jittered by 0.82 to 1.18 from
the spawn-index hash that already seeds births. `MAX_FOLLOWED_PARTICLES`
stays a world cap but is reserved per effect at `Reserve` time (stars plus
children), so a 512-star crossette does not starve other effects; an
effect that exceeds its reservation is refused cleanly with `runs.Refused`.

Files: `mono.engine/effects/include/engine/effects/VisualEffects.hpp`,
`mono.engine/effects/src/VisualEffects.cpp`. No shader change, no pool
change. Test: `mono.engine/effects/tests/VisualEffects.cpp` gets a trail
event on a followed emitter and asserts bursts land at the followed
position at the stretched interval, and that a second effect's reservation
is not consumed by the first.

### 3.2 Authored spawn directions

Add a direction mode to `ParticleEmitter`: `SpawnPattern` with `Random`
(current behavior), `GoldenAngle` (Fibonacci sphere, index times the
golden angle, squashed by a `VerticalSpread` field, optionally mirrored
into opposite pairs by an `OppositePairs` flag, per-particle `angle_jitter`
from the spawn hash), and `PlanarRing` (arms evenly spaced in a plane
perpendicular to flight, or a seeded random plane). Consumed in
`SpawnDirection` (`ParticleSystem.cpp`) and mirrored in
`particle-emission.comp`. Deterministic from the spawn index, so recordings
replay and no new randomness plumbing is needed. `EmitterSpawnState`
carries the mode and its two numbers; the authored row stays untouched
per frame.

Files: `Particles.hpp`, `ParticleSystem.hpp` / `.cpp`,
`particle-emission.comp`, `Classes.cpp` (script binding). Test:
`mono.engine/effects/tests/Particles.cpp` asserts the first N directions
of a `GoldenAngle` emitter against the golden-angle sequence, that pairs
mirror, and that `PlanarRing` arms are evenly spaced and perpendicular to
the parent velocity at the split.

### 3.3 Split at a life fraction

`EffectEvent` gains `SplitAt`, a fraction of the source particle's life
(0 means death, current behavior), plus a timing variation. `StepFollowed`
checks the followed particle's age against `Lifetime * SplitAt` and fires
once, at the followed position with the followed velocity. The child
emitter uses `PlanarRing` from 3.2; `VelocityInheritance` on the event is
`child_inherit_motion`, and the child emitter's own `Speed` is
`child_speed`. The child diameter term `star_size * (1 - 0.36 * split_fraction)
* crossette_child_size` rides as a `ParticleStart.Scale` (default 1),
applied at birth in `BirthOf` / `PlaceBirth` and in `particle-emission.comp`.
Child overrides (own life, gravity, drag, brightness, glow, colour) are
just the child emitter's authored fields, exactly as `BurstStarLayer` and
the crossette overrides already separate them in the source.

Files: `VisualEffects.hpp` / `.cpp`, `ParticleSystem.hpp` (the `Scale`
field), `ParticleSystem.cpp`, `particle-emission.comp`. Test:
`VisualEffects.cpp` asserts a split fires at 52% of a known lifetime with
the parent's velocity at that moment, once, and that children inherit at
the authored fraction.

### 3.4 Brightness over life, with the material gain

Add a `Brightness` `NumberSequence` to `ParticleEmitter`, sampled into
`ParticleCurves` as a 16-entry float table. The instance stream does not
change: `RenderParticles` computes per emitter a gain, `max(1, peak)`,
clamped to 4, boosts the batch material albedo by the gain, and normalizes
instance colour and alpha by it, exactly as `_create_layer` does in the
source. The scalar `Brightness` becomes the peak of the curve when no
curve is authored, so existing scenes keep their values. Hot-white to
preset colour over the first 0.36 of life is a `Colour` sequence the
author writes; the engine needs no special case.

Files: `Particles.hpp`, `ParticleSystem.hpp` / `.cpp` (`ParticleCurves`,
`SampleCurves`), `mono.engine/render/src/RenderParticles.cpp`,
`particle.frag` (material gain uniform). Test: `effects/tests/Particles.cpp`
pins the sampled table; `render/tests/presentation/*Gpu.cpp` (or the
existing particle presentation test) asserts a brightness curve peaking at
3.9 renders brighter than a flat 1.0 through the gain path, with instance
alpha never above 1.

### 3.5 Halo as a second draw, not a second emitter

`ParticleEmitter` gains `HaloSize` (multiplier, 0 disables) and
`HaloStrength` (alpha scale). `RenderParticles` draws the batch twice:
halo pass first (size scaled by `HaloSize`, alpha scaled by
`HaloStrength`), then the core pass. No pool change, no extra instances,
no second emitter in the authored tree. With 3.4 the halo largely merges
into bloom, but the source's halo is a real layer and the StarLifetimeDemo
preset exercises it; keep the mechanism, tune by capture.

Files: `Particles.hpp`, `RenderParticles.cpp`, `particle.vert` (size and
alpha scale uniforms through the existing `Options` / `Material` block).
Test: presentation test asserts two draws per halo batch and one for a
plain batch.

### 3.6 Sampled lights and sound at the event position

Generalize `EffectRuns::Flash` into persistent sampled lights: an event
with a `Light` target and a `ParticleBorn` trigger on a star emitter picks
up to 8 followed particles evenly spaced across the burst, alternates
sides for opposite pairs, splits the authored energy evenly, and re-places
the light at the followed particle each tick. After a split, one child per
sampled parent at 0.55 energy. The lights are real, so smoke lit by
`LightInfluence` in `particle.frag` follows them with no shader change;
range and falloff live on the light, as `star_light_range` and
`star_light_falloff` already say. `MAX_EFFECT_FLASHES` becomes the sampled
light budget, 8 per effect by default.

Sound: `Happen` gains a `PlaySoundAt` path for particle-triggered sound
events that moves a pooled sound host to the particle's position before
playing; the authored sound row is never written. This replaces the demo's
hand-pooled sound hosts with the same throttle the source has (two voices,
85 ms apart), enforced in `StepEffects`.

Files: `VisualEffects.hpp` / `.cpp`, `mono.engine/script` only if a binding
is needed (it is not: sounds are authored rows). Tests:
`VisualEffects.cpp` asserts 8 lights track followed particles and a sound
event fires at the split position.

## 4. Budget mapping

Godot's per-role caps map onto per-emitter `MaxParticles` plus the pool's
`BlockCeiling` (4096 by default, raised per role where the source says so):

| Source cap | Engine |
| --- | --- |
| `MAX_PARENT_SPARKS` 9216 / 11264 | spark trail emitter `MaxParticles`, `BlockCeiling` raised to 11264 |
| `MAX_PARENT_SMOKE` 4096 | smoke trail emitter `MaxParticles` |
| `MAX_CROSSETTE_STARS` 4096 | child star emitter `MaxParticles` |
| `MAX_CROSSETTE_SPARKS` 6144 | child spark emitter `MaxParticles` |
| `MAX_CROSSETTE_SMOKE` 4096 | child smoke emitter `MaxParticles` |
| `MAX_SPARKS_PER_SECOND` 2048, `LEGACY_SPARK_RATE_LIMIT` 256 | `Rate` plus the fractional `Pending` accumulator; no bucketing |
| `MAX_STAR_LIGHTS` 8 | sampled-light budget in 3.6 |
| `MAX_PARTICLE_BIRTHS` 1024 (engine) | burst window; unchanged |

The pool capacity for the demo scene is sized from the sum of the six
presets' worst case, not from the 100,000-emitter roadmap number.

## 5. Preset conversion

Each `.tres` becomes one authored `VisualEffect` tree: a star emitter
(golden-angle, drag, gravity, over-life curves), a spark trail emitter, a
smoke trail emitter, a crossette child emitter with `PlanarRing` when
enabled, halo settings on each, 8 sampled lights, burst / tail / split-pop
sounds, and one extra star emitter per `BurstStarLayer` (visual only: no
audio, no lights, no smoke, per `apply_to`). The six presets, in order:

1. GoldChrysanthemum (defaults only), 2. SilverChrysanthemum,
3. GoldOuterRedInner, 4. CrossetteSample, 5. StarLifetimeDemo,
6. CometSample (launch only, no burst).

Acceptance sight per preset: CrossetteSample proves 3.2 + 3.3 (planar arms,
split at 52%), StarLifetimeDemo proves 3.4 + 3.5 (brightness curve peaking
at 3.9, child overrides, split pops), GoldOuterRedInner proves extra
layers, CometSample proves launch stays script-side.

## 6. Demo rewrite and tests

`Fireworks.luau` loses the per-star parts, their two emitters each, the
Heartbeat loop, and the hand-pooled sound hosts. Launch stays in the server
script (flight, not particles), and `PlayEffect` fires the authored effect
at `time_to_burst`. The e2e suite `mono.engine/examples/tests/e2e/Fireworks.cpp`
is rewritten from "star parts exist and move" to "the effect plays, star
count and burst attributes advance, and a second burst follows", using
`ParticleStatistics` rather than part positions.

Every item lands with its test, per `AGENTS.md`. The `effects` module guide
requires `engine.effects.bench.particles` before and after any change to
the step or the emission path; 3.1 and 3.6 are host-side and are
benchmarked against `StepEffects` cost, 3.2 and 3.4 against the step
benchmark. `just test-architecture` must stay green; no new module, no new
tier edge.

## 7. Order of work

1. 3.1 trail events, then the demo rewrite on top of them. This is the
   main cost the demo pays today and it unblocks everything else.
2. 3.2 + 3.3 together: authored directions and split fraction turn the
   composer into a scriptless crossette, the CrossetteSample acceptance.
3. 3.4 + 3.5: brightness curve and halo, against StarLifetimeDemo.
4. 3.6 only as captures demand it, per `fireworks-demo.md` section 3
   item 5: the demo's PointLights already light the ground and the smoke
   reads correctly at demo distance, so sampled lights and sound position
   are last.
5. Preset conversion (section 5) and the e2e rewrite, last, once the
   engine mechanisms are proven by the items above.
