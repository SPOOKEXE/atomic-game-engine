# What is new

This page lists the v0.28 features that [ROADMAP.md](../../ROADMAP.md) marks finished, with the
names they added to the script API.

Work that the roadmap does not mark finished is not on this page. For every new class, enum and
member of each release, with the items of each enum, see "Changes by release" in the Reference tab
of the site. The build makes that page from the release tags.

## Input and testing

| Feature | New names | Guide |
|---|---|---|
| Input actions, rebinding, touch layouts, pens, rumble | `InputActionService`, `InputActionMap` | [INPUT_ACTIONS.md](../engine/INPUT_ACTIONS.md) |
| Virtual devices | `VirtualDeviceService`, `VirtualDevice` | [VIRTUAL_DEVICES.md](../engine/VIRTUAL_DEVICES.md) |
| A client script that plays the game, F11 stops it | `AutomationService` | [AUTOMATION.md](../engine/AUTOMATION.md) |
| Breakpoint history, profiles and flame graphs | `BreakpointService` (existing) | [BREAKPOINTS.md](../engine/BREAKPOINTS.md) |
| One benchmark tool | `just bench` | [PROFILING.md](../PROFILING.md) |
| CPU and GPU memory graphs, and frame graphs by system or in full | (no new names) | [PROFILING.md](../PROFILING.md#memory-graphs) |
| The profilers, worlds and memory of a running program in a browser | `--dashboard`, `--dashboard-port` | [PROFILING.md](../PROFILING.md#the-dashboard-in-a-browser) |
| Update profiler: what runs again in every frame although nothing changed | `just updates`, `just updates-audit` | [PROFILING.md](../PROFILING.md#what-is-updated-in-a-frame) |
| Audit of what scripts reach outside | `HttpService` (existing), `WebSocketService`, `WebSocket`, `WebSocketServer` | [HTTP](../engine/SCRIPT_HTTP.md), [WebSockets](../engine/SCRIPT_WEBSOCKETS.md) |

## Vegetation, scatter and surfaces

| Feature | New names | Guide |
|---|---|---|
| Painted surface masks | `MaskService`, `BasePart.SurfaceMaskNames`, `BasePart.MaskCellSize` | [SURFACE_MASKS.md](../engine/SURFACE_MASKS.md) |
| Plants from recipes | `VegetationService`, `VegetationLayer`, `VegetationSpecies` | [VEGETATION.md](../engine/VEGETATION.md) |
| Foliage fields | `FoliageField`, `FoliageSpecies` | [FOLIAGE.md](../engine/FOLIAGE.md) |
| Feet, `Trample` and the wind bend grass and trees on every side of a planet | `VegetationService:Trample` | [FOLIAGE.md](../engine/FOLIAGE.md#trails) |
| Fur, shells and biome stacks | `Fur`, `ScatterService` | [SHELLS.md](../engine/SHELLS.md), [SCATTER.md](../engine/SCATTER.md) |

## Terrain, water and weather

| Feature | New names | Guide |
|---|---|---|
| Smooth terrain | `TerrainLayer`, `Terrain.Smooth`, `Terrain:FillBall`, `Terrain:DigBall`, `Terrain:FlattenBall` | [SMOOTH_TERRAIN.md](../engine/SMOOTH_TERRAIN.md) |
| Gravity per thing, walks on walls and ceilings, up on round worlds | `GravityController`, `Workspace:GetUpAt`, `Workspace:GetGravityAt`, `BasePart:GetGravity`, `BasePart:GetGravityUp`, `TerrainPlanet:PointAt` | [GRAVITY.md](../engine/GRAVITY.md) |
| Rain and snow under the clouds of a planet | `CloudCompute.RainEnabled`, `CloudCompute.RainStrength`, `TerrainPlanet:GetWeatherAt` | [SKY_FROM_SPACE.md](../engine/SKY_FROM_SPACE.md#rain-and-snow) |
| The sky of a planet, from the ground to space | `TerrainPlanet.HasAir`, `Atmosphere` and `AtmosphereProcedural` (existing) | [SKY_FROM_SPACE.md](../engine/SKY_FROM_SPACE.md) |
| Water and fluid | `WaterBody`, `WaterSource`, `WaterPoint`, `Buoyancy`, `Workspace:GetWaterAt`, `AddWater` | [WATER.md](../engine/WATER.md) |
| Characters swim, dive and climb out, on flat and round worlds | `Humanoid.SwimSpeed`, `Humanoid.CanSwim`, the state `Swimming` | [WATER.md](../engine/WATER.md#swimming) |
| Rivers of a planet run into the sea without a line, and brown ones leave a plume | (no new names) | [WATER.md](../engine/WATER.md#round-a-planet) |
| A box of water, and water painted into the ground | `WaterVolume`, `Terrain:FillWaterBall`, `Terrain:FillWaterBlock` | [WATER.md](../engine/WATER.md) |
| Waves throw light on the bed | `WaterBody.Caustics` | [WATER.md](../engine/WATER.md) |
| Cloud light and shadows | `CloudCompute.Scattering`, `CloudCompute.ShadowsEnabled` | [LIGHT_SCATTERING.md](../engine/LIGHT_SCATTERING.md) |
| Aurora | `AuroraEffect` | [LIGHT_SCATTERING.md](../engine/LIGHT_SCATTERING.md) |
| Tornado and weather upgrade | `WeatherVortex.SuctionVortices`, `FunnelFlare`, `LeanMetres` | [weather skill](../../skills/atomic-weather-sky/SKILL.md) |
| `Volume` is now `FogVolume` | `FogVolume` | [FOG.md](../engine/FOG.md) |

## Materials, effects and particles

| Feature | New names | Guide |
|---|---|---|
| Sparkle and scattering in materials | `Material.Sparkle`, `Material.Scattering`, `Material.ScatterMap` | [LIGHT_SCATTERING.md](../engine/LIGHT_SCATTERING.md) |
| Wet surfaces that age | `SurfaceWetness.AgeTime`, `AgedColor`, `AgedGloss` | [LIGHT_SCATTERING.md](../engine/LIGHT_SCATTERING.md) |
| Material graphs and instances | `MaterialGraph.BakedShader` | [MATERIAL_GRAPHS.md](../engine/MATERIAL_GRAPHS.md) |
| Projected decals | `ProjectedDecal` | [PROJECTED_DECALS.md](../engine/PROJECTED_DECALS.md) |
| Effects made of parts, mesh particles | `VisualEffect`, `EffectEvent`, `ParticleEmitter.Mesh`, `ParticleEmitter.TrailOf` | [EFFECTS.md](../engine/EFFECTS.md) |
| Interface particles | `ParticleEmitter2D` | [INTERFACE_PARTICLES.md](../engine/INTERFACE_PARTICLES.md) |
| Particle field collisions | `PhysicalParticleField.OnParticleCollision` | [EFFECTS.md](../engine/EFFECTS.md) |
| Moving image graphs draw many nodes in one shader | (no new names) | [compute skill](../../skills/atomic-compute-procedural/SKILL.md) |
| Image Composer work, mesh projection, texture LOD | (no new class) | [MESH_PROJECTION.md](../engine/MESH_PROJECTION.md), [TEXTURE_LOD.md](../engine/TEXTURE_LOD.md) |

## Rendering and large worlds

| Feature | New names | Guide |
|---|---|---|
| Light off other surfaces, traced in the picture or baked in Studio | `Lighting.BouncedLight`, `LightProbeVolume` | [BOUNCED_LIGHT.md](../engine/BOUNCED_LIGHT.md) |
| Metal and gloss that show the room they are in, baked in Studio, and balls that show what every probe holds | `ReflectionProbe` | [BOUNCED_LIGHT.md](../engine/BOUNCED_LIGHT.md#what-shines-baked-too) |
| Hybrid and path traced light | `Lighting.RaytraceEnabled`, `RaytraceMode`, `RaytraceProfile` | [rendering skill](../../skills/atomic-rendering/SKILL.md), [BOUNCED_LIGHT.md](../engine/BOUNCED_LIGHT.md) |
| The frame for players and machines without traced rays (v0.29) | `Lighting.RenderingFallback` | [RENDERING_PRESETS.md](../engine/RENDERING_PRESETS.md) |
| Render graph layers and view modes | `RenderPass.ScreenFixed`, `Camera.Projection`, `Camera.OrthographicSize` | [VIEW_MODES.md](../engine/VIEW_MODES.md) |
| Camera views that hide or show tags | `Camera.HideTags`, `Camera.ShowTags` | [RENDER_CAMERAS.md](../engine/RENDER_CAMERAS.md) |
| Octahedral impostors | `AutoLodImpostorDistance` on `BasePart`, `Model`, `Folder` | [IMPOSTORS.md](../engine/IMPOSTORS.md) |
| Distant cells | `StreamingCell.FarPlaceholder`, `WorldStreamingService.FarPlaceholderRange` | [HLOD.md](../engine/HLOD.md) |
| Reversed depth, faster shader builds | (no new names) | [guide](../engine/RENDERING_PRESETS.md#depth-in-a-frame-of-your-own) |

`RaytraceOptions` is in the class list but is deprecated. Set the `Lighting` properties.

## Characters

| Feature | New names | Guide |
|---|---|---|
| Motion matching | `MotionMatcher`, `MotionDatabase`, `LoadMotionMatcher` | [MOTION.md](../engine/MOTION.md) |
| Planted feet, retargeting | `FootLockController`, `RetargetProfile`, `RetargetClip` | [MOTION.md](../engine/MOTION.md) |
| Faces and speech | `FaceController`, `SetMorphTarget`, `SayLine` | [MOTION.md](../engine/MOTION.md) |
| Track options | `AnimationTrack.InPlace`, `AnimationTrack.Inertial` | [character skill](../../skills/atomic-characters-animation/SKILL.md) |

## Network, worlds and shipping

| Feature | New names | Guide |
|---|---|---|
| Bad network simulation and multiplayer work | `--net-profile` | [NETWORK_SIMULATION.md](../engine/NETWORK_SIMULATION.md) |
| One world over several processes | `--split-world` | [SPLIT_WORLDS.md](../engine/SPLIT_WORLDS.md) |
| Play redraws only what changed | (no new names) | [Studio skill](../../skills/atomic-studio-plugins/SKILL.md) |
| One folder for each built-in demo | (no new names) | [DEMO_ASSETS.md](../engine/DEMO_ASSETS.md) |
| Asset pipelines | (no new names) | [ASSET_PIPELINE.md](../engine/ASSET_PIPELINE.md) |
| Installer, runtime package, game folders | `mono.installer` | [RELEASING.md](../RELEASING.md) |
| LAN server list, server and CDN start text | `client --browse`, `server --advertise` | [multiplayer skill](../../skills/atomic-multiplayer/SKILL.md) |
