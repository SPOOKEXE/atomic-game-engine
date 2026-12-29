# Fireworks

Fireworks over a night field, ported from the Godot project FireHazardLabV2. How it is made is in
[the demo's document](../../docs/system-plans/fireworks-demo.md).

| Key | Does |
| --- | --- |
| Space | sends up the shell that is picked |
| 1 to 6 | picks gold, silver, gold with a red heart, crossette, star lifetime or comet |
| F | starts the finale |
| Arrows | move the mortars |
| C | clears the sky |
| Right mouse, W A S D, Q E, Shift | look and fly |
| V, R | next place to watch from, back to the first |

`assets/audio` holds synthesized placeholder sounds from the source: `burst.wav` (the burst),
`tail.wav` (the late fizz) and `split-pop.wav` (crossette splits). Replace them with owned
recordings when the demo gets real audio; the names stay the same.
