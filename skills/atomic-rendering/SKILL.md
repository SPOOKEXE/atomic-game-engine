---
name: atomic-rendering
description: Atomic engine rendering - cameras, lights, ray tracing and upscaling, fog, post effects, lenses, mirrors, camera screens, wet surfaces, highlights, render pipelines, LOD and impostors. Use when changing how a world looks or why it draws wrong or slow.
---

# Rendering

`Lighting` and the camera say how a world looks. A render pipeline (a frame) says which
passes draw it. Units are metres. A headless client draws too:
`--headless --frames 200 --max-fps 60 --capture out.bmp` gives a picture to look at.

## Capabilities

### Cameras and frames

| You want | Use | Facts |
|---|---|---|
| Move the view | `Camera` (`workspace.CurrentCamera`), `Enum.CameraType.Scriptable` | Local to the client. |
| 3D, isometric, cabinet, 2D | `Camera.Projection`, `OrthographicSize` | See [cameras](references/cameras.md). |
| A camera's picture on a screen | `RenderCamera` and its `ContentId` | [cameras](references/cameras.md). |
| A mirror | `SurfaceCamera` parented to a flat part | [cameras](references/cameras.md). |
| Draw only tagged things | `Camera.ShowTags`, `HideTags` | |
| The world's own camera class | `WorldCamera` | Not creatable. |

### Light

| You want | Use | Facts |
|---|---|---|
| Sun and ambient | `Lighting.ClockTime`, `GeographicLatitude`, `Brightness`, `Ambient`, `OutdoorAmbient` | A client may change these for its own player. |
| Colour of the sun | `Lighting.SunColor` | Multiplies `Brightness`. Gold for morning and evening. |
| Shade of grass, leaves and cobbles; far woods that shade themselves | `Lighting.ContactShadowLength` (0.3 to 0.6 m), `MicroShadows` (0 to 1), `ShadowDistance` (up to 4096 m) | Off, off and 512 by default. Plants seem to cast nothing where the sky is as bright as the sun: keep the sun 2.5 times `OutdoorAmbient` and `Ambient` in linear light. [SUN_SHADOWS.md](../../docs/engine/SUN_SHADOWS.md). |
| Fine edges of the sun's shade close by | `Lighting.FineShadowDistance` (10 to 20 m) | Off by default. For rooms, streets and people. Half the distance is half the texel. |
| Lamps | `PointLight`, `SpotLight`, `SurfaceLight` (all `Light`) | `Brightness` 1, `Range` 8 m by default. `Range` is a hard cutoff. `Angle` and `Face` on spot and surface. `Shadows`. One view carries 16 local lights. |
| A glow round a point, drawn after lenses | `LightEmitter` under a part or attachment | `Range` 16 m. It lights nothing around it: add a `Light`. |
| Ambient occlusion, screen reflections | `Lighting.AmbientOcclusionQuality` (`Full`, `Half`), `ScreenSpaceReflections` (`Off`, `Half`, `Full`) | |
| Light off other surfaces | `Lighting.BouncedLight` (`Off`, `Half`, `Full`) | Only what the picture shows gives light. Off by default. [BOUNCED_LIGHT.md](../../docs/engine/BOUNCED_LIGHT.md). |
| A room lit from its door, baked | `LightProbeVolume`, `Bake light` in its Properties, or the `bake_light_probes` tool | `Size`, `Spacing` 2 m, `Baked`. Lights everything in the box, moving things too. Bake again after a change. |
| Metal and gloss that reflect the room and not the sky, baked | `ReflectionProbe`, one a room, `Bake reflections` in its Properties, or the same tool | `Size` from wall to wall, since things are taken to stand on its sides. `Offset` is where the picture is taken, `Resolution` 256. Works with `ScreenSpaceReflections` or without. [BOUNCED_LIGHT.md](../../docs/engine/BOUNCED_LIGHT.md#what-shines-baked-too). |
| See what baked probes hold | Studio, `View > Viewport Diagnostics > Baked Probes`, or select one | A ball a probe. Red stands inside of something, grey is not baked. |
| Ray traced or path traced light | `Lighting.Raytrace*`, `Lighting.RenderingProfile`, `Lighting.RenderingFallback` without rays | [raytracing](references/raytracing.md). |
| Draw small and upscale, FSR, DLSS | `Lighting.Upscaler`, `UpscaleRenderScale`, `UpscaleTargetLines` | [raytracing](references/raytracing.md#upscaling-any-frame). |

### Air, glow and lens

| You want | Use | Facts |
|---|---|---|
| Fog or haze | `FogEffect` under `Lighting` | `Start`/`End` is a line to full colour. `HazeDistance` above 0 ignores `End`. [FOG.md](../../docs/engine/FOG.md). |
| Local fog, smoke, cloud | `FogVolume` (box or ellipsoid) | `Bounds`, `Density`, `Extinction`, `Falloff`, `NoiseScale`, `NoiseStrength`, `Scattering`, `Steps`, `ShadowSteps`. At most 16 drawn; the ones filling most of the picture win. |
| A volume driven by weather | `FogVolume.Source`, `SourceChannel`, `SourceScale` | Channels `Fog`, `Humidity`, `Condensate`, `Rain`, `Debris`. See `atomic-weather-sky`. |
| Bloom, blur, sun shafts | `BloomEffect`, `DepthOfFieldEffect`, `GodRaysEffect` under `Lighting` | `Intensity`, `Radius`; `Threshold`, or `FocusDistance` and `FocusRange`. |
| Your own final image step | `Lighting.PostProcessShader` = a `ShaderScript` name | Replaces the tone map: your shader must map and encode. |
| Extra passes over the picture | `RenderPass` under `Lighting` or a `RenderCamera` | [pipelines](references/pipelines.md). |
| Warp space: black hole, heat | `ShaderLens`, `GravitationalLens`, `LensShader` | [effects](references/effects.md). |
| Sand glint, translucency, lit fog | `Material.Scattering`, `Sparkle`, `FogVolume.Scattering` | [LIGHT_SCATTERING.md](../../docs/engine/LIGHT_SCATTERING.md). All 0 by default. |
| Wet parts, oil | `SurfaceWetness` under a part | [effects](references/effects.md). |
| Stars, aurora, skies, clouds | `StarsEffect`, `AuroraEffect`, `SkyboxTextures`, `SkyboxCompute` | See `atomic-weather-sky`. |

### Marks on things, distance and pipelines

| You want | Use | Facts |
|---|---|---|
| Outline and tint a model | `Highlight` | [adornments](references/adornments.md). 31 per world. |
| Boxes, handles, gizmos | `SelectionBox`, `HandleAdornment` kinds, `Handles` | [adornments](references/adornments.md). |
| Far meshes as one square | impostors (automatic) | [lod](references/lod.md), [IMPOSTORS.md](../../docs/engine/IMPOSTORS.md). |
| Far cells of a streamed world | baked proxies | [lod](references/lod.md), [HLOD.md](../../docs/engine/HLOD.md). |
| Read or edit frames from a Studio plugin | `RenderPipelineService` | [pipelines](references/pipelines.md). |
| Turn features off | `RenderFeatureDisableMask` on `Lighting`, camera or part | [pipelines](references/pipelines.md). |

## Rules that catch mistakes

- A ray tracing setting on `Lighting` beats `Lighting.RenderingProfile`. A player's graphics
  menu sets `RenderingProfile` from a `LocalScript`; scripts of joined players cannot change
  the `Raytrace*` settings.
- `RaytraceOptions` is deprecated. Set the `Lighting.Raytrace*` properties. An old
  `RaytraceOptions` under `Lighting` still wins over them until deleted.
- A `Light` or `LightEmitter` takes its place from its parent part or attachment.
- `SurfaceWetness:Splash` and `Wipe` belong in a client script: each machine keeps its own
  wetness picture.
- Fog does not colour the sky. Give `FogEffect.Color` the horizon colour.
- `RenderPipelineService` exists only for Studio plugins. A game script cannot get it.
- `ScreenGui`, highlights and adornments are not in a `RenderCamera` picture.
- `Lighting.RenderingProfile` takes `Enum.RenderingProfile` and refuses a frame nobody has. A game's
  own frame joins the enum when the game loads: `(Enum.RenderingProfile :: any).MyFrame`.
- A server compiles no shaders. Read `ShaderScript.CompileError` on a client.

## Code layout

`mono.engine/render` owns the device (L12, client). `mono.engine/graph` decides what is
drawn, with no device types, and `mono.engine/graphcore` compiles node graphs.
`mono.engine/msl` turns SPIR-V into Metal for both the build and authored shaders.

## Examples

- [Lamps.luau](examples/Lamps.luau): lights, fog, a fog volume and post effects.
- [Rays.luau](examples/Rays.luau): ray tracing profiles and a named frame.
- [Screen.luau](examples/Screen.luau): a `RenderCamera` with its own pass, shown on a part.
- [Marks.luau](examples/Marks.luau): highlight, selection box and handle adornments.
- [LensAndWet.luau](examples/LensAndWet.luau) with [its client script](examples/LensAndWet.client.luau): a gravitational lens and a wet floor.

- [plugin/Frames.luau](examples/plugin/Frames.luau): a Studio plugin that lists frames and layers.

## Read next

- [VIEW_MODES.md](../../docs/engine/VIEW_MODES.md), [RENDER_CAMERAS.md](../../docs/engine/RENDER_CAMERAS.md),
  [RENDERING_PRESETS.md](../../docs/engine/RENDERING_PRESETS.md).
- Demos: `Lighting` (compare every light mode), `BouncedLight` (baked probes in a house), `LightScattering`, `ViewModes`,
  `RenderFeaturesDemo` (masks, mirrors, LOD), `RenderGraphStation` (shared subgraph),
  `RecursionHall` (mirror depth and budgets), `SecurityCameras`, `BlackHoleSimulator`,
  `Mirrors-1-world`, `Mirrors-4-worlds`, `StressMirrors`, `TownCadence` (update rates),
  `VirtualCameraCapture` (a saved `.agame`).
- Related skills: `atomic-weather-sky`, `atomic-assets-pipeline`.
- [RENDER_GRAPH.md](../../docs/engine/RENDER_GRAPH.md): the frame as a graph of subsystems, and how to change it.
- [LIGHT_THROUGH_THINGS.md](../../docs/engine/LIGHT_THROUGH_THINGS.md): glass, water, fog and doorways over each other.
