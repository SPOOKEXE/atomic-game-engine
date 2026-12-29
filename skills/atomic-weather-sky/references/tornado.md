# Tornadoes

A `WeatherVortex` is a child of a `WeatherCompute` and changes its wind, pressure and
condensate. It is a formula of its controls, position and clock: nothing is sent each tick.
A layer publishes at most 4. Back to [SKILL.md](../SKILL.md).

| Property | Meaning, default |
|---|---|
| `Energy` | 0 to 1 (0.72): scales speeds and pressure drop. |
| `CoreRadiusMetres`, `InfluenceRadiusMetres`, `TopHeightMetres` | 34, 260, 360. |
| `OriginMetres`, `TranslationMetresPerSecond`, `OriginSeconds` | Where the foot is and how it moves. |
| `TangentialMetresPerSecond` | 92, with `InflowMetresPerSecond`, `UpdraftMetresPerSecond`, `DowndraftMetresPerSecond`, `OutflowMetresPerSecond`, `TurbulenceMetresPerSecond`. |
| `UpperWindMetresPerSecond`, `LeanMetres`, `SwayMetres` | Lean and snaking. |
| `PressureDropHectopascals` | 72. |
| `Humidity`, `CloudBaseMetres`, `FunnelFlare` | How much condenses; above a base the funnel only reaches down as far as pressure takes it. |
| `DebrisDensity`, `DebrisHeightMetres`, `GroundFriction` | Dust and drag near ground. |
| `SuctionVortices` (to 6), `SuctionStrength` | Small whirls round the foot. |
| `LifecycleSeconds` | 0 steady; else grows, ropes out and repeats. |
| `CounterClockwise`, `Enabled`, `Tightness` | |

`SampleVortex(position)` gives `WindMetresPerSecond` (with travel and lean),
`CentreMetres`, `Energy`, `ElapsedSeconds`, `PressureDeficitHectopascals`, `Condensation`,
`Debris`, `DamagePotential`, `Influence`. Blend with the layer:
`wind * (1 - Influence) + sample.WindMetresPerSecond`.

## Seeing it

A vortex draws nothing by itself. Give it a `FogVolume` with `Source = vortex` and
`SourceChannel = Condensate` for the funnel, or `Debris` for dust. The volume follows the
moving foot; its position is an offset from it.
