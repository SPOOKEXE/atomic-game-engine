# Smooth terrain

`Workspace.Terrain` makes ground from a recipe: a generator, a seed and a height.
With its `Smooth` property on, that ground is a signed distance field. Brushes and
scripts then dig caves and build arches in it, layers cover it by slope and height,
and it is drawn to the horizon.

With `Smooth` off nothing changes: the ground is the grid of chunks it always was,
and worlds saved before load as they did.

## Using it

1. Windows, Engine, Terrain. Tick `Smooth ground`.
2. `Edit terrain` selects the Terrain. Its properties have the recipe and, for smooth
   ground, `VoxelSize`, `Horizon` and `Detail`. `Enabled` puts
   the recipe's ground into the field. Without it, or without a generator, the ground
   is empty until something is built.
3. `New layer` for each thing the ground is covered with. Properties has where it grows.
4. Tick `Sculpt` and drag in the viewport.

| Mode | What a drag does |
|---|---|
| Raise | Adds ground made of the picked layer. |
| Dig | Takes ground away. Shift swaps Raise and Dig. |
| Smooth | Wears bumps down. |
| Flatten | Pulls the ground to the height where the drag began. |
| Paint | Changes what the ground is made of and not its shape. |

One drag is one undo step. Strokes are not sent to others in a team session.

## Properties of the Terrain

| Property | Default | What it does |
|---|---|---|
| `Smooth` | off | Makes the ground a field. |
| `VoxelSize` | 1 | Metres between two samples. Edits are kept at it, so a change stretches them. |
| `Horizon` | 4096 | Metres from the camera the ground is drawn. At most 500000. |
| `Detail` | 3 | How many of its own widths away a chunk is still drawn at full detail. |
| `RiverCatchment` | 0 | Square kilometres of land that make a stream. 0 is no rivers. See Rivers and ponds. |

## Layers

A `TerrainLayer` under the Terrain is one thing the ground is made of. A world has at
most 16. They lie over each other in the order of `Index`.

| Property | What it does |
|---|---|
| `Index` | Which layer it is, 0 to 15. A painted place stores this number. |
| `MaterialId` | A published material whose maps cover it. Empty is a plain colour. |
| `TileSize` | Metres that one copy of those maps covers. 4 to begin with. |
| `Color` | Its colour, times the material's colour map. The numbers are amounts of light. A colour picked on a screen comes out too pale unless each channel is raised to the power 2.2 first. |
| `Roughness` | Used where the material has no map of it. |
| `MinimumSlope`, `MaximumSlope` | Degrees from level it grows on. Past 90 is an overhang. |
| `MinimumHeight`, `MaximumHeight` | Metres above the world's zero it grows on. |
| `SlopeBlend`, `HeightBlend` | How wide the ends of those ranges are. |
| `MinimumTemperature`, `MaximumTemperature` | Degrees Celsius it grows in, on a planet. See Climate. |
| `MinimumMoisture`, `MaximumMoisture` | How wet it likes a planet's land, 0 to 1. |
| `TemperatureBlend`, `MoistureBlend` | How wide the ends of those two ranges are. 6 degrees and 0.15 to begin with. |
| `MinimumRock`, `MaximumRock` | How hard the rock under it is on a planet, 0 to 1. The ends are 0.2 wide. |
| `From` | Metres from the camera at which it starts to show. |
| `CrownSize` | Metres between the tree tops drawn on a layer with a `From`. 0 is an even cover. |
| `NearWater` | Metres from the edge of a river or pond that it covers, with the bed. The strip is narrower in some places and wider in others. At most 5. 0 is everywhere. |
| `Cover` | Share of the ground in its ranges that it covers, in patches. 1 is all of it. See Patches and trees. |
| `PatchSize` | Metres across one patch, 1 to 4096. The nearest power of two is used. |
| `UnderTrees` | How much of the light from above tree crowns stop where it lies, 0 to 1. 0 needs no trees. |
| `TurfHeight` | Metres that grass stands on it past the last real plant. 0 is none. See Far grass. |
| `TurfFrom` | Metres from the camera at which that grass is whole. It grows up over the two fifths before. |
| `TurfSize` | Metres between its tufts. |
| `TurfColor` | What its blades multiply the layer's colour by, to match the plants near by. |
| `Grows` | Off leaves the layer to brushes and scripts. |

The edges of a layer wander by some metres, so no contour line shows. Its colour is a
little lighter and darker in patches.

A material gives a layer its colour, normal, roughness, occlusion and height maps, or
the channels of a packed one. Its own shader or graph, metalness and glow are not used.
Its `SpecularFactor` says how strongly the ground reflects. At 1, the usual, that is half as
strongly as a part with the same material. Grass is not one smooth sheet and wants about 0.5.
Below 1 the ground also reflects less where it is seen flat on.
Rays find it as strong as it is drawn.
The maps lie on the ground from three sides, so a cliff is not smeared. No copy lies
beside itself: patches of the ground read the maps from different places, and on top
also turned. Where a copy is less than about 96 pixels wide on the screen, copies 8 times
as large take over from it, and 8 times larger ones from those, so a mountain far off
does not show the same stone again and again. On level ground the larger copies are paler
and softer. Bumps too small to see far off make the ground rougher there instead, so
it has no bright patch towards the sun. Where two layers meet, the height maps decide
which one shows, so grass fills the gaps between stones first.

A material's `Sparkle`, `Scattering` and `ScatterMap` come with it: grains of sand flash in the sun. See
[LIGHT_SCATTERING.md](LIGHT_SCATTERING.md).

A layer without a material is its plain `Color`. Until the maps of a named material arrive,
and where it was never published, the `Color` tints a plain brown of the usual brightness
of ground instead.

The `Island` and `Oasis` demos wear the ten materials of [shared/assets/image/ground](../../builtin_demos/shared/assets/image/ground/README.md):
grass, the floor of a wood, stones, sands and rock. They are image graphs, the build bakes them, and
nothing has to be downloaded. Any world of a program that ships them can name one, such as
`demoassets/shared/image/ground/meadow.amat`.

`scripts/assets/fetch-materials.py` downloads others that are free to use, such as those of Poly Haven, and
`contentimport` puts them into your content store:

```sh
just build contentimport
python3 scripts/assets/fetch-materials.py --out ~/Documents/atomic-game-engine/cdn/raw \
	--sources polyhaven --names leafy_grass,aerial_rocks_02
.cache/build/dev/tools/contentimport --publish
```

`From` is for what is a thing near by and only a colour far off. A forest of
`FoliageField` plants with a dark green layer behind it, `From` the distance where the
plants thin out, goes on to the horizon. A `VegetationLayer` with a `FarDistance` carries
the single trees out to four kilometres; there the layer can start nearer, where a tree is
a few pixels and one sees the ground between it and the next. Set `CrownSize` to about the distance between two
trees, and the layer is a closed wood of tree tops with dark gaps between them, without
the bare patches other far layers have. Give it the slopes and heights the plants grow
at, or it paints a wood where none is. The tops are shading only, so the edge of a hill
stays smooth. They fade to their mean brightness before one is as small as two pixels,
and close by where the eye looks along the ground and not down on it.
Stands some hundred metres wide differ in their green and in how dark they are.

### Patches and trees

A hill of one layer looks like a lawn. A second layer of the same material with another `Color`, a `Cover` of 0.4 and a
`PatchSize` of 64 lies over it in patches of dry grass, a third of 32 metres makes damp hollows, and bare earth or scree
can come through on a slope. Each `Index` has patches of its own, so two layers do not keep to the same places. Where a
patch is smaller than a pixel, the ground has the layer's share of its colour.

```lua
layer.MinimumSlope = 35    -- scree
layer.Cover = 0.5
layer.PatchSize = 16
```

`UnderTrees` brings a layer to the ground below crowns and nowhere else, such as leaf mould in a wood. At 0.3 it begins
where the leaves overhead stop about a third of the light that comes straight down, and only where crowns stand together
over some 24 metres, so a lone tree keeps its grass. Crowns count that belong to a
`VegetationLayer` or a `FoliageField` species with a `CrownShade`, for 256 metres round the camera and from about two metres above the ground. Rays
know no crowns, so light that bounces off such ground has the colour of the layer under it.

### Far grass

Plants of a `VegetationLayer` end at its `GroundDistance`, and past it a meadow is bare paint. With a `TurfHeight` the
layer stands on there as grass with no plants: the ground itself is drawn some times more, each time higher, with only
the tufts that reach there. That costs triangles of the ground, and past the distance where the grass is under a pixel
high it costs nothing.

```lua
layer.TurfHeight = 0.6                 -- metres, a little under the real grass
layer.TurfFrom = green.GroundDistance  -- where the real grass ends
layer.TurfSize = 0.8
layer.TurfColor = Color3.new(0.62, 0.85, 0.6)
```

Its blades have the layer's own colour. Where the plants near by are darker or greener, `TurfColor` closes the step.

Mirrors, doorways and the pictures inside a wormhole's mouth show it too. It begins `TurfFrom` metres of way from the
eye, so it has the same place before a camera goes through a mouth and after.

## Rivers and ponds

`RiverCatchment` digs beds into the `Island` and `Isles` recipes: where the rain on that many square
kilometres comes together, a stream begins. With 2 the island of seed 7 has about 4,800
km of them, from the mountains to the sea, and 390 ponds. Fewer square kilometres are
more and smaller streams. A stream gets wider with the land it drains and joins larger
ones. It runs downhill everywhere, falls where the land is steep, and ends in the sea or
in a pond. Along its way it is wider here and narrower there, with high banks where it is
narrow, and the valley under a fall opens downstream. On level land it swings from side to
side, about once in eleven of its widths. Other recipes have no sea all round, so they have
no rivers.

Islands of a few kilometres want small streams: 0.08, which is 8 hectares, gave six islands of
2.4 km 12 to 17 streams each, 4.5 to 7.0 km in all, with 4 to 15 falls and 1 to 3 ponds. The least
is 0.02.

The beds are dry until a `WaterBody` with the `Shape` `Terrain` fills them all.
`docs/engine/WATER.md` has its settings. Far off the ground is drawn too coarsely to hold a
bed, so there the river is painted on it in the colour of that body, until a pixel covers a
hundred metres of ground and it fades out. The change is at 34 times `Detail` times the
width of the river, so a creek of 4 metres has real water for about 400 metres with a
`Detail` of 3, and the widest rivers have it for 3.7 km.

A `TerrainLayer` with `NearWater` puts gravel or sand in the beds and along the banks.
Plants of a `VegetationLayer` keep out of the water, all but those that like it, such as
`Bulrush`. Rays of the ray traced looks do not know the banks: a mirror shows the layers
that would be there without a river.

The network is worked out from the recipe when it is first needed, on worker threads, and
kept as long as anything uses it. Every machine makes the same one, whatever its
processor or its build, so nothing of it is sent. A world that opens waits for it. With
a new `Seed` the old ground stays until the new one is ready.

Measured 2026-12-24 on a busy 12-core desktop, engine sources at `-O2`, seed 7 with a
`RiverCatchment` of 2: 0.9 s on 6 workers, and 24 MB kept. In a `dev` build it is 4 to 6 s.

## Islands

The generator `Isles` makes islands of a few hundred metres to several kilometres. Each
`TerrainIsland` under the Terrain is one of them, and several make an archipelago. Without
any there is one of the default numbers, about 2.4 km across and 260 m high.

```lua
local ground = workspace.Terrain
ground.Generator = "Isles"
ground.Smooth = true
ground.RiverCatchment = 0.08
local island = Instance.new("TerrainIsland")
island.Seed = 7
island.Radius = 1200
island.Height = 260
island.Mountains = 0.7
island.Parent = ground
ground.Enabled = true
```

| Property | Default | What it does |
|---|---|---|
| `Position` | 0, 0, 0 | Its middle. Y is not read: the sea is at zero. |
| `Seed` | 1 | What makes two islands of the same numbers different. |
| `Radius` | 1200 | Metres from the middle to the shore, on average. 150 to 6000. |
| `Height` | 260 | Metres of its highest land. 5 to 2000, and no more than `Radius`. |
| `Mountains` | 0.5 | 0 is rounded hills all over, 1 is steep land along a few ridges with plains round it. |
| `Ruggedness` | 0.45 | How deep gullies cut, how steep slopes get and how much rock stands out. |
| `Coast` | 0.55 | 0 is a round shore. 1 is bays, capes, stacks and skerries. |
| `Cliffs` | 0.4 | The share of the shore that is cliff and not beach. |
| `Beach` | 26 | Metres from the water to the back of a beach. Past 8 it has dunes. |
| `Lowland` | 0.3 | The share of the land that is low and gentle, below about 9 degrees. The hills get the rest. |
| `Terraces` | 0.35 | How much harder some layers of the rock are. They stand out as steps with shelves over them. |

Rain is run over each island until its valleys have cut themselves, so valleys join, ridges
run between them, and some land half way up is level enough for a meadow. This takes 0.1 s to a
few seconds of one worker, once for each set of numbers. A moved island is not grown again. While
a changed one grows the ground stays as it was, and then changes at one stroke, so nobody
falls through. Every machine grows the same bits, and only the numbers are sent.

Islands that touch grow together. The sea bed shelves between others, and goes down to 46 m
far from land. A world has at most 64. `VerticalExtent` says nothing here, for each island has
its `Height`. `Isles` needs `Smooth`: the grid of chunks shows the default island alone.

Measured 2026-12-30 on a busy 24-thread desktop, engine sources optimised, one thread, the middle
of three runs: an island of 2.4 km grows in 0.34 s, and the height of one place costs 0.96 µs,
with or without streams, against 1.3 µs on the `Island` recipe. With 25 roads and 60 pads, what
three towns take, it is 1.6 µs where they lie close together.
`engine.scene.bench.terrain-ground` measures it.

## Roads and pads

A `TerrainRoad` under the Terrain is a way through the ground, and a `TerrainPad` is a level
place for a building. Both are part of the recipe, so they take no edited bricks, however long
a road is. They work on every generator, and follow the ground when it changes.

```lua
local road = Instance.new("TerrainRoad")
road:SetPoints({ Vector3.new(-200, 0, 40), Vector3.new(-60, 0, 0), Vector3.new(90, 0, 70) })
road.Width = 3.5
road.Layer = 5
road.Parent = workspace.Terrain
local pad = Instance.new("TerrainPad")
pad.Position = Vector3.new(-60, 0, 16)
pad.Size = Vector2.new(22, 14)
pad.Turn = 20
pad.Layer = 4
pad.Parent = workspace.Terrain
```

| Property of a road | Default | What it does |
|---|---|---|
| `Points` | empty | The same places as text, `x,z;x,z`. At most 1024. It bends smoothly between them. |
| `Width` | 4 | Metres. |
| `Blend` | 3 | Metres beside it over which the ground comes back to what it was, and more where it cuts deep. |
| `Grade` | 0.16 | The most it climbs, in metres a metre. Hills are cut and hollows filled for it. |
| `Wear` | 0.7 | 0 is paved with a clean edge. 1 is two wheel tracks with plants between, or one path where it is too narrow for wheels. |
| `Layer` | -1 | The `Index` of the `TerrainLayer` that covers it. -1 leaves the cover as it is. |

| Property of a pad | Default | What it does |
|---|---|---|
| `Position` | 0, 0, 0 | Its middle. Y is its height without `FollowsGround`. |
| `FollowsGround` | on | It lies at the mean height of the ground under it. |
| `Size` | 20, 20 | Metres along its own x and z. |
| `Turn` | 0 | Degrees about Y, as a part turns. |
| `Rounding` | 3 | Metres of the radius of its corners. Half its size makes it round. |
| `Blend`, `Wear`, `Layer` | 6, 0.5, -1 | As for a road. |

- Where a road reaches a pad it comes to the pad's height, and where two roads cross the
  narrow one comes to that of the wide one.
- A worn road that ends in the open gets narrow and runs out in the grass. End it within 5 m of
  a pad or another road, or set `Wear` to 0, and it keeps its width.
- A road stops at the banks of a river or a pond, for a bridge. `GetBridges` says where.
- Plants of a `VegetationLayer` keep off both. Trees and bushes stand up to 3 m away, by how far they
  spread, and grass grows in the ragged edge and between wheel tracks.
- A new road makes only the ground along it again. A world has at most 256 roads and 1024 pads.
- Points and places are metres from the world's zero, also after the world's origin moved.
  `SetPoints` and `GetPoints` take and give world points as other methods do.

## Planets

A `TerrainPlanet` under a smooth Terrain is round ground: a ball that can be walked on, dug and
built on, on every side, and seen from space.

```lua
local ground = workspace.Terrain
ground.Smooth = true

local planet = Instance.new("TerrainPlanet")
planet.Position = Vector3.new(0, -60000, 0)
planet.Radius = 60000
planet.Relief = 900
planet.Seed = 7
planet.Parent = ground

local above = planet:PointAt(35, 120, 2000) -- latitude, longitude, metres up
local place = ground:FindGround(above, workspace:GetUpAt(above) * -4000)
if place then
	ground:DigBall(place, 12, 2)
end
```

| Property | Default | What it does |
|---|---|---|
| `Position` | 0, -1000000, 0 | Its middle, in metres from the world's zero. |
| `Radius` | 1000000 | Metres from its middle to its zero height, 250 to 10000000. |
| `Relief` | 6000 | Metres the highest land without a map stands over the zero height. At most a fifth of `Radius`. |
| `Craters` | 0 | How thick craters lie on a body without a map, 0 to 1. See [Moons and asteroids](#moons-and-asteroids). |
| `Seed` | 1 | Another seed, another ball. |
| `Map` | empty | The baked map of its land. Empty is a ball of noise. See [below](#a-planet-that-waits-for-its-map) for what it is until the map is there. |

The rest of its properties are about its pull, sea, air and climate. See
[GRAVITY.md](GRAVITY.md#on-a-round-world) for how things fall and walk there.

- A Terrain with a planet under it has no flat ground. `Generator`, roads, pads and islands then
  do nothing, which the log says once. At most 8 planets count, and two that touch grow together.
- `Horizon` is not read. A planet is drawn as far as it can be seen, and `Detail` works as before.
- All brushes, `GetDistance` and `FindGround` work on every side. `FlattenBall` pulls the ground to
  the centre's height over the planet's middle.
- A dig costs about what it costs on flat ground: a ball of 4 m well under a millisecond of the
  tick. The first one at a place takes longer than those beside it, and more so in mountains. What
  bodies collide with is made on other threads and opens a tick later, in the same tick on every
  machine.
- A hole of 100 metres in a mountain is a tenth of a second of work and more. A script's brush of
  more than some 60 bricks of 16 voxels a side, a ball with a radius of 14 to 20 voxels by how it
  lies, is therefore worked out behind the ticks. It is in the ground 3 to 16 ticks later: all of it
  in one tick, and in the same one everywhere. What a script does next is as if it were there.
  `FindGround`, `GetDistance`, another brush there and the edits you save have it land at once. Its
  colliders then open one chunk a tick, nearest first, which for 100 metres is about 40 ticks. The
  old ground holds until then.
- `ReadHeights` gives zeros and `ReadWater` sixes, since a grid of columns has no place on a ball.
  Use `FindGround`.
- The heights and slopes of a layer count from the planet's zero height and from the up of the place.
  With several bodies each has its own.
- A planet with a radius under an 8192nd of its distance is not drawn as ground.
- No planet may reach further than 134217728 voxels from the world's zero along an axis.

### Moons and asteroids

```lua
--!strict
local moon = Instance.new("TerrainPlanet")
moon.Radius = 270000
moon.Relief = 7000
moon.Craters = 1
moon.Gravity = 3.27
moon.HasAir = false
moon.HasSea = false
moon.Position = Vector3.new(0, -270000, 0)
moon.Parent = workspace.Terrain
```

With `Craters` over 0 a body without a map is ground that nothing ever washed or blew over. Craters lie
on it from half its radius across down to some metres. Large ones have a flat floor, a slid wall and a peak,
and small ones are bowls. Old ones are worn, and young ones break them. 1 is as thick as they lie, and
0.5 leaves half of them out.

- From 20 km of radius on a body is a ball. Old lava fills some of its lowest land, and a few young
  craters have rays of dust. A smaller body is a lump, longer one way than the other, and grey all over.
- Without air the lava is dark and the rays are pale, in any layer. So one grey `TerrainLayer` is enough,
  and a Terrain without layers makes it by itself. `GetClimateAt` gives a `Rock` of 0 on lava, 0.5 on
  dust and 1 on fresh dust there, and a `Moisture` of 0.
- Beside a planet with layers, give the moon a `Temperature` that the planet never has, and a layer of
  dust with a `MaximumTemperature` over all the others.
- With air a body keeps its moisture and its climate, and has the craters alone.
- A height costs about twice as much as one of a baked map.
- An asteroid of up to 4 km of radius has chunks as fine as ground 2.5 times nearer, as its craters are its
  whole shape.

### A planet that waits for its map

A map may take seconds to arrive. Until then the planet that names it has no ground at all, on
any side, and nothing that depends on it is decided. When the map is there workers lay its rivers, a second
or a few once for each map, and the planet waits for those in the same way:

- Bodies that move and characters are held within a fifth of the radius and 64 m over the
  planet's zero height, and so is what a joint or a weld fixes to them. They keep their speed, and
  in the tick that has the map they go on. They end where they would have ended with the map there
  from the start, to the last bit.
- `FindGround`, `GetDistance` and `planet:GetClimateAt` return nil, and so does a line that would pass
  the planet on its way to other ground. A brush there changes nothing and returns false.
- The planet has no sea, lakes or plants, and the view shows no ground. Its air and its pull are there.
- What was built or poured on it is kept, and shows once it has ground.

Other planets of the world go on as usual, and so do flat worlds and planets without a `Map`.

A map that can never be read makes the planet a ball of noise, as if `Map` were empty, and
everything held goes on there. The log says so once for each map. No clock decides that, only
whoever runs the world:

- A server has every map it will ever have before the tick that asks: those of its content store are
  read as it starts, those that ship with it in the tick that names them. A name without a map is
  lost at once, so on a server nothing waits.
- A client that plays a world of its own, and Studio, know it when the source answers that it has no
  such file, when the file cannot be read or its kind is turned off, or when there is no source left
  to ask.
- A client of a server never decides it. The server sends with the planet whether its map is lost.
  If it is, the client has the ball of noise too, even with the map at hand. If it is not, the
  client waits until it has the map: its own character and the parts it owns then follow the server,
  and it shows no ground rather than other ground than the server's. If the client cannot read
  that map it stays so, and the log says it.

Cloth, soft bodies, strands and particles are not held. A map that is published later takes the
place of the noise at once, as any new `Map` does.

### Baking a map in Studio

A baked map gives a planet plates, mountains where they met, a climate, rivers and lakes. In
Studio select the planet and press Bake planet in Properties, or open Windows > Engine > Planet.

1. Set Seed, Plates, Land and Age. The world stays as it is while you try numbers.
2. Press Preview. It bakes 256 cells a face to look at and changes nothing. A seed is the same
   planet at every size, so the full bake has the coasts that you see.
3. Drag the globe to turn it, and use the wheel to come nearer. The buttons over it show its
   height, plates, climate, biomes or rivers, and under it stands what lies below the pointer.
4. Choose the cells along a face and press Bake. The planet gets the map and the numbers as one
   step of undo.

| Number | Range | What it does |
|---|---|---|
| Seed | 0 to 4294967295 | Another seed, another planet. |
| Plates | 2 to 64 | How many there are at first. Few give large continents. |
| Land | 0 to 100 % | Of the surface. |
| Age | 0 to 500 | For how many million years the plates move. |
| Cells | 256 to 4096 | Along each of the six faces. The map holds 8 bytes a cell: 201 MB at 2048. A bake of 4096 takes some minutes and 6 GB. |

- `Radius`, `SeaLevel`, `HasSea`, `Temperature` and `HasAir` count in the bake as well. Set them
  first: a map's heights are metres and do not grow with another radius.
- The bake goes on while you work or close the panel. In a world that plays, the map goes on the
  planet at Stop. A bake whose planet or project is gone is thrown away.
- The file is `planets/<name>-<number>.planet` in `baked/` of the local store. Publish the content
  to send it to players. Undo needs the older files, so Studio deletes none: delete them by hand.
  Nor does it clean up as a project is saved or closed, because all projects of the machine share
  that store and one cannot tell what another still names.
- `just planet-bake` makes the same file without Studio.

### Climate

Every place of a planet has a temperature, a moisture and a hardness of rock. A baked map brings
the moisture and the rock with it, and a ball without a map has them from noise. The temperature
comes from the latitude and falls by 6.5 degrees for each 1000 m over the sea. `planet:GetClimateAt`
reads the same three numbers in a script.

```lua
--!strict
local ground = workspace.Terrain

-- A colour as it is seen on a screen, as the amounts of light a layer wants.
local function light(red: number, green: number, blue: number): Color3
	return Color3.new((red / 255) ^ 2.2, (green / 255) ^ 2.2, (blue / 255) ^ 2.2)
end

local desert = Instance.new("TerrainLayer")
desert.Index = 0
desert.Color = light(203, 178, 139)
desert.Parent = ground

local meadow = Instance.new("TerrainLayer")
meadow.Index = 1
meadow.Color = light(114, 126, 76)
meadow.MinimumMoisture = 0.35
meadow.MoistureBlend = 0.2
meadow.Parent = ground

local snow = Instance.new("TerrainLayer")
snow.Index = 2
snow.Color = light(238, 243, 249)
snow.MaximumTemperature = -8
snow.MaximumSlope = 48
snow.Parent = ground
```

- A layer with a `Minimum` and a `Maximum` left alone grows in every climate.
- Flat ground has no climate. These properties do nothing there.
- A planet whose Terrain has no layers is covered by its climate: pale steppe, yellow savanna, sand,
  meadow, needles, leaves, red earth, dark jungle floor, tundra, beach, sea bed, rubble, rock, snow
  and ice. They are plain colours. `PlanetGround` of the `Planet` demo gives the same climates
  materials with stones, blades and leaves, so copy that for a planet somebody walks on.
- A border between two climates is at least some tens of metres wide, and ragged. Give it a wide
  blend, or a border of colour can be seen from space.
- Rays see the climate of the corners of the ground they meet, so a border in a mirror is a little
  smoother.

Measured 2026-12-30 with the engine at `-O2` and 1280x720 on a 24-thread desktop that was busy
with other work, on a ball of noise with a radius of 1000 km. The time is until the whole
picture is there. Coarser ground shows before that:

| Eye above the ground | Ground shows | At full detail | Chunks | Memory for ground |
|---|---|---|---|---|
| 1500 km | 0.3 s | 0.3 to 0.5 s | 50 to 75 | 5 MiB |
| 243 km | 0.2 s | 1.0 s | 351 | 20 MiB |
| 10 km | 0.4 s | 2.0 s | 1122 | 80 MiB |
| 2 m | 0.8 s | 3.8 s | 2446 | 120 MiB |

The same ball with a baked map, whose heights take longer to work out:

| Eye above the ground | Ground shows | At full detail | Chunks | Memory for ground |
|---|---|---|---|---|
| 243 km | 0.2 s | 1.0 s | 371 | 20 MiB |
| 10 km | 0.2 s | 2.3 s | 1433 | 120 MiB |
| 2 m over a sea bed | 0.4 s | 3.3 s | 2904 | 160 MiB |
| 2 m on a mountain | 0.4 to 0.5 s | 5.6 to 6.7 s | 3510 | 200 MiB |

Five counts tell what a planet costs, in the group Terrain: `planet.heights`, how many heights of
the land were worked out in a frame, `planet.height-time`, the nanoseconds for each with its share
of the mesh, `planet.levels-behind`, how many sizes coarser than it should be the ground under the eye
is, and `planet.behind-time`, for how many milliseconds that has been so. When it was so for a second
or more, the log says for how long and by how many sizes once it is over.
The fifth, `planet.rivers`, is how many cross-sections of its rivers are drawn as water.

An eye that flies fast and low goes without the finest ground, which it would have passed before it is
made. Each size of ground slides into the next, so none of this is seen as a jump.

## From a script

The methods are on the Terrain instance. Places are world points. They work on the
server, or in a world that is its own; a client cannot change the ground.

```lua
local ground = workspace.Terrain
ground.Smooth = true
ground:FillBlock(Vector3.new(0, -8, 0), Vector3.new(200, 16, 200), 1)
ground:FillBall(Vector3.new(0, 0, 0), 30, 1, 10)
ground:DigBall(Vector3.new(12, 10, 0), 9)
local above = Vector3.new(40, 500, 0)
local place = ground:FindGround(above, Vector3.new(0, -1000, 0))
```

| Method | What it does |
|---|---|
| `FillBall(centre, radius, layer?, blend?)` | Adds a ball. `blend` is the metres over which it melts into the ground. |
| `FillBlock(centre, size, layer?, blend?)` | Adds a box along the world's axes. |
| `FillHeights(corner, spacing, columns, heights, layer?, blend?)` | Adds ground with a top of your own. `heights` is a buffer of float32: metres over `corner`, `spacing` metres apart, `columns` along X and then row after row along Z. It only adds; a height of zero or less leaves the ground there as it is. Two grids side by side must overlap by one step, or a crack stays between them. |
| `DigBall(centre, radius, blend?)`, `DigBlock(centre, size, blend?)` | Take ground away. |
| `SmoothBall(centre, radius, strength?)` | Evens out bumps. |
| `FlattenBall(centre, radius, strength?)` | Pulls the ground to the centre's height. |
| `PaintBall(centre, radius, layer?)` | Changes the layer. Without one the layers' own rules hold again. |
| `FillWaterBall(centre, radius, blend?)`, `FillWaterBlock(centre, size, blend?)` | Paint water, which stays where it is put. See [Painted water](WATER.md#painted-water). |
| `DrainBall(centre, radius, blend?)`, `DrainBlock(centre, size, blend?)` | Take painted water away. They do not touch the ground, and digging does not touch the water. |
| `Clear()` | Puts back the ground the recipe makes and takes all painted water away. True when there was an edit to take away. |
| `GetDistance(position)` | Metres to the ground, negative inside it. Nil where a planet that [waits for its map](#a-planet-that-waits-for-its-map) may be nearer. |
| `FindGround(origin, direction)` | Where a line as long as `direction` meets the ground, or nil. |

Reading many places in one call, on any machine:

| Method | What it does |
|---|---|
| `ReadHeights(corner, spacing, columns, rows)` | A buffer of float32: the height of the recipe's ground with its rivers, roads and pads, without what brushes and scripts changed. A row along X after the other along Z. |
| `ReadWater(corner, spacing, columns, rows)` | The same places' metres from the edge of the nearest river or pond, below zero in it. 6 is 6 or more. |
| `TerrainRoad:SetPoints(points)`, `GetPoints()` | The points as a list of `Vector3`. Their Y is not read. |
| `TerrainRoad:GetPath()` | The middle of the finished road as a list of `Vector3`, one each 4 m or less, at its height. Empty for a road that is not under the Terrain. |
| `TerrainRoad:GetBridges()` | A list of `{From, To, Width, Water}`: where the road stops for water and goes on behind it, and the height of the water. |

On a planet both reads find nothing, see Planets. A read takes at most 4096 columns or rows and 2097152 places. These wait for islands and rivers that are
still being worked out.

A change answers false when the ground did not take it: `Smooth` is off, or the shape
is more than 256 voxels wide, or 1024 for `FillHeights`. `FindGround` reads the field, so it finds ground no
player is near, where a raycast finds nothing.

One `FillHeights` over 512 by 512 voxels takes about a third of a second on a server and adds some 3 MB to the place file
and to what a joining client is sent. A thousand by a thousand takes about a second and 12 MB, so call it while a place
loads, not in play. Put `corner` only as far down as the ground has to reach: what is solid far below is kept too.

A ball or block with no `blend` has an edge as sharp as a voxel is wide, a metre to
begin with. A `blend` of one voxel or more makes the rim round.

## What is saved and sent

The recipe with its islands, roads and pads, the layers, and the places somebody changed. A changed place is a
`TerrainRegion` under the Terrain, 32 voxels a side, which Studio does not list. A
stroke sends the regions it touched. Everything drawn or collided with is made from
those on each machine. Painted water has regions of its own beside those of the ground.

A world holds 65536 edited bricks of 16 voxels a side. On flat ground that is all there is, and every
client is sent all of it. A planet has more, see below. What a file or the wire holds
keeps to the limits a script has: a layer's numbers are brought into their range, and
a region that is broken, too far out or painted with a layer above 15 is refused.

### The edits of a planet

Only what was changed is ever kept: the rest of a planet comes from its seed or its map.

- **In memory.** A server keeps the 49152 edited bricks nearest to its players as `TerrainRegion`s, and at most
  65536. The others lie in `TerrainPack`s, one for each 128 voxels, on the disk where the host has a
  folder for its streaming cells. They come back before a player gets there.
  Somebody who is put down where the edits still lie in a pack is held in place, with all that moves
  there, until the ones within 64 m are back, a tenth of a second for one player and under a second when
  64 go at once. So nobody lands on the ground of before the edits, and no tick waits for the disk. A planet holds up to 4194304 edited bricks this way.
- **On the wire.** A client is sent the edits near its player and no others: more as it goes, and what it
  leaves is taken away again. Whoever joins has the nearest few in the first moment, and the rest
  follow, the nearest first, as fast as the connection takes them. Until a client has what is close to its
  own character, that character and the parts the player owns follow the server. How near is said by the rule that
  chooses how finely ground is drawn. With a `Detail` of 3 a hole somebody dug is sent from about 1.5 km, a site of 128 m from 12 km, and a crater
  of 1 km from 50 to 100 km.
- **In the place.** Packs are saved in the place file as they are, beside the regions. A file holds up to
  512 MiB, which is some 300000 dug bricks. A save of more is refused and leaves the file as it was.

`GetDistance` and `FindGround` see packed ground on the server. On a client they see what it was sent.

### Keep the edits yourself

A game that saves in a data store reads and writes regions, each a buffer under a key of its own.
This runs on the server:

```lua
--!strict
local DataStoreService = game:GetService("DataStoreService")
local ground = workspace.Terrain

local changed: { [string]: boolean } = {}
ground.RegionChanged:Connect(function(key)
	changed[key] = true
end)

-- Call it now and then, and when the last player leaves.
local function save()
	local batch = changed
	changed = {}
	for key in batch do
		local bytes = ground:ReadRegion(key)
		if bytes then
			DataStoreService:SetAsync("ground:" .. key, bytes)
		else
			DataStoreService:RemoveAsync("ground:" .. key)
		end
	end
	DataStoreService:SetAsync("ground:keys", ground:GetEditedRegions())
end

-- Call it once, before players come.
local function load()
	for _, key in DataStoreService:GetAsync("ground:keys") or {} do
		local bytes = DataStoreService:GetAsync("ground:" .. key)
		local good, reason = pcall(function()
			ground:WriteRegion(key, bytes)
		end)
		if not good then
			warn(`region {key} is lost: {reason}`)
		end
	end
end
```

A value of a data store holds 64 KiB. That is some 3000 keys, so a game with more of them keeps the list in
parts. `skills/atomic-terrain-water/examples/KeepEdits.server.luau` does that.

`WriteRegion` looks through every byte before it changes anything, so a buffer may come from anywhere. After a
`Clear`, throw the whole save away: `RegionChanged` tells of at most 65536 regions a beat.

## How it is drawn

`scene/terrain/TerrainSurface.hpp` makes a chunk's mesh: one vertex in each cell the
surface passes, one quad for each edge it cuts. Chunks of 32 cells form an octree
round the eye, and a chunk that is twice as far has cells twice as wide. Where two
sizes meet, both read the same samples, so the ground is closed, with no skirts.

The chunks are made on worker threads. A new set is shown only when all of it is
there, so an edit or a step never opens a hole. A frame sends at most 4 MiB of them.

The pixel works out which layers cover it, in `terrain-weights.glsl`. The four that
cover it most are blended, by `engine-ground.glsl`. The maps of all layers are copied
into two texture arrays, 1024 texels a side with up to 8 materials and 512 with more. That
is 85 MiB of device memory at most, and none in a world whose layers are colours. Layers of one
material with one roughness share their copy, so a meadow in four greens costs one.

Measured 2026-12-24 at 1920x1080 on the `Island` recipe with a `Horizon` of 120 km and 5
layers, engine sources at `-O2`, on a desktop GPU that other work shared. Milliseconds of
the GPU for drawing the ground, the middle of four runs:

| Camera above the ground | Layers are colours | Layers have maps |
|---|---|---|
| 1.8 m | 0.17 | 0.34 |
| 200 m | 0.32 | 0.57 |
| 2000 m | 0.26 | 0.54 |

The `terrain` node of a render pipeline draws it into the planes of the G-buffer
pass. Shadows, mirrors, doorways and wormholes draw the same chunks.

Ground casts the sun's shadow on ground up to 8 km from the camera, or up to `Horizon`
where that is less.

In a wide world the sun has a map of what is near the camera, one of the land about it
and one of all of it. The two wide ones draw each chunk in the shape of the next coarser
size, with about a quarter of the triangles. That is the shape a chunk slides to before
it is replaced, so chunks still meet without gaps. Each chunk keeps a second, short list
of triangles for it.

### Virtual texturing was measured and not built

Virtual texturing would keep the blended ground of each distant tile in a cached picture, a page, so that a pixel reads one
picture instead of blending every layer. Two smaller changes took most of its reason away:

- Materials are read at up to four places along a surface seen at a low angle ([Texture detail](TEXTURE_LOD.md)).
- `engine/ground` (`mono.engine/resources/shaders/engine-ground.glsl`) blends up to four layers and hides the repeat of
  their maps.

Measured on 2026-12-23 in the client: `dev` preset, RTX 4090, 1280 by 720, load average 51 to 66, a height field with four
materials. The time is the G-buffer pass on the GPU, the middle of three runs. "Simple blend" is the same ground with plain
layers.

| View | Simple blend, plain filtering | Simple blend, 4 places | `engine/ground`, 4 places |
|---|---|---|---|
| 20 m | 0.044 ms | 0.067 ms | 0.075 ms |
| 200 m | 0.037 ms | 0.046 ms | 0.061 ms |
| 2,000 m | 0.046 ms | 0.047 ms | 0.050 ms |
| Low, across the ground | 0.036 ms | 0.048 ms | 0.039 ms |

A page could save part of 0.05 to 0.075 ms. No stripes or repeated spots are left in the pictures for it to hide, and at
2,000 m all three versions look the same.

What pages would give, from a separate test program with a first version of them:

- The error against a finely sampled picture fell from 6.6 to 2.3 steps of 255 at 250 to 1,000 m.
- Far flicker fell by 40 to 50 %. It is small already: 0.51 of 255 at 200 m and 0.40 at 2,000 m.
- They held 60 to 377 MiB, by their resolution.

Look at this again when real terrain shimmers in motion at a distance, or when a surface blends many more layers than four.
Repeat the table on that terrain first.

## Collision

Each viewer and character has colliding chunks round it at full detail, out to the
Terrain's `ViewDistance`. They have the shape that is drawn near by.

- A world has at most 512 squares of 32 voxels that collide. With many viewers or a
  long `ViewDistance` the squares nearest to a viewer come first.
- Over one square, edits collide at up to 16 heights of 32 voxels. The lowest ones
  come first.
- A large brush reaches many squares. They are made over several ticks, the nearest
  first, and the old ground stays solid until the new ground is.
- Where somebody appears with no ground made yet, that square is made in the same tick.
- On a planet the squares are cubes, and up is away from its middle. The limit is 512 cubes, the
  nearest first.
- On a planet the ground round a camera without a character is made in the background, so a fast
  flight does not hold up the ticks. A raycast there may find no ground yet, and that is meant: what
  collides follows bodies and never a camera, or where somebody looks would decide what happens. Ask
  `FindGround`, which reads the field and needs no collider. Under a loose part or a character the
  ground is there before they can fall through.
- A character that new ground closes over is put on top of it. A loose part is not.

Measured 2026-12-23 on a 24-thread desktop that was busy with other work, engine
sources at `-O2`, on the island with one viewer:

| Brush radius | Squares made again | Ticks until all is solid | Longest tick |
|---|---|---|---|
| 4 m | 5 | 3 | 15 ms |
| 12 m | 8 | 7 | 15 ms |
| 40 m | 18 | 18 | 23 ms |

Ticks are the middle of 12 strokes, and physics may put a bake off to a later one.
The stroke itself is on top: about 3, 2 and 14 ms.

A 40 m brush that is dragged on every tick costs more: 30 to 35 ms in the middle and 57
to 70 ms for one tick in twenty. Use a smaller brush while others play.

## What it leaves out

- Sharp shadows of small things kilometres off. The sun's light is placed from the
  stored depth, which gets coarser with the distance. In a test with a thin roof and a
  thin wall 2 km off and a `NearPlane` of 0.1, 11% of their shadow was missing. With 0.5
  it was 2.4%, and at 500 m under 1% with either.
- Water that runs. Painted water stays where it was put, and the beds of rivers are dry until
  a `WaterBody` of the shape `Terrain` fills them.
- Rivers under or through what brushes build. A bed is cut into the recipe's ground, and
  edits lie over that.
- Roads and pads in rays. A mirror or a traced look shows the layers that would be there without
  them, on ground that has their shape.
- Bridges and tunnels. A road only says where a bridge belongs.
- Rivers, roads, pads and plants on a planet.
- Colliders for ground no viewer is near. Use `FindGround`.
- The shader or graph of a layer's material. Only its maps are read.
- The `Hills` and `Ridges` recipes are made on a square grid, and from high up `Ridges`
  shows it as straight lines. They stay as they are because saved worlds stand on them.
  Use `Island` for long views.
