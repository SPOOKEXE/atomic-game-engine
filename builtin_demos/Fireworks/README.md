# Fireworks

Fireworks over a night field. Six of the shells are ported from the Godot project FireHazardLabV2,
and eight are graphs of effects made for this show. How it is made is in
[the demo's document](../../docs/system-plans/fireworks-demo.md).

| Key | Does |
| --- | --- |
| Space | sends up the shell that is picked |
| 1 to 9, 0 | picks one of the first ten |
| [ and ] | picks the one before or after |
| F | starts the finale |
| L | turns the lamps off or on |
| Arrows | move the mortars |
| C | clears the sky |
| Right mouse, W A S D, Q E, Shift | look and fly |
| V, R | next place to watch from, back to the first |

| Number | Shell | What it is |
| --- | --- | --- |
| 1 to 6 | gold, silver, gold with a red heart, crossette, star lifetime, comet | the six of the source |
| 7 | cascade | one star into 5, into 25, into 125, into 625 |
| 8 | dragon eggs | coals that each go out in a crackle |
| 9 | brocade willow | gold that hangs in the air and ends in glitter |
| 10 | saturn | a blue ball in a leaning ring |
| 11 | palm | thick arms with a flower at each tip |
| 12 | strobe | white stars that blink |
| 13 | triple break | bursts three times on its way up |
| 14 | mine | a fan of stars straight out of the mortar |

The board beside the mortars shows how high each goes and how wide it opens.

`assets/audio` holds synthesized placeholder sounds: `burst.wav` (the burst), `tail.wav` (the late
fizz) and `split-pop.wav` (a star that breaks up) are files of the source, `thump.wav` (the mortar)
is made the way the source makes its own in code, and `crackle.wav` is new. Replace them with owned
recordings when the demo gets real audio; the names stay the same.
