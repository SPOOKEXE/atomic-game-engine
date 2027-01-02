# effects - module invariants

L8, `shared` tier. Particles, beams, trails and projected decals. Particles are sized
for 100,000 emitters of five. Read the header of `Particles.hpp` first: it lists the arrangements that
number rules out.

## Particles

- A particle is not an entity. The emitter is. Particles are pooled in a resource,
  because create and destroy are what an archetype store does worst.
- A particle is not a `scene::DrawInstance`. `ParticleInstance` is 28 bytes, pinned
  by a `static_assert`. A value shared by one emitter's particles goes on the
  emitter and is reached through `Slot`.
- Nothing per frame walks the `ParticleEmitter` column, which is over 1 KB a row.
  `RefreshEmitters` derives the small `EmitterBlock`, and the step reads that. Move a
  field you need into the block.
- When parts only moved, `RefreshEmitters` asks each parent once and claims only the
  emitters below one that went elsewhere. An emitter that anything else can change is told
  by `AsksForItself`. A block written anywhere else moves its `RowRevisions` or
  `AllRowsRevision`, or readers keep the old row.
- Particles never leave their block. Retirement swaps with the last live one in the
  block, so `StepParticles` needs no lock. A global compaction would end the
  parallel step.
- A block is sized when it is claimed and gets more rows, with its particles, when `Rate`
  or `Lifetime` later asks for them. It keeps its index and generation. A device fetches
  the particles itself on its next step (`Rehouse` in `particle-emission.comp`), so the
  old rows wait in `ParticleSystem::Vacated` for one lifetime before anyone gets them.
- Randomness is a pure function of emitter, spawn index and purpose, so a recording
  replays. `core::Random` is too slow here.
- Seed from `EmitterBlock::Spawned`, never from the slot. Slots are reused, and the
  emitter would settle into a loop.
- `particle-step.comp` in `render` steps the drawn pool on the device, and the step
  here is its CPU form. Change both.

- An emitter with a `ParticleMesh` uses the same rows. `RotationAndCell` holds the
  attitude or the velocity where a quad has its flipbook cell, see
  `ParticleInstance`, and `render` picks near or far mesh for the whole emitter. A
  field for meshes goes on `ParticleMesh`, so emitters without one pay nothing.

## Particles of the interface

- A `ParticleEmitter2D` is a `ParticleEmitter` with an `InterfaceEmitter` beside it, which
  keeps it out of `RefreshEmitters`. `InterfaceParticles.hpp` has its pool, and
  `StepPool` in `ParticlePool.hpp` is the one step both pools take.
- It is stepped by whoever compiled the interface, with the list. It is no scheduler
  system: only a compile knows where the parent is, and a server compiles nothing.
- A world can have several lists in a frame, and each step sees one. Whether an emitter is
  still drawn is told in stepped time, which a slow frame moves by a tenth of a second at
  most, or one list would release what the other draws.
- Stepping writes no row the interface's signature folds. If it did, a moving particle
  would lay out and upload the interface each frame.

## Beams and trails

- `RecordTrails` runs in `Simulation` and everything else derives in `PreRender`. A
  trail sampled at frame rate depends on the machine that draws it.
- A trail's history ring is on the row and is not saved. `WriteTrails` skips it and
  `ReadTrails` restores it empty, which `engine.effects.ribbon` checks. Do not split
  the component to shrink the file.

## Face images

- `Decal` and `Texture` rows are drawn from quads that `src/FaceImages.hpp` keeps for the
  world, because an imported place has 160,000 of them that never move. `BuildRibbons`
  looks only at what was written, moved or came and went. A new input to a quad needs its
  signal in `SyncFaceImages`, and `engine.effects.face-images` compares every quad with
  the world after each kind of change.
- `PreviousTransform` and the frame of a character's limb are written without a report.
  Parts between two ticks and limbs are looked at for every picture for that reason.
- In a `RibbonBuffer` the vertices of the face images come first, and beams, trails and
  weather are behind them. Their runs are behind those of beams and trails, which is the
  order they are drawn in. An image keeps its vertices' place while it lives.
- `RibbonBuffer::Faces` gives every chunk a revision that is unique in the process. Pass it
  on beside the two spans: without it a reader signs, uploads and tests every image again.
- An image that names a picture the renderer does not have is not drawn, as on Roblox. One
  that names none is a flat board of its colour.

## Projected decals

- `ProjectedDecals.hpp` states the pool's two limits and its one eviction rule. A
  stamp is a row in `DecalPool`, never an instance, and reads its look from its
  `ProjectedDecal`.
- `CollectDecals` runs once a frame for each world a view shows, and leaves
  `DecalFrame::Revision` at zero with nothing to paint. The renderer's cache relies
  on equal revisions meaning equal rows.
- `DecalInstance` has no padding, because its bytes are compared.

## Effects made of parts

- `VisualEffects.hpp` states the rules: what an event does follows from its target's
  class, the authored parts are never written, and playing is a replicated row anchored
  to a tick. Everything else is `EffectRuns`, which belongs to one machine.
- `StepEffects` runs before `RefreshEmitters` on each machine that draws. A server does
  not run it.
- Births, lives and deaths are of particles the host follows itself, by `FollowBirth` and
  `FollowStep`, which call what the pool's own step calls. Nothing is read back from the
  device. Change how a particle is born or moves and the followed ones follow.
- An effect started by a particle is a row of `EffectRuns::Plays`, not a second playback. It
  shares the authored rows through its `Plan` and has its own time, place and scale. Only
  the first effect of a graph reserves room, for all that the graph can ask for.
- A burst with a place of its own is a `ParticleBirths` row, read by the host step and by
  `particle-emission.comp`. A particle finds its row by its number among those asked for,
  so both count births in one order: the rate's first, then those asked for.

## Absent on purpose

Particle collision and `WindAffectsDrag` are not declared. A property nothing reads
misleads an author. `PhysicalParticleField` in `scene` is the particle that lands on
the world.

## Links

`gui`, for the class an interface emitter derives from and the list it is drawn in.
Not `render`, `assets` or `physics`. The host turns the stream into a
`render::ParticleBatch`, and a texture is a `core::Name`.

## What replicates

`ParticleEmitter`, `ParticleMesh`, `Beam`, `Trail`, `Decal`, `Texture`, `ProjectedDecal`,
`InterfaceEmitter`, `VisualEffect`, `EffectEvent` and `EffectPlayback` cross to clients, and only what is authored:

- They are observed, never signed: they are the widest rows in the engine and are written about once.
- The particle pool, `EmitterSlot`, `TrailHistory`, `RibbonBuffer`, `FaceImages`, `DecalPool` and
  `DecalFade`, `InterfaceEmitterSlot` and `InterfaceParticles` belong to one process. A client adds its own when an effect arrives, so a
  new per-run field goes in one of those and not in an authored row.

## Measuring

`engine.effects.bench.particles` is the benchmark. If a reading disagrees with a
comment here, correct the comment in the same change.
