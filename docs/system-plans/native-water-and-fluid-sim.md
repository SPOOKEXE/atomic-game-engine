# Water and fluid simulation plan

Goal: a game places a sea, a lake or a river, and what is drawn is what a boat floats on. Rain fills it, wind raises
it, and where a flood matters a bounded region runs real shallow water.

**The rule that settles new cases:** one definition is read twice. Physics and the picture take the same waves, the same
channel and the same clock, and neither reads the other's result. A fixed tick never reads a GPU value.

**The second rule:** the authority owns water. It moves levels, pushes bodies and steps the shallow-water grid. A client
is sent the outcome and draws finer detail over it that nothing depends on.

## The seam other work joins

| what | name | where |
|---|---|---|
| component | `scene.WaterBody`, with `scene.WaterWaves`, `scene.WaterAppearance` beside it | `mono.engine/scene/include/engine/scene/environment/WaterBody.hpp` |
| height, normal and velocity, processor | `water::EvaluateWaves` for one wave set, `water::CurrentWater(store).At(place)` for the world | `mono.engine/water/include/engine/water/Waves.hpp`, `WaterField.hpp` |
| the same, shader | `WaterWaves` | `mono.engine/resources/shaders/engine-water.glsl` |
| **where ripples go** | `WaterMicroNormal`, called once per water pixel after the waves and before any light | `mono.engine/resources/shaders/water-micro-normal.glsl` |
| **where ripples a pixel cannot show go** | `WaterMicroSpread`, the slopes left out, as a standard deviation | the same file |
| its strength | `WaterAppearance::Ripples`, 0 to 2 | the component header |

`WaterMicroNormal` is given the world position, the wave normal, the current, the wind at 10 m, the rain, a wrapped
clock, the metres a pixel covers and the strength, in this order:

```glsl
vec3 WaterMicroNormal(
	vec3 place, vec3 normal, vec2 flow, vec2 wind, float rain, float seconds, float footprint, float strength
)
```

It returns a unit normal. Ripples are drawn and never felt, so replacing the
function body changes no physics and needs no other edit.

The ripples are seven bands, from 0.9 m to 4 cm. How steep each is comes from the short-wave part of the spectrum of
Elfouhaily and others (1997), equations 40, 41 and 44, as the
[Ocean Optics Web Book](https://oceanopticsbook.info/view/surfaces/level-2/wave-variance-spectra-examples) restates
them. The spectrum starts all at once at 2.2 m/s. Ours starts softly round that speed, or every lull in the wind would
have a hard edge. What holds, and is tested in `mono.engine/render/tests/water/WaterRipples.cpp`:

- A ripple's heading and rate never follow the wind, only its height does. Otherwise a turning wind would throw the
  whole pattern across the lake.
- Every rate fits the clock's 1024 seconds, so nothing jumps when it starts over.
- A band fades out before a pixel is too wide for it, and `WaterMicroSpread` takes over what it leaves. The two slope
  variances add up to the same at every distance. `water-surface.frag` and `water-picture.frag` widen the mirrored
  light and the sun's glitter by it. Without it the sun's path breaks into separate blobs.

The weather's wind comes in at one place, `WindOver` in `mono.engine/water/src/WaterField.cpp`. It sizes the waves of
`WindSea` bodies and ripples every body.

## What exists

| id | part | where | what it gives |
|---|---|---|---|
| K1 | gravity as a `PreSimulation` system over `scene.Motion` | `scene/src/environment/Gravity.cpp` | the slot the water push runs in, right after it |
| K2 | assemblies: welded parts solved as one body | `physics/src/Assemblies.hpp` | `physics::MovingBodyOf` and `PushBody` read and move a whole one |
| K3 | the solver gathers only bodies something touches | `physics/src/Solve.cpp`, "gather" | a floater touching nothing never sleeps there, so the water step lays it down |
| K4 | weather queries: wind, rain rate, temperature at a place | `weather/include/engine/weather/Runtime.hpp` | waves, levels and ripples, with no second weather |
| K5 | the authority's clock on a replica | `world::AuthorityTick`, `scene::ServerClock` | both ends draw the same wave at the same moment |
| K6 | `SurfaceWetness`, its strokes and shaders | `scene/environment/SurfaceWetness.hpp` | a part that goes in comes out wet |
| K7 | world-scope and view-scope graph nodes, composites, frame counters | `graph/src/PipelineLibrary.cpp`, `render/src/nodes` | the water subgraph |

## Decisions

- **Waves are a sum of at most 16 trochoidal waves.** Two models make the set: `Swell`, authored height and length, and
  `WindSea`, a JONSWAP spectrum read at fixed wavelengths. Wind changes amplitudes only, so a rising wind never makes a
  wave jump. An FFT ocean is not used: physics would need the same transform on the processor each tick.
- **Phases are reduced in double on the processor.** Neither the shader nor `EvaluateWaves` ever sees a large time or a
  large world.
- **The sideways reach is bounded**, so the surface never folds and the height over a place has one answer, found by
  four Newton steps.
- **Buoyancy cuts a shape into cells** and is integrated implicitly with the rise and the speed. An explicit step throws
  a light body out of the water.
- **Water pushes assemblies, not parts.** A cabin welded to a hull is ballast, and so is an engine under the floor.
- **A river is its `WaterPoint` children**: a Catmull-Rom line in plan, straight in height, with a width, a depth and a
  speed at each. Slope and Froude number make the white water, so a waterfall is a steep piece and not another object.
- **Levels move in millimetres.** Rain, inflow, evaporation and overflow gather in `scene.WaterLedger`, which is saved
  and never sent, and `Level` is written when a millimetre has gathered.
- **Shallow water is a `WaterBody` of shape `Simulated`**: a box of square cells with depths in them and speeds between
  them, a staggered scheme after Stelling and Duinmeijer (2003). It keeps momentum, so a dam break runs at the speed
  theory gives, which the virtual pipe scheme first planned here does not. It cannot go below the bed, and it is the same
  sums on the processor and in `water-simulate.comp`. `scene.WaterCells` has its settings and `scene.WaterSource` is a
  spring or a drain.
- **The grid's bed comes from downward physics rays** against what is solid, so bricks, meshes and baked terrain all work.
- **A client's grid is steered by the authority's.** Depths are sent as `scene.WaterTile` rows of 16 x 16 cells in steps
  of 5 mm, at most two tiles a tick. The device steps between them at frame rate, in the `water-simulate` node.
- **Water that meets water**: a lake or river that reaches into the box holds the cells it covers at its own level, and
  is paid what they gain or lose, so a flood drains into a lake and a lake floods its shore.

- **A reflection is the mean of four mirrored rays**, spread over the slopes one pixel holds. A single ray switches
  between shore and sky from one pixel to the next, and a wave's back turns it down into the water, where it has no
  answer: certainty falls smoothly to the sky for a ray that does not climb, a thick hit and the picture's edge.
- **A river's surface fades into the still water its ends stand in.** Two solid surfaces at one height cut through each
  other along every wave.
- **A capture draws a plainer surface into its own pass.** A mirror, a doorway or a wormhole's cube would need copies of
  its picture and its depth for the real one. `water-picture.frag` blends instead, and shares its waves, light and foam
  with `water-surface.frag` in `water-lighting.glsl`, so the two cannot drift apart.

Rejected: smoothed particles for the body of a lake (cost follows volume, not surface), a height field per lake (a sea
would need one the size of the world), buoyancy from the drawn mesh (a client would decide physics).

## Joins

| with | who owns what | when one side is missing |
|---|---|---|
| physics | water adds to `Motion` before the step and wakes through `SetSleeping`. Physics knows nothing of water | no water: the system returns after one count |
| weather | read through `QueryWeather` only | the authored wind, no rain, 20 °C |
| replication | `WaterBody` rows go as ordinary components. `WaterLedger` stays at home | a client with no water step still draws |
| renderer | `SyncWater` copies the compiled bodies and last tick's wet bodies once a frame | no `water` node in the pipeline: nothing is drawn, physics is unchanged |
| scripts | `Workspace:GetWaterAt`, `WaterBody:GetSurfaceAt`, `GetVolume` and `AddWater`, `BasePart:GetWaterContact`, and every property | |
| particles | `game::StepPhysicalParticles` asks the same field without its waves: they die on water or float along it | they fall as they did |

## Slices

| id | what | done when |
|---|---|---|
| W1 | definitions, waves, field, buoyancy, levels, the push hook | `engine.water.step`: a box and a welded boat rest within 2 mm for 40 s after a 20 s settle, at the depth their mass asks for |
| W2 | the shader twin | `engine.render.water-waves-gpu`: heights agree within 1 mm and normals within 0.001 on a device |
| W3 | the surface: sea, lake, river; depth, refraction, absorption, reflection, foam, rapids | captures of the demo from above, at the shore and at the fall |
| W4 | under the surface, and shores that stay wet | a capture from below, one of the wet line |
| W5 | shallow water on the processor: terrain, sources, rain, bodies | volume kept to a part in a million over 60 s, a dam break at the speed theory gives |
| W6 | the same on the device | the two grids agree within 5 mm after 300 steps |
| W7 | scripts, Studio, the guide, the demo, a bench | `just bindings-check`, `just components-check`, `just bench suite.engine.water.bench.water` |

## Costs

Device time of the demo at 1920 x 1080 on a GeForce RTX 4090, the median of 35 sampled frames of
`client --headless --frame-timings`, `dev` preset, on a desktop that was busy with other builds:

| pass | above the valley | at the shore | under the lake |
|---|---|---|---|
| `water-surface`, one mirrored ray | 0.13 ms | 0.22 ms | 0.46 ms |
| `water-surface`, as it is now, four | not timed | 0.46 ms | as above: no rays |
| `water-underwater` | - | - | 0.13 ms |
| `water-simulate`, 110 x 100 cells | 0.02 ms | 0.02 ms | 0.05 ms |

`water-pictures` is the plainer surface in what a mirror, a doorway or a wormhole shows, all of a frame's captures
together, on the same machine and preset. Other work moved the device's clock between and during these runs, so the
fastest of about 73 frames is the figure to read. The share is steadier: both passes are of the same frames.

| what shows the lake | fastest | median, two runs | share of `water-surface`, same frames |
|---|---|---|---|
| a mirror on the shore | 0.02 ms | 0.02 ms, 0.10 ms | 5% to 7% |
| a doorway, from 2 m | 0.17 ms | 1.6 ms, 0.52 ms | 58% |
| a round mouth, from 3.5 m | 0.11 ms | 0.72 ms, 0.57 ms | 37% to 39% |

The device's shallow water stays within 0.006 mm of the processor's after 300 steps.

The processor side, from `just bench suite.engine.water.bench.water` on the `bench` preset, on a Ryzen 9 9900X busy with other work (load 18
to 23 on 24 threads):

| Step | Time |
|---|---|
| a world without water | 40 ns |
| 100 floating boxes, 8 waves | 0.64 ms |
| 1,000 floating boxes, 8 waves | 6.6 ms |
| 4,000 floating boxes, 8 waves | 26.6 ms |
| one question to a river of 128 points | 0.40 us |
| a simulated body of 128 x 128 cells, one tick | 1.1 ms |

So a box costs about 6.5 us, and 1,000 boxes awake in water take 40 percent of a tick at 60 a second.

## Limits

16 waves a body, 128 points a river, 1,024 cross-sections, 256 x 256 cells a simulated region, 8 regions a world. Every
authored number is clamped or refused where it is read, and `engine.water.step` runs on numbers that are not numbers.

## Not here

Swimming (the character controller owns it), breaking waves that curl over, caustics, water inside a moving hull, more
than one height over one place, and ripple physics.
