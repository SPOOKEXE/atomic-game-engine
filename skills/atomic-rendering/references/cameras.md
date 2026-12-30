# Cameras, mirrors and screens

Guides: [VIEW_MODES.md](../../../docs/engine/VIEW_MODES.md),
[RENDER_CAMERAS.md](../../../docs/engine/RENDER_CAMERAS.md). Back to [SKILL.md](../SKILL.md).

## View modes

| Mode | `Camera.Projection` | Built-in frame |
|---|---|---|
| 3D | `Perspective` (`FieldOfView`, vertical degrees) | `DefaultPBR` |
| Orthographic, isometric | `Orthographic` (`OrthographicSize`, metres of picture height) | `DefaultOrthographic` |
| Pseudo 3D | `Oblique` (`ObliqueAngle`, `ObliqueDepth`, `ObliqueDistance`) | `DefaultPseudo3D` |
| 2D | `Orthographic` | `Default2D` (no shadows, AO, reflections, portals, weather) |

- Any projection draws in any frame. The frame belongs to the world, the lens to the camera.
- Zoom a parallel camera with `OrthographicSize`, not by moving it. Keep it far enough back:
  `NearPlaneZ` still cuts.
- LOD and `MaxDistance` treat a parallel camera as standing 0.71 x `OrthographicSize` away.
- Particle batches are never sorted among each other.
- `CameraSubject`, `CameraSubjectAutomatic`, `CameraType` drive the built-in follow camera.
  `ViewportSize` is read only.

## Render cameras

A `RenderCamera` draws the world into a texture. `camera.ContentId` goes on
`ImageLabel.Image`, `Decal.Texture` or `Material.EmissiveMap`.

| Property | Meaning |
|---|---|
| `AutoRender`, `FPS` | Default on at 30. `FPS = 0` draws each frame. Skipped while nothing it shows changes: a player who walks out of its sight, shadow included, does not wake it. A pass that reads `Time`, or adding and removing parts anywhere, does. |
| `Render()` | One picture, when `AutoRender` is off. A server call reaches every client. |
| `ImageWidth`, `ImageHeight` | 0 means window size, inside `MaxImageWidth`, `MaxImageHeight`. |
| `TransparentBackground` | No sky behind. |
| `WorldPasses` | false leaves out the `Lighting` passes. |

- A world draws at most 16 cameras and four pictures a frame. Each is a whole world render.
- It must be under `workspace` to draw. A camera that sees its own screen shows the last picture.
- `ScreenGui`, highlights and adornments are not in it. `SurfaceGui`, `BillboardGui` are.
- Frame settings on the `engine.geometry` composite: `camera-scale`, `camera-budget`
  (megapixels a frame), `camera-graph`.

## Mirrors (SurfaceCamera)

A `SurfaceCamera` parented to a pane makes it a mirror. The engine fits its view.

| Property | Meaning |
|---|---|
| `Face` | Which face mirrors. |
| `SurfaceSize` | Texture size in pixels, such as `Vector3.new(512, 542, 0)`. |
| `FPS` | Redraw cap, 60 by default, 0 uncapped. |
| `ImageTransparency` | How much of the pane shows through the picture. Separate from the part's `Transparency`. |
| `Effect` | `Enum.SurfaceEffect`: `None`, `NightVision`, `Thermal`, `Cctv`, `Swirl`. |
| `TagFilter` | Draw only instances with these tags. Empty draws all. |
| `DoubleSided` | Both faces. |

- A mirror picture is one frame old by design, and runs no `RenderPass`es.
- While the eye stands still, a mirror keeps its picture until something it shows changes: a part, its
  shadow, a particle, a beam or a sign. What moves out of its sight costs it nothing. A moving eye, a part
  that comes or goes, and one that makes the world wider draw every mirror again. Rain, a particle mesh that casts a shadow,
  and a sign with a `ViewportFrame` or particles draw every mirror each time, up to its `FPS`.
- Portals and wormholes are a different thing: see the `Portals-1-world` demo.
- Recursion depth is a frame setting: see [pipelines](pipelines.md#inner-views).
- Demos: `Mirrors-1-world` (four effects, a faceted mirror, and wormhole gates seen in mirrors), `Mirrors-4-worlds`,
  `StressMirrors` (a mirror ball).
