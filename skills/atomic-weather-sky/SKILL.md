---
name: atomic-weather-sky
description: Atomic engine sky and weather - atmosphere, skyboxes, clouds and shadows, WeatherCompute, tornadoes, sampling weather from scripts, stars, aurora, wind. Use when building a sky, a storm, rain or snow, or when something should move or get wet with the weather.
---

# Weather and sky

Sky instances go under `Lighting`. In each of skybox, atmosphere and cloud the first one in
tree order wins. Weather is one field computed from its controls and a replicated clock,
so server, client and shader read the same values. Units are metres and m/s.

## Capabilities

| You want | Use | Facts |
|---|---|---|
| A generated sky | `SkyboxCompute` | `Shader` = `Enum.SkyboxComputeShader`: `Gradient`, `Sunset`, `Night`, `Nebula`, `Voxel`. `ZenithColor`, `HorizonColor`, `GroundColor`, `SunSize`, `Seed`. |
| A sky from six pictures | `SkyboxTextures` | `Front`, `Back`, `Left`, `Right`, `Up`, `Down` content ids. |
| Air over distance | `Atmosphere` | `Density` 0 to 1 (0.395), `Offset` -1 to 1, `Haze` and `Glare` 0 to 10, `Color`, `Decay`. |
| Physical scattering | `AtmosphereProcedural` (an `AtmosphereComponent`) | `Shader` = `Earth`, `Thin`, `Mars`, `Alien`. `Rayleigh`, `Mie`, `PlanetRadius`, `AtmosphereHeight`, `Samples`, `ProceduralEnabled`. |
| The sky of a planet, its dusk and its look from space | A `TerrainPlanet` with `HasAir`; without it a black sky by day | [SKY_FROM_SPACE.md](../../docs/engine/SKY_FROM_SPACE.md) |
| Plain fog | `FogEffect` | See `atomic-rendering`. |
| A cloud layer | `CloudCompute` | [clouds](references/clouds.md). |
| Weather all round a planet: belts, fronts, storms, their rain and snow | The same `CloudCompute`, in a world with a `TerrainPlanet` with `HasAir` | [clouds](references/clouds.md#round-a-planet). |
| Cloud shadows on the ground | `CloudCompute.Shadow*` | [clouds](references/clouds.md). |
| Real weather: rain, storms, fronts | `WeatherCompute` | [weather](references/weather.md). |
| A tornado | `WeatherVortex` under a `WeatherCompute` | [tornado](references/tornado.md). |
| Rain, snow and cloud over a place on a planet | `planet:GetWeatherAt(position)` | Works on the server. [clouds](references/clouds.md#round-a-planet). |
| Weather at a point | `WeatherCompute:Sample`, `WeatherVortex:SampleVortex` | Return `WeatherSample` and `WeatherVortexSample`, or nil. |
| Stars | `StarsEffect` | `Density` 0 to 1 (0.35), `Size` in screen pixels, `Brightness`, `Color`, `ColorVariation`, `Twinkle`, `HorizonFade`, `Seed`. |
| Aurora | `AuroraEffect` | `Brightness` 0 to 20, `Cover` 0 to 1, `Speed` 0 to 100, `Color`, `CrownColor`, `Seed`. |
| Rain that wets parts | `SurfaceWetness` under the part | See `atomic-rendering`. |
| Is this spot under a roof | `workspace:GetRainExposure(position)`, `RainExposureExtent` | |
| Things that go with the wind | [wind](references/weather.md#wind) | Plants, water, clouds do. Cloth and particles need telling. |

## Rules that catch mistakes

- The sky is presentation only. Nothing in it moves a body: a script applies wind to
  characters and parts itself.
- Stars and aurora give no light and do not show in reflections. Set
  `Lighting.OutdoorAmbient` for the glow. The first of each wins even when disabled.
- A `CloudCompute` with `Source` set draws that weather, and the weather stops drawing
  itself. Height, thickness and wind of the cloud are then relative to the default cloud.
- `Sample` is for `WeatherCompute` and `SampleVortex` for `WeatherVortex`. Both give nil when
  disabled; a vortex also outside a `WeatherCompute`.
- `CloudShadows` as an instance is retired. Use the `Shadow*` properties on the cloud.
- A `PathTraced` frame draws no cloud shadows.
- In a world with a `TerrainPlanet` the planet's air is the sky: `SkyboxCompute` counts only as
  `Nebula`, behind the air. A `CloudCompute` without `Source` is weather round the whole planet; a
  `WeatherCompute` stays one flat box and keeps the world's origin still. Keep `Lighting.Ambient` near
  black, or the night side glows.

## Demo code, not engine API

`builtin_demos/shared/libraries/StormKit` is the Luau library behind the `Weather` and
`Tornado` demos. It is a pattern to copy, not something the engine provides.

| Module | Holds |
|---|---|
| `Air` | Weathers as rows of numbers, blended into `WeatherCompute`, sky, haze, rain, hail, gusts. |
| `Twister` | One tornado: `WeatherVortex` plus funnel `FogVolume`, dust, rubbish, life cycle. |
| `Stage` | Server side: country, town, air, up to three tornadoes. |
| `Blown`, `Wreck` | Wind pushes people, and tears parts off the town. |
| `Country`, `Grove`, `Town`, `Skin` | Terrain, plants, buildings, a wet and snowy surface shader. |
| `StormView` | Client panel, sounds and lightning bolts. |

## Examples

- [Sky.luau](examples/Sky.luau): generated sky, air, a cumulus layer with shadows.
- [Night.luau](examples/Night.luau): stars and aurora over a night sky.
- [Storm.luau](examples/Storm.luau): a rain layer and what it says at two heights.
- [Twister.luau](examples/Twister.luau): a tornado, its wind at two places, its funnel.

## Read next

- [LIGHT_SCATTERING.md](../../docs/engine/LIGHT_SCATTERING.md) (cloud glow, aurora),
  [WATER.md](../../docs/engine/WATER.md), [FOLIAGE.md](../../docs/engine/FOLIAGE.md).
- Demos: `Weather` (every weather and four stories), `Tornado` (EF0 to a monster),
  `LightScattering` (aurora, snow).
- Source: `mono.engine/scene/include/engine/scene/environment/` (`Atmosphere.hpp`,
  `WeatherCompute.hpp`, `WeatherVortex.hpp`, `LightingEffects.hpp`).
- [WEATHER.md](../../docs/engine/WEATHER.md): the fields, who reads them, and how whole weathers are put together.
