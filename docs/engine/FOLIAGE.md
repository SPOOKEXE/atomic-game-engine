# Foliage

A `FoliageField` holds plants by the thousand without an instance for each. Its
plants are 32 bytes each, in batches the device culls and draws by itself, and
they move with the world's wind.

Two classes:

- `FoliageSpecies` says how one kind of plant looks, moves and is placed. Its
  properties are ordinary ones: meshes, distances, wind, cut-out, shadows.
- `FoliageField` holds the plants. Each batch names its species by the species
  instance's `Name`: a child of the field first, then one anywhere in the world.

Plants do not collide, think or replicate one by one. Give a trunk somebody can
walk into a part of its own.

## Placing plants

```luau
local field = Instance.new("FoliageField")
local pine = Instance.new("FoliageSpecies")
pine.Name = "Pine"
pine.MeshId = "trees/pine.amesh"
pine.Lod1MeshId = "trees/pine-far.amesh"
pine.Parent = field
field.Parent = workspace

local plants = buffer.create(32 * count)
for index = 0, count - 1 do
	local at = index * 32
	buffer.writef32(plants, at, x[index])          -- metres in the field's frame
	buffer.writef32(plants, at + 4, y[index])
	buffer.writef32(plants, at + 8, z[index])
	buffer.writef32(plants, at + 12, 1)            -- scale
	buffer.writei16(plants, at + 22, 32767)        -- rotation x y z w, normalised
	buffer.writeu32(plants, at + 24, 0xFFFFFFFF)   -- tint: red in the lowest byte
	buffer.writeu16(plants, at + 28, 65535)        -- wind weight
	buffer.writeu16(plants, at + 30, 0)            -- wind phase
end
field:AddPlants("Pine", plants)
```

`ErasePlants(position, radius, species?)`, `GetPlants(species?)` and
`GetPlantCount()` do the rest. JavaScript has the same methods over an
`ArrayBuffer`.

From C++, `scene/foliage/FoliageField.hpp` has `MakeFoliageInstance`,
`BatchFoliage`, `SetFoliageBatches`, `AddFoliage` and `EraseFoliage`.

| Limit | Value |
|---|---|
| Plants in one batch | 16,384 |
| Batches in one field | 2,048 |
| Plants in one field | 1,048,576 |
| Plants on the device at once | 8,388,608 |

**Planned, not built:** a limit on the triangles of the plants one view draws. Nothing
bounds them today but the plants on the device times the triangles of their meshes.
The plan is a budget a view, counted before the device culls, with every plant at the
finest level its batch can reach. Past it plants take coarser levels first, then the
furthest batches are left out, and the log says so once. 32 million is the first
proposal: MixedForest counts 6.3 million for its camera and 8.7 million with its
shadows. The number waits for a larger scene and for the device's time at the limit.

A batch is one culling box, so it should be small on the ground. `BatchFoliage`
and `AddPlants` cut batches by 64 metre tiles.

## Painting plants in Studio

Windows, Engine, Foliage opens the brush.

1. `New field`, then `New species`. The new species is selected, and Properties
   has its meshes, distances and wind, and what the brush reads: `Spacing`,
   `MinimumScale`, `MaximumScale`, `MaximumSlope`, `AlignToGround`, `Sink` and
   `ColourVariation`.
2. Tick `Paint` and drag in the viewport. Hold Shift to erase.

| Mode | What a drag does |
|---|---|
| Scatter | Fills the ground under the brush with plants `Spacing` apart. Going over a place again adds none. `Density` leaves some of the places empty. |
| Place | One plant for a click. |
| Erase | Takes plants away: the picked species, or every one with the box unticked. |

A dab plants the level it points at. Under a roof, a bridge or in a cave it stays
under what is overhead, and it plants neither inside solid parts nor below them. In
the open, ground up to half a radius above the point belongs to the dab too, so a
wide brush beside a low roof also plants the roof. Under a roof that slopes with the
ground, one dab covers less on the uphill side. Another dab further up fills it.

One dab looks at 65,536 places at most. With the widest radius, 128 m, plants of a
`Spacing` under 1.7 m come out thinner than asked. Dab again with another `Seed` or use a
smaller brush. A `Spacing` under 0.05 m counts as 0.05.

A field holds up to 1,048,576 plants in 2,048 batches. The panel says so when a
stroke did not fit.

Plants stand on what a raycast in a script would hit, so the ground needs
`CanQuery`. Plants of one species keep their distance from each other and none from
other species, so grass grows under trees. The same seed strews the same ground the
same way.

One drag is one undo step. It holds the tiles that changed and not the whole
field. Strokes are not sent to others in a team session.

A field with a generator cannot be painted.

## Painting a plant by its vertices

A mesh can say its own colours and movement through the first two `Attributes`
channels of an `EditableMesh` or an `assets::Mesh`:

| Channel | x, y, z | w |
|---|---|---|
| 0 | Linear colour. It may pass 1, to outshine a tint | How open the vertex is to the sky, 0 to 1 |
| 1 | Metres it leans, metres it shakes, and where the shake starts in turns | Tissue: 1 leaf, 1.06 a leaf with a toothed rim, 1.2 a leaf drawn as a spray, 1.35 a spray of lobed leaves, 1.45 a fine spray, 1.49 a bough, 2 petal, and bark by how banded it is, 0 to 0.9, with -0.5 for the rings of a palm and -1 for a plain skin |

The metres are for a plant of scale one in a wind of 10 m/s. With channel 1, the
species' `WindStrength` and `WindFlutter` are not read, only leaves take a plant's
tint, and only they let light through. A mesh without it is all leaf.

Where the mesh has no texture, the tissue also draws what the mesh does not carry:
bark on wood, and on leaves a rib and side veins by their `UVs`, across and along the leaf.
A mesh without the channel, or without `UVs`, shows none.

A spray is a leaf cut into a twig with nine small leaves, each with its own green. The
pixel shader does it, so a crown shows nine times the leaves for the same triangles. A
spray needs the root of the leaf at `UVs` (0.5, 0) and its tip at (0.5, 1). Where the
small leaves are finer than a pixel it is one narrow leaf again, which covers as much:
65 % of the whole. A fine spray has a small spray in the place of each leaf, about eighty leaves in
all, and covers 53 %. It is for sprays as long as an arm, which would otherwise show leaves as big
as a hand. A bough is two sheets of small leaves that lie any way, for the far levels of a tree. Its
leaves keep a size of about two pixels as it goes away, and it covers 54 %. A leaf of tissue 1.06 keeps its size and gets a round, toothed rim and
a stalk, for bushes one stands beside; it covers 76 % of the whole. Ray tracing has no
holes to cut and takes a leaf as narrow as that always.

`Tint` is linear light, 0 to 1. `Translucency` is how much of the sun passes
through a leaf from behind.

The engine takes leaves as flat when, at every level of a species, nearly all of the area
stores the normals of its own triangles; a flat leaf is lit on the side one sees. Bent
normals, or both windings over the same corners, are lit from either side as they are
stored.

## Crowns that shade themselves

A shadow map is too coarse to show the leaves of a crown shading each other, so by
default a crown is lit almost as if it were hollow. `CrownShade`, from 0 to 1, darkens it
as its leaves would. 1 is the measured shade of leaves that lie every way, and 0, the
default, is none. A crown whose leaves are packed in clumps may want less, about 0.5.
A `VegetationLayer` has the same property for every plant it grows.

The renderer takes the plant as an even haze in a ball, which it measures once for each
version of the mesh: where its surface is, how far it spreads and how much area it has.
Texture that is a hole does not count, and a leaf with a front and a back counts once.
Sun and sky light fade with the way they go through that ball to a point. The mesh works
that out for each vertex and the impostor for each pixel, by the same formula. Where one
turns into the other a crown's brightness changes by 18% at most on the plants measured.

The haze is even, and a crown has clumps with gaps between them. Channel 0 of a vertex says
how open its place is, and the sun of the haze is up to 1.6 times as strong at the open ones
and an eighth of it at the closed ones. The impostor keeps that number and does the same.

The haze darkens leaves only. Wood and petals keep the light they have. To mark wood,
give its vertices a `w` below 0.95 in channel 1, such as 0.5, and leaves a `w` of 1. The
same channel then has to bring the plant's sway. A mesh without channel 1, such as an
imported tree, counts as all leaf, so its trunk darkens with its crown.

Where a shadow map does show the shade, the darker of the two counts and not both. That
holds for ray traced and path traced frames too. A plant placed as a part has no species
and does not shade itself. A frame of your own that has traced occlusion but no traced
bounce multiplies that occlusion by the crown's own sky shade, so its sky light is
darkened twice. None of the engine's frames is built that way.

## The light of the sky under crowns

A species with a `CrownShade` also takes the light of the sky from what stands under it:
the ground, trunks, walls, parts and other plants. At 1 it stops as much as its mesh does,
at 0 nothing, and a wood where every species is at 0 looks as it did before. Under a dense
wood at 1 about 2% of the light of the sky is left. The engine does not adapt the eye, so
such a wood is nearly black away from its sunlit patches. A game often wants 0.3 to 0.6.

How much a species stops comes from its finest mesh, seen from straight above and from two
sides at 60 degrees. A leaf's holes and what lies behind another leaf are left out. Each
view then has a map of the crowns round its eye from above. It is drawn again only when a
plant, a shade or a field changed or the eye went on 32 metres. A point looks up through
four rings of that map. A leaf takes the darker of this and its own crown's shade, not
both.

On a planet it works in the same way everywhere, near a pole and on the equator. The map lies
level where the eye is, heights are measured along the way up at each place, and what stands
under a crown on the round ground lies under it in the map. While the eye walks, the map goes
along by whole steps and does not turn, so the shade neither swims nor jumps. On a body with
a radius of some hundred metres the shade is right round the eye, and crowns further off than
half that radius shade a little more than they should. A `VegetationLayer` starts with a
`CrownShade` of 0 there too, so a wood on a planet has none of this until it is asked for.

- It counts in every raster frame, and in its mirrors, doorways and glass. It is off in
  `RayTracedPerformance`, `RayTracedQuality` and `PathTraced`, where rays find the
  light of the sky themselves. A frame of your own has it unless it holds the `ray-trace`
  or the `path-trace` node.
- Only `OutdoorAmbient` is taken. `Ambient`, the sun and lamps are not.
- It reaches 256 metres from the eye and fades out over the last 32. A plant past its
  `CullDistance` still counts here, though its shadow from the sun ended with it: the map
  is kept while the eye moves.
- Plants whose crown is less than half a metre across, such as grass, take nothing.
- Roofs and trees placed as parts are not in the map. A room is as bright as before, but
  for the crowns over it.

## Growing plants from a seed

A field whose `Generator` names a registered function builds its plants from its
own settings: `Seed`, `Size`, `Density` and where it stands. Register one with
`scene::RegisterFoliageGenerator`.

Such plants are neither saved nor sent. Every machine that draws the field builds
its own, so a generator has to be a pure function of its request. A field with no
generator is saved and replicated with its plants.

A field builds when something collects its world to draw it, four fields a frame
at most. A server that draws nothing builds nothing.

## What is drawn

Each frame the CPU tests the batches' boxes against the camera and the sun's two
shadow maps. A compute pass then tests every plant of the ones that remain,
picks its level by distance and files it, and one indirect draw a material
follows. Nothing is read back.

Levels start at the species' `Lod1Distance` and so on, for a plant of scale one.
Zero derives them from the plant's size: 9, 24 and 60 times its longest side.
These distances, set or derived, are meant for a lens of 70 degrees and a picture 1440
lines high. A longer lens moves them out. Fewer lines bring them nearer, because a plant
then covers fewer pixels: at 1080 lines level one of a species with a `Lod1Distance` of
40 metres starts at 30. Half the distance, at 720 lines, is the nearest they come. More
than 1440 lines move nothing. Under an `upscale` node that draws a share of the lines,
the root of that share counts, as the finished picture shows more than one frame draws.
`CullDistance` and an `ImpostorDistance` above zero do not move, and a level that would
start behind that `ImpostorDistance` is left out.
A plant between two levels is drawn as both, each with the pixels the other
leaves, so nothing pops. One that ends at its `CullDistance` loses whole leaves instead,
the same ones wherever the eye is, so it does not break into single pixels.

A leaf of a low plant whose mesh says how open to the sky its foot and its tip are gets one
light where it is only a few pixels long, as much as its pixels had together. It needs a
`TexCoord` that runs along it from 0 to 1. Without that a meadow far off is black and
green specks, which change as the eye moves.

An orthographic or pseudo 3D camera shows a plant at one size from any distance, so
where it stands does not count. Every plant is as far away as a lens of 70 degrees
would stand to show the same height: 0.71 times `OrthographicSize`. Zooming in
brings finer levels, and moving the camera back does not change them.

Past its last mesh a plant is drawn as its impostor, one square that looks like the
plant from every side. That starts where the last mesh would have more triangles
than its size on the screen is worth, or at the species' `ImpostorDistance`, and
minus one never does it. A species whose impostor would not look like it, such as a
bare tree, keeps its last mesh. In the sun's middle and far maps it may still cast
the shade of its impostor. See [Impostors](IMPOSTORS.md#shade-alone). An impostor is as far away as
the middle of its plant, and its shaders must not write a depth of their own:
[The depth of a plant](IMPOSTORS.md#the-depth-of-a-plant) says why.

Mirrors, surface cameras, flat doorways and the pictures inside a wormhole's
mouth show plants too, culled and levelled for the eye that looks through them, down to the impostor, and
lit like the parts beside them. That costs one more cull and one more set of draws a picture,
and only in a frame that redraws the picture. A mirror whose plants move in the
wind is redrawn every frame.

The wind is the weather's at the camera, or half of what drives the clouds in a
world with no weather. Water ripples in the same wind, and a surface shader's
`Vertex` reads it as `v.Wind`, in metres a second. `Blow(v, root, height, lean, shake)`
there moves a vertex as the engine moves a plant's, in the same gusts. It leans a plant by `WindStrength` metres at 10 m/s and
shakes its leaves by `WindFlutter`. A plant's own wind weight scales both. A shadow sways
with its plant up to about 90 metres from the eye. Past that it stands still, so that the
sun's wide maps can be kept from frame to frame. [Shadows of the sun](SUN_SHADOWS.md) says
which there are and in what steps they follow the camera.

On a [planet](SKY_FROM_SPACE.md) the same wind goes round the ball with the clouds: X is east, and
Z is south at longitude zero. Each plant leans along the ground it stands on, as far as on flat land, near and far
and in its shadow. A wind that turns about an axis has two places where it cannot blow. For one from the west they
are the poles. Plants there stand still, and the wind rises to its full strength within 6 degrees of them. `v.Wind`
and `Blow` know nothing of the ball: they stay as on flat land.

A light wind moves leaves less far and also more slowly: at 3 m/s they shake about half as fast
as from 10 m/s on.

`Workspace.GlobalWind` is a wind of your own in metres a second, up to 100, in place of the
weather's. Only its X and Z count here. Use it when plants shake too much: at 1 m/s leaves hardly
move, 3 is a light wind, 10 a fresh one and 20 a gale. While it is zero the weather or the clouds
blow. Turn `Workspace.WindFromWeather` off and zero is a calm, in which every plant stands still.
Both are for the whole world and are saved. The server sets them for every player.

```luau
workspace.GlobalWind = Vector3.new(0, 0, 1) -- 1 m/s along z: calm plants, whatever the weather
workspace.WindFromWeather = false -- and none at all once GlobalWind is zero
```

They act on plants, on `v.Wind` in a surface shader and on the ripples of water. A sea that
raises its own waves by a `WindSpeed` keeps its wind, and so do the height of simulated waves,
cloth, particles and the drift of clouds: each has a setting of its own. Gusts go on from where
they are when a script or the Studio changes the wind little by little. Those of `Blow` start
elsewhere at once.

A species with a `BendStrength` above zero gives way to characters: a plant near
the feet turns about its root, away from them, and one right under them is pressed
down. A plant that stands up more than two metres is not laid over but parts: twigs near the
body swing to the side their stem is on and shake while the body moves. The stem stands fast
in the ground and the crown over the body stays. Between 1.2 and 2 metres a plant does some
of both. What they leave stands up again over about a second. At most 16 characters
bend the plants of a view, the nearest within 60 metres of the camera, and the last
of them do so faintly, so none stops with a jump. Feet above the plant, or a floor
below it, do nothing. An impostor does not bend, so a plant stands upright by the
distance at which it begins to fade into one. This is the picture's alone: it is worked out for each view on
the graphics device, and the world, its saves and other machines never hear of it.
A script that asks for a plant's place gets the one it grew in.

### Trails

`TrailSeconds` makes a species remember. Whoever goes through it leaves a way that others
can see and follow: the plants lie along the direction of travel, flat where the body went and
brushed outwards at its sides. For about a third of the time the trail stands, and then
it rises. No two plants beside each other rise at the same moment. A way that is walked again
is pressed harder and stands up to three times as long. 0, the default, keeps no trail.
`VegetationLayer.TrailSeconds` gives it to all that grows in a layer.

With a trail in the world, things press plants too: every unanchored part
that moves within 60 metres of a viewer, at most 32 things, the near and large ones first. Parts of one
model that touch count as one thing. A log that has come to rest still holds down what it lies on.
An anchored part presses nothing, but a character does, even one that a script puts from place
to place: it is found by the `RootPart` of its `Humanoid`.

```lua
local vegetation = game:GetService("VegetationService")
species.TrailSeconds = 90
-- A landing, a blast, a monster that has no body. Radius up to 32 metres, strength 0 to 1.
vegetation:Trample(Vector3.new(4, 0, -12), 3, 0.8)
-- How trodden a place is, 0 to 1. Something that tracks can follow the highest.
print(vegetation:GetTrample(Vector3.new(4, 0, -12)))
```

```js
const vegetation = game.GetService("VegetationService");
species.TrailSeconds = 90;
vegetation.Trample(Vector3.new(4, 0, -12), 3, 0.8);
print(vegetation.GetTrample(Vector3.new(4, 0, -12)));
```

Each machine follows who moves in its own copy of the world, so nothing is sent for a walk. What a server
script presses goes to every player, the last 32 presses, and what a client script presses stays with
its own player. Someone who joins sees those presses at the age they have, and no walk from
before. A trail is not saved.

- Round a planet feet, things and `Trample` press the ground where they are, on every side of it.
  `Trample` takes a place on the ground, as everywhere, and a disc lies in the slope of the planet there.
- A world remembers the last 8192 strips of about 0.75 metres, some six kilometres of ways. They
  are kept from the world's own zero, so a trail stays in its place when `WorldOrigin` moves,
  and it is there again when the camera comes back.
- Trails show up to about 115 metres from the camera, where the plants themselves have not
  yet become impostors. An impostor stands upright.
- A floor above or below by more than about a metre and a half is another floor.
- `GetTrample` answers for the plants with the longest `TrailSeconds` of the world.
- A trail that stands or rises costs no upload. How far each plant has risen follows from the
  clock. Someone who walks sends a few pages of 4 KiB, 1.5 times a metre.

A view that builds its picture up over several frames, such as one with an
`upscale` node, draws the camera's plants once more in the `velocity` node to say
how far the wind and the characters moved them. A level whose plants move less than a twentieth of a
pixel between two frames is left out, so a distant wood costs nothing there.

## What is not there

- Plants have no object, semantic or part identifiers in captured planes.
- A pipeline whose scene pass is the `forward` node draws no plants. The
  `foliage` node needs the G-buffer.
- A surface camera with a tag filter shows no plants, which have no tags.
- A captured metalness plane shows how much light a leaf lets through, which
  travels in that channel. `surface-planes.glsl` says how the two are told apart.
- A mesh stored packed cannot be a plant.
- A plant's shadow from the sun is whole until the plant has faded out at its
  `CullDistance`, and ends with it.
- Plants cast shadows from the sun, not from local lights. The sun's maps hold those
  within `Lighting.ShadowDistance` of the camera, 512 metres unless the world says
  otherwise and 4096 at most, and their shade thins out over the last fifth of it. In a
  frame whose rays light the picture the maps end at 512 metres, and rays show the rest.
