# Lenses, glows and wetness

Back to [SKILL.md](../SKILL.md).

## Lenses

| Class | Use |
|---|---|
| `ShaderLens` | A sphere that warps the finished scene behind it: `Shader`, `Radius`, `InnerRadius`, `Falloff`, `Strength`, `Spin` (radians a second), `Priority`, `Enabled`. |
| `GravitationalLens` | A `ShaderLens` preset on `gravitational-lens`, with `HorizonRadius`, `WarpRadius`. |
| `LensShader` | Your own lens program: `Source` is a whole fragment shader; name the instance, then set `ShaderLens.Shader`. |

- Built-in names: `gravitational-lens` and `light-field`
  (`ContentService:GetBuiltInLensShaders`).
- A view resolves at most 16 lenses and glows together. Glows win, then high `Priority`.
- A lens adds no light. Put a `LightEmitter` for the glow; it is drawn after every lens so
  it is not bent. `LightEmitter.ShapeStyle` is `Volume` (bright at centre) or `Surface`.
- A lens program can not `#include`. It gets the picture, linear depth and all lenses: copy the head of
  `builtin_demos/BlackHoleSimulator/libraries/HoleLight`, which marches bent light through a disk of gas.
- Demo `BlackHoleSimulator`.

## Wetness

`SurfaceWetness` under a part. Methods `Splash(point, radius, amount?)`,
`Wipe(point, radius)`, `GetWetness(point)` with field `Film` 0 to 1, read a moment later.

| Property | Meaning |
|---|---|
| `Color`, `Gloss`, `AgedColor`, `AgedGloss`, `AgeTime` | Fluid; white and 1 is water; ageing for oil or mud. |
| `DryTime`, `SoakTime` | Seconds. |
| `Porosity` | 0 to 1 darkening; below 0 follows roughness. |
| `Resolution`, `Tiles` | State picture: 64 to 512 texels, up to 8 UDIM tiles. |
| `Absorb`, `Bead`, `Enabled` | Soak and bead behaviour. |

- One fluid per `SurfaceWetness`. A box shares one UV square across faces: use a
  `MeshPart` with `engine.Plane`. It does nothing on `Terrain`.
- `Workspace.SurfaceBounces` and rain settings live in the same module; rain from a
  `WeatherCompute` wets it too.

## Light through materials

`Material.Scattering`, `Sparkle`, `SparkleGrains`, `ScatterMap`; `CloudCompute.Scattering`
and `FogVolume.Scattering` light cloud and fog from inside. The full path tracer and impostors
draw materials without scattering. Guide: [LIGHT_SCATTERING.md](../../../docs/engine/LIGHT_SCATTERING.md).
