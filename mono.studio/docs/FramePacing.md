# Studio frame pacing

Fresh Studio preferences use the active, idle, focused and unfocused rate
limits, with Decoupled Display off. The lowest applicable limit sets the
presentation cadence, so an editor nobody is touching presents at the idle rate
and sleeps between frames. The fixed simulation rate remains 60 Hz. Existing
saved pacing preferences keep their chosen values.

Between frames the loop sleeps in SDL's event wait, and input wakes it at
once. Otherwise it wakes for the next image, for the next simulation tick while
a world runs (`Universe::SecondsUntilNextTick`), and at least every 8 ms so the
control socket and plugins get a turn. A tick runs up to a millisecond after it
is due, the resolution of SDL's wait. An image due less than its own build time
before a tick waits for the tick, so the tick is not held up behind the image.

In Preferences, turn on **Uncapped presentation** to bypass the rate limits.
**Vertical sync** instead lets the display pace frames. With **Decoupled
Display** on, frames go out at the display rate, lowered by the rate limits.

`--uncapped` overrides saved pacing for one run and locks those controls without
writing the override into preferences. It is a benchmark's flag, for reading
maximum presentation throughput. Saved rate limits remain available when
uncapped presentation is turned off.
