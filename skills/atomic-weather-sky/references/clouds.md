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
`Workspace.GlobalWind` takes its place: see [wind](weather.md#wind).

## Round a planet

In a world with a `TerrainPlanet` that has air, a `CloudCompute` without `Source` is the weather of the
whole planet: seen from space, flown through, and over the ground, always the same clouds in the same
places. It follows the planet's climate, and server time and the two seeds decide it, so all players
see one weather. Its thick, tall clouds drop rain, and snow where it is cold.

| Property | What differs |
|---|---|
| `Cover` | Wet belts get more, deserts less. Start at 0.36: more hides the land from space. |
| `Height`, `Thickness` | Times 5 km. Storms go to 12 km. |
| `CellSize` | Times 12 km. |
| `Shader` | `Storm` taller, `Stratus` lower, `Voxel` blocks that show from near. |
| `WindDirection`, `WindSpeed` | Turns the whole weather round the planet: X east, Y south, at longitude zero. |
| `Steps` | Four march steps for each. |
| `RainEnabled`, `RainStrength` | The switch and the strength of what falls: 0 to 4, usual 1 for 60 mm an hour at the most. |
| `ShadowDistanceMetres` | Reach of the sharpest shadows. Coarser ones cover the planet. |

`planet:GetWeatherAt(position)` gives `Cloud`, `LiquidMillimetresPerHour` and `SnowMillimetresPerHour`, the
same on the server and on every client, or nil while the map is on its way. It knows no roofs: ask
`workspace:GetRainExposure` too. The sound is yours: `PlanetRain.Hear` in the Planet demo.

Heights and widths shrink with the air of a small planet. More in
[SKY_FROM_SPACE.md](../../../docs/engine/SKY_FROM_SPACE.md#clouds-round-the-planet).
