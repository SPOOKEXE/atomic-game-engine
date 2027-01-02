# How a frame is drawn

This page gives an overview of the render graph, its passes, and the settings that change them.

## Who does what

| Module | Role |
|---|---|
| `graph` | Decides what is drawn, in what order, through which passes. No GPU types |
| `render` | Owns the GPU device. Binds, uploads and draws |
| `scene` | Holds the camera, materials and draw rows that a world publishes |

A frame is a document: a list of nodes with named inputs and outputs. Nodes run in the order of
declaration. The graph checks that each read has an earlier write. You can copy a shipped frame and
edit it in Studio, and scripts have `RenderPipelineService`.

## Passes of the default frame

The expanded default frame is in
[`DefaultFrames.pipelines`](../../mono.engine/graph/tests/golden/DefaultFrames.pipelines).
Some passes do nothing when the scene does not need them.

| Order | Scope | Nodes | Work |
|---|---|---|---|
| 1 | World | `world`, `mesh-residency` | Gather entities, keep meshes on the GPU |
| 2 | World | `shadow` | Sun shadow maps |
| 3 | World | `rain-exposure`, `surface-wetness` | Where rain reaches and what is wet |
| 4 | World | `skybox-compute`, `clouds-compute` | Sky and cloud images |
| 5 | World | `weather-residency` to `weather-shadow-map` | Weather fields and their shadow |
| 6 | View | `camera`, `last-frame`, `entities` | Inputs of one view |
| 7 | View | `cull-frustum`, `order-draw`, `delta-upload`, `select-lod` | Choose what to draw |
| 8 | View | `local-shadows`, `surface-capture` | Lamp shadows, mirror pictures |
| 9 | View | `gbuffer`, `terrain`, `foliage`, `impostors`, `particle-meshes` | Opaque surfaces |
| 10 | View | `depth-peel`, `depth-linearise`, `decals` | Depth layers and decals |
| 11 | View | `ssao`, `ssao-upsample` | Screen space occlusion |
| 12 | View | `deferred-lighting`, `bounced-light`, `screen-space-reflections` | Lighting |
| 13 | View | `water-simulate`, `water-surface`, `sky` | Water and sky |
| 14 | View | `weather-integrate` to `weather-reconstruct`, `fog` | Weather and fog |
| 15 | View | `mirror-overlay`, `transparent`, `highlights` | Mirrors and see-through things |
| 16 | View | `water-underwater`, `wormholes`, `shader-lenses` | Effects on the picture |
| 17 | View | `dof`, `god-rays`, `bloom`, `tonemap`, `adornments` | Post work |
| 18 | Frame | `present`, `interface`, `overlay`, `output-image` | Interface and output |

World passes run once for all views of a world. View passes run for each view.

## Presets

A world names its frame. `Lighting.RenderingProfile` changes it, with a member of `Enum.RenderingProfile`.

| Profile | Drawn part of each side | Light |
|---|---|---|
| `DefaultPBR` | 1 | Shadow maps, even ambient |
| `RasterUpscaled` | 0.667 | Shadow maps, even ambient |
| `RayTracedPerformance` | 0.5 | Traced shadows, bounce and reflections |
| `RayTracedQuality` | 0.75 | Traced, with more rays and bounces |
| `PathTraced` | 0.667 | Paths for all the light |

Traced presets put `ray-trace` or `path-trace` lighting in place of the raster lighting.
See [RENDERING_PRESETS.md](../engine/RENDERING_PRESETS.md), which also has costs.
For flat and orthographic games, see [VIEW_MODES.md](../engine/VIEW_MODES.md).

## Ray tracing options

`Lighting` can turn rays on and set each part of them, with no frame of your own.

```luau
local Lighting = game:GetService("Lighting")
Lighting.RaytraceProfile = Enum.RaytraceProfile.Balanced
Lighting.RaytraceBounces = 4
```

| Setting | Values or use |
|---|---|
| `RaytraceProfile` | `Off`, `Performance`, `Balanced`, `Quality`, `PathTraced`, `Custom` |
| `RaytraceMode` | `Hybrid` (raster surfaces, traced light) or `PathTraced` |
| `RaytraceShadows`, `RaytraceGlobalIllumination`, `RaytraceReflections`, `RaytraceRefraction` | `Off`, `Quarter`, `Half`, `Full` |
| `RaytraceUpscaler` | `None`, `Temporal`, `FSR1`, `FSR2` |

The ray profiles of `Lighting` draw every pixel, with no upscaler. The named frames above draw
fewer pixels and build the picture up.

Without rays, `Lighting.BouncedLight` and baked `LightProbeVolume`s give light from the surroundings,
and a baked `ReflectionProbe` gives metal and gloss the room to reflect.
See [BOUNCED_LIGHT.md](../engine/BOUNCED_LIGHT.md).

## Upscaling

The frame draws the world small and builds it up in an `upscale` node, before post work.
The named upscaled frames use `fsr2`. The interface is drawn after it.

## Level of detail

| Step | What it does |
|---|---|
| Mesh levels | Four levels: authored meshes, or meshes that the bake step reduces |
| Automatic LOD | Set on parts, models and folders |
| Impostor | Past the last mesh, a flat square that looks and lights like the mesh |
| Distant cells | A streamed world shows one baked proxy mesh for far cells |

- Impostors need nothing baked or saved. Rays do not meet them. See [IMPOSTORS.md](../engine/IMPOSTORS.md).
- A proxy has no collision and scripts do not see the cell through it. See [HLOD.md](../engine/HLOD.md).

## Texture streaming

The client keeps each large texture at the mip level that the picture needs, inside a budget.

| Option | Default |
|---|---|
| `--texture-streaming-mib` | 384. Zero keeps every texture whole |
| `--texture-anisotropy` | 4 |

See [TEXTURE_LOD.md](../engine/TEXTURE_LOD.md).

## More guides

| Topic | Guide |
|---|---|
| Sun shadows | [SUN_SHADOWS.md](../engine/SUN_SHADOWS.md) |
| Fog and light scattering | [FOG.md](../engine/FOG.md), [LIGHT_SCATTERING.md](../engine/LIGHT_SCATTERING.md) |
| Water | [WATER.md](../engine/WATER.md) |
| Foliage and scatter | [FOLIAGE.md](../engine/FOLIAGE.md), [SCATTER.md](../engine/SCATTER.md) |
| Materials | [MATERIAL_GRAPHS.md](../engine/MATERIAL_GRAPHS.md) |
| Cameras that render | [RENDER_CAMERAS.md](../engine/RENDER_CAMERAS.md) |
| Using it from a game | [atomic-rendering](../../skills/atomic-rendering/SKILL.md) |
