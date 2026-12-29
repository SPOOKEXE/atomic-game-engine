# Clouds

Back to [SKILL.md](../SKILL.md).

| Property | Meaning, default |
|---|---|
| `Cover`, `Density` | Share of sky 0.5, opacity of it 0.7. |
| `Color`, `Enabled` | |
| `WindDirection` (Vector2: x is world X, y is world Z), `WindSpeed` | Drift, 6 m/s. |
| `Shader` | `Enum.CloudComputeShader`: `Cumulus`, `Stratus`, `Storm`, `Voxel`. |
| `Height`, `Thickness`, `CellSize`, `Detail` | Shape of the shell volume. Not metres: 0.28, 0.12, 0.18, 0.55. |
| `Steps`, `Seed` | March steps 12, layout. |
| `Scattering` | 0 to 1: thin edges glow to the sun, thick middles darken. |
| `Source` | A `WeatherCompute` to draw. |
| `Effect`, `ContentShader` | A `Enum.SurfaceEffect` grade and a hook shader of your own. |

## Shadows

On the cloud: `ShadowsEnabled`, `ShadowStrength` (0.7), `ShadowDistanceMetres` (8192),
`ShadowResolution` (256), `ShadowCascades` (1), `ShadowUpdateSeconds` (0.2). Writing one
replaces the drawn weather's shadow settings. Unwritten, the weather's apply.

With no `WeatherCompute`, ground wind for plants and water ripples is half of the cloud wind.
