# Fireworks demo

`builtin_demos/Fireworks` is a port of FireHazardLabV2, a Godot 4 project in which a developer
looks at firework shells over a night field. This says how the source maps onto the engine, which
gaps in the particle system were closed for it, and what still differs.

## The shape of it

| File | Holds |
| --- | --- |
| `Fireworks.luau` | The show: which shell goes up when, and what the keys ask for. |
| `Fireworks.client.luau` | The camera, the keys and one line of text. |
| `libraries/FireworkKit/Presets.luau` | The six shells as numbers of the source, in metres and seconds. |
| `libraries/FireworkKit/Shell.luau` | Makes one `VisualEffect` out of a row of those. |
| `libraries/FireworkKit/Field.luau` | Sky, moon, ridges, grass and mortars. |

A shell is one `VisualEffect` of up to twelve emitters. Its first particle is the shell itself.
When that dies, an event gives birth to the stars where it was, and when those of a crossette die,
another gives birth to their arms with a share of their speed. Every spark and every thread of
smoke is laid by an emitter whose `TrailOf` is the emitter of the stars. No script runs while a
shell flies: a shot is a clone of the effect and a call to `Play`.

Nothing is a light. A star's middle is about 28 times as bright as white. The glow round it is a
`BloomEffect` with a `Threshold` of 5, which most sparks stay under, and a steep, faint fall of
light in the star's own picture. The smoke has `LightInfluence` 0 and one moonlit shade, so the
stars cannot light it.

## Gaps that were closed

Each is a property of every `ParticleEmitter`, for any effect. The use of them is in
[the effects guide](../engine/EFFECTS.md#sparks-and-stars), and the two halves of each, the host's
step and the device's shaders, are held together by `ParticleBirthsGpu.cpp`.

| Gap | Closed by |
| --- | --- |
| No trail along the path of a particle. Every star was a part moved by script with two emitters on it. | `TrailOf`. The device lays the births along the paths it steps itself. |
| Colours ended at white. | `Brightness` and `Color` above 1 reach the picture. A `Color` sequence is a curve of brightness as well. |
| Bursts by chance, with gaps and lumps. | `EvenCount` and `EvenTurned`: a spiral over the sphere, arms round a ring. |
| All sparks shone alike. | `Flicker` and `FlickerRate`, for each particle in its own time. |
| Sizes of one emitter could not differ. | The envelope of `Size`, which was read and ignored before. |
| Sparks smaller than a pixel blinked. | They are drawn one and a half pixels thick and as much fainter. |
| Past 2048 emitters changing in a frame the rest were not drawn. | They take turns, and are drawn as they were until theirs comes. |
| A sky always had a sun disc at least 5 degrees across. | `SkyboxCompute.SunSize` 0 draws none. |

Not needed after all, though [an earlier plan](fireworks-particle-upgrade.md) asked for them:

- **Splitting at a share of a life.** The parent simply lives that much shorter, and its curves are
  read only up to there.
- **A second draw for halos.** One picture holds the hot middle and the glare round it. That glare
  must fall steeply: a flatter one, or a bloom any stronger, turns stars into blurred discs.
- **Lights that follow stars.** The port shines and lights nothing on purpose.

## What was changed from the source

- The source's brightness goes from 1 to 40. Here a root of it is used, so that a gold star is not
  lost beside a crossette, and the least size of stars and sparks is raised, as one watches from
  100 metres.
- Smoke is a little thicker, or it could not be seen against this sky.
- The source draws a spark as half of its trail's budget allows; here there are twice as many, each
  as much dimmer.

## What still differs

- A split pop is heard from the middle of the burst and not from each star that splits.
- The thump at the mortar is missing: the source makes that sound in code and has no file of it.
- Stars are stepped sixty times a second and not solved in closed form. The difference is less than
  a star's own size.
- The size chart next to the source's mortar was left out.
