---
name: atomic-vegetation-scatter
description: Grass, trees, plants, fur and ground scatter in the Atomic engine. Use when planting instances, growing a forest from paint and climate, felling trees, painting masks, or putting grass, fur, moss or flowers on a part with biome stacks.
---

# Vegetation and scatter

Four systems grow things. Pick by whether each plant matters.

| You want | Use | Facts |
|---|---|---|
| Your own meshes by the thousand, placed by hand or code | `FoliageField` with `FoliageSpecies` | 32 bytes a plant, wind, LODs, impostors. No collision. |
| Trees, shrubs, ground cover grown from recipes by climate | `VegetationLayer` | Trunks collide, plants can be harvested. |
| Grass, flowers, mushrooms, pebbles, scales on a part | `ScatterService` stack on an `engine.Scatter` Material | No meshes, no plant identity, drawn in layers. |
| Fur, hair, wool, spikes, leaves on a part | A `Fur` in the part or in the model (shell layers), `engine.Hedge` | `Drawn` = `Enum.StrandDrawing.Curves` for animals, with `Lying` and a `CoatMap`. Shadows take the skin only. |

`MaskService` is the paint that `VegetationLayer` (and your own code) reads.

## Instanced foliage

| You want | Use | Facts |
|---|---|---|
| Define a kind | `FoliageSpecies`: `MeshId`, `Lod1MeshId`/`Lod2MeshId`/`Lod3MeshId`, `Name` | Field children are found first, then anywhere. |
| Add, erase, read | `AddPlants(name, buffer)`, `ErasePlants(pos, radius, species?)`, `GetPlants`, `GetPlantCount` | 32 bytes: x, y, z, scale (f32 at 0, 4, 8, 12), rotation xyzw as i16 (16 to 22), tint RGBA u32 at 24, wind weight u16 at 28, phase u16 at 30. |
| LOD and culling | `Lod1Distance`..`Lod3Distance`, `ImpostorDistance`, `CullDistance` | Metres for scale 1. 0 derives them; `ImpostorDistance` -1 never. |
| Wind, walkers | `WindStrength`, `WindFlutter`, `BendStrength` | Weather wind; plants shake too much: set `Workspace.GlobalWind` to about 1 m/s. On a planet it goes round with the clouds: X east, Z south at longitude 0. At most 16 walkers within 60 m bend plants. |
| Trails | `TrailSeconds`; `VegetationService:Trample(pos, radius, strength?)`, `GetTrample(pos)` 0 to 1 | 0 keeps none. Works on every side of a planet. Walked again lasts up to 3 times as long. Unanchored moving parts press too, but only with a trail. Server `Trample` reaches all players. Not saved. |
| Look | `Translucency`, `CrownShade`, `AlphaCutoff`, `Roughness`, `ColourVariation`, `CastShadow` | `CrownShade` also darkens the sky light under the crown. Shade of plants shows only under a sun well over the sky, and grass shades only by `Lighting.ContactShadowLength`: [SUN_SHADOWS.md](../../docs/engine/SUN_SHADOWS.md#plants-without-shade). |
| Studio brush (Windows, Engine, Foliage) | `Spacing`, `MinimumScale`, `MaximumScale`, `MaximumSlope`, `AlignToGround`, `Sink` | Read by the brush, not by `AddPlants`. |
| Procedural field | `Generator` with `Seed`, `Size`, `Density` | Generators are registered in C++. Not saved; cannot be painted. |

Limits: 16384 plants a batch (cut by 64 m tiles), 2048 batches and 1048576 plants a field,
8388608 on the device.

## Grown vegetation

| You want | Use | Facts |
|---|---|---|
| A stand | `VegetationLayer`: `Mask` or empty for generated terrain, `Biome` or comma list `Species`, `Seed`, `Density` | Paint weight is the share of a full stand. At most 48 species. |
| Built-in biomes | `Boreal Forest`, `Cold Steppe`, `Desert`, `Dry Scrub`, `Dry Tropical Forest`, `Ice` (bare), `Meadow`, `Rain Forest`, `Savanna`, `Temperate Forest`, `Temperate Rain Forest`, `Tropical Shore`, `Tundra`, `Wetland`; `Planet` for all of them on a round planet | `VegetationService:GetBiomes()`. What tells each apart: [VEGETATION.md](../../docs/engine/VEGETATION.md#biomes). |
| Species no other world has | `Invented` and `Strangeness` of a layer, 0 to 1, from the planet's `Seed`; or by hand `InventRecipe(biome, {Seed, Number, Strangeness})`, then `SetRecipe(recipe.Name, recipe)` | Same on every machine. `Number` 0 to 5 is one stand: trees, shrubs, ground. `Strangeness` 0 Earth to 1. Stores nothing. |
| Built-in species | Oak, Beech, Birch, Spruce, Pine, Willow, Acacia, Palm, Dead Tree, Hazel, Gorse, Fern, Fallen Log, Saguaro, Barrel Cactus, Meadow Grass, Short Grass, Coltsfoot, Feather Grass, Sedge, Bulrush, Agave, Daisy, Poppy, Cornflower, Buttercup, Lupin, Heather, Moss, Fly Agaric. Cold: Wind Spruce, Dwarf Willow, Dwarf Birch, Cotton Grass, Reindeer Lichen, Steppe Elm, Sagebrush, Broom, Steppe Fescue, Tussock Grass. Dry: Golden Barrel, Olive, Juniper, Stone Pine, Dragon Tree, Rock Rose, Lavender, Joshua Tree, Quiver Tree, Umbrella Thorn, Baobab, Thorn Bush, Red Oat Grass, Bottle Tree, Flame Tree. Wet: Redwood, Hemlock, Bigleaf Maple, Sword Fern, Kapok, Meranti, Mahogany, Strangler Fig, Tree Fern, Elephant Ear, Red Ginger, Prayer Plant, Carpet Fern, Leaf Litter, Swamp Cypress, Marsh Sedge, Mangrove, Screw Pine | `GetSpecies`. |
| Climate | `Temperature`, `Moisture`, `Fertility` (each with variation), `ClimateScale`, `LapseRate`, `WaterLevel`, `Season`, `Wind` | Colder by `LapseRate` C per 100 m. `Season` 0 spring, 0.25 summer, 0.5 autumn. |
| Recipes | `SetRecipe(name, table)`, `GetRecipe`, stored as `VegetationSpecies` (`Recipe` is JSON) | `Form` Tree, Palm, Shrub, Fern, Grass, Flower, Moss, Cactus, Mushroom, Log, Litter; `Stratum` Canopy, Understory, Ground; `Crown` Round, Cone, Umbrella, Column, Weeping. Outline: `Forks`, `ForkWays`, `Swell`, `WindLean`, `Flatness`, `Tufted`, `RootCount`, `RootReach`, `RootWeb` (0 stilts, 1 buttress), `CrownVariation`. Max 64 KiB, unknown fields refused. |
| Ground colours | `ColdColor`, `DryColor`, `LushColor`, `MossColor`, `GetGroundColor` | Tint the ground with it. |
| Ask what grows | `SampleClimate`, `GetPlantsNear(pos, radius, layer?, {Ground, Species, MaxPlants, Standing})` | Same answer on a headless server, in milliseconds. `Standing = true` reads only what this machine has grown, in microseconds: use it for anything asked often. |
| Fell and pick | `Harvest`, `Clear`, `Restore`; `PlantsCleared`, `PlantsRestored`, `LayerGrown` | Saved and replicated, 1024 places a layer. A felled tree just vanishes. |
| One plant | `CreatePlant(species, {Seed, Age, Season, CFrame, Collide})`, `CreatePlantMesh` | A `Model` with 4 LODs, or one level as `EditableMesh`. Use it to animate a fall. |
| Distance | `ViewDistance` (stemmed, 400 m is much), `FarDistance` (canopy trees, default 1000, up to 4096, 0 off), `GroundDistance`, `DetailScale` | Lower `GroundDistance` first. |
| Trunks, walkers | `Collide`, `Bend`, `BendStrength`, `TrailSeconds` | Colliders follow bent and forked stems, cactus arms and high roots up to 3 m, and exist within 56 m of a viewer. Bushes up to 3.5 m part at a body, trees never. |
| Cost | `GetStats(layer)`; `Undrawn` above 0 means too many plants | `CrownShade` on the layer too. |
| Studio | Windows, Engine, Vegetation | Species editor and climate maps. |

The engine makes `VegetationKind` (a `FoliageSpecies`), `VegetationMesh`, `VegetationField`
(a `FoliageField`) and `VegetationTrunk` (a `Part` collider) under a layer: a raycast hits the
trunk, so pass the hit position to `Harvest`.

## Masks

| You want | Use | Facts |
|---|---|---|
| Paint | `MaskService:Paint(part, pos, radius, strength, mask, options)`, `PaintStroke`, `Fill`, `Erase`, `Clear` | Server only; replicates. `nil` part paints all of `Workspace`. A cell keeps the higher weight. |
| Read | `Sample`, `SamplePoints`, `GetPainted`, `GetArea`, `GetMasks`, `GetMaskChangedSignal` | |
| Points for your own planting | `Scatter(mask, {Spacing, Seed, MinSlope, MaxSlope, Min, Max, Frame})`, `ScatterBuffer` | Same seed, same points everywhere. |
| Cell size | `MaskCellSize` on the part | 0.5 m default, 0.05 to 16. |

32 masks a part, 1024 a world. Studio: Home, Paint; Surface Masks panel.

## Stacks and shells

A stack is **biomes** (noise regions, nestable) holding **pieces** (shapes) and optional **masks**.
Presets: `Lawn`, `Meadow`, `Mushroom glade`, `Leaf dome`, `Mossy stone`, `Flower bed`, `Forest floor`,
`Blossom`, `Pebbles`, `Dragon scales`, `Spikes`, `Feathers`, `Geode`, `Confetti`.

- Apply: `Material` with `Shader = "engine.Scatter"`, `SetMaterialParameter("size"/"height"/"wind"/"world")`,
  `SetMaterialTexture("scatter", ScatterService:Write(stack))`, then `part.MaterialInstance`. `pictures` is a 4 by 4 sheet.
- Methods: `GetPresets`, `Read`, `Write`, `Add(stack, other, {Name, In, Scale, Amount})`, `Take`, `CreateMask`, `Sample`, `GetBiomesAt`.
- `Enum.ShellShape`: `Tuft`, `Ring`, `Bloom`, `Cap`, `Dome`, `Scale`, `Custom`, `Box`, `Star`, `Heart`, `Crystal`, `Hoop`.
  `Enum.ShellNoise`: `Smooth`, `Ridges`, `Cells`, `Spots`, `Everywhere`. `Enum.ShellMix`: `Inside`, `Outside`, `Joined`.
- At most 12 biomes, 16 pieces, 8 masks (2 to 64 cells, 1 to 32 layers).
- Coats: `Fur` is a `Material` with a property per number: `Size`, `Height`, `Droop`, `Wind`, `CoatMap` (red height, green
  and blue lie), `Strands`, `Tufts`, `Clump` (below 0 hairs part), `Smooth`, `Layers` and more. In a `Model` it coats all
  parts with no `Material`. With `Comb` above 0 `Drawn` may be `Curves` (fine animal hair), `Streaks` (soft lines) or `Both`.
  `Style` is all of it as text, `strand:strands=95;tufts=14`, which a plain `engine.Fur` Material has as texture `strand`.
  `engine.Hedge` takes `scatter`.
  Studio: Strand Editor and Biome Editor (Windows, Render). Custom shells: `#include "engine/shell"`, `#pragma shells`.
- Far grass on smooth terrain is `TerrainLayer` `TurfHeight`, see [SMOOTH_TERRAIN.md](../../docs/engine/SMOOTH_TERRAIN.md).

## Rules that catch mistakes

- Use vegetation for plants that are walked among, cut or lit one by one; stacks for small, dense or far.
- A layer needs a `Mask` painted on a part, or generated terrain. It grows only near viewers.
- Shadows and masks take the ground, not stack pieces or fur.
- A bad stack or strand text is refused whole; the log says why. A shell part has hard edges, use TAA.
- Give parts a few sizes, not one each: each size costs a draw and a pass.
- Foliage does not draw in a `forward` pipeline and has no IDs in captures.
- A part moving under paint loses its plants until still; for plants on a moving part use `FoliageField` with its `CFrame`.

## Examples

- [Instanced.luau](examples/Instanced.luau): write a plant buffer, count and erase.
- [PaintedWood.luau](examples/PaintedWood.luau): paint ground, grow a layer, ask and fell.
- [Glade.luau](examples/Glade.luau): a custom stack on one part, a fur coat on another.

## Read next

- [FOLIAGE.md](../../docs/engine/FOLIAGE.md), [VEGETATION.md](../../docs/engine/VEGETATION.md), [SCATTER.md](../../docs/engine/SCATTER.md), [SHELLS.md](../../docs/engine/SHELLS.md), [SURFACE_MASKS.md](../../docs/engine/SURFACE_MASKS.md).
- Demos: `WildForest` (19 km² of wood by the shared library `Wildwood`), `FloatingIslands` (ivy and hanging strands on a mesh, by `FoliageField:AddPlants`), `SurvivalIsles` (trails, felling, seasons), `PaintedMeadow` (paint and climate), `MixedForest` (felling), `VegetationClimates` (every species), `Biomes` (stacks), `Fur` (coats), `ScatterStress` (cost), `ForestVillage` (a village made by `ProceduralService`).
- Source: `mono.engine/vegetation`, `mono.engine/scene/include/engine/scene/materials`.
