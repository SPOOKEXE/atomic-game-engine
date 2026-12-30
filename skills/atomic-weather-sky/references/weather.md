# WeatherCompute

A `CloudCompute` that also computes temperature, vapour, pressure, wind and precipitation.
Put it under `Lighting`. Back to [SKILL.md](../SKILL.md).

## Modes and domain

| Property | Values |
|---|---|
| `Mode` | `Enum.WeatherMode.Procedural` (default): any tick is computed directly. `Stateful`: a solver evolves and is restored from checkpoints; physics and seed edits start a new epoch, wind edits keep the cells. |
| `Domain` | `Enum.WeatherDomain.Bounded`, or `Horizon`: a procedural layer draws to `HorizonDistanceMetres` round the viewer. Stateful is always drawn bounded. |
| `BoundaryX`, `BoundaryZ` | `Enum.WeatherBoundary`: `Periodic` (default), `Closed`, `Open`. |
| `TopBoundary` | `Enum.WeatherTopBoundary`: `Closed`, `Escape`. |
| Geometry | `CellSizeMetres` 64, `BaseHeightMetres` 1000, `ThicknessMetres` 1600, `ExtentMetres` 16384 x 4096 x 16384. |
| Time | `TickRate` 20, `TimeScale`, `Paused`, `MaintenanceSeconds`. |
| Identity | `Seed`, `LayerName` (128 bytes), `TerrainRevision`; `AlgorithmVersion`, `DefinitionRevision` read only. |
| Quality | `MaximumResidentBricks` 512, `MaximumLod` 4, `LodError`. |

## Controls that make a weather

| Group | Properties |
|---|---|
| Cloud amount | `Coverage`, `CondensateScale`, `VapourMixingRatio`, `VapourScale`, `FeatureCells`, `FrontContrast`, `GrowthRate`. |
| Air | `BaseTemperatureCelsius`, `BasePressureHectopascals`, `TemperatureLapseCelsiusPerKilometre`, `TemperatureVariationCelsius`, `PressureVariationHectopascals`. |
| Wind | `WindMetresPerSecond`, `TurbulenceMetresPerSecond`, `ShearMetresPerSecond`, `LiftMetresPerSecond`. |
| Fall | `PrecipitationRate` (mm/h, to 1000), `IceFraction` (snow), `HailIntensity`, `RainEvaporation`, `RainFallSpeedMetresPerSecond`. |
| Storm | `StormIntensity`, `LightningRate` (strikes a second, to 10). |
| Convective cells | `CellStrength` (0 none), `CellSpacingMetres`, `CellLifetimeSeconds`, `CellUpdraftMetresPerSecond`, `ColdPoolCelsius`, `ColdPoolDepthMetres`. |
| Front | `FrontDropCelsius` (0 none, negative warm), `FrontHeadingDegrees` (0 is +X, 90 is +Z), `FrontOffsetMetres`, `FrontSpeedMetresPerSecond`, `FrontWidthMetres`. |
| Sounding | `SoundingLevels` 0 to 4, then `Level1` to `Level4` each with `AltitudeMetres`, `TemperatureCelsius`, `VapourMixingRatio`, `WindMetresPerSecond`. Replaces lapse rate and uniform wind. |
| Ground vapour | `GroundVapourFluxKilogramsPerSquareMetreSecond`. |
| Feeds other effects (0 off) | `AtmosphereDensityStrength`, `AtmosphereHazeStrength`, `AtmosphereGlareSuppression`, `FogStrength`; `AmbientDimming` (1) dims ambient under cloud. |

`WeatherEnabled` false keeps the definition but contributes nothing.

## Sample

`weather:Sample(position, groundHeight?)` gives `WindMetresPerSecond`, `TemperatureCelsius`,
`PressureHectopascals`, `CondensateKilogramsPerCubicMetre`, `VapourKilogramsPerKilogram`,
`LiquidMillimetresPerHour`, `SnowMillimetresPerHour`, `HailMillimetresPerHour`,
`HailDiameterMetres`, `IceFraction`, `FogExtinctionPerMetre`, `ChargeSeparation`,
`HailGrowth`, `Debris`, `DamagePotential`, `SpawnSeed`, and `Tick`, `Epoch` as strings.

Lightning: the fields give rates and charge. `StormView` draws the bolts in the demo; that
is script code.

## What draws from a weather

`GpuParticleField.Source` (rain, snow, hail drops, with `SourceScale`), `PhysicalParticleField.Source`
with `SourceChannel` (`Enum.ParticleChannel`), `WindResponse` (hail that bounces),
`FogVolume.Source` with `SourceChannel`.

## Wind

| Thing | How |
|---|---|
| Plants (`FoliageSpecies.WindStrength`, `WindFlutter`; `VegetationLayer.Wind`) | Automatic: the weather's wind at the camera. A shader reads `v.Wind`. |
| Calmer or harder for plants and water ripples | `Workspace.WindScale`, 0 to 10, default 1; 0 is still. |
| A wind of your own for plants and water ripples | `Workspace.GlobalWind`, Vector3 in m/s; zero leaves the weather's. Not for waves, cloth, particles or clouds. |
| `WaterBody` waves | The weather's wind times `WindInfluence`, else its own `WindSpeed`. |
| `ClothGroup`, `MeshCloth`, `ClothStrand` | Set their `Wind` (and `WindDrag`) from a script. |
| Parts and characters | A script samples the wind and pushes. |
