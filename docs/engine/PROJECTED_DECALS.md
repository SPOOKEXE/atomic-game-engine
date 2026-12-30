# Projected decals

A `ProjectedDecal` is a box that paints the surfaces inside it. It changes the
colour, normal, roughness, metalness and emission a surface already has, before
light reaches it, so it follows curved and stepped shapes and is lit and shadowed
like the surface. Use it for bullet holes, scorches, footprints, puddles and area
markers.

The older `Decal` puts a picture on one flat face of one part. Use that for signs
and labels.

```luau
local hole = Instance.new("ProjectedDecal")
hole.Size = Vector3.new(0.4, 0.4, 0.5)
hole.ColorMap = "rbxassetid://1234"
hole.MaxStamps = 200
hole.Enabled = false
hole.Parent = workspace.Templates

local hit = workspace:Raycast(origin, direction)
if hit then
	hole:Stamp(CFrame.lookAt(hit.Position, hit.Position + hit.Normal), hit.Instance)
end
```

## Placing one

The picture lies in the box's local X and Y, and `LookVector` points out of the
surface. `CFrame.lookAt(position, position + normal)` puts a decal on any hit.
`Size.Z` is the depth of the box: make it deep enough to reach into the hollows of
the surface and shallow enough to miss what is behind it.

A `ProjectedDecal` has a place of its own, like an `Attachment`. Under a part it
follows that part.

## Stamps

`decal:Stamp(place, part)` copies the decal to another place. With a `part` the
stamp sticks to it and follows it. `decal:Clear()` removes every stamp.

Smooth ground counts as one part. A stamp given any piece of it, which is what a raycast
returns, or the `Terrain` itself stays in the world while the ground round it is dug,
loaded and unloaded.

A stamp is not an instance. It is a small row in a pool, so a gun can make
hundreds. It takes its look from the decal it was stamped from, and changing that
decal changes its stamps. A decal with `Enabled = false` paints nothing itself but
its stamps still show, so one can be kept only to stamp from.

There are two hard limits:

- `MaxStamps` for one decal, 64 unless set.
- 1024 for a whole world.

When a limit is reached the oldest stamp under it is removed. The oldest start to
fade out when the limit is seven eighths full, so at an ordinary rate of fire none
is seen to vanish.

Stamps belong to the machine that made them. They are not saved and not sent. In a
game with a server, send the hit through a `RemoteEvent` and stamp on each client.
The `ProjectedDecal` itself saves and replicates.

## Covers of soil and leaves

Two properties turn a decal from a mark into a layer that lies over whatever is in its box, ground
and rock alike. With them earth hides the line where a stone meets the turf, and leaves lie against
the foot of a tree.

| Property | What it does |
|---|---|
| `TileSize` | Metres one copy of the maps covers. They repeat, and each surface takes them from the side of the box it faces. So nothing is stretched on a slope or a wall, and the box can have any size. 0, the default, lays one copy over the box. |
| `HeightMix` | How the decal thins out. 0, the default, fades all of it alike. 1 takes the alpha of `ColorMap` for a height and leaves out the lowest first. |

`HeightMix` works on all that takes from a decal: `EdgeFade`, `DepthFade`, the angle fades,
`Transparency`, `FadeDistance` and the fades in time. With `Transparency = 0.5` half of the leaves
lie, and each of them is whole. The alpha says in which order things go:

- For soil, gravel or snow it is the height. Clods and stones stay longest.
- For leaves it is one random number for each leaf, with zero between them. Leaves then go one by one.
- Use all of the range from 0.05 to 1 evenly, or the cover comes and goes at once.

Between 0 and 1 it does both. At 0.3 the cover mostly fades and its edge is only a little uneven, which
suits a stain, such as earth that rain has thrown up the foot of a trunk.

Above zero the decal does not paint the leaves of plants, so grass stands in the soil and is not
coloured by it. Trunks and moss are painted. Far off, where many clods share a pixel, it fades.

```luau
local soil = Instance.new("ProjectedDecal")
soil.Size = Vector3.new(4, 4, 2)                 -- it climbs a metre up the stone
soil.ColorMap = "demoassets/shared/image/ground/soil.colour.atex"
soil.NormalMap = "demoassets/shared/image/ground/soil.normal.atex"
soil.RoughnessMap = "demoassets/shared/image/ground/soil.surface.atex"
soil.Roughness, soil.SurfaceWeight = 1, 1
soil.TileSize, soil.HeightMix = 2.3, 1
soil.EdgeFade, soil.DepthFade = 1, 1
soil.AngleFadeStart, soil.AngleFadeEnd = 80, 125 -- and holds on its side
soil.CFrame = CFrame.lookAlong(footOfStone, Vector3.yAxis, Vector3.xAxis)
soil.Parent = workspace
```

The library `GroundCover` of the demos has this ready, for `Soil` and `Litter`, and lays both at the
foot of every tree near the camera. The layers of smooth ground mix by height with each other by
themselves; see `TerrainLayer`.

## Properties

| Group | Properties |
|---|---|
| Shape | `Size`, `Shape` (`Box`, `Ellipse`) |
| Pictures | `ColorMap`, `NormalMap`, `RoughnessMap`, `MetalnessMap`, `EmissiveMap`. The alpha of `ColorMap` masks all of them. |
| Look | `Color`, `Transparency`, `Roughness`, `Metalness`, `EmissiveTint`, `EmissiveStrength`, `Flatness` |
| How much it replaces | `ColorWeight`, `NormalWeight`, `SurfaceWeight` (roughness and metalness, 0 unless set) |
| Covers | `TileSize`, `HeightMix` |
| Fades in space | `DepthFade`, `EdgeFade`, `AngleFadeStart`, `AngleFadeEnd`, `FadeDistance` |
| Fades in time | `Lifetime`, `FadeInTime`, `FadeOutTime` |
| What it paints | `Receivers` (`Scenery`, `Everything`, `Characters`, `ParentOnly`), `ReceiverTag`, `IgnoreTag` |
| Order and stamps | `SortOrder`, `MaxStamps`, `SizeVariation`, `RandomSpin` |

`Flatness` turns the surface's normal towards the decal's axis. A puddle uses 1,
with a low `Roughness` and `SurfaceWeight = 1`, so it reflects as level water over
rough ground.

A decal whose `ColorMap` has not arrived yet is not drawn, rather than drawn as a
plain square.

## What receives a decal

| Surface | Rule |
|---|---|
| Opaque and cut-out parts, meshes, terrain | Painted. |
| Smooth ground | Painted, by the tags of the `Terrain`. For `ParentOnly` put the decal under the `Terrain`, or stamp on it. Far off, where the ground is drawn coarser and some way from its true place, the box reaches as much deeper for the ground alone. With voxels of 1 m and the usual `Detail`, a mark on a cliff is whole to 2 km and faded at 3 km, where the cliff is drawn leaning. After a jump of kilometres a mark shows once the ground there has arrived. |
| Transparent parts | Not painted. The paint shows on the opaque surface behind. |
| Characters | Not painted unless `Receivers` is `Everything` or `Characters`. |
| Moving parts | A decal under a part, or a stamp given a part, moves with it. Any other decal stays in the world, and a part passing through it is painted while it is inside. |
| Skinned meshes | A stamp follows the part, not the bend of the skin. |
| Flat portals and doorways | The world behind shows its own decals. A decal does not carry across the opening. |
| Mirrors, surface cameras and bent wormhole mouths | Their pictures show decals, lit like the surface under them. These pictures hold light and not material, so a decal that changes only the normal, roughness or metalness does not show there. |
| `ViewportFrame` | Left out. |

## Render pipelines

Decals are the `decals` node, which runs after the `gbuffer` node has written the
surface and before `deferred-lighting` reads it. The engine's own pipelines have
it, and an older saved pipeline gets it when it loads. A pipeline saved in the
current version without the node draws no decals.

With no decal in view the node records nothing. `DecalsDrawn`,
`DecalsUploadBytes`, `DecalsReceiverClasses` and `DecalsRefusedReceivers` in the
render counters report its work.

One view tells apart 127 different sets of receivers, a set being which kinds,
tags or owner a decal asks for. Decals past that are not drawn and are counted in
`DecalsRefusedReceivers`.

One view draws at most 4,096 decals, the nearest of those it sees. A decal that was
drawn keeps its place until another is nearer by a tenth, so two at the same distance
do not take turns as the camera moves. The log says so the first time. A mirror's or a
portal's picture has the same limit without that margin, so decals there may flicker
when the view holds more than the limit.

The `Decals` demo shows each of these.
