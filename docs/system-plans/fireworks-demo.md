# Fireworks demo: port plan and particle system assessment

Port of FireHazardLabV2 (Godot 4) into a built-in demo: `Fireworks.luau` plus
its client companion, sounds in `builtin_demos/Fireworks/assets/`, and an e2e suite.
This document records what the source does, what maps cleanly onto the engine
today, what does not, and the order to fix the gaps in. Skim the mapping
table and section 3 if you only need the decision.

## 1. What the source is

A night field where a developer previews firework bursts. Three pieces:

- **Burst player.** Stars are analytic trajectories (exponential drag plus
  gravity, closed form per star, golden-angle sphere directions, optional
  opposite pairs). Each star lays spark and smoke trails along its path by
  spawning particles at sampled points on the trajectory. Crossette stars
  split at a fraction of their life into evenly spaced children in a plane.
  Eight sampled stars carry real omni lights; smoke is lit from those eight
  by a custom shader. Per-star brightness, size and colour curves over life,
  plus halo layers, are evaluated per frame. Everything is billboard quads
  in `MultiMesh` layers (smoke, sparks, cores, halos).
- **Launch.** A shell flies a drag/gravity path (tilt, heading, speed range,
  wobble) with ascent spark and smoke trails, a ground flash and puff, then
  bursts at `time_to_burst`. A comet preset is the same flight with no burst.
- **Presets and sound.** Six `.tres` presets carry every number above,
  including colour gradients and curves. Positional boom, delayed tail and
  throttled split pops play from the sampled WAVs.

The night field scene adds a shader sky (panorama stars, moon disc, ridge
silhouettes), a noise grass ground shader, a free-fly camera and a preset
picker (keys 1-4, arrows move the mortar, space relaunches).

## 2. What the port uses today

The demo keeps the source architecture because the engine cannot yet say
where a GPU particle went (section 3, gap 1):

- **Stars and crossette children are script-moved parts.** Their positions
  are the same closed-form drag/gravity curves, evaluated from shot age on
  Heartbeat, so trails, lights and splits agree with the star exactly, at
  any frame rate. Parts are pooled and elongated along velocity; emissive
  strength carries brightness and bloom carries the halo.
- **Sparks and smoke are `ParticleEmitter`s parented to the star parts.**
  Emission therefore happens along the path, as in the source. Smoke uses
  `LightInfluence` and `DepthFade`, which replaces the source's custom
  eight-light smoke shader and its ground-cut line with engine features
  (section 3, gap 5).
- **Sprites are `EditableImage`s made in Luau** (the `Effects.luau` puff
  pattern): a radial core for sparks and a noise-lumped puff for smoke.
  Section 4 covers moving these to baked Image Composer assets.
- **Sound** is three WAVs baked from `builtin_demos/Fireworks/assets/`, played from
  pooled host parts at the burst and split positions, with the source's
  tail delay and split-pop throttle (at most two voices, 85 ms apart).
- **The show is server script plus client companion**: the main script owns
  launch timing along the tick, a `FireworksControl` remote carries keys
  from the companion, and workspace attributes publish the preset and shot
  counts to the HUD. This is the `WormholeLab` pattern.

## 3. Particle system gaps, in the order they bite

Each item names the engine module it belongs to and the demo that proves it.
None of these blocks the port; they are what stands between this demo's
script simulation and an authored `VisualEffect` firework that needs no
script, which is the shape `Effects.luau` already proves for a simple shell.

1. **A script cannot learn where an emitted particle is, and an emitter
   cannot lay a trail along a particle's path.** Trail sparks in the source
   spawn at the star's position at spawn time. `ParticleEmitter` spawns at
   the emitter, and `ParticleBorn` events answer at the birth place with
   `VelocityInheritance`, which puts the spark at the burst origin carrying
   the star's velocity, not along its later path. `RateOverDistance` covers
   emitters on moving parts, not particles. Fix options, smallest first:
   (a) a `TrailEmitter` mode on `ParticleEmitter` that spawns its particles
   at live positions of a source emitter's particles; (b) expose followed
   particle state (position, velocity, age) to scripts for one emitter.
   Either deletes the per-star parts and their two emitters each (the
   demo's main cost) and lets stars return to the GPU pool. `effects`.
   Hard part: the followed set is capped at 1024 today
   (`MAX_FOLLOWED_PARTICLES`); a 512-star crossette with trails needs the
   cap accounted per role, not per world.
2. **No authored spawn directions.** Burst shape in the source is exact:
   a Fibonacci sphere, opposite pairs, a pistil, a ring, crossette arms in
   a chosen plane. `Emit(count)` and sphere shapes give a random shell.
   A deterministic direction source (seeded golden-angle sphere, pairs,
   planar rings) is the difference between a firework and a generic burst.
   `effects`, beside the spawn functions in `ParticleSystem.cpp`, where
   randomness is already a pure function of emitter and spawn index.
3. **Split timing is death timing.** `ParticleDied` chaining works and
   would carry crossettes (child bursts already spawn at the death place
   with inherited velocity), but the split happens at the end of the
   parent's life, so parent life variation and split-time fraction are the
   same knob. The source separates them (split at 52% of a 3 s life, child
   lives 1.47 s). A `ParticleSplitAt` fraction, or letting a death event
   fire at a life fraction, closes it. `effects` (`VisualEffects`).
4. **No HDR brightness-over-life curve.** Colour sequences stop at 1 and
   `Brightness` is per emitter, so a curve that peaks at 3.9 mid-life
   (the lifetime demo preset) can only be shaded through transparency.
   A per-particle emission multiplier curve would let bloom do the halo
   work the source does with its halo layer. `effects` + `render`.
5. **Smoke lighting is one knob.** `LightInfluence` tints by world light
   with no range or falloff shaping, where the source drives smoke from
   its eight sampled star lights with a range and falloff. This is the
   least urgent: the port's PointLights already light the ground and the
   smoke reads correctly at demo distance. Revisit only if captures show
   the burst light not reaching its own smoke.
6. **Sound events play from their own place.** `EFFECTS.md` states a sound
   target is heard from where the sound is, even for `ParticleBorn` and
   `ParticleDied` triggers. Split pops need the split position. Either
   move the sound for the event's play, or accept one pooled sound part per
   voice as the port does. `effects` (`VisualEffects` sound action).
7. **No halo layer per particle.** Core plus halo in one draw is two
   emitters in the port. With gap 4 fixed this largely disappears into
   bloom threshold tuning.

Also absent and noted in the source, not started here: comet glow sprites
(the port's comet is its shell plus ascent emitters), the panorama sky with
moon and ridges, and the size-chart reference model in the night field.
The sky is the cheapest of these to improve (section 4).

## 4. Image Composer: sprites yes, simulation no

The Image Composer composes still pictures. Nothing in a firework burst is
a still picture except the sprites, so its role is bounded and clear:

- **Good fit, do first:** bake the smoke puff and spark core as
  `.imagegraph` assets in `builtin_demos/Fireworks/assets/` (noise lumps masked by a
  radial falloff for smoke; a radial ramp with a hot centre for the core),
  the same way `builtin_demos/shared/assets/image/ground/` bakes its materials. Build-time baking
  removes the runtime `EditableImage` fills from the demo, the sprites
  become art-directable in Studio, and `ParticleEmitter.Texture` already
  consumes baked outputs. A night-sky panorama graph (stars, moon, ridge
  silhouettes) is the same kind of asset and would replace the gradient
  sky. One graph at 256 px costs assetc well under a second.
- **No fit:** star trajectories, trail laying, crossette timing, the eight
  moving lights, curve evaluation per star. These are functions of time
  and place, and an image graph has neither. Any design that puts burst
  motion in the composer buys a second simulation with worse tools.

Runtime graphs (the `ImageComposer.luau` pattern, `GetImage` into a
texture slot) are the fallback if a sprite must change per shot; nothing
in this demo needs that.

## 5. Order of work

1. Port as built here: analytic script, emitters for trails, baked WAVs,
   e2e suite stepping the show and checking the burst attributes.
2. Bake smoke, core and sky sprites as `builtin_demos/Fireworks/assets/*.imagegraph`
   and point the emitters and sky at them. Delete the runtime fills.
3. Gap 1 (trail laying on a source emitter's particles) with the
   `Fireworks` demo as its visual test: stars move to one GPU emitter,
   per-star parts and emitters go away, `Effects.luau`'s shell gains a
   trail. Benchmark with `engine.effects.bench.particles`, as the module
   guide requires.
4. Gaps 2 and 3 together (authored directions, split fraction) turn the
   composer of part 3 into a scriptless `VisualEffect` crossette, the
   demo's crossette preset being the acceptance sight.
5. Gaps 4 to 7 only as captures demand them, each against the
   `StarLifetimeDemo` preset, which is the one that exercises curves,
   child overrides and split pops at once.
