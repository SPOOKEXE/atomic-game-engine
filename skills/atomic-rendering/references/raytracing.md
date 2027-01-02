# Ray tracing, profiles and upscaling

Full guide: [RENDERING_PRESETS.md](../../../docs/engine/RENDERING_PRESETS.md). Back to
[SKILL.md](../SKILL.md). Rays run in compute shaders on any GPU.

## Two ways to choose

1. `Lighting.RenderingProfile` = a member of `Enum.RenderingProfile`. `WorldSetting` is the
   world's own. A game's own frames are members too, by their names.

| Frame | Scale of each side | Traced |
|---|---|---|
| `DefaultPBR` | 1 | none |
| `RasterUpscaled` | 0.667 | none |
| `RayTracedPerformance` | 0.5 | sun shadows, 1 in 16 indirect, 1 in 4 reflections, 2 bounces |
| `RayTracedQuality` | 0.75 | more of each, 4 bounces |
| `PathTraced` | 0.667 | paths, 5 bounces |

   All four non-default frames upscale with `fsr2`. `client --rendering-profile PathTraced`
   forces one on a machine.

2. `Lighting.Raytrace*` properties, saved and replicated. Set them on the server.

## RaytraceProfile

`Enum.RaytraceProfile`: `Off`, `Performance`, `Balanced`, `Quality`, `PathTraced`, `Custom`.
Writing one fills every setting, at full size with no upscaler. It is derived, not stored:
change one setting and it reads `Custom`.

## Settings

| Property (`Raytrace` prefix) | Meaning, default |
|---|---|
| `Enabled` | false. |
| `Mode` | `Enum.RaytraceMode`: `Hybrid` (raster plus rays) or `PathTraced`. |
| `Bounces` | 1 to 8, 4. |
| `Shadows`, `GlobalIllumination`, `Reflections`, `Refraction` | `Enum.RaytraceResolution`: `Off`, `Quarter`, `Half`, `Full`. |
| `ShadowRays`, `IndirectRays`, `ReflectionRays`, `RefractionRays` | 1 to 16 a pixel, 1. |
| `Upscaler` | `Enum.RaytraceUpscaler`: `None`, `Temporal`, `FSR1`, `FSR2`. `None`. |
| `ResolutionScale`, `Sharpness` | 0.75, 0.2. Unused with `None`. |
| `MaxDistance` | metres, 0 no end. |
| `SunSize` | degrees, 0.53. Sets shadow softness. |
| `BounceSteps` | tree nodes a path may read, 0 all. |
| `ReflectionRoughness` | 0.6. Rougher sends no reflection ray. |
| `OcclusionOnly`, `OcclusionDistance` | ambient occlusion only, 3 m. |
| `LightCache` | true: paths end at light kept per cube of space. Turn off for all-foliage worlds. |
| `RestDistance`, `Detail` | 100 m, 1. |
| `MaxTriangles`, `BrightestRay` | 1,048,576 and 32. |
| `HistoryFrames`, `DenoisePasses` | 32 and 5. |

## Which wins

1. `client --rendering-profile` or Studio's picker.
2. The player's ray tracing choice in the engine's menu. No script reads or writes it.
3. `RenderingProfile` a player's own `LocalScript` set.
4. The `Raytrace*` settings when on.
5. The world's `RenderingProfile`.
6. The world's own setting.

Without rays, by the player's choice or the machine's, the first that fits: the frame asked for if it
traces none, `Lighting.RenderingFallback`, the game's own frame, `RasterUpscaled`, `DefaultPBR`. A game with a
frame of its own name keeps it, and the menu offers no traced choice there.

`RaytraceOptions` (deprecated instance) has the same settings without the prefix.

## Upscaling any frame

| `Lighting` property | Meaning, default |
|---|---|
| `Upscaler` | `Enum.Upscaler`: `Default` (the frame decides), `None`, `Temporal`, `FSR1`, `FSR2`, `Neural`, `DLSS`. |
| `UpscaleRenderScale` | drawn part of each side, 0 = usual. Nearest size the upscaler takes. |
| `UpscaleTargetLines` | 720, 1080, 1440, 2160, or 0 = window. Above the window it supersamples. |
| `UpscaleSharpness` | 0.2. |

A player's own choice goes first (`client --upscaler FSR2 --render-scale 50% --upscale-target 1440p`, the ESC menu,
Studio's Client Settings), then `Lighting` (`server --upscaler` writes it), then the frame. It also goes before
`RaytraceUpscaler`. `Neural` has the least error on any card and draws half. One that cannot run gives way to the next best, with the reason in the log.

## What goes wrong

- Without an upscaler edges are not smoothed. `Temporal` at scale 1 smooths them.
- Low sizes and history blur mirrors first: keep `Reflections` at `Full` for mirrors.
- A part with a shader or ground material is one plain colour to rays. Particles and smoke
  are not lit by rays.
- `PathTraced` frames get no cloud shadows.
- `ray-trace` cannot feed the capture outputs of `deferred-lighting`; the frame is refused.
- XeSS, FSR 3 and FSR 4 are not available. DLSS needs a build with `MONO_DLSS_SDK` and an NVIDIA card.
- Cost figures and limits are in the guide; measure with
  `just bench suite.engine.render.bench.raylighting`.
