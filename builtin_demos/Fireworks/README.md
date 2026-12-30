# Fireworks

Fireworks over a night field, and an editor to make a show of them. The demo opens with a full
show of three minutes, plays it, and lets you change all of it while it runs. How the shells are
made is in [the demo's document](../../docs/system-plans/fireworks-demo.md).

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

## Where things are from

- Six shells and the wooden mortar racks are from the Godot project FireHazardLabV2.
- `burst.wav`, `tail.wav` and `split-pop.wav` are files of that project as well. `thump.wav` and
  `crackle.wav` are made in code. They are placeholders for recordings.
- `overture.mp3` and `parade.mp3` are made from sums of sines and noise by the scores in
  `source/music`.
- The steps on grass are from Kenney's Impact Sounds, which are in the public domain (CC0).
