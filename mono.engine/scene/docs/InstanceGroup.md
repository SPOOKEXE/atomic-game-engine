# Instance groups

An `InstanceGroup` draws ordinary parts at a great many places from one
instance. It holds packed points: a place, a turn, a size, a colour and which
mesh. Its `InstanceMesh` children say what stands there, each through a
`Template` part, and share the points out by weight. The points stay on the
graphics card, so a group costs a few draws however many it has, and a school of
fish, a hedge of coral or a field of stones needs no part of its own for each.

**A group is a picture and nothing else.** Its points have no entity, collide with
nothing and are found by no query. What a player stands on or picks up is a part.

## Scripts

```luau
local group = Instance.new("InstanceGroup")
for index, part in { ReplicatedStorage.Cod, ReplicatedStorage.Bream } do
	local mesh = Instance.new("InstanceMesh")
	mesh.Template = part
	mesh.Index = index
	mesh.Weight = if index == 1 then 3 else 1 -- three cod for each bream
	mesh.MinimumScale, mesh.MaximumScale = 0.7, 1.2
	mesh.ColorVariation = 0.2
	mesh.Parent = group
end

local places = {}
for index = 1, 5000 do
	places[index] = CFrame.new(math.random(-40, 40), math.random(2, 20), math.random(-40, 40))
end
group:SetFrames(places)
group.Parent = workspace
```

The group's own `CFrame` moves all its points at once, which costs nothing more
than moving a part.

| Method | What it does |
| --- | --- |
| `SetFrames(frames, mesh?)` | Replaces every point by one at each `CFrame` |
| `AddFrames(frames, mesh?)` | Adds such points |
| `SetPoints(points)` | Replaces every point by those of a buffer |
| `WritePoints(first, points)` | Writes over the points from `first` on, counted from 0, and adds what goes past the end |
| `GetPoints()` | The points as such a buffer |
| `GetPointCount()` | How many there are |

The first four return `false` and change nothing for a number that is not finite,
a point over a million metres off or more than 1,048,576 points. A client may
change only groups it made itself.

## Points as bytes

A buffer has 48 bytes for each point, and all but the position may stay nought:

| Byte | Type | What |
| --- | --- | --- |
| 0 | 3 × `f32` | Position in metres, in the group's frame |
| 12 | 3 × `f32` | Turn: x, y and z of a unit quaternion whose w is not negative |
| 24 | 3 × `f32` | Scale over the template's size, or all nought for one |
| 36 | 4 × `u8` | Red, green and blue over the template's colour, and a byte nobody reads. Nought is white |
| 40 | `u32` | Mesh: the `Index` of an `InstanceMesh`, 0 for any by weight, `0xFFFFFFFF` for a point that is not drawn |
| 44 | `f32` | `Value`, 0 to 1, for the template's shader |

Points that move every frame are written this way: fill one buffer and hand it to
`SetPoints`. Points are kept in blocks of 4096, and only the blocks that hold
another point than before are sent to the card.

## What a template gives

Everything a part has: mesh, size, colour, PBR maps, `Material` with its shader and
parameters, `CastShadow`, and the `Model` it is in for levels of detail. A template
may wait in `ReplicatedStorage`, where it is not drawn itself.

A shader's `Vertex` reads two numbers of the point it draws: `v.Value`, which the
points carry, and `v.Random`, which chance gave it and is never 0. Both are 0 on an
ordinary part. So one shader can swim every fish of a school out of step:

```glsl
#pragma parameter float speed = 6
void Vertex(inout VertexInput v) {
	float beat = v.Time * speed * (0.8 + 0.4 * v.Random) + v.Random * 6.283;
	MoveLocal(v, vec3(0.05 * sin(beat + v.Local.z * 3.0), 0.0, 0.0));
}
```

Chance is the same on every machine: the `Seed` and the number of a point decide its
mesh, its size and its shade.

## How it is drawn

Each mesh of a group joins the draw list as one row whose box holds all its points.
Every pass that reaches that row, whether geometry, a shadow map, a mirror or the
motion image, draws the points instead, with counts the card found itself. The
camera, each map of the sun and each face of a lamp have their own list of the points
they see, and each point picks its own level of detail. `CullDistance` and the
template's own hide distance leave out what is far off. A mesh that no point can be
costs no draw, so a group may hold spares.

Rays walk a scene the processor builds, so they meet only the 16,384 points nearest
the eye.

## Limits

- 32 meshes and 1,048,576 points a group, 1024 groups a world.
- See-through templates are drawn, but the points of one group are not sorted among
  each other.
- A template with bones stands in its rest pose, and one with a layered coat such as
  `Fur` shows its skin alone.
- A shader may move a vertex by half the size of its mesh. What goes further can be
  left out at the edge of the picture.
- Rays see the plain material of a shader's surface, not what its `Surface` paints.

## Kept true by

- `mono.engine/scene/tests/meshes/InstanceGroup.cpp`: points, blocks, chance, saving.
- `mono.engine/render/tests/groups/`: pictures of points against parts in their places.
- `mono.engine/scripthost/tests/InstanceGroupMethods.cpp`: the methods in both languages.
