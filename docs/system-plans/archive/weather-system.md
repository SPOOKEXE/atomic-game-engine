# Weather system

## Model

Weather is a set of separate components. `WeatherCompute` simulates and
publishes fields. Other components read those fields and draw or act on them.
Each reading component also works without weather, from its own authored
values. A target weather system (overcast, storm with hail, fog valley,
tornado) is a composition of these pieces, wired by a script.

Canonical time, determinism, checkpoints and gameplay events stay on
`WeatherCompute`. Consumers only read. A missing or disabled `Source` falls
back to the consumer's own behaviour, so nothing goes blank.

## Components

| Component | Role | Code |
|---|---|---|
| `WeatherCompute` | Field source: seeded procedural field or stateful solver, canonical clock, events, checkpoints. `Domain` is `Bounded` or `Horizon` (`HorizonDistanceMetres`, default 16 km). Without a `CloudCompute` sourcing it, it draws itself with its own shadow settings | `mono.engine/scene/include/engine/scene/environment/WeatherCompute.hpp`, `mono.engine/scene/src/environment/WeatherCompute.cpp` |
| `CloudCompute.Source` (`CloudSource`) | Draws a weather field volumetrically with its own look (shader preset, colour, cover, density). Without a source it shell-marches its own noise into the sky. `CloudCompute` is the only cloud class; `Clouds` and `CloudProcedural` documents load as it | `mono.engine/scene/include/engine/scene/environment/Atmosphere.hpp` |
| `CloudCompute.ShadowsEnabled`, `ShadowStrength`, `ShadowDistanceMetres`, `ShadowResolution`, `ShadowCascades`, `ShadowUpdateSeconds` (`CloudShadows`) | A component of the cloud, added by the first write of one of these. Sun transmittance from the cloud's density; `ShadowsEnabled = false` turns its shadows off. A cloud without the component casts the shadows its weather is set to. `CloudShadows` was an instance under the cloud: saved ones become these properties as they load, and ones a script makes are copied to the cloud each tick by `weather.cloud-shadows`. Weather clouds also light their own body with it. A `CloudCompute` without a source casts the opacity it paints over the sun, as a layer 2 km up that stays put while the viewer moves | `Atmosphere.hpp`, `mono.engine/render/src/weather/WeatherShadows.cpp`, `mono.engine/render/src/weather/DomeCloudShadows.cpp` |
| `FogVolume.Source` (`VolumeSource`) | `SourceChannel` (Fog, Humidity, Condensate, Rain, Debris) and `SourceScale`. `weather.volumes` samples the source at the volume centre each tick into `VolumeFieldSample`; `ResolveVolumes` scales the authored density by it. With a `WeatherVortex` source the volume follows the tornado's foot and the shader evaluates its condensation or debris at every step. Not saved or replicated | `mono.engine/scene/include/engine/scene/Volume.hpp` |
| `GpuParticleField.Source` (`GpuParticleSource`) | Cosmetic rain, snow and hail look: three styles, population cap, rate scale. Weather decides where and how fast it falls, with roof occlusion and wind. Also takes packed spawn samples (`SetSpawnSamples`) for non-weather effects | `mono.engine/scene/include/engine/scene/environment/GpuParticleField.hpp`, `mono.engine/resources/shaders/gpu-particle-field.*` |
| `PhysicalParticleField` (`PhysicalParticleSource`) | Gameplay particles: Q16 fixed point on server and client, spawns a pure function of seed, tick and weather sampled once per clock second (`weather::QueryWeatherAt`). Segment raycasts against anchored parts only. Response Bounce, Stick or Die. `OnParticleCollision` in Luau and JavaScript, capped by `MaxEventsPerStep`. Nothing replicates; late joiners replay the last lifetime silently | `mono.engine/scene/include/engine/scene/environment/PhysicalParticleField.hpp`, `mono.engine/game/src/PhysicalParticles.cpp` (`particles.physical`) |
| `WeatherVortex` | Child of a `WeatherCompute`: an analytic tornado with authored speeds, radii, pressure drop, humidity, debris, path and lifecycle. A pure function of its controls and the layer's clock, so nothing replicates per tick. Up to four per layer. A `FogVolume`, `GpuParticleField` or `PhysicalParticleField` may name it as `Source` | `mono.engine/scene/include/engine/scene/environment/WeatherVortex.hpp`, `mono.engine/resources/shaders/weather-vortex.glsl` |
| `Atmosphere`, `SkyboxCompute`, `Sunlight` | Unchanged by weather. Scripts read weather samples and set sky, ambient and brightness | `Atmosphere.hpp`, `mono.engine/scene/src/environment/Sunlight.cpp` |

Lightning and thunder are scripted from the deterministic samples and clock.
The shared module also emits authoritative lightning and hail events
(`mono.engine/weather/include/engine/weather/Events.hpp`).

## Fields and sampling

- CPU: `weather::QueryWeather(store, provider, position, ground)` returns every
  channel: condensate, temperature, vapour, pressure, wind, ice, and
  precipitation split into liquid, snow and hail, with the layer's tornadoes
  applied. Canonical and deterministic. `weather::QueryWeatherWind` returns wind
  alone, for many positions at one tick.
- Script: `WeatherCompute:Sample(position[, groundHeight])` returns an owned
  record in Luau and JavaScript. `Tick` and `Epoch` are decimal strings. See
  `mono.engine/weather/docs/Design.md`. `WeatherVortex:SampleVortex(position)`
  returns one tornado's own air.
- GPU: `mono.engine/resources/shaders/weather-field.glsl` holds the page lookup
  and channel decode (`WeatherChannelCode`, 0 to 7: density, temperature,
  vapour, pressure, wind X, Y, Z, ice). Consumers name their page
  key array with `WEATHER_FIELD_PAGES`.
  `RendererState::WeatherFieldOf(world, pipeline)` finds a world's resident field.
- Precipitation is also on the GPU. `weather-precipitation.glsl` gives liquid,
  snow and hail rates, hail diameter and wind for a column and height, from the
  procedural field or the resident solver cells. `weather-precipitation.comp`
  fills a camera-local map from it, which weather particles and splashes follow.
  `QueryWeather` stays for the eye's air, fog and rain, for gameplay and for
  `PhysicalParticleField`.

## Shared weather module

`mono.engine/weather/` (headless, no GPU):

| File | Content |
|---|---|
| `Weather.cpp`, `WeatherBatch.cpp`, `WeatherSample.hpp` | Algorithm version 1: integer noise on per-purpose rotated horizontal lattices (`PurposeRotation`), eight-byte semantic cells, arbitrary-time seeking, four-lane SSE2/NEON batches. Sounding levels, storm cells with cold pools and fronts, each off at its default |
| `Clock.cpp` | Anchors, `ResolveTime`, `Reanchor` |
| `Simulation.cpp`, `StatefulRuntime.cpp` | Stateful FP32 grid: pressure projection, condensation, source and boundary budgets, terrain solids, surface moisture, falling-water transport |
| `Checkpoint.cpp` | Format 5 complete state, bounded replay, transactional refusal |
| `Residency.cpp`, `Assemblies.cpp` | Sparse page planning; exact merged assemblies with hysteresis |
| `Consumers.cpp`, `Events.cpp` | Precipitation split, snow and size-aware hail melt, rain evaporation, hail growth, fog, tornado composition; lightning and hail events |

## Composition into target systems

`builtin_demos/shared/libraries/StormKit/Air.luau`, which the `Weather` and `Tornado`
demos share, builds the reference set:

- `WeatherCompute` "Weather", `Domain = Horizon`, 12 km.
- `CloudCompute` "Clouds" with `Source = weather` and shadows of its own
  (2 cascades, 3000 m).
- `GpuParticleField` "Rain and snow" sourcing the weather.
- `PhysicalParticleField` "Hail" over whoever is there to be hit; it bounces off
  what it lands on and lies on the ground for a while.
- `SkyboxCompute` "Sky" and `FogEffect` "Haze", which the script tints by cloud,
  dust, snowfall and the hour.
- Twenty looks, from clear to hurricane. Each is a row of numbers in `Air.Looks`,
  and the script goes from one row to another over some seconds.

The same pieces without a weather source make a hand-authored cloud bank, a
smoke column or a snowfall.

A tornado (`StormKit/Twister.luau`) names one `WeatherVortex` as the source of
everything drawn. The scripts read the wind with `SampleVortex` for what it does
to the town (`Wreck`), the trees (`Grove`) and people (`Blown`). It forms by
`CloudBaseMetres`: only `Energy` grows, and the funnel comes down out of the cloud
by itself (`mono.engine/weather/docs/Design.md`, Tornadoes).

| Tornado part | Piece |
|---|---|
| Wind, pressure, condensation, debris | `WeatherVortex` under the `WeatherCompute` |
| Cloud deck | `CloudCompute` |
| Funnel, dust round it | Two `FogVolume`s, channels `Condensate` and `Debris` |
| Wall cloud over it | A wide `FogVolume` on top of the funnel's, channel `Condensate` |
| Fine cloud, specks | `GpuParticleField` |
| Wreckage | `PhysicalParticleField`, channel `Debris` |

## Clock and residency

| Data | Residency |
|---|---|
| Packed cells, assemblies, page tables, summaries | Retained GPU buffers |
| Cloud history, reconstruction, shadow maps, baked clipmap textures | Retained GPU textures |
| Stateful cells, falling water, terrain flags, scratch | Retained GPU buffers; checkpoint decode is transient |
| Phase counter and displacement | One 32-byte GPU buffer per world/pipeline generation |
| Definitions, anchors, events | Shared ECS and copied network messages |
| Client clock estimate | Local ECS, monotonic time |

- `mono.engine/render/src/weather/WeatherGpuClock.cpp` plans absolute anchors or
  increments; `weather-clock.comp` adds 64-bit phase with carry and wraps
  displacement modulo uint32. No CPU volume mirror and no clock readback.
  Unchanged ticks and repeated views do no dispatch. Absolute anchor at start,
  every five source seconds, and on identity, revision, rate, backward or large
  seek changes.
- Server and Studio Play send reliable clock anchors every second, respecting
  interest. Clients estimate receipt with RTT/2 (capped 0.5 s) and slew their
  local rate within 90% to 110%. Errors over two seconds, new epochs and
  timeline changes reconstruct. Without fresh samples the estimate extrapolates
  two seconds, then holds. Authoritative time never follows a client.
- Stateful GPU evolution is cosmetic; authoritative state is the CPU solver and
  its checkpoints. Publication swaps only after validation.

## GPU path

Shaders in `mono.engine/resources/shaders/weather-*`; host in
`mono.engine/render/src/weather/`.

1. `weather-generate.comp` packs cells; `weather-evolve.comp` advances stateful
   cells.
2. `weather-summary.comp`: one 64-lane workgroup per page, exact integer
   reductions. Certified-empty pages carry no payload.
3. `weather-bake.comp` bakes a coarse 3D density texture around the eye;
   `weather-detail.comp` fills three finer clipmap levels
   (`WeatherBake::DETAIL_LEVELS`, about 16 km). Level k's voxel is 2^k times
   level 0's; centres snap to a quarter span so nearby eyes, including portal
   virtual eyes, share a box. Non-resident cells rebuild from canonical noise
   once per voxel. The bake keeps two voxels of margin past the layer so the
   cubic B-spline reaches baked data at the layer's top and bottom, and always
   holds the layer's whole height. Its texture has 16, 32 or 64 rows, made as
   the layer needs them (8, 17 or 34 MB). A layer over 59 cells tall takes one
   cell in every few up a column (`BakeVoxels.w`): three for one 10 km tall at
   64 m. A level is 64 voxels tall, 1 km for level 0. In a taller layer it
   holds the part nearest the eye and fades into the next level out. Levels 1
   and 2 are read with the B-spline; `ProfileDetail` keeps only the octaves a
   level's voxel can hold, and the coarse path keeps the broadest one.
   Both run inside the `weather-integrate` node. `PrepareWeatherBake` keeps the
   box and each level while their inputs (field contents, clock sample, box,
   look) are unchanged, so at the default 20 Hz weather tick five of six
   frames at 120 FPS march without baking. An LOD transition bakes nothing of
   its own: the bake holds exact cells, which it does not change.
4. `weather-clouds.comp` marches the bake within a fixed 640x360 ray budget.
   `weather-profile.glsl` shapes Cumulus, Stratus, Storm and Voxel bodies and
   `ProfileErode` detail.
   Direct sun is scaled by `WeatherShadowFactor`, plus a multiple-scattering
   term and a weak back lobe. The view's local lights that reach the layer add
   the same scattering over their range and cone, dimmed by the cloud between
   and shadowed by the `local-shadows` atlas when the node reads it. The part a
   lamp sits inside is left out of that lamp's shadow map, so a lamp with a
   solid housing still lights the cloud around it.
5. `weather-shadow.comp`: cloud shadow map. A stale ready map is kept one frame
   and rebuilt on the next record of its world, never deferred twice. Field
   motion rebuilds it every `ShadowUpdateSeconds`. Between those steps a sun
   turned by under 0.1 degrees or a cover changed by under 1 percent keeps the
   map (`HoldsCloudShadowLighting`), so a script easing the time of day or the
   cover does not rebuild it every frame. The march skips the heights where the
   preset's body is empty (`ProfileEmpty`): two thirds of a stratus layer.
   `environment-cloud-shadow.comp` fills the same map for a `CloudCompute`
   painted on the sky, from the noise `environment-clouds.glsl` shares with it.
   Views of a world that are lit alike share one map. A view with another sun,
   cover or shadow setting has its own, which it keeps on later frames
   (`ShowCloudShadowMap`): two such views cost a second map of storage and no
   rebuild while nothing moves. A world keeps at most four, and drops one that no
   view has used for 120 frames. Together they take at most 128 MiB, which is one
   map at the highest settings (2048 texels, 4 cascades, 8 bytes a texel); the
   default map takes 512 KiB. A map that no longer fits is not made: its view
   reads the one lit most like it, sun first, and
   `render.weather.shadow_borrowed` counts that on every such frame. The limit
   counts maps in use, not the spare copies SDL may keep of a texture it cycles.
   The field underneath stays the first view's.
6. `weather-temporal.comp`, `weather-reconstruct.comp`: depth-aware temporal
   reconstruction. Camera cuts, travel over 32 m, preset and shadow toggles
   reset history. Exact-neutral samples preserve the scene bit for bit.
7. `weather-fallback.frag`: bounded fragment clouds for Tier B, missing graph
   products or refused compute. Local lights reach them unshadowed.

Portal and mirror captures use stored depth, their own camera, bank-owned
scratch, the generation's clock and no shared temporal history.

## Validation

| Command | Covers |
|---|---|
| `just test` / `just test-pre-commit` | `test_weather` (`engine.weather.*`), scene sources and volumes, `ParticleCollision` in both VMs, render headless weather, `engine.examples.tornado-sim`, `engine.scene.gpuparticlefield` |
| `just test-pr` | Adds GPU cases |
| `.cache/build/dev/tests/test_render '[gpu][weather],[gpu][weather-stateful],[cloud-seams]'` | Device parity, seams, eviction, shadows, portal and mirror weather, precipitation, lightning, stateful evolution, presets |
| `just weather-fuzz` | Checkpoint decoding under ASan and UBSan |
| `just weather-neon` | `test_weather` on the NEON branch, cross-built and run under qemu |
| `just weather-metal` (a Mac, or `.github/workflows/weather-metal.yml`) | MSL through Apple's compiler, the suite on native NEON, the GPU cases on Metal |
| `just bench 'suite.engine.weather.*'` | Shared module: sampling, packing, clocks, assemblies, residency, solver |
| `just bench 'suite.engine.render.bench.weather*'` | Device-free render planning |
| `just bench suite.engine.render.bench.weather-gpu.device` | Real device generation, summary, integration, shadows; `MONO_WEATHER_GPU_BENCH_TICK` picks a phase, `MONO_WEATHER_GPU_BENCH_PROFILE` the cloud preset (`--env`) |
| `just bench suite.engine.render.bench.gpu-particle-field` | GPU particle presets |
| `just bench suite.engine.render.bench.ray-consumers.tornado` | Legacy cloud deck of a tornado |

Image fixtures must set `RendererState::WeatherPresentationSeconds`; live
presentation reads `steady_clock` and is not repeatable. Measure on a quiet
machine and compare paired runs.

The renderer opens SDL's Vulkan backend on every platform; a Mac reaches Metal
through MoltenVK. `just weather-metal` last passed the weather suite on arm64
NEON and every GPU weather case on Metal at `9fc449875` (2026-12-15), on a
virtual Apple device; see "Open work". It has not run on a physical Mac, and no
Metal cost has been measured.

Metal's compiler does not finish a kernel that inlines the canonical evaluator
once per trilinear corner. Read corners in a loop through `TrilinearCorner` in
`weather-field.glsl`, and keep the number of `WeatherDensityCode` calls small.

## Cloud shadow map cost

Measured 2026-12-18, release and bench presets, RTX 4090, Vulkan, 256 texels,
2 cascades, 64 march steps.

- The `Weather` demo eases `ClockTime`, `Cover` and `Density` towards its preset
  every frame for about 17 s after start or a preset change. Each frame's tiny
  change rebuilt the map: 55 to 58 rebuilds a second (the stagger's maximum)
  against 5 in steady state. Holding small sun and cover changes keeps it at 5
  to 6.
- One rebuild in `just bench suite.engine.render.bench.weather-gpu.device`:
  stratus 5.2 ms before the empty-height skip, 1.42 ms after; cumulus and storm
  3.7 to 3.9 ms, unchanged. Images of every preset in the GPU profile fixture are
  identical byte for byte.
- Most of a cumulus rebuild is the canonical cross-check at coarse or merged
  pages: eight `WeatherDensityCode` calls a sample. Without it the map cost
  0.7 ms. Refused, no measurable change: reusing the sample's page for its
  corners, and caching the eight canonical codes while a ray stays in one cell
  (rays in a warp leave their cells on different steps).

- `weather-integrate` holds the coarse bake and three clipmap levels as well
  as the march. In the busy bench scene at 1280x720, a frame of the same tick
  cost 0.355 ms with the bake and levels rebuilt every frame and 0.168 ms with
  them kept; the march alone is about 0.16 ms. A tick that moves the field
  still pays the full cost.
- A bake that holds the whole height of a tall layer, measured 2026-12-29 with
  dev binaries on a card other programs were also using, 1920x1080, camera at
  the sky, two or three runs each. Before, the bake stopped at 16 cells and the
  march read the field itself above that.

  | Layer | Kept bake, before | after | Moving tick, before | after |
  | --- | --- | --- | --- | --- |
  | cumulus, 896 m | 0.12 ms | 0.12 ms | 0.31 ms | 0.34 ms |
  | storm, 1600 m | 0.13 ms | 0.13 ms | 0.37 ms | 0.51 ms |
  | storm, 10 km | 0.74 ms | 0.14 ms | 3.2 to 4.8 ms | 0.68 ms |

  A tick bakes more rows, so it costs 0.03 to 0.15 ms more in common layers.
  Clouds above the old limit are softer at the edge, as those below it were.
  Refused: averaging the cells between two rows of a tall layer. It costs five
  reads a voxel at three cells to a row and is no closer to the field (RMS
  error 0.0031 against 0.0026 at the default `FeatureCells`).
  `MONO_WEATHER_GPU_BENCH_THICKNESS` and `MONO_WEATHER_GPU_BENCH_CAMERA=sky`
  repeat it.
- The round-1 sweep's higher `weather-integrate` and `clouds-compute` in
  light demos (Weather, RainYard, Planet, SoftBodies, Cloth) came with the
  same 2x to 4x growth on passes no change touched (overlay, output-image),
  so it is the GPU's clock at low load, not weather work.

## Open work

- The weather metal workflow has failed since `9fc449875`. `test_render` does not
  compile there: Apple's standard library has no `std::jthread`, which
  `render/tests/WormholeGpu.cpp` and `render/tests/e2e/WormholeTravel.cpp` use.
  No GPU weather case has run on Metal since.
