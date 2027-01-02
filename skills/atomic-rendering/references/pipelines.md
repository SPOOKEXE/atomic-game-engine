# Passes, frames and feature masks

Back to [SKILL.md](../SKILL.md). Frames: [RENDERING_PRESETS.md](../../../docs/engine/RENDERING_PRESETS.md).

## RenderPass

A `ShaderScript` defines `vec4 Pass(PassInput i)`; a `RenderPass` names it.

| Property | Meaning |
|---|---|
| `Shader` | The `ShaderScript`'s name. |
| `Stage` | `Enum.PassStage.Lighting` (after deferred lighting) or `Transparent` (before tone map). |
| `Order`, `Enabled` | Order within a stage. |
| `Composite` | true blends over the scene by alpha. false writes a scratch image at `Scale`, read by the next pass as `Previous`, or a named `Output`. |
| `Demand` | Run only on frames that draw that surface shader. |
| `Parameters` | Values for the shader. |
| `ScreenFixed` | Stays on the screen (drops, frost): drawn after upscaling. |

- At most 8 passes (world plus camera). A shader defining `Compute(PassInput, ivec2)` is a
  compute pass, never composite.
- A `Lighting` stage pass is skipped when nothing is drawn: paint backgrounds in `Transparent`.
- In shader: `Colour(uv)`, `CameraPosition()`, `CameraRay(uv)`, `i.Depth`, `Depth(uv)` (metres).

## PostProcessShader

`Lighting.PostProcessShader` names a `ShaderScript` with a whole `#version 450` fragment
that samples `set = 2, binding = 0` at `location = 0` UV. It takes the place of the tone
map. See the `Materials` demo.

## RenderPipelineService

Studio plugins only: a game script gets "not a service this engine provides".
Frames are node graphs grouped in layers. Methods:

- Read: `GetProfiles`, `GetNodes`, `GetNodeKinds`, `GetLayers`, `GetNodePositions`,
  `GetInstances`, `WhatIsLost(fromFormat, toFormat)`.
- Edit (each one undo step, raises when refused, affects every world on that frame):
  `AddNode`, `MoveNode`, `SetNodeEnabled`, `SetNodeParameter`, `ConnectPorts`,
  `DisconnectPort`, `AddLayer`, `MoveLayer`, `RemoveLayer`, `SetLayerHidden`, `AddEffect`,
  `MoveEffect`, `PublishSubgraph`.

A `.pipeline` file is a set of frames and subgraphs (a subgraph has `input`/`output`
lines). Run a demo with `--render-pipeline <name or file>`; `--game` worlds own theirs.
`graph` orders nodes as declared; it never derives order from reads and writes.

Demo `RenderGraphStation` uses one subgraph twice with different parameters.

## Inner views

Recursion is a setting on the node that takes the pictures, `recursion.<source>.<part>`,
with source `mirror`, `portal`, `doorway` or `camera` and part `depth`, `budget` (pixels),
`scale` (at least 0.125) or `graph`. Deepest: mirror 3, portal 4, doorway 12. A camera has no
depth. Demo `RecursionHall`.

## Feature masks

`RenderFeatureEnableMask` and `RenderFeatureDisableMask` exist on `Lighting`, `Camera` and
parts. All on by default. Order: world, camera, part; later wins; in one object a refusal
beats a request.

| Bit | Feature |
|---|---|
| 1 | Shadows (world, camera) |
| 2 | AmbientOcclusion |
| 4 | Emission (also part) |
| 8 | Reflections (mirrors draw nothing) |
| 16 | Refraction |
| 512 | Displacement (also part) |
| 1024 | ComputeEffects (also part) |
| 2048 | PostProcessing: bloom, DOF, god rays, lenses, passes, `PostProcessShader` |

Bits 32, 64, 128, 256 are unused. Parts name a node for their own effect with
`ComputeEffectNode` and `PostProcessEffectNode` (demo `RenderFeaturesDemo`).
