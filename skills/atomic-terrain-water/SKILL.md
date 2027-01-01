---
name: atomic-terrain-water
description: Terrain and water in the Atomic engine - smooth terrain, digging, planets, seas, rivers, shores, floods, buoyancy and water queries. Use when building ground or water, floating things, or debugging either.
---

# Terrain and water

`Workspace.Terrain` is ground made from a recipe. `WaterBody` instances are water that
parts float on. The server owns water levels, pushing and floods; clients draw them.

## Capabilities

### Terrain

| You want | Use | Facts |
|---|---|---|
| Ground from a recipe | `Terrain.Generator`, `Seed`, `VerticalExtent`, `Enabled` | `Generator` is `"Flat"`, `"Hills"`, `"Ridges"`, `"Island"` (120 km) or `"Isles"`. Without `Enabled` and a generator the field is empty. |
| Ground you can dig | `Terrain.Smooth = true`, `VoxelSize` (m, default 1) | A signed distance field: caves and arches. Off is the old chunk grid (`ChunkExtent`, `ChunkResolution`). |
| Draw distance | `Horizon` (m, 4096, up to 500000), `Detail` (3) | `ViewDistance` sets how far round viewers collide. |
| Build | `FillBall`, `FillBlock`, `FillHeights(corner, spacing, columns, heights, layer?, blend?)` | `heights` is a float32 buffer in metres over `corner`, X first then Z rows. It only adds. |
| Dig and shape | `DigBall`, `DigBlock`, `SmoothBall`, `FlattenBall`, `PaintBall`, `Clear` | `blend` is the metres of rounding. `Clear` returns to the recipe and drains painted water. On a planet a hole over some 40 voxels across opens 3 to 16 ticks later, all at once; your script reads it right away. |
| Paint water | `FillWaterBall`, `FillWaterBlock`, `DrainBall`, `DrainBlock` | Stays where it is put, also in the air. Needs `Smooth`. The first brings a `WaterBody` of shape `Terrain` for its looks. |
| Ask the ground | `GetDistance(p)` (negative inside), `FindGround(origin, direction)`, both nil beside a planet whose `Map` is not here yet | `FindGround` reads the field, so it works where no player is and a raycast finds nothing. |
| Keep the edits yourself | `GetEditedRegions()`, `ReadRegion(key)`, `WriteRegion(key, buffer)`, `RegionChanged(key)` | Server only. Each region is a buffer for a data store. Damaged bytes raise and change nothing. An empty buffer clears. `ReadRegion` gives nil where nothing is edited. |
| Cover by slope and height | `TerrainLayer` under the Terrain, `Index` 0 to 15, `MaterialId` or `Color` | `Minimum`/`MaximumSlope` (degrees), `Minimum`/`MaximumHeight` (m), `SlopeBlend`, `HeightBlend`, `TileSize`, `Grows`. |
| Cover by climate, on a planet | layer `Minimum`/`MaximumTemperature` (degrees C), `Minimum`/`MaximumMoisture`, `Minimum`/`MaximumRock` (0 to 1), `TemperatureBlend`, `MoistureBlend` | Flat ground ignores them. A planet without layers is covered by its climate. `Color` is linear light: raise screen colours to the power 2.2. |
| Patches, ground under trees | layer `Cover` (share, 0 to 1), `PatchSize` (m), `UnderTrees` (0 to 1) | Several turfs, scree on slopes and leaf mould in a wood make a hill that is no lawn. `UnderTrees` wants plants with a `CrownShade`. |
| Far looks | layer `From`, `CrownSize`, `TurfHeight`, `TurfFrom`, `TurfSize`, `TurfColor` | A distant forest canopy, and grass past the last real plant. |
| Islands of 0.3 to 12 km | `Generator = "Isles"`, a `TerrainIsland` under the Terrain for each | `Position`, `Seed`, `Radius` (1200), `Height` (260), and `Mountains`, `Ruggedness`, `Coast`, `Cliffs`, `Lowland`, `Terraces` from 0 to 1, `Beach` (m). Needs `Smooth`. Changed ones regrow while the old ground stays. |
| Roads and paths | `TerrainRoad` under the Terrain, `SetPoints({Vector3})` | `Width`, `Blend`, `Grade` (most it climbs), `Wear` (0 paved, 1 wheel tracks), `Layer`. `GetPath()` gives its middle with heights, `GetBridges()` where it stops for water. Costs no edited bricks. |
| Ground for a building | `TerrainPad` under the Terrain | `Position`, `FollowsGround`, `Size`, `Turn`, `Rounding`, `Blend`, `Wear`, `Layer`. Plants keep off pads and roads. |
| A round world | `TerrainPlanet` under the Terrain, with `Smooth` | `Position`, `Radius`, `Relief`, `Seed`, `Map`. See Planets. |
| Many heights at once | `ReadHeights(corner, spacing, columns, rows)`, `ReadWater(same)` | A float32 buffer, X first then Z rows, at most 2097152 places. The recipe's ground without edits; metres from the nearest river or pond, at most 6. |
| Rivers and ponds | `RiverCatchment` (km² per stream, 0 off), layer `NearWater` (m, up to 5) | `Island` and `Isles` only; 0.08 suits an island of 2 km. Beds are dry until a `Terrain` water body fills them. |

Edits are saved and sent as `TerrainRegion` instances (32 voxels a side), made by the
engine. On a planet, those nobody is near lie packed in `TerrainPack` instances: saved with
the place, never sent, so go over edits with `GetEditedRegions`, not over instances. A
character moved there is held until they are back, under a second. A
`TerrainChunk` is a local generated part, never saved or replicated. Do not build or keep
any of the three.

Collision: chunks collide round each viewer and character (at most 512 squares of 32
voxels). Big brushes turn solid over several ticks and old ground holds until then. Ground
closing over a character lifts it; a loose part is not lifted.

### Water bodies

| You want | Use | Facts |
|---|---|---|
| Sea | `Shape = Enum.WaterShape.Ocean` | Everywhere at `Position.Y`; `Size.Y` is depth. |
| Lake or pool | `Rectangle`, `Ellipse` | `Size.X` by `Size.Z`, turned about Y. |
| Cube of water, tank, water in the air | `WaterVolume` (a `WaterBody` with `Shape` `Box`) | `Position` is its middle, `Size` all three ways. Sides and bottom show; parts and cameras go in through any side. |
| River | `River` with `WaterPoint` children in order | Each has `Width`, `Depth`, `Speed`. Up to 128 points. A waterfall is two close points with a drop. |
| Fill terrain river beds | `Terrain` | One body fills all beds and ponds, and says how painted water looks. Ignores `Position`, `Size`, `Level`; `AddWater` is false. |
| Flood that runs over the ground | `Simulated`, `Filled`, `CellSize`, `OpenEdges`, `Headroom`, `BedRoughness`, `Calming`, `Soak`, `RainScale` | At most 8 per world, 256 cells a side. Moving size, cell size or place restarts it. |
| Spring or drain | `WaterSource` in the body: `Rate` (m³/s, negative drains), `Radius`, `Enabled` | Up to 16 feed one simulated body. |
| Level that rises and falls | `DynamicLevel`, `Inflow`, `Evaporation`, `Catchment` (m²), `LowestLevel`, `OverflowLevel` | `Level` moves with rain and sources. |
| Current | `Flow` (Vector3), river point `Speed` | Parts are carried; foam in fast, steep water. |

`WaterTile` instances are engine rows that send a flood's depth or a shore's ground to
clients. Scripts cannot create them.

### Waves and shores

- `WaveModel`: `Calm`, `Swell` (`WaveHeight`, `WaveLength`, `WaveDirection`, `WaveSpread`
  degrees) or `WindSea` (wind of `WeatherCompute` times `WindInfluence` over `Fetch` km;
  `WindSpeed` without weather). Also `WaveCount` (12, max 16), `WaveSeed`, `WaveSteepness`.
  Waves follow the server clock, so late joiners see the same sea.
- `ShoreFade` (m) calms waves toward the edge of a rectangle or ellipse.
- `ShoreWaves` on an `Ocean`: the sea finds the ground, turns, breaks into breakers, runs up
  beaches, washes rocks, leaves foam and wet sand (`ShoreDryTime`, `ShoreShine`). `Size.X/Z`
  is the box searched. `ShoreFollowsViewer` moves the box with the camera for long coasts.
  Two shore oceans per world. Box cells are at most 512 a side.
- Switch `CanQuery` off on bridge and pier parts, or they count as land.
- Wind ripples (`Ripples` scales them) are drawn only, never felt. No wind gives a mirror.

### Floating

- Every unanchored part floats or sinks by density and shape; a welded assembly is one body.
  Body `Density`: 1000 fresh, 1025 sea. `LinearDrag`, `AngularDrag`, `FormDrag` tune it.
- A part's `Density` only counts with `CustomPhysicalProperties = true`. Without it the part
  in these examples weighs 1 kg and rides on top.
- `Buoyancy` child: `VolumeScale`, `DragScale`, `Enabled = false` lets water through.
- Characters swim where the water is over the chest: look to steer, jump rises, `Humanoid.SwimSpeed`
  (0 is half of `WalkSpeed`), state `Swimming`. `Humanoid.CanSwim = false` walks on the bed.

### Ask the water

| Call | Gives |
|---|---|
| `workspace:GetWaterAt(p)` | `WaterSample?`: `Body`, `Height`, `RestHeight`, `Depth`, `Normal`, `Velocity`, `Rapids`. Nil on dry land. |
| `body:GetSurfaceAt(p)`, `body:GetVolume()` | The same for one body; m³ (0 for an ocean). |
| `body:AddWater(m3, p?, radius?)` | Server only; negative takes out; false if no room. |
| `part:GetWaterContact()` | `Body`, `Submerged` 0 to 1, `SurfaceHeight`, `Impact`. Nil when dry. |

### Looks

`Color`, `Turbidity`, `Absorption` (loss per metre per channel), `Foam`, `FoamColor`,
`ShoreFoamDepth`, `WetShore`, `Refraction`, `Roughness`, `Spray` (falls and rocks),
`Caustics` (0 to 2), `CausticsLines`, `CausticsMap`, `CausticsSize`, `CausticsSpeed`.

## Planets

A `TerrainPlanet` under a `Smooth` Terrain is round ground: drawn from space down to one's
feet, solid round each viewer, and dug and built on with the same brushes on every side.

- `Position` is its middle, `Radius` its zero height (250 m to 10,000 km), `Relief` the highest
  land without a `Map`. At most 8 of them count, and a world with one has no flat ground: no
  `Generator`, islands, roads, pads or rivers.
- `Craters` from 0 to 1 makes a body without a `Map` a moon, or a lump of an asteroid under 20 km. Turn
  `HasAir` and `HasSea` off, and it is grey dust with dark lava plains and pale rays.
- `Vector3.yAxis` is not up there. Ask `workspace:GetUpAt(p)`. `planet:PointAt(latitude,
  longitude, altitude)` gives a place, and `FindGround` from it down along the up finds the land.
- `Map` names a baked map with plates, rivers, lakes and climate. Bake it in Studio (Bake planet
  on the selected planet), or with
  `just planet-bake --side 2048 --radius 1000000 --seed 7 --output x.planet`, then ship it in a
  demo's `assets/planet` or publish it. Give the planet the `Radius` it was baked
  with: the heights of a map are metres and do not grow with another radius.
- `HasSea` gives a sea at `SeaLevel`, and a `Map` its lakes and rivers, with no `WaterBody`. A
  `WaterBody` of shape `Ocean` (sea) or `Terrain` (lakes and rivers) under the planet sets look and
  waves; `Position` and `Size` do nothing. Rivers run down to a lake or the sea, carry what floats
  and cannot be moved: only a new `Map` changes them. Their water gets browner than the look you set the wider,
  slower and warmer they are. A brown river leaves a plume in the sea, a clear one does not, and
  a swimmer feels no step from river to sea. No breakers.
- `planet:GetClimateAt(p)` gives warmth, moisture and rock, and `planet:GetBiomeAt(p)` the biomes
  by name with their shares, which add up to one. `planet:GetWeatherAt(p)` gives rain and snow. All are nil while the `Map` is on its way.
- Before a camera or player is set down far off, look there with a small `RenderCamera`
  and wait for its `GroundFineWithin` to reach 200. `GroundReady` says all of the ground is there, and
  comes later ([RENDER_CAMERAS.md](../../docs/engine/RENDER_CAMERAS.md)). `PlanetTravel` of the demo does it.
- `ReadHeights` gives zeros on a planet. A layer's heights and slopes count from the planet.
- The origin follows the players. Keep places as `WorldStreamingService:ToAbsolute` tables, or
  add the shift of `OriginMoved`.
- A camera in space needs a `FarPlaneZ` past the planet.
- Only edits are saved. A client is sent those near it: a hole from 1.5 km, a crater of 1 km from 50 km or
  more. A server keeps 49152 bricks near players in memory and packs the rest, up to 4194304.

[GRAVITY.md](../../docs/engine/GRAVITY.md) tells how things fall and walk there. The `Planet` demo
flies from space to the ground on F: take its `PlanetFlight` for a camera over a ball.

## Rules that catch mistakes

- Terrain changes need `Smooth` and run on the server or in a lone world; a client cannot
  dig. They return false when refused: smooth off, or a shape over 256 voxels wide
  (1024 for `FillHeights`).
- A 1000 by 1000 `FillHeights` takes about a second and 12 MB. Call it at load, not in play.
- Water moves only in a running world. In an edited place it is drawn still and pushes nothing.
- Make a lake a bit larger than its hollow so the ground cuts the shore.
- Waves shorter than a part do not move it. Many floaters make high `WaveCount` expensive.
- `SetGeometry` indices count from 0, and the call yields.
- Rivers are not seen in traced (ray) frames. Mirrors and portals show plainer water.

## Examples

- [TerrainDig.luau](examples/TerrainDig.luau): fill, layer, dig, heightfield, `FindGround`.
- [WaterProbe.luau](examples/WaterProbe.luau): swell sea and river, read their heights.
- [Flotation.server.luau](examples/Flotation.server.luau): buoyancy, sinking, a flood and a spring.
- [KeepEdits.server.luau](examples/KeepEdits.server.luau): edits saved to and loaded from a data store.
- [RoundWorld.luau](examples/RoundWorld.luau): a planet of 3 km, a layer by height, dug on three sides.

## Read next

- Guides: [SMOOTH_TERRAIN.md](../../docs/engine/SMOOTH_TERRAIN.md), [WATER.md](../../docs/engine/WATER.md).
- Demos: `SurvivalIsles` (islands with roads, pads and creeks from a seed), `WaterShapes` (a cube, a painted ball and a painted pool),
  `Terrain` (endless meshed landscape, made of `EditableMesh` chunks, not `Workspace.Terrain`),
  `Island` (smooth ground, layers, rivers), `Oasis` (breakers on six shores), `Water`
  (lake, river, flood), `WaterRipples` (wind and current), `Planet`.
- Source: the `water` module (`mono.engine/water`), `scene/terrain` headers.
- `atomic-weather-sky` for wind and rain, `atomic-physics` for the rest of what floats.
- [PLANETS.md](../../docs/engine/PLANETS.md): how a round planet is made, kept and drawn.
