# Levels of detail, impostors and proxies

Back to [SKILL.md](../SKILL.md). Guides: [IMPOSTORS.md](../../../docs/engine/IMPOSTORS.md),
[HLOD.md](../../../docs/engine/HLOD.md).

## Mesh levels

Parts: `AutoLod*` and `CustomLod*` properties (strategy, levels, mesh ids, ratios). A custom
level beats the automatic one. Demo `RenderFeaturesDemo`.

## Impostors

A far mesh becomes one square that lights and turns like it. Nothing to bake or ship.

| What | When | Property |
|---|---|---|
| Plant of a `FoliageField` | past the species' last mesh | `FoliageSpecies.ImpostorDistance` |
| Part with automatic LOD | automatic | `AutoLodImpostorDistance` on part, model or folder |

0 works it out, above 0 is metres, -1 never. A part gets one only when it saves a view
8,192 triangles, unless a distance is set.

- None for thin open shapes (bare trees, lattices), meshes under 24 triangles, and parts that
  glow, are transparent, skinned, deformed or have a custom shader.
- 16 atlases at most, 16 MiB each. Rays never meet an impostor.
- Studio View menu: `Tint Impostors`, `Draw All As Impostors`.

## Cell proxies (HLOD)

For streamed worlds: Studio World Streaming, `Declare cells`, then `Bake proxies`.
A proxy is picture only: no collision, not seen by scripts.

| Property | Default |
|---|---|
| `WorldStreamingService.PlaceholderFade` | 0.5 s |
| `WorldStreamingService.FarPlaceholderRange` | 2048 m |
| `StreamingCell.Placeholder`, `FarPlaceholder` | set by the bake |

- Proxies cut memory and triangles, not draws: each is its own mesh, about 1 MiB a cell.
- Left out: moving parts, emission, custom shaders, foliage fields.
- From C++: `CellProxyBaker` in `game/CellProxies.hpp`.
