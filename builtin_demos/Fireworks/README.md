# Fireworks

Fireworks over a night field, and an editor to make a show of them. The demo opens with a full
show of three minutes, plays it, and lets you change all of it while it runs. How the shells are
made is told [below](#how-it-is-made).

    client --script Fireworks.luau

## The editor

| Part | What it does |
| --- | --- |
| Library, on the left | 44 fireworks with a picture of each. Type a name or a number to find one. Drag a card onto the timeline, onto a rack or onto the grass, or press it twice. |
| Inspector, on the right | Flies the picked firework alone, again and again. Under it are the numbers of what is selected, a tool that puts a sequence of shots over the racks, and the settings of the show. |
| Timeline | The music, and a lane for each rack. A bar is a firework: the thin line is its way up, the block is from its burst until its last star is out. Drag bars to another time or rack. |
| Cue list | The same as a table. Shift takes all rows up to the one you press, Ctrl one more or less. |
| Datasheet | Number, name, kind, calibre, height, width, times and approximate cost of each firework and rack, how many the show uses and what they come to. Type into a price to change it for this show. `Copy as CSV` gives it to a spreadsheet. |

`File` opens the two shows the demo brings along, starts an empty one, saves, and shows a show as
text that can be copied out and pasted back in. A show that is saved lasts as long as the server,
or longer if the server keeps its data stores on a disk. A name that another saved show has gets a
number behind it.

Everything goes through the server, so several people can work on one show. Undo is one for all.

## Keys

| Everywhere | |
| --- | --- |
| Space | play or pause (P on foot) |
| Home, End | to the start, to the end |
| , and . | one beat back or on |
| Ctrl Z, Ctrl Y | undo, redo |
| Ctrl S | save |
| Tab | fly or walk |
| H | hide the editor and watch, H or Escape brings it back |
| L | lamps of the shells |
| K | this list |

| Timeline | |
| --- | --- |
| Press twice | add the picked firework so that it bursts there |
| Drag a bar | another time or rack. Alt lets it off the beat. |
| Drag nothing | select what is inside, with Shift on top of what is |
| Wheel, Shift wheel, middle mouse | zoom, move. Over the names of the racks the wheel goes up and down. |
| Arrows | half a beat, or a rack up or down |
| Ctrl C, V, D, A, Delete | copy, paste, duplicate, all, remove |

| Flying | |
| --- | --- |
| Right mouse, W A S D, Q E, Shift | look and fly, faster |
| V, R | next place to watch from, back to the first |
| Z | go to what is selected |
| B | a new rack where the pointer is |
| Press a rack, drag it | select it, move it |

| On foot | |
| --- | --- |
| W A S D, Shift, Space | walk, run, jump |
| 1 to 9, wheel | which firework is in the hand. Pick others in the library while flying. |
| Click | load it into the rack you look at, at the time of the playhead. While the show plays it is fired and noted down. |
| F | light one by hand |
| E | carry the rack, put it down |
| G, T | a new tube, another kind of rack |
| [ and ] | lean left or right |
| X | take the nearest cue out of the rack, or an empty rack away |
| Q or Escape | free the pointer, click the grass to go on |

## The shows

`Midnight Parade` is three minutes in seven acts, about 1,000 shots with every firework of the
datasheet in it. `Night Field` is half as long and shows one kind after another before its finale.
`libraries/FireworkShow/Parade.luau` and `Starter.luau` write them down in beats of the music.

## Costs

The prices are rough guesses in US dollars, from the size of a firework and the work in it. No
dealer's list is behind them. Put your own into the datasheet, or into `Catalogue.luau`.

## Adding to it

- **A firework:** its numbers go into `libraries/FireworkKit/Assortment.luau`, and one line with
  its number, name and price into `Catalogue.luau`. Its picture is
  `assets/image/works/fw-NUMBER.jpg`, 210 by 120.
- **Music:** put a WAV or MP3 into `assets/audio` and run
  `uv run --with numpy --with scipy source/music/band.py NAME FILE BPM FIRST_BEAT`. That writes its
  row and its waveform into `Tracks.luau`, and the inspector lists it.

## How it is made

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

### A show and its editor

A show is a table: racks, cues, prices of its own and the tempo of its music. A cue names a firework by its number, a rack,
when its fuse is lit and how far it leans. An edit makes a new table and leaves the old one alone. So undo is a list of
tables that share all that did not change, and what differs between two is found by comparing the cues' tables.

```
editor --op--> server: Document.Apply -> Session (undo, store) -> Playback
editors <--what changed--/
```

The server checks every edit and refuses one whole if any part makes no sense. The editor holds only what it was sent. A
drag moves bars on the screen at once and asks when the button is let go.

The clock is three attributes of `Workspace`: whether the show plays, where it stood and since when. Each editor works out
the playhead from them and the server's time, so nothing is sent while a show runs.

Particles cannot be stopped or wound back. So when a show is paused or the playhead is dragged, the real shells are cleared,
and each editor draws where the stars would be at that second, as lines in an `EditableMesh` (`Ghosts.luau`). The ways up
of selected cues are drawn the same way.

The inspector's preview is a `RenderCamera` that looks at a shell of the viewer's own five kilometres up. The cards of the
library have pictures made from the same place.

A shell is lit as much before its beat as it needs to climb. The timeline snaps the burst and not the fuse, and `Score.luau`
does the same for the shows that are written in code. At most a set number of shells are alive at once (`MOST` in
`Playback.luau`). Past it the oldest goes, which by then is smoke.

### The graph of a shell

A shell is one `VisualEffect` whose first particle is the shell itself. When that dies, or partway up, an event with
`Source` starts a burst where it was. A burst is an effect inside the shell's: stars, a flash, sounds and a lamp. Its stars
have events of their own that start further bursts, so a kind of shell is a graph in data:

```
Cascade   shell -> 5 stars -> 5 at each -> 5 at each -> 5 at each
Palm      shell -> 13 arms -> a flower at each tip
Triple    shell -> red at 40 % of its climb, green at 68 %, blue at its end
Willow    shell -> 90 stars -> glitter at one in four partway, at another one in four at their end
```

A burst is made once however many stars start it. Its emitters keep their own particles, and the event only says where and
how large it plays. Every spark and every thread of smoke is laid by an emitter whose `TrailOf` is the emitter of the
stars. No script runs while a shell flies: a shot is a clone of the effect and a call to `Play`. What each of these
properties does is in [the effects guide](../../docs/engine/EFFECTS.md#sparks-and-stars).

A star's middle is about 28 times as bright as white, and `HaloSize` draws the faint glare round it. A `BloomEffect` with a
`Threshold` of 5, which most sparks stay under, spreads the rest. Where a shell bursts a `PointLight` flashes, and more of
them ride on one star in so many with `FollowParticle`. They light the grass and a little of the smoke. L, or the attribute
`Lights=0`, turns all of them off, and then the shells shine and light nothing.

### What differs from FireHazardLabV2

- The brightness there goes from 1 to 40. Here a root of it is used, so that a gold star is not lost beside a crossette, and
  the least size of stars and sparks is raised, as one watches from 100 metres.
- A burst opens 1.35 times as wide as its numbers say, so that it fills the sky from where one stands.
- Smoke is a little thicker, or it could not be seen against this sky. It takes the light of every lamp near it, where the
  source takes that of eight stars.
- There are twice as many sparks, each as much dimmer.
- Stars are stepped sixty times a second and not solved in closed form. The difference is less than a star's own size.
- The heights and widths of the datasheet are what the numbers come to and not what was measured in flight.

## Where things are from

- Six shells and the wooden mortar racks are from the Godot project FireHazardLabV2.
- `burst.wav`, `tail.wav` and `split-pop.wav` are files of that project as well. `thump.wav` and
  `crackle.wav` are made in code. They are placeholders for recordings.
- `overture.mp3` and `parade.mp3` are made from sums of sines and noise by the scores in
  `source/music`.
- The steps on grass are from Kenney's Impact Sounds, which are in the public domain (CC0).
