# Client frame pacing

The client defaults to uncapped presentation and requests immediate mode from
the GPU backend. The fixed simulation rate remains 60 Hz by default and can be
set separately with `--tick-rate`.

- `--max-fps 144` limits presentation to 144 FPS. Zero removes the cap.
  A frame that takes longer than its share is followed at once, so 7.2 ms a frame gives
  139 FPS under that cap and not 72. What was missed is not made up for in a burst.
- `--vsync` requests display pacing and ignores the presentation cap.
- `--uncapped` overrides configured VSync. Combining it with `--vsync` is an error.

Persistent settings are `client.uncapped` (default `true`) and `client.max-fps`
(default `0`). Config files, environment variables and `--flag` establish their
values; explicit `--uncapped`, `--vsync` and `--max-fps` options override them. A person's own
[settings](../../RUNNING.md#a-players-own-settings) go between the two.

Startup logs report the requested present mode and effective cap. If immediate
mode is unsupported, the renderer warns and retains the supported present mode.
An unchanged image submits no presentation.

Headless data-factory and inherited presentation hosts keep a 60 FPS service
cadence unless `--max-fps` supplies a nonzero rate. This does not change their
fixed simulation rate. A data-factory host draws a requested capture at once,
whatever the cadence, and answers its control port between frames without
waiting for the next one. A low `--max-fps` therefore costs a caller nothing
and leaves the GPU to other programs.

## Renderers without a window

`render.frame-rate` is the most frames a second that a renderer without a window draws,
in any program. Zero or less means no limit. A frame that kept the device longer than
its share is waited for and followed by a short rest. At its end the program prints how
many frames it drew and the longest time one submission took on the device.

Every test program sets it to 240 for itself and for the programs it starts, unless `CI`
is set, through `ATOMIC_RENDER_FRAME_RATE`. Zero lifts it for a run that measures time.

A client without a window waits for its shaders, so that its pictures show them as they are
written. `client.shader-edits-behind` has it go on with the last one, or with the engine's own
where there was none, as a client with a window does. Smooth ground and plants then show some
frames later than they are asked for, once their pipelines are made. That is for a run that
measures how long new shaders hold a frame.
