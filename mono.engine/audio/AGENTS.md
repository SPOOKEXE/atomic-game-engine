# audio - module invariants

L12, `client` tier. The mixer graph, spatialisation and the device. Sample buffers
and decoders are `audiocodec`.

## The sample clock

- A `Command` carries a sample deadline, and `AudioMixer::Render` splits its block
  at each one. A tick queues a command and the mixer schedules it.
- Add no "play now" that skips the deadline. Starts rounded to a block are audibly
  uneven.
- A deadline in the past is applied, never dropped, or a frame hitch loses a sound.
- `ApplyPending` is for building a routing before the clock runs. Never call it on
  the device thread.

## The device thread

The callback has a hard deadline and a missed one is heard. Nothing on it allocates,
blocks or locks.

- The mixer owns the graph and only the callback touches it. Never reach for
  `Graph()` from a tick while a device runs.
- Commands cross on a ring with one producer and one consumer. A second of either
  corrupts it silently.
- Scratch buffers and routing storage are sized before the render path needs them.
- A `SoundRef` is copied on the tick side, so the callback never drops the last
  reference and frees a buffer.
- A full queue drops and counts. It never waits.

## Graph rules

- One id space. `AudioGraph::OUTPUT_ID` is reserved and everything else starts at
  `FIRST_FREE_ID`. A collision makes no sound and no error.
- `Connect` refuses a cycle, which would be unbounded gain. The direction of the walk
  in `Reaches` is easy to invert, and the suite pins both ways.
- `graphcore` may compile topology, with bounds and no allocation in the callback.
  The sample clock, deadlines and summation order stay here. Do not route audio
  through `Engine::graph`.

## Levels

- Samples are interleaved float. Going past 1.0 inside the graph is legal. The clamp
  happens once, at the output, and `MixReport::Peak` reports the level before it.
- Gains are linear. Convert decibels in the interface.
- Panning is equal power, or a sound sags as it crosses the centre.

## Devices

`OpenDevice` answers null on a machine with no output, and the game runs silent. It
is not an error. `NullDevice` is how everything above the device is tested.

## Not here

Do not add half of one of these:

- Reverb, low-pass, occlusion or any filter. There is no filter node.
- Binaural or surround output. `CHANNELS` is 2.
- Streamed sound. A `SoundRef` is a whole decoded buffer.
- A good resampler. `SampleBuffer::ConvertTo` is linear and runs at load time, never
  on the device thread.
- Voice. Capture and jitter buffers are another subsystem.

Scripts author `scene::Sound`, `SoundGroup` and `SoundService`, and the client turns
them into commands.
