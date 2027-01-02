# Vegetation

Plants grown from recipes: trees, shrubs, ferns, grass, flowers, moss, cacti and
mushrooms, placed where the climate suits them.

## The parts

| Part | Where |
|---|---|
| What a species is | a recipe: numbers in JSON, built in or in a `VegetationSpecies` |
| Where plants may grow | a painted surface mask, or `Workspace.Terrain` |
| What grows there | a `VegetationLayer` instance: a biome or species, a seed, a climate |
| The plants themselves | made by each machine near its viewers, never saved or sent |

A saved world holds the recipe and the layer, a few hundred bytes. Every machine
that has them grows the same plants in the same places.

## Growing a layer

```lua
local masks = game:GetService("MaskService")
masks:Fill(workspace.Hill, "Meadow", 1)

local layer = Instance.new("VegetationLayer")
layer.Mask = "Meadow"
layer.Biome = "Meadow"
layer.Temperature = 15
layer.Moisture = 0.5
layer.Parent = workspace
```

`Biome` names a built-in set, see [Biomes](#biomes). `Species` lists names separated by commas and
is used in place of the biome. A layer grows at most 48 species in one place. With `Mask`
empty the layer grows on the generated terrain, see [On a planet](#on-a-planet) for a round one. On smooth terrain, digging
or heaping up the ground grows only the plants there again.

The weight of the paint is the share of a full stand that grows: a mask at 0.25
carries about a quarter of the plants a mask at 1 does.

Painting or erasing the mask grows only the ground under the brush again. So does
changing a species: only the layers that use it grow again.

Paint lies on the triangles a part has when it is painted, and a mesh from a file is a box
until its file is read. So paint it once a ray meets its real shape, as
`WildForest/libraries/ForestFall` does. Plants that already stand there move to the new shape.

A script may move, turn or resize the painted parts. Plants stand on ground that
rests:

- A part that jumps to another place keeps its plants where they were for up to
  half a second, and then they grow where it is now.
- A part that keeps moving loses its plants, trunks too, until it has been still for
  a fifth of a second. A lift grows grass at each stop, and a raft that never stops rocking
  grows none.

Only the chunks such a part left or came to grow again. For plants that ride on a
part, put a `FoliageField` on it and set the field's `CFrame` with the part's.
`VegetationService:Refresh(layer)` still grows a whole layer again.

## Climate

Three smooth noise maps give every place a temperature, a moisture and a
fertility. The layer sets their middle, how far they vary and how wide the regions
are (`ClimateScale`). Then the ground changes them:

- It is colder higher up, by `LapseRate` degrees for each 100 metres. The default,
  0.65, is that of real air. Raise it to give a small hill a tree line.
- A slope that faces +Z, which is south, is warmer and drier. One that faces away
  is cooler and damper.
- Steep ground loses soil and water. On generated ground a gully gathers what the
  ribs beside it lose, so a mountain's trees stand in its gullies and leave bare rock
  between. Digging does not change this.
- Ground just above `WaterLevel` is wet. Nothing but water plants grows below it. The
  same holds beside and in the rivers and ponds of a smooth terrain.

Each species has a niche for temperature, moisture, fertility, slope, light and
distance from water. A niche is four numbers: nothing grows outside the first and
the last, and it grows best between the middle two. The place picks a species by
how well it suits each one, how abundant each is, and a patch map that makes a
species gather in groups. `SizeVariation` says how much smaller or larger a plant may
be: a tree by itself, ground cover mostly together with what grows around it, in clumps
a metre or two wide that also differ a little in green. A species with `Form = "Grass"`
and `Leaf = "Lobed"` grows round leaves in a low rosette instead of blades, as Coltsfoot
does.

Trees are placed first, then shrubs, then ground cover. A plant too close to one
placed before it gives way, and a crown shades what is under it, so ferns and moss
stand in a wood and grass in its clearings.

`VegetationService:SampleClimate(layer, position, normal)` tells what a place is
like, and `GetGroundColor` gives the colour its ground cover has. Use the second
to tint the ground, so the grass does not end at its roots.

## Biomes

Each has trees or bushes, smaller plants and ground cover of its own. Those of a planet are chosen
so that you can tell where you are by the outline of the trees alone:

| Biome | What tells it apart |
|---|---|
| Boreal Forest | Spruce, Pine and Birch over heather |
| Cold Steppe | a lone low Steppe Elm, Sagebrush, Steppe Fescue, Tussock Grass |
| Desert | Saguaro, Joshua Tree and Quiver Tree, tufts of leaves on bare arms, patches of Golden Barrel in open sand |
| Dry Scrub | Olive, Stone Pine, Dragon Tree and Juniper with Lavender and Rock Rose |
| Dry Tropical Forest | Bottle Tree, Baobab and Flame Tree, wide stems and flat red crowns |
| Meadow | grasses and flowers, copses of Oak and Birch on a planet |
| Rain Forest | Kapok and Strangler Fig on roots like walls over Meranti, Mahogany and Tree Fern |
| Savanna | Umbrella Thorn, a flat roof on a forked stem |
| Temperate Forest | Oak, Beech, Birch and Pine |
| Temperate Rain Forest | Redwood, Hemlock and a mossy Bigleaf Maple over Sword Fern |
| Tropical Shore | Palm, Mangrove and Screw Pine on stilts |
| Tundra | Wind Spruce bent over, Dwarf Willow, Dwarf Birch, Cotton Grass, Reindeer Lichen |
| Wetland | Swamp Cypress with a flared foot, Willow, Bulrush |

Nothing grows on Ice. `VegetationService:GetBiomes()` lists them all with their species. Desert,
Meadow, Savanna, Tropical Shore and Wetland have fewer species on flat ground than on a planet.

## Species of its own

A world can have plants no other world has. Two numbers of a layer do it:

```lua
layer.Biome = "Planet"
layer.Invented = 0.5 -- half of the species of every biome are the planet's own
layer.Strangeness = 0.1 -- how far they are from what Earth has
```

- `Invented` goes from 0, the default, to 1. That share of a biome's trees, shrubs and flowers gives its
  place to new species, each as common as the one before it and as close to its neighbours, so no
  biome has more kinds than it had and a closed forest stays closed.
  Grass, moss, dead wood and leaf litter stay.
- Which ones go and what comes follows from the `Seed` of the `TerrainPlanet`, and on flat ground from the
  layer's. Two planets of one world have woods of their own, and two of one seed the same.
- Only the two numbers are saved and sent. Every machine works out the same species from them, trunks and
  all. `GetPlantsNear` gives their names and `GetRecipe` their recipes.
- What `Species` lists stays as you wrote it. A `VegetationSpecies` with the name of an invented one
  changes that one.

`InventRecipe` makes one up for a biome, to change it or to choose it yourself:

```lua
local vegetation = game:GetService("VegetationService")
local names = {}
for number = 0, 5 do
	local recipe = vegetation:InventRecipe("Rain Forest", { Seed = 42, Number = number, Strangeness = 0.4 })
	vegetation:SetRecipe(recipe.Name, recipe)
	table.insert(names, recipe.Name)
end
layer.Species = "Rain Forest: " .. table.concat(names, ", ")
```

- The same seed, biome and number give the same species on every machine, to the bit. A stand
  of six takes some microseconds to make up, and nothing has to be sent.
- Numbers 0 to 5 make one stand: trees first, then shrubs, then ground cover. Higher numbers go through
  the three again.
- The biome bounds the plant. Cold gives needles and narrow crowns, dry gives small leaves and stout
  stems, wet and warm gives height and wide leaves. The size of the stem, the crown, the leaves and the
  spacing follow from each other.
- `Strangeness` goes from 0, the colours and outlines of Earth, to 1: leaves of any colour and crowns
  that nothing here has. Height, spacing and niche stay as they are.
- `InventRecipe` stores nothing. What it returns is a recipe like any other, so change what you like
  before `SetRecipe`.

## Trees to the horizon

`ViewDistance` is for everything with a stem, and 400 metres is much for it.
`FarDistance` carries the trees alone further, up to 4096 metres. It starts at 1000. At 0
it is off, and then the smallest trees are gone at a little less than half of
`ViewDistance`.

```lua
layer.ViewDistance = 300 -- shrubs, and the trunks one runs into
layer.FarDistance = 4000 -- the trees of the canopy
```

```js
layer.ViewDistance = 300;
layer.FarDistance = 4000;
```

They are the same trees. One you see from three kilometres is the one you reach, with
the same turn and tint, and nothing changes hands on the way. Trees are drawn as
pictures of themselves once they are small, see [Foliage](FOLIAGE.md). Past 768 metres
generated ground under them is read eight metres apart, which can set a trunk up to a
metre too high or low until you come nearer.

Shrubs and ferns come and go at the edge of `ViewDistance` as a camera moves. More than
96 metres away they wait up to two seconds and change together, because every change has
the wide shadow maps of the sun drawn again. What you clear or edit shows at once.

- Only species whose `Stratum` is `Canopy` are drawn far off.
- A layer with a `Mask` has them wherever it is painted. Bare ground costs nothing.
- Small trees end first, so the wood thins out towards the end and has no edge. Behind
  it a `TerrainLayer` with a `From` and a `CrownSize` goes on to the horizon, see
  [Smooth terrain](SMOOTH_TERRAIN.md).
- A clearing or a hole that is dug takes far trees too.

## On a planet

A layer without a `Mask` grows on the ground of a round planet as it does on flat ground.
Every plant stands along the up of its place, trunks too.

```lua
local layer = Instance.new("VegetationLayer")
layer.Biome = "Planet" -- every biome, where the planet has it
layer.Parent = workspace
```

`"Planet"` grows the species of whichever biomes the place has. The planet decides them from
its own warmth, moisture, slope, rock and height over the sea. The 14 biomes are Ice, Tundra,
Boreal Forest, Cold Steppe, Temperate Forest, Temperate Rain Forest, Meadow, Dry Scrub,
Desert, Savanna, Dry Tropical Forest, Rain Forest, Wetland and Tropical Shore. A place has a share of
each, and the shares add up to 1:

```lua
for name, share in workspace.Terrain.Aurelia:GetBiomeAt(position) or {} do
	print(name, share)
end
```

Towards a border the one biome's plants get fewer as the next one's get more, over some
hundred metres. There is no line. Round a lake Wetland or Tropical Shore grow less the further its
water is, up to a kilometre or two away. Another `Biome`, such as `"Desert"`, grows only where the
planet has that biome. `Species` names your own, one list for each biome:

```lua
layer.Species = "Savanna: Acacia, Sedge; Desert: Agave"
```

A biome you do not name keeps its built-in species. A list without a biome before it grows
wherever each species likes the climate.

How trees stand follows the biome, for your own species as well:

- Forests are closed. Towards open land they break up into copses.
- A Meadow and a Wetland have copses with open land between them.
- Savanna, Cold Steppe, Dry Scrub, Desert and Tropical Shore have trees all over, in loose groups some
  100 metres apart.
- Tundra has none, only shrubs and what is lower.
- Where two biomes meet, each has as many trees and shrubs as its share of the place. One with less than a
  fifth or so has few of them, and under a tenth none. Its grass still mixes in.
- Shrubs stand in thickets some 50 metres wide with few of them between, closer together than their
  `Spacing` says, so that there are as many in all. Desert has half as many, and wide stretches of sand.
  Those with a `Spacing` of 1 metre or more gather in bushes of three to eight that touch.
- On a Tropical Shore about half of the beach is bare, in stretches some 200 metres long.

Trees of one kind gather in groves of 100 to 200 metres. A tree whose `Spacing` is 12 metres or more
stands by itself between the others, over the roof of the wood. A list without a biome keeps to
none of these but the groves.

What differs from flat ground:

- `Temperature`, `Moisture`, their variation, `LapseRate`, `ClimateScale` and
  `WaterLevel` do nothing. The planet has a climate and a sea of its own.
- The limit of 48 species is for one place. A whole planet may have more.
- Nothing grows in the sea, in a lake, in the bed of a river, where somebody dug or heaped up the ground, or
  where it is painted. An edit takes the plants on it and moves no other.
- The slope towards the equator is the warm one.
- Leaves take on some of the colour that `LushColor`, `DryColor`, `MossColor` and `ColdColor` give the ground of a
  place: 0.6 in a shrub, half in ground cover, or a species' `GroundTint` where that is more. Otherwise low plants of
  another green look like stones from the air. One shrub in some twenty keeps more of its own colour. Trees keep
  theirs, but one that is yellower than its ground gives up half of that. Set the four colours to those of your
  ground, a little lighter.
- Trees of one kind stand together in groves up to some 200 metres wide, so a wood seen from
  above has patches and no speckle.
- Far trees are worked out ahead of an eye that flies, up to 1200 metres along its way.
  `GetStats(layer).NearestMissing` tells how near the nearest are that came too late.
- Density is by true area, so a wood is as dense at the corner of a cube face as in its
  middle.
- A species has fewer individuals, because each has a [far picture](IMPOSTORS.md#what-it-costs) and a view
  may take in three biomes. The trees of a biome have 11 between them, no species fewer than 3 or more
  than 6. A shrub has 2.

### From afar

Where the last plant of a layer ends, the ground of the planet draws on what stands there. Nothing has to be
switched on, and a flat world does not have it: there a `TerrainLayer` with a `From` and a `CrownSize` is the wood
behind the last tree, see [Smooth terrain](SMOOTH_TERRAIN.md).

- Past `FarDistance` a wood is crowns of the same size, colour and number as the trees near by, in the same
  copses and groves. Some kilometres off, where a crown is less than two pixels high, they melt into a colour on the
  ground, and that goes on into space.
- Crowns from afar are as dark as the `CrownShade` of the layer makes the trees near by.
- Past `GroundDistance` and `ViewDistance` the ground shows tufts of grass and shrubs. Reeds and sedge stand
  at the edge of the sea alone.
- Land steeper than 33 degrees has fewer trees and from 55 degrees on none. From 40 degrees on a far wood has the
  colours of the few kinds that hold on there. Grass and shrubs end between 25 and 40 degrees.
- It follows from the climate and the shape of the ground, and from what was done to them. Painted ground has none of
  it, nor has ground that was dug or heaped up by more than 0.35 metres, or from afar by more than a quarter of the
  width of the triangles there.
- What `Clear` took away stays away from afar where it is 8 metres in radius or wider, and so does a field of that size
  whose trees were felled one after the other. A single felled tree is back once you are past the last real one. One
  view shows the 16 places that look widest from its eye, and a mirror or a doorway as many of its own.
- Mirrors, doorways and wormholes show it as the eye would see it from there. Rays do not see it. A
  doorway that fills 2560 by 1440 pixels takes 0.5 to 1.5 ms more on an RTX 4090 with woods or shrubs in it, and
  nothing more where nothing grows.
- Beside real trees, from 350 metres up and 680 to 1400 metres away, its mean colour is within 6 of 255 in most biomes,
  with the sun ahead and behind, and within 9 in a Temperate Forest, a Temperate Rain Forest and a Rain Forest. From
  1000 metres up a Rain Forest is within 3, a Temperate Forest up to 15 too bright and a Temperate Rain Forest up to 13
  too dark.

Measured on 2026-12-31 on an RTX 4090 that other work shared, as time of the `terrain` pass at
1280x720. Low plants added 0.37 ms over a Meadow and 0.22 ms over a Savanna from 60 metres up, 0.14 ms in a Desert
from 12 metres, and 0.55 to 0.65 ms over a Tundra, whose shrubs are everywhere.

## Walking through it

Grass, ferns and flowers bend away from every character that walks through them and
stand up again behind it. Bushes up to about 3.5 metres, such as Hazel, part: the twigs near the body
swing aside and the crown stays. Trees, cacti and larger shrubs do not move. `Bend = false` turns it off for a layer and `BendStrength`, 0
to 1, says how far they go over. A species goes over by its `Flexibility`: meadow
grass lies down and an agave hardly moves.

```lua
layer.Bend = true
layer.BendStrength = 0.6
```

```js
layer.Bend = true;
layer.BendStrength = 0.6;
```

`TrailSeconds` lets the way through them be seen for that long, in seconds, and up to three
times as long where many go. It is 0 by default. A minute or two suits a game in which players
track each other. Things that move leave a trail as well, and scripts have
`VegetationService:Trample` and `GetTrample`. See [Trails](FOLIAGE.md#trails).

```lua
layer.TrailSeconds = 90
```

```js
layer.TrailSeconds = 90;
```

Each machine bends the plants it draws, so nothing is sent or saved.
[Foliage](FOLIAGE.md) says how many characters count and what that costs.

## Recipes

A recipe is JSON. Fields left out come from the built-in species of the same name,
or from the defaults.

```json
{
  "Name": "Blue Spruce",
  "Form": "Tree",
  "Stratum": "Canopy",
  "Crown": "Cone",
  "Leaf": "Needle",
  "Size": { "Height": 16, "Spread": 2.8 },
  "Leaves": { "LeafColor": "#5f7f78", "Evergreen": 1 },
  "Niche": { "Temperature": [-15, -6, 12, 19] }
}
```

| Field | Values |
|---|---|
| `Form` | `Tree`, `Palm`, `Shrub`, `Fern`, `Grass`, `Flower`, `Moss`, `Cactus`, `Mushroom`, `Log`, `Litter` |
| `Stratum` | `Canopy`, `Understory`, `Ground` |
| `Crown` | `Round`, `Cone`, `Umbrella`, `Column`, `Weeping` |
| `Leaf` | `None`, `Ovate`, `Lobed`, `Needle` |

A tree draws each leaf of its recipe as a spray, a twig of small ones. With a `LeafLength` of 0.6 or
more the spray is a fine one with about eighty leaves, so a wide crown closes with few triangles and
still shows small leaves.

What gives a tree its outline, beside `Crown`:

| Field | What it does |
|---|---|
| `Forks`, `ForkWays` | the stem splits so often, into 2 to 4 arms each time |
| `Swell`, `SwellHeight` | a belly in the stem, and how far up |
| `WindLean` | bent over by the wind, all of a species the same way |
| `Flatness` | branches and leaves lie level, so the crown falls into flat layers |
| `Tufted` | leaves gather at the ends of bare branches. On a `Moss` it makes a frayed cushion |
| `RootCount`, `RootHeight`, `RootReach`, `RootWeb` | roots above the ground: stilts at a `RootWeb` of 0, walls at 1 |
| `Moss` | moss on the bark, most on its upper sides and low down |
| `CrownVariation` | how much the crowns of one species differ in width, depth and green |

`Litter` is dead leaves strewn over a disc `Spread` wide: `BladeCount` of them, about `BladeWidth`
long, curled and folded up to `Height`. They are of three outlines, and go from `LeafColor` to
`LeafAccent`. A third is near `AutumnColor`, and another third is last year's, dark as earth.

The numbers are in groups. Studio's species editor shows each with its range and
what it does, and `VegetationService:GetRecipe(name)` returns all of them for any
species. Lengths are metres, angles are degrees, colours are `#rrggbb`.

A recipe may come from a stranger. It is read whole or refused with a reason: at
most 64 KiB, no unknown fields, and numbers outside a range are brought into it.

```lua
local vegetation = game:GetService("VegetationService")
vegetation:SetRecipe("Blue Spruce", { Form = "Tree", Crown = "Cone", Leaf = "Needle" })
vegetation:SetRecipe("Oak", { Size = { Height = 20 } }) -- every layer with oaks changes
```

`SetRecipe` stores the recipe as a `VegetationSpecies` in `ReplicatedStorage`. It
is saved with the world and sent to clients. A client script can store a species of
its own under a new name, for plants that only its player sees.

## One plant

`CreatePlant(species, options)` makes a `Model` with four levels of detail and a
trunk that is solid. `CreatePlantMesh` makes one level as an `EditableMesh`, to
change or to export. `Seed` picks the individual, `Age` runs from 0, a seedling, to
1, full grown, and `Season` from 0, spring, over 0.25, summer, and 0.5, autumn, to
0.75, winter.

## Harvesting

```lua
local picked = vegetation:Harvest(position, 2, layer, { Species = "Poppy", MaxPlants = 1 })
vegetation:Clear(blast, 12)
vegetation:Restore(layer)
```

`GetPlantsNear` works plants out from the layer and the paint, so a server that
draws nothing gives the same answer as a client. What was taken is remembered on
the layer, up to 1024 places, and is saved and replicated. Clearings, and recipes that
the engine or the server has, can only be changed on the server.

Working them out takes milliseconds. `{ Standing = true }` answers from the plants this
machine has grown round its viewers instead, in microseconds, so a script can ask every
step. Plants that are not grown yet or are out of reach are missing from it, and a server
has no ground cover.

`PlantsCleared` and `PlantsRestored` fire with `{ Layer, Position, Radius }`.
`LayerGrown` fires with `{ Layer }` when everything near the viewers stands.

## In Studio

Windows, Engine, Vegetation lists the world's layers with their plants, triangles,
memory and the time a chunk and a plant take to make. New layer grows on the mask
named beside it, and Grow again makes a layer afresh. Choosing a layer selects it,
so the Properties panel edits its climate and colours.

Below are the species the layer grows and an editor for one of them, with a picture
of the plant that follows each slider. A change reaches the world when the slider
is let go, as one undo step. Copy makes a species of its own, and Reset goes back
to the built-in one. Climate maps draws temperature, moisture, fertility and the
ground's colour around the camera.

## Servers and clients

A server grows no leaves. It keeps invisible cylinders for each trunk near a
character, in the same place as the tree each client draws. They follow a bent or forked stem, the
arms of a cactus, and roots that stand above the ground, up to three metres over the foot. A plant has at most 24. `Collide = false` on a
layer leaves trunks out. Every trunk a character can reach is there: trunks are
kept to 56 metres from a viewer.

The first trunks of a layer stand after 30 ticks, so that a world starts without waiting for
them. From then on the trunks of new ground stand 4 ticks after a character came to it, and
those further away have half a tick more for each metre, which is time enough for a body
that goes 120 metres a second. The tick follows from the distance alone and is the same on a fast and
a slow machine. A machine waits for a trunk only when somebody may touch it, and never
for a picture.

## Cost

- A plant has at most 60000, 24000, 7000 and 1400 triangles at its four levels, and
  only a leafy tree has more than 640 at the last.
  A layer draws each leaf once and shows both its faces. A plant from `CreatePlant` keeps
  a front and a back for each leaf, so it has more triangles than the same one in a layer.
- The two coarsest levels of a tree or shrub have a few large leaves, turned a little out
  of the crown to where a viewer on the ground stands. Turned further, they would hide the
  crown's far side: too bright with the sun behind the viewer and too dark against it.
  Needles are spikes there: each spray is two long spikes, turned half way, and all the
  way on a crown with the shape `Cone`, where the ground would show between the branches.
  The fronds of palms and ferns keep a few pointed leaflets, as wide as all those that are
  gone.
- The leaves of a tree are sprays: four corners that the shader cuts into a twig with nine
  small leaves. From the second level on they are boughs: two sheets of small leaves that lie
  any way, or the few large ones would look like the fronds of a fern. The crown shades as a
  ball, so it has a light and a dark side. Each leaflet of a fern is a spray at the two finest
  levels. Bushes have sprays from the third level on, and before that
  round leaves with a toothed rim, of four corners too. Needles are sprays at the two finest
  levels, a twig with smaller ones and needles on all of them. Further off the needles close to
  pointed twigs. Leaves narrower than 0.4 of their length, such as those of a willow, stay as they are.
  See [Painting a plant by its vertices](FOLIAGE.md#painting-a-plant-by-its-vertices).
- Branches grow unevenly, so a crown has clumps with gaps between them. Each leaf knows how
  much sky it sees through the others: leaves within a clump are darker and bluer, those at
  its edge lighter and yellower.
- No two trees or shrubs are the same green: each leans a little to yellow or to blue.
- Plain leaves have six corners at the two finest levels, where all of them fit. Six
  corners cover as much as four, so a rounder leaf costs triangles and no pixels.
- The ribs and veins of leaves, bark, and the damp foot of trunks are worked out in the
  shader (`foliage-detail.glsl`), without a picture or a cut-out edge. They fade into their
  mean before they are finer than a pixel. Bark follows `BarkBanding` and how dark
  `BarkColour` is: a pale one is smoother. Palms have the rings of old fronds.
- Trees change level at 1.4, 3.5 and 7.5 times their size, and an impostor takes over
  where a tree is 48 pixels wide. A level comes in leaf by leaf, and is whole before the first leaf
  of the other one goes.
  Bushes and ferns do too, but none before the grass
  round them, at 8, 20 and 38 metres.
- Crown leaves are lit as they grew, so the crown shines against the sun as it does close
  by. A species with a `LeafWidth` under 0.45 or with three stems or more is lit by the way
  its leaves lie: its coarse levels show less bark, and would be too bright.
- A coarser level drops twigs. Its leaves are darker by the light those twigs took, so the
  crown keeps its brightness and its colour.
- As a tree goes away, it mostly keeps the light of its finest mesh within 5 %. The
  furthest off are willows with the sun in front, whose middle level is 11 % too dark and
  whose impostor is 9 % too dark.
- A plant is 32 bytes: every species has six individuals, [fewer on a planet](#on-a-planet), and each plant is one of
  them, turned, scaled and tinted. The graphics device picks the plants in view and
  the level of each.
- Trees and shrubs have a far picture for each of their six individuals, and one view has room for
  64 at a time. A biome of a planet needs 12 to 60, Temperate Forest the most, and a made up stand at most
  30, see [Foliage](FOLIAGE.md). Plants that find no room, as where two rich biomes meet, keep their coarsest mesh.
- `GroundDistance` sets how far grass and flowers reach. They thin on the way, and
  this is the number to lower first. Past it a terrain layer can stand on as slices with no
  plants: give it a `TurfHeight` and make `TurfFrom` the same distance, see
  [SMOOTH_TERRAIN.md](SMOOTH_TERRAIN.md). `DetailScale` moves the distances at which
  coarser levels take over.
- `FarDistance` holds about 10,000 trees for each square kilometre of closed wood, 32
  bytes each on the graphics device and twice that in memory.
  The 1000 metres it starts at cost 0.3 ms at 2560x1440 on an RTX 4090 and 2.5 MB, in a
  Temperate Forest on hills that covers all there is to see.
  On the `Island` demo's valley, with trees to 4 km at 2560x1440 on an RTX 4090, the
  `foliage` pass takes about 3 ms, where without them it takes under 0.1 ms.
- `CrownShade` darkens crowns as their own leaves would and takes the light of the sky
  from what is under them, 0 to 1, and starts at 0. A change is told to the plants that
  stand and grows nothing again. See [Foliage](FOLIAGE.md).
- Work runs on the job workers and is published a few chunks at a time, nearest
  first. In front of a viewer who goes faster than about 20 metres a second, chunks are
  grown up to 96 metres ahead.
- A viewer near a mouth of a wormhole has plants round the mouth it leads to as well, as far
  as the way there leaves of each distance. So they stand before anybody comes out of it.
- Layers of a world that grow the same species with the same `Seed` hold its meshes once.

`GetStats(layer)` counts chunks, plants, triangles, bytes and milliseconds. Its
`Undrawn` is above zero when a layer asks for more plants than can be drawn.
`just bench suite.engine.vegetation.bench` measures growing and placing.

How much a coarser level covers, of what the finer one covers where it takes over: the
mean of eight plants from four sides, at age 0.54 (young) and 1 (grown).
`a plant covers as much where its coarser level takes over` in `tests/Growth.cpp` keeps
each of these between 78 and 122 %, with four plants from one side. It looks at the
plants on the ground too: they keep 81 to 118 % at 20 and at 38 metres.

| Species | 2 of 1, young | 2 of 1, grown | 3 of 2, young | 3 of 2, grown |
|---------|---------------|---------------|---------------|---------------|
| Acacia  | 101 %         | 103 %         | 116 %         | 119 %         |
| Beech   | 100 %         | 99 %          | 110 %         | 113 %         |
| Birch   | 98 %          | 100 %         | 110 %         | 110 %         |
| Fern    | 91 %          | 94 %          | 106 %         | 108 %         |
| Gorse   | 94 %          | 92 %          | 95 %          | 94 %          |
| Hazel   | 100 %         | 99 %          | 107 %         | 111 %         |
| Oak     | 99 %          | 100 %         | 104 %         | 110 %         |
| Palm    | 79 %          | 90 %          | 89 %          | 87 %          |
| Pine    | 92 %          | 92 %          | 103 %         | 106 %         |
| Spruce  | 110 %         | 100 %         | 106 %         | 112 %         |
| Willow  | 116 %         | 109 %         | 104 %         | 109 %         |
