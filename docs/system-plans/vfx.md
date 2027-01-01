# Visual effects plan

**Status: most of it is built; on the roadmap for v0.30. Open: an effect as an asset, one-shot effects without an
instance, tools in Studio, several fields at once, ribbons, and a few looks.** Checked against `3b9f0a18b` on
2027-01-02.

What exists is in [Effects](../engine/EFFECTS.md), [Projected decals](../engine/PROJECTED_DECALS.md),
[Interface particles](../engine/INTERFACE_PARTICLES.md) and
[GPU particle field](../../mono.engine/scene/docs/GpuParticleField.md). That covers particles as pictures and as solids,
effects made of parts with events, particles that start effects, a timeline and a graph of events in Studio, sending of
who plays what, and limits on triangles and on particles over each other.

## Rules for what is missing

- **Visuals never decide a game.** No hit, damage or loot hangs on a particle, a picture, a quality level or a number
  read back from the card. A game works out its result and then asks for the effect.
- **A particle is not an entity.** It is a row in a bounded pool. So are the pieces of a ribbon.
- **One advance a tick**, however many cameras, mirrors and doorways look. Sorting and facing are for each view.
- **Chance is a pure function** of (seed of the effect, name of the emitter, number of the birth, purpose). A new use of
  chance gets a new purpose, so it does not shift the others.
- **No second runtime.** An asset drives the emitters, beams, trails and decals that exist. A graph runs on `ang` with
  `angview`, and comes down to data: no walk of a graph for each particle.
- **Messages carry names, a tick, a place and a seed**, never particles, rows or handles.
- **Nothing is read back for each particle.**
- **Names in files are text that stays**, never numbers of an order.
- **Hostile input is refused before memory is taken**: bytes, nodes, outputs, curve keys, names, depth of effects in
  effects, and each product of a count and a size. The last good effect stays when a new one is refused.

## V1. An effect as an asset

Today an effect is a tree of instances that one clones. There is no file of one, no shared copy, and no way to say
"the same with another colour" but to change the clone.

| part | what |
|---|---|
| file | one published kind, read and checked like a mesh: version, outputs, curves, names of textures and meshes, names of effects inside |
| compiled form | what the emitters' blocks need, made once and shared by all that play it |
| parameters | named and typed (boolean, whole number, number, `Vector2`, `Vector3`, `Color3`, place, asset name), with a default and a range. An unknown name or a wrong type is an error and no guess |
| late content | one of three rules for an effect whose files are not there: leave it out after a short deadline, start late from its beginning, or catch up by a bounded number of steps. A hit takes the first, a fire the last |

Done when one compiled output gives the same births and the same picture as the emitter it was made from, for one
seed, and a process without a card can load, step and check it.

## V2. One shot without an instance

An impact should not need a clone in the tree. A service takes the name of an effect, a place, a seed and parameters,
puts a copied request in a bounded queue of the world, and counts what it refuses. What the server asks for reaches
the clients with the tick it was meant for, and one who joins gets only what still shows.

- `VisualEffect:Play` takes no seed today (`mono.engine/script/src/EffectMethods.cpp:29`). Both ways should.
- Nothing ranks effects when a limit is reached: what comes last is left out. A priority on the request would.
- A client's requests to a server are limited in number, bytes and names by the server.

[Game feel](camera-and-feel.md) asks for effects by name and place, and is the first user.

## V3. Studio

| missing | today |
|---|---|
| pause, step and wind back an effect | the timeline has Play and Stop (`mono.studio/src/EffectTimeline.hpp`). Particles cannot be wound back, so the Fireworks demo draws the stars of a paused show itself (`Ghosts.luau`) |
| editors for curves and colour runs | a `NumberSequence` and a `ColorSequence` are typed as text (`mono.studio/src/PropertyWidgets.cpp`, from line 262) |
| a graph of how particles move and change | the graph that exists says which effect starts which, and no more |

Winding back is a new run from the start, or from a kept state near by, with the same seed. It uses the ordinary effect
systems in a preview world, and stops when its panel is hidden. One change of a graph is one step of undo.

## V4. Fields

Built: the nearest `VectorField3D` or `VectorField2D` above an emitter pushes it
([guide](../engine/EFFECTS.md#fields-that-push-particles)). Missing:

- more than one at a time. An output says how many it takes, and the rest go by priority and then by a stable
  distance, and are counted. No pass of all fields over all particles;
- a box in which particles end, drag along one axis, and noise in a place instead of in an emitter.

**To mend now.** `VectorField.hpp` says that `Radial` and `Tangential` are "proportional to distance" (lines 31, 33
and 53) and that `Falloff` is "in normalized field space" (35 and 57). The code does neither: both pushes are as
strong at every distance, and the falloff is metres (`mono.engine/scene/src/environment/VectorField.cpp`, `AxisWeight`
and `SampleVectorField`). The effects skill repeats the first (`skills/atomic-effects/SKILL.md:70`). So a vortex
pushes at full strength right beside its axis. Either the words or the sums are wrong: ask which was meant, then
change one.

## V5. Ribbons, beams and trails

- A beam has ten pieces always (`BEAM_SEGMENTS`, `mono.engine/effects/src/BeamGeometry.cpp`). More only if a release
  profile or a picture asks for it, and then its picture must not slide as the number changes.
- A trail has no curve of its width along its length, and no choice between one picture drawn out and one repeated.
- A trail breaks only where its part is moved with `CutTo`. One that is put elsewhere by setting its place is joined
  across the gap.
- An emitter of ribbons is wanted only once a beam and a trail cannot do an effect.

Trails are turned to the eye on the processor; that is S8 of [card simulation](card-simulation.md).

## V6. Looks of flat particles

Not found in the code, and worth it only with an effect that needs it: a least and a greatest size by distance,
hard-edged pictures without blending, a map of normals, shadows cast by pictures. Shadows stay off unless asked for
and have a limit of their own.

The particles of one group are not sorted among themselves
([guide](../engine/EFFECTS.md#which-particle-covers-which)). A sort, or blending without an order, belongs to the
render frame and not to effects, and waits for pictures in which it shows.

## V7. Less for a slow machine

Limits on triangles and on covered pixels are built. What a player sets is not: no search found a quality setting that
gives fewer births, shorter lives or a nearer end to an effect. It may drop particles, never the event or its order.
[Frame budget](frame-budget.md) owns such levers, and has none for particles yet.

## Belongs to others

| what | who |
|---|---|
| particles that bounce off the world on the card | S8 of [card simulation](card-simulation.md). Kept out of `effects` on purpose. On the processor `PhysicalParticleField` lands today |
| gas, smoke and fire as a grid | S9 there |
| a lost graphics card | the renderer. Today it is told and nothing is rebuilt (`DeviceLossOf`). Effects start again from what the world holds |

## To settle by measuring

1. Below how many particles is the processor faster than the card's step?
2. Do projected decals need a cull of their own at the numbers games use?
3. Does a beam with more or fewer pieces by distance save enough to pay for itself?
4. Do kept states for winding back save enough time for their memory?

## Not doing

Gameplay from particles; an entity for each particle; scripts for each particle; free compute shaders from users;
equal places of particles on two makes of card; saving or sending living particles; animated skeletons as particles;
effects in effects without a limit; collision of all particles with the whole scene by default.
