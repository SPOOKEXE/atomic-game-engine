# Fireworks demo

`builtin_demos/Fireworks` began as a port of FireHazardLabV2, a Godot 4 project in which a developer
looks at firework shells over a night field. It has grown into an editor for shows: 44 fireworks,
racks to fire them from, a timeline, a datasheet and a show of three minutes. This says how a show
and its editor are built, how the source maps onto the engine, which gaps in the engine were closed
for it, and what still differs.

## The shape of it

| File | Holds |
| --- | --- |
| `Fireworks.luau` | The server's half: owns the show, takes edits and tells everybody what changed. |
| `Fireworks.client.luau` | Finds the editor and starts it. |
| `libraries/FireworkKit/Presets.luau`, `Assortment.luau` | The fireworks as graphs of bursts, in metres and seconds. Six have the numbers of the source. |
| `libraries/FireworkKit/Shell.luau` | Makes one `VisualEffect` with others inside it out of a row of those, and works out its size and times. |
| `libraries/FireworkKit/Catalogue.luau` | The datasheet: number, name, kind, calibre and price. |
| `libraries/FireworkKit/Racks.luau`, `Field.luau` | The mortar racks with their tubes, the sky and the ground. |
| `libraries/FireworkShow` | What a show is, its undo and store, what plays it, its music, and the two shows the demo brings along. |
| `libraries/FireworkDesk` | The editor, which runs with each player. |

## A show and its editor

A show is a table: racks, cues, prices of its own and the tempo of its music. A cue names a
firework by its number, a rack, when its fuse is lit and how far it leans. An edit makes a new
table and leaves the old one alone, so undo is a list of tables that share all that did not change,
and what differs between two of them is found by comparing the cues' tables.

```
editor --op--> server: Document.Apply -> Session (undo, store) -> Playback
editors <--what changed--/
```

The server checks every edit and refuses one whole if any part makes no sense. The editor holds
only what it was sent. A drag moves bars on the screen at once and asks when the button is let go.

The clock is three attributes of `Workspace`: whether the show plays, where it stood and since when.
Each editor works out the playhead from them and the server's time, so nothing is sent while a show
runs.

Particles cannot be stopped or wound back. So when a show is paused or the playhead is dragged,
the real shells are cleared and each editor draws where the stars would be at that second, as lines
in an `EditableMesh` (`Ghosts.luau`). The ways up of selected cues are drawn the same way.

The inspector's preview is a `RenderCamera` that looks at a shell of the viewer's own five
kilometres up. The cards of the library have pictures made from the same place.

A shell is lit as much before its beat as it needs to climb. The timeline snaps the burst and not
the fuse, and `Score.luau` does the same for the shows that are written in code.

At most a set number of shells are alive at once (`MOST` in `Playback.luau`). Past it the oldest
goes, which by then is smoke.

## The graph of a shell

A shell is one `VisualEffect` whose first particle is the shell itself. When that dies, or partway
up, an event with `Source` starts a burst where it was. A burst is an effect inside the shell's:
stars, a flash, sounds and a lamp. Its stars have events of their own that start further bursts, so
a kind of shell is a graph in data:

```
Cascade   shell -> 5 stars -> 5 at each -> 5 at each -> 5 at each
Palm      shell -> 13 arms -> a flower at each tip
Triple    shell -> red at 40 % of its climb, green at 68 %, blue at its end
Willow    shell -> 90 stars -> glitter at one in four partway, at another one in four at their end
```

A burst is made once however many stars start it. Its emitters keep their own particles, and the
event only says where and how large it plays. Every spark and every thread of smoke is laid by an
emitter whose `TrailOf` is the emitter of the stars. No script runs while a shell flies: a shot is
a clone of the effect and a call to `Play`.

A star's middle is about 28 times as bright as white, and `HaloSize` draws the faint glare round
it. A `BloomEffect` with a `Threshold` of 5, which most sparks stay under, spreads the rest. Where a
shell bursts a `PointLight` flashes, and more of them ride on one star in so many with
`FollowParticle`. They light the grass and a little of the smoke. L, or the attribute `Lights=0`,
turns all of them off, and then the shells shine and light nothing.

## Gaps that were closed

Each is a property of every `ParticleEmitter`, for any effect. The use of them is in
[the effects guide](../../engine/EFFECTS.md#sparks-and-stars), and the two halves of each, the host's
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
| A star could not start an effect, only one more emitter's burst. | An event's `Target` may be a `VisualEffect`, with `Source`, `Every`, `Skip`, `Chance` and `Scale`. It plays at each such particle, and may start others. |
| A star had to die to split. | `ParticleLived` and `LifeShare`: at a share of its life, drawn for each star by itself. |
| Lights and sounds stood where the effect was. | They play at the particle, and `FollowParticle` keeps them on it. |
| A halo had to be painted into the star's picture. | `HaloSize` and `HaloStrength`, a second draw of the same particle. |
| A mesh of ground with no height had no normal, so no lamp lit it. | Such an axis counts as very thin and no longer as nothing. |
| A sky always had a sun disc at least 5 degrees across. | `SkyboxCompute.SunSize` 0 draws none. |

## What was changed from the source

- The source's brightness goes from 1 to 40. Here a root of it is used, so that a gold star is not
  lost beside a crossette, and the least size of stars and sparks is raised, as one watches from
  100 metres.
- A burst opens 1.35 times as wide as its numbers say, so that it fills the sky from where one
  stands.
- Smoke is a little thicker, or it could not be seen against this sky.
- The source draws a spark as half of its trail's budget allows; here there are twice as many, each
  as much dimmer.

## What still differs

- Stars are stepped sixty times a second and not solved in closed form. The difference is less than
  a star's own size.
- The heights and widths of the datasheet are what the numbers come to and not what was measured in
  flight.
- Smoke takes the light of every lamp near it, where the source takes that of eight stars.
