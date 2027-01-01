# Effects

Three things: an effect made of several parts that happen in time, particles that meet the
ground without a line, and particles that are solids.

## Effects made of parts

A `VisualEffect` plays its parts together: a flash, then sparks, a scorch under them, a
sound, dust where each stone lands. The parts are ordinary instances under it, switched
off. What happens to them and when is its `EffectEvent` children, one for each thing. The
whole effect saves, clones and replicates as instances do, and needs no script to run.

```luau
local effect = Instance.new("VisualEffect")
effect.Parent = crate

local flash = Instance.new("PointLight", effect)
flash.Enabled = false
local stones = Instance.new("ParticleEmitter", effect)
stones.Enabled = false
local dust = Instance.new("ParticleEmitter", effect)
dust.Enabled = false

local light = Instance.new("EffectEvent", effect)
light.Target = flash
light.Duration = 0.06
light.FadeTime = 0.4

local throw = Instance.new("EffectEvent", effect)
throw.Target = stones
throw.Time = 0.02
throw.Count = 18

local land = Instance.new("EffectEvent", effect)
land.Trigger = Enum.EffectTrigger.ParticleDied
land.Source = stones
land.Target = dust
land.Count = 3

effect:Play()
```

`effect:Play()` starts it from the beginning and `effect:Stop()` ends it. What is in the
air finishes, unless `effect:Stop(true)`. `AutoPlay` plays it when it enters the world and
`Looped` plays it again. `Duration` is the length of one play, or 0 for as long as its
timed events. `Playing`, `TimePosition` and `TimeLength` can be read.

### What an event does

It follows from the class of its `Target`:

| Target | What happens |
|---|---|
| `ParticleEmitter`, `ParticleEmitter2D` | `Count` particles at once. With a `Duration`, its own `Rate` for that long. |
| `Beam`, `Trail`, a light | On for `Duration`, then out over `FadeTime`. |
| `ProjectedDecal` | One stamp where the decal is. |
| `Sound` | Played from its start. |
| `VisualEffect` | Played whole, where it is or at a particle. |

An event never writes to its target. A `Beam` is drawn at the brighter of what effects ask
and its own `Enabled`, so author the parts off.

### When it happens

`Trigger` is `Time` unless set: `Time` seconds in, `Repeat` times, `Interval` apart.
`Chance` is how likely each one is.

`ParticleBorn`, `ParticleLived` and `ParticleDied` happen for each particle of `Source` that
this effect asked for, at the place of that particle. `ParticleLived` is part of the way
through its life, by `LifeShare`: 0.5 is half-way, and `NumberRange.new(0.3, 0.6)` gives
each its own moment between the two.

- An emitter's particles start there, with `VelocityInheritance` of its velocity.
- A decal is stamped there and a light stands there.
- A sound is heard from there, wherever the `Sound` itself is.
- A whole effect plays there, see below.
- A beam or a trail has one place, so nothing happens.

Three more settings of the event say for which particles, and how:

| Setting | What it does |
|---|---|
| `Every`, `Skip` | Only one particle in `Every`, after leaving out the first `Skip`. Two events with `Every` 2 and `Skip` 0 and 1 share out a burst between two effects. |
| `Chance` | How likely each of those is. |
| `FollowParticle` | A light, a sound or an effect goes along with the particle. The light goes out with it. |

Do not leave a `Source` running by itself with a `Rate`. Its own particles take the
numbers the effect's are followed by, and the places drift apart.

### Effects that start effects

The `Target` of a particle's event may be a whole effect. It plays there once, with all its
parts, and its own particles may start effects again. That is a graph: one shell bursts
into five stars, each star into five, each of those into five.

```luau
local function pop(parent, count)
	local effect = Instance.new("VisualEffect", parent)
	local stars = Instance.new("ParticleEmitter", effect)
	stars.Enabled = false
	local burst = Instance.new("EffectEvent", effect)
	burst.Target = stars
	burst.Count = count
	return effect, stars
end

local shell, first = pop(workspace, 5)
local second, small = pop(shell, 5)

-- Every star of the shell ends in the second effect, half the size.
local split = Instance.new("EffectEvent", shell)
split.Trigger = Enum.EffectTrigger.ParticleDied
split.Source = first
split.Target = second
split.Scale = 0.5

shell:Play()
```

- One star may start as many effects as it has events: a pop, a flash and a crackle.
- `Scale` makes the started effect larger or smaller: how far its particles fly, their size
  and how far its lights reach. Scales multiply along a chain. An event that puts a light at
  a particle may have a `Scale` of its own, so a burst can light the ground from further up
  than a light's `Range` goes.
- An effect may start itself or one before it. `MaxDepth` ends that: the event happens only
  at fewer than so many effects deep. Without it a chain ends at 8.
- The effect that a particle starts plays once, whatever its `Looped` says, and
  `Playing` stays false for it. `effect:Stop()` on the first one ends them all.
- The particle's velocity is handed on, and each emitter takes its own
  `VelocityInheritance` of it.
- A parent makes no difference to what starts what. Keep the effects of one graph under the
  first, so that it is cloned and saved as one.

Numbers grow fast: 5 stars in 4 steps are 625 at the end. An emitter that has no
`MaxParticles` makes room for all that one play can ask of it.

### Who sees it

Playing is replicated, so what the server plays every client sees, and one who joins
half-way sees the rest. A client script that plays an effect the server made plays it on
that client alone. A headless server does no work for it.

An effect is for the eye. Nothing in a game's rules may wait for one.

### Limits

| Limit | Value |
|---|---|
| Particles from one event at once | 1,000 |
| Enabled events with a `Target` in one effect. One with more does not play, and the log names it. | 1,024 |
| Particles followed for their births, lives and deaths in a world | 4,096 |
| Lights at particles | 32 |
| Sounds at particles | 32 |
| Effects playing at particles | 2,048 |
| Bursts at particles in one frame | 4,096 |
| Effects inside effects | 8 deep |

What does not fit is left out, never queued. An emitter makes room for one whole play, up
to its `MaxParticles`.

### In Studio

Open Windows, Render, Effect Timeline and select the effect or any part of it. Each event
is a row: drag a bar to move it, drag its end to change how long it lasts, and hold Alt for
thousandths of a second. Add event lists the parts it can act on. The rest of an event is
in Properties. Play shows it in the viewport without running the game, and leaves nothing
in the saved world.

The button Graph shows the same effect as a graph, for effects that start effects. Each
effect, emitter, light and sound is a node, and a wire is an event: from what starts it,
when it is born, part way or gone, to what then happens. A node says how many of it there
are in all, so one star into five, into twenty-five reads 5, 25, 125. Pull a wire from an
emitter to an effect and each of its particles plays that effect. Pull one into the open to
make a new effect, light or sound there. Remove a wire or a node and its events go with it.
Undo takes back each such step.

## On a part that moves

A part is drawn between the last tick and this one, and what hangs on it should be too:

| On the part | Where it is |
|---|---|
| `Beam`, `Decal`, `Texture`, `ProjectedDecal`, a light, a `LightEmitter`, the newest end of a `Trail` | Where the part is drawn. |
| A `ParticleEmitter`, its `LockedToPart` particles | At the tick, so ahead of the part by up to one tick of way. |

A part with `Visible` off has no drawn place, so what hangs on it is at the tick too.

A part that `CutTo` moved has no way between its two places. What hangs on it goes with it
at once, a `Trail` starts anew there, and `RateOverDistance` counts no way.

One tick of way is 0.27 studs at the default `WalkSpeed` of 16 and grows with the speed.
An emitter's place also decides births, `RateOverDistance` and locked particles, on the
processor and on the device, so it cannot be moved for the picture alone.

In a joined world the bodies of others are drawn from smoothed ticks, behind the last one
received. What hangs on them, a beam or a lamp too, is at the received tick, so it is
ahead by more.

## Particles that meet ground, walls and water

A particle is a flat picture. Where it sinks into the ground, the ground cuts it off in a straight line, and one sees that
the smoke is made of cards. `DepthFade` on the `ParticleEmitter` takes the line away: each picture fades over that many
metres in front of what stands behind it. Half a metre to two metres is right for smoke, dust and mist that touch the
ground. The default 0 turns it off, and what is small or never touches anything needs none.

```lua
emitter.DepthFade = 1.5
```

`SoftParticles` sounds alike and does something else. It rounds a particle that has no `Texture`, so that it is a soft disc
and not a square, and it knows nothing of the scene. A particle may have both.

The fade follows whatever is solid, smooth terrain and the surface of water. Glass and other particles do not count. It is
missing in mirrors, portals and the pictures a `transparent-layer` node takes, and a mesh particle has none. In a frame of
your own, wire the `linear-depth` the water writes to the `transparent` node; a frame saved before v0.28 has no such wire,
and its particles keep their line until you add it.

## Fields that push particles

A `VectorField3D` pushes all emitters under it, at any depth. Put the emitter inside the field, or the field round the
model that holds the emitter.

| Property | What it does |
|---|---|
| `Vector` | A push that is the same everywhere. |
| `Radial` | Away from the middle, or towards it below zero. As strong at every distance. |
| `Tangential` | Round `Axis`: a vortex. As strong at every distance. |
| `Axis` | The axis of that, up by default. |
| `Bounds` | Half the size of the box it acts in. Zero on an axis is without end. |
| `Falloff` | Over how many metres inside the sides of that box it fades. |
| `LocalSpace` | Whether box and push turn with the field. |

`VectorField2D` is the same over the ground, X and Z alone. The push is added to `Acceleration`, in metres a second
squared, so `Drag` and the limits of speed work on it. Only the nearest field above an emitter counts: two of them do
not add up. For a [GPU particle field](../../mono.engine/scene/docs/GpuParticleField.md) under one, the field is the
speed it goes towards and not a push.

## What holds for all effects

- **They never decide a game.** No hit, damage or loot may hang on a particle, on a picture or on how fine a client
  draws. Work out the result first, then play the effect of it.
- **They go by the clock of the world.** An effect moves on once for a tick, however many cameras, mirrors or doorways
  show it. Sorting and turning to the eye is done for each view.
- **Chance comes from the emitter and the number of the birth**, never from a place in memory or the order of threads,
  so the same play gives the same births.
- **Files and the network hold what was written, never particles.** A saved world has the emitters, events and their
  settings. Living particles, the past of a trail and stamped decals are not in it.

## Which particle covers which

All flat particles that share a look, which is their `Texture`, blend mode and the like, are drawn at once. Such a group
covers another one if all of it is nearer to the eye than all of the other. If their places overlap, or an emitter has moved
or changed within one `Lifetime`, nobody can tell, and the group keeps a fixed place: what blends goes before what glows.
So give fireflies behind a stage and smoke on it emitters of their own look, and do not spread one look over near and far
if something stands between. The particles of one group are not sorted among themselves.

## Which way up a picture is

A particle that faces the camera shows its `Texture` as it was painted, and `Rotation` turns it as the hands of a clock go.
With `VelocityParallel` the top of the picture is ahead, so paint a dart or a drop pointing up. With `VelocityPerpendicular`
one sees it as painted when it comes closer, and as through a glass when it goes away. Up to v0.27 all but the last were
drawn turned by half a turn, and the last upside down: an effect that made up for that needs its own correction taken out.

## Torn water

`engine.Spray` is a picture that is always there, with nothing to upload: a splash of white water with a ragged edge and
loose drops. It is a flipbook of four by four, and over its 16 steps the splash comes apart into shreds. So a particle that
wears it tears as it ages, where a soft disc would fade as a ball. The spray of falls and of waves on rock is made of it.

```lua
emitter.Texture = "engine.Spray"
emitter.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
emitter.FlipbookMode = Enum.ParticleFlipbookMode.OneShot
emitter.Rotation = NumberRange.new(0, 360)
```

There is one splash, so turn the particles and let their sizes differ, or one sees that they are alike.

## Sparks and stars

What burns is brighter than white, leaves something behind it and never looks quite alike.
`builtin_demos/Fireworks` is made of nothing else.

**Brighter than white.** `Brightness` times `Color` may be any size, and `Color` may itself
hold more than 1, so a `ColorSequence` is also a curve of brightness over a life. The hue
stays as it is, and a `BloomEffect` whose `Threshold` is 1 puts the glow round it. No light
falls on anything: that takes a `PointLight`, which an event with `FollowParticle` can hang
on a star.

```luau
star.Additive = true
star.LightEmission = 1
star.LightInfluence = 0
star.Brightness = 20
```

**A halo.** `HaloSize` puts a round glow about each particle, so many times as wide as the
particle, and `HaloStrength` is how bright it is beside it. It is drawn with the particle,
so it needs no bloom and no second emitter. It covers its square in area, so give it to a
few hundred bright stars and not to a million sparks. A mesh particle has none, and it is
missing in the pictures a `transparent-layer` node takes.

**Trails along particles.** An emitter with `TrailOf` gives birth along the paths of
another emitter's particles, `Rate` a second along each, wherever they fly. Those births
then live by the settings of their own emitter: they fall, slow down and fade after what
laid them is gone. `VelocityInheritance` is how much of its speed they take along.

```luau
local sparks = Instance.new("ParticleEmitter")
sparks.TrailOf = stars -- the emitter whose particles leave the trail
sparks.Rate = 60
sparks.Lifetime = NumberRange.new(0.4, 0.7)
sparks.Acceleration = Vector3.new(0, -3, 0)
sparks.Parent = effect
```

Such an emitter has births of no other kind: `Emit`, `RateOverDistance` and the events of a
`VisualEffect` do nothing to it. A trail is not laid along another trail. All the rows it
may need are kept from the start: the particles it follows, times what lives of one trail
at once. `MaxParticles`, or 65,536 without it, holds that down, and then trails get thinner
and shorter.

**Even bursts.** Births take directions by chance, which leaves gaps and lumps. With
`EvenCount` every round of so many births is spread evenly over the `Shape`: over the sphere
for `Sphere`, round the rim for `Cylinder` and `Disc`. `SpreadAngle` then moves each off its place.
`EvenTurned` turns every round another way, so that no two bursts are alike.

**Flicker.** `Flicker` is how much of its light a particle loses at its darkest, from 0 to
1, and `FlickerRate` how many times a second it changes. Each does it in its own time.

**Sizes.** The third number of a `NumberSequenceKeypoint` in `Size` is how much larger or
smaller a particle may be. Each keeps its own share of that for life.

**Far away.** A particle thinner than one and a half pixels is drawn that thick and as much
fainter, so distant sparks do not blink as they cross the pixels. Mirrors, portals and
other captures leave them as they are.

## Too many over each other

Each flat particle is blended over those behind it, so a picture pays for all of them. It
draws at most 256 screens over each other, which is ten times a thick smoke and takes an RTX
4090 under two milliseconds at 1920x1080. Past that the emitters that cover the most are
thinned out, always by the same particles, and `render.particles.thinned` counts what is
missing. Fewer and more opaque particles look the same and cost less. Bursts that an effect
starts at one of its particles, and the spray of water, are not counted.

## Particles that are solids

A `ParticleEmitter` draws flat pictures
until its `Mesh` is set. Then every particle is that mesh: lit, shadowed and hidden
behind things as a part is, and still one row in the particle pool. Use it for
debris, leaves, shells, shards, coins and sparks.

```luau
local stones = Instance.new("ParticleEmitter")
stones.Mesh = "engine.Cube"
stones.Rate = 30
stones.Speed = NumberRange.new(9, 13)
stones.Acceleration = Vector3.new(0, -17, 0)
stones.RotSpeed = NumberRange.new(-420, 420)
stones.Size = NumberSequence.new(0.7, 0)
stones.Parent = hopper
```

`Mesh` takes an engine mesh, a mesh asset, or the `ContentId` of an `EditableMesh`.

### What the properties mean for a mesh

| Property | For a mesh |
|---|---|
| `Size` | The length of the mesh's longest side in studs, whatever size it was made at. |
| `Squash` | Stretches the mesh along its own Y and narrows it across. |
| `Color` | Multiplies the mesh's own colours and textures. |
| `Texture` | Dresses the whole mesh. Leave it empty to keep the mesh's own. |
| `Transparency` | Dissolves the mesh pixel by pixel. A solid has no blending, so it stays sorted and lit. Shrinking `Size` to 0 often reads better. |
| `LightEmission`, `Brightness` | Their product is how brightly the mesh glows in its own colour. |
| `Rotation`, `RotSpeed` | Turn about `MeshSpinAxis`. With no axis each particle has a random attitude and tumbles about an axis of its own. |
| `Orientation` | `VelocityParallel` points the mesh's top along its flight, for sparks and arrows. `VelocityPerpendicular` points its front (`-Z`) along its flight, for birds and darts. Neither spins. |
| `MeshRoughness`, `MeshMetalness` | The surface, as on a part. |
| `MeshCastShadow` | Whether the sun's shadow includes them. Turn it off for sparks. |
| `FarMesh`, `MeshFarDistance` | A cheaper mesh for emitters further off than this. |
| `MeshMaxDistance` | Beyond this the emitter's particles are not drawn. 0 has no limit. |

The other curves, shapes, forces, noise and limits work as they do for pictures.
`ContentShader`, `Effect`, `Additive`, `ZOffset`, `SoftParticles`, `DepthFade` and flipbooks
are for pictures and do nothing to a mesh.

### Distance and cost

An emitter picks its near or far mesh, and is left out when it is out of view, as a
whole. It is measured by the box its particles can reach, so many small emitters are
culled better than one that fills a map. A new or edited emitter is drawn whatever the
distance until its first particles have died, because until then the box is not
trusted. One that only moves is still left out of view: its box then also has the places
it was at within the last lifetime or two.

Each particle draws every triangle of its mesh. A thousand stones of twenty triangles
is cheap and a thousand of two thousand is not, so give `Mesh` something light and
`FarMesh` something lighter.

One picture draws at most 4 million of those triangles. The view, its sun shadow and each
mirror are a picture each. Past that the furthest emitters take their `FarMesh` first,
whatever `MeshFarDistance` says. If that is not enough, the furthest lose particles, and
the nearest are the last to lose any. The `Effects` demo draws 146,952 with its shadows.

A picture also draws at most 32 screens of them over each other. Past that the emitters that
cover the most are thinned out, so pieces are missing only inside a dense cloud of large
ones, and an emitter that covers little keeps all it has.

The log says once that a picture went over. How much was lost stands beside the other
particle numbers, each frame it happens:

| Profiler, `Particles` | Metric | What it counts |
|---|---|---|
| `mesh particles cut` | `render.particles.mesh_cut` | Particles that were not drawn |
| `mesh particles made far` | `render.particles.mesh_made_far` | Particles whose emitter took its `FarMesh` early |
| `particles thinned` | `render.particles.thinned` | Particles, flat ones too, left out because the picture was covered too often |

Each picture over its limit adds its own, so a particle lost in the view and in the
shadow counts twice. The MCP tool `metrics_read` reads the metrics.

What they cost at 1920x1080 on an RTX 4090. A shadow costs the same again:

| Triangles | Small particles | Large particles |
|---|---|---|
| 2.2 million | 0.41 ms | 0.18 ms |
| 4 million, the limit | 0.42 ms | 0.24 ms |
| 8 million, before there was a limit | 0.76 ms | 0.40 ms |

An emitter without a mesh costs what it did before.

### Where they show

| Place | Rule |
|---|---|
| Surfaces and lighting | In the surface images with parts, so decals, ambient occlusion, reflections, fog and all lights treat them as parts. |
| Sun shadow | In the near shadow map. The middle and the far map leave them out. |
| Local lights | Lit by them, but cast no shadow from them. |
| Mirrors and surface cameras | Drawn, and lit as they are drawn. |
| Bent wormhole mouths | Left out of the picture on the sphere. |
| `Highlight`, picking and object labels | Not parts, so never outlined or picked, and their label is 0. |

They are the `particle-meshes` node of a render pipeline, which runs after `foliage`.
An older saved pipeline gets it when it loads. With no mesh particle in view it records
nothing.

Particles are pictures for the player. They do not collide, and nothing in a game's
rules may read them.

The `Effects` demo shows stones, sparks, swarf, leaves and paper darts, and a blast, a
firework and a coil made of parts.
