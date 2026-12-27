# Surface masks

Named areas painted on parts and on the terrain, and points generated on them.

A tag says which part. A mask says where on it. Somebody paints an area of a
hill as "Vegetation" and a generator asks for points on that area.

## The parts

| Part | Where |
|---|---|
| The paint | `scene::SurfaceMasks` on the painted part, or on `Workspace.Terrain` |
| The names and colours | `scene::SurfaceMaskTable`, one for each world |
| Painting, asking, scattering | `engine/scene/SurfaceMasks.hpp` |
| From a script | `MaskService` |
| By hand | the Surface Masks panel and the Paint tool in Studio |

Paint has no texture and no texture coordinates. It is a grid of 8-bit weights
in the part's own space, kept once for each of the six directions a surface can
face and for the depth it lies at. So:

- it follows a moving part and is destroyed with it,
- the back of a thin wall is another surface than its front,
- it works on any mesh, on blocks, spheres and on an `EditableMesh`.

A cell is 0.5 metres. `MaskCellSize` on a part changes that, from 0.05 to 16
metres, and lays the paint it has over the new cells.

## What moves the paint

| Change | Paint |
|---|---|
| The part moves or turns | goes with it |
| The part is resized | stretches with it. The next stroke lays new cells |
| An `EditableMesh` changes shape | stays where it is in the part. Ground raised by more than two cells is bare |
| A terrain chunk is generated again | stays. It is on the terrain, by place in the world |
| The part is cloned, saved, sent or undone | is copied with it |

## Painting

```lua
local MaskService = game:GetService("MaskService")

-- One press: part, place, radius, strength, mask.
MaskService:Paint(hill, Vector3.new(0, 12, 0), 6, 1, "Vegetation")

-- A path. One edit, whatever its length.
MaskService:PaintStroke(nil, points, 4, 1, "Vegetation", { Hardness = 0.8 })

MaskService:Fill(roof, "Moss", 0.5, Vector3.yAxis)
MaskService:Erase(hill, spring, 3, 1, "Vegetation")
MaskService:Clear(hill)
```

With `nil` for the part, the brush paints everything in Workspace it reaches.

A cell is left with the higher of what it had and what the brush gives. Erasing
leaves the lower. The order of presses, their spacing and a repeated stroke
change nothing. Three presses at half strength are half strength.

A brush paints the sides that face the way of its normal and leaves a wall's
back alone. `AllSides` paints them too. Without a `Normal`, a press takes the
one of the nearest side.

Only a server paints. The paint replicates, and a client can ask and scatter.

## Asking

```lua
MaskService:Sample(hill, "Vegetation", place)            -- 0 to 1
MaskService:SamplePoints(hill, "Vegetation", places)     -- a buffer of f32
MaskService:GetPainted("Vegetation")                     -- the parts
MaskService:GetArea(hill, "Vegetation")                  -- square metres
MaskService:GetMaskChangedSignal("Vegetation"):Connect(function(part)
	-- nil when a painted part was destroyed or left Workspace
end)
```

The signal fires at the end of the tick, once for each part, however many
strokes there were.

## Scattering

```lua
local points = MaskService:Scatter("Vegetation", {
	Spacing = 1.5,
	Seed = 7,
	MaxSlope = 35,
	Min = Vector3.new(-32, -100, -32),
	Max = Vector3.new(32, 100, 32),
})
for _, point in points do
	-- Position, Normal, Weight, Key, Instance
end
```

- The same seed gives the same points in every process and on every client.
- No two points are closer than `Spacing`, unless the surfaces under them turn
  60 degrees or more from each other, as at the edge of a cliff.
- A full mask gets about 0.53 points for each square of `Spacing` by `Spacing`.
  A weight keeps each point with that chance.
- Painting more adds points. It moves none on the same part.
- Two painted parts that touch share one grid. There is no gap at the seam and
  no double row.
- Boxes laid side by side give together exactly what one box around them gives,
  so a world can be filled a piece at a time.
- `Key` names a place. A generator that keeps keys can tell which points stayed
  after an edit and leave those plants standing.

`ScatterBuffer` gives the same points as seven 32-bit floats each, for a script
that makes many. `Frame` holds the grid still on a moving part, such as a ship.

A request that would look at more than 8,388,608 places is refused. Ask by
smaller boxes.

From C++, `scene::MaskTileBounds` gives the world box a changed tile has a say
in, so a generator redoes only that. A point's neighbours are looked at up to
five spacings away, so redo that much round the box.

The `SurfaceMasks` demo paints a hill and stands a marker on every point.

## In Studio

`Paint` in the Home tab takes the brush and opens the Surface Masks panel, which
is also under Windows, Engine.

| Input | Does |
|---|---|
| Drag | paints. One drag is one undo step |
| Ctrl and drag | erases, or paints while `Erase` is on |
| `[` and `]` | make the brush smaller and larger |
| Escape while dragging | takes the stroke back |

- Pick a mask in the list. A new one gets its name and colour in the row above.
- `Only this surface` keeps a stroke on the part it began on.
- `Fill selection` and `Clear selection` work on every selected part.
- The list's menu selects the parts that wear a mask, or removes the mask with
  its paint.
- `Show` turns the coloured cells on and off. They are drawn for the mask in
  hand, or for all of them, while the panel or the brush is open. Where there is
  more paint than a viewport draws, the panel says how far it is shown.
- The Properties panel lists a part's masks under Surface Masks. A property
  search for `SurfaceMaskNames` with a mask's name finds the parts in the
  Explorer.

A stroke is kept and sent as the tiles it changed. Two people can paint one part
at once, and each undoes their own strokes. Strokes on the same tile, 8 by 8
cells, are the exception: the later one stands.

## Limits

| Limit | Value |
|---|---|
| Masks on one part | 32 |
| Masks in one world | 1024 |
| Tiles on one part | 131,072: two square kilometres of flat ground in 0.5 metre cells |
| Bytes in a mask's name | 128 |

An edit past a limit is refused whole and leaves the part as it was. `Paint`
then answers fewer parts than it was given, and Studio says so in the panel.

## Costs

`just bench suite.engine.scene.bench.surfacemasks` on the `sims-bench` preset, over a hill of 32,768
triangles, 256 metres on a side, in 0.5 metre cells. One thread, 120 samples in
two runs. The machine was busy (load 66 to 71 on 24 threads), so the minimum is
the figure to compare and the medians are high.

| Work | Minimum | Median of each run |
|---|---|---|
| One press, 4 metre radius | 0.048 ms | 0.055, 0.055 ms |
| A stroke of 100 presses over 100 metres | 3.3 ms | 3.6, 4.9 ms |
| Fill the hill | 15.7 ms | 18.2, 17.6 ms |
| A sample with its normal | about 0.2 us | 0.29, 0.29 us |
| A sample that finds the side itself | 1.1 us | 1.3, 1.4 us |
| Scatter 10,000 points over the hill | 47 ms | 51, 56 ms |
| Scatter 1,000 points in a 32 metre box | 4.9 ms | 5.6, 5.6 ms |
| The overlay's cells in a 64 metre box | 3.1 ms | 3.3, 3.3 ms |

The sample with a normal swung between 0.19 and 0.26 us from run to run.

The overlay is built again when paint, a part or the mask's colour changes, or
the camera moves 8 metres. With the panel and the brush put away it costs one
comparison a frame.

A brush stroke holds 6.5 bytes for each square metre of paint in memory, and 6.0
encoded. A flat fill holds 4.9, and 0.5 encoded.
