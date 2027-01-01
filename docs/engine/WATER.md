# Water

Seas, lakes, rivers and floods that parts float on. What is drawn and what a boat feels come from one definition, so
they agree. The server owns the water: it moves levels, pushes parts and runs floods, and clients draw the result.

`builtin_demos/Water/Water.luau` shows all of it in one valley.

## Make some

In Studio, insert a `WaterBody` and set its `Shape`. From a script:

```lua
local lake = Instance.new("WaterBody")
lake.Shape = Enum.WaterShape.Ellipse
lake.Position = Vector3.new(0, 10, 0) -- the middle of the surface
lake.Size = Vector3.new(80, 6, 50)    -- 6 metres deep
lake.Parent = workspace
```

| `Shape` | What it is |
|---|---|
| `Ocean` | Everywhere at the height of `Position`. `Size.Y` is its depth. It has waves to 4 km from the eye and is flat from there to the horizon. In a world with a `TerrainPlanet` it speaks for the seas of planets instead. |
| `Rectangle`, `Ellipse` | `Size.X` by `Size.Z`, turned with the body about Y. |
| `Box` | A block of water with sides and a bottom, `Size` all round its middle, for a tank or water in the air. A `WaterVolume` begins as one, small and still. |
| `River` | A channel through its `WaterPoint` children, in child order. |
| `Terrain` | Every river and pond of the ground, where `Terrain.RiverCatchment` dug beds for them, and all water that was painted there. See Rivers and Painted water. On a planet, its lakes and rivers. |
| `Simulated` | A box of water that runs where the ground lets it. See below. |

Make the shape a little bigger than the hollow it stands in. The ground then cuts the shore, and the edge of the shape
is hidden under it.

Water moves in a running world. In a place that is being edited it is drawn, stands still and pushes nothing.

### A block of water

A `WaterVolume` is a `WaterBody` that begins as a cube of 8 m with the shape `Box`. Its `Position` is the middle of the
block, not of its surface. You see its top, its sides and its bottom, and what stands behind it through all of them. It
needs no ground, no bed and no walls: it can hang in the air. Parts float in it and leave it through any side, and a camera
may go in.

```lua
local tank = Instance.new("WaterVolume")
tank.Position = Vector3.new(0, 6, 0)
tank.Size = Vector3.new(12, 4, 8)
tank.Parent = workspace
```

Its waves lie on its top and end toward the edge over `ShoreFade` metres, 1 to begin with, so the sides stay straight. Every
other property of a `WaterBody` works on it. A plain `WaterBody` with `Shape = Enum.WaterShape.Box` is the same thing.

### Painted water

Water can be put into the [smooth ground](SMOOTH_TERRAIN.md) with the brushes that build it, in any shape. It stays where
the brush put it: it does not run off, and a ball of it hangs in the air. Dig a hole and paint water in it for a pond, or
let the water reach into the ground on all sides, and the ground cuts the shore.

```lua
local ground = workspace.Terrain
ground.Smooth = true
ground:DigBall(Vector3.new(0, 0, 0), 12)
ground:FillWaterBlock(Vector3.new(0, -7, 0), Vector3.new(26, 12, 26)) -- up to a metre under the rim
ground:DrainBall(Vector3.new(4, -2, 0), 3)
```

In Studio, pick Water beside Ground in the terrain panel. Raise pours, Dig drains, and Flatten fills a pool up to the height
the stroke began at.

One `WaterBody` with the shape `Terrain` says how all painted water in a world looks and moves. The first water you paint
brings one along when the world has none, and without it, or with it disabled, there is no painted water. It is the body
that fills the rivers of the ground too, so both have one colour. Level tops of painted water have small waves, steep sides
have none, and parts float in it. It is saved and sent with the ground. `AddWater` answers false for it: paint more instead.

## Waves

`WaveModel` picks where waves come from.

- `Calm` has none.
- `Swell` is one swell of `WaveHeight` and `WaveLength`, spread over `WaveCount` waves within `WaveSpread` degrees of
  `WaveDirection`. The longest wave runs that way exactly, and the rest fan out evenly on both sides of it. With the
  default of 45 a crest is about twice as long as the gap to the next. 20 gives long straight rows, as of a swell from
  far off, and 0 gives rows without an end. The height is the mean of the highest third, from trough to crest, and the
  spread does not change it.
- `WindSea` is sized by the wind of the world's `WeatherCompute`, times `WindInfluence`, over `Fetch` kilometres of open
  water. Without weather it reads `WindSpeed`. `WaveLength` is the longest wave it can hold. Every one of its waves runs
  with the wind, and the sea turns with it without a jump. Wind of 14 m/s over 20 km with a `WaveLength` of 40 raises
  waves of 0.97 to 1.31 m, by the way the wind blows, and bodies float on these same waves.

`WaveCount` is 12 for a new body. 16, the most, looks a little less regular still. 8 or 4 are the cheap choice where
many parts float, because every one of them asks for the height of the waves, but a wide sea of them looks like ribbed
cloth from above. A part does not feel waves shorter than itself, for they lift one side as much as they let the other
down, so small ripples cost a boat nothing.

Crests that are steep enough break and are white. As much of the sea is white as the wind that raises such waves would
have, after [Monahan and O'Muircheartaigh, 1980](https://scilit.com/publications/3cd49b23f8ae5ea87d197556e7be23ab):
under one part in a hundred at 9 m/s, and seven at 18. A `WindSea` goes by its wind and a `Swell` by its height and length,
so a long, low swell has none. `Foam` multiplies it. Waves too far off for a pixel to show go on to the horizon as streaks of
light and dark with a white crest here and there, as many as near by.

The sea and the lakes of a `TerrainPlanet` ask the ground too: water over a shoal takes the height out of a wave, the longest
first, so in a still bay a metre deep no crest is white. Theirs are torn at the rim and let the water through where they are
thin. Water of a flat world has the same crests at any depth, but for the shore, where the ground heaps them up.

A point light glints on water as the sun does: a path of broken light runs from it to the eye. That takes a lamp in the
picture, for one that something hides or that lies outside of the view has no path. At most eight lamps of a view do this,
and no spot light.

The waves follow from these settings, the `Seed` and the server's clock, so a player who joins late sees the sea all others
see. The foam of a splash goes by that clock too.

What moves through the water leaves foam along the way it came. The foam stays where it is and fades, so a body that turns
draws a bent wake, and one that stops or leaves the water has it fade behind it. A wide body has a long wake: a wader's is
about 4 metres long, and that of a boat 6 metres wide about 24.

Waves fade out over `ShoreFade` metres toward the edge of a `Rectangle` or an `Ellipse`.

## Shores

An `Ocean` with `ShoreWaves` on lets the ground change its waves. `Size` X and Z are then the box, about the body's position,
in which it looks for a shore. Outside of it the sea is as open as before, and nobody sees where the box ends.

Where nothing tells the waves of the ground, in a sea without `ShoreWaves` and past the box, they are as high over sand as
over deep water. On ground that is nearly flat the picture then goes by the height of the still water, which laps a little:
no trough lays the sand bare and no crest throws a sheet on dry land. What floats there still goes with the whole wave.

- Waves turn toward the shore as the water gets shallow, crowd together, steepen and break. A reef or a bar breaks them
  further out, and the water behind it is calm. So is the lee side of an island.
- Where the sea is knee deep for a hundred metres, broken waves run in over it as low bores that stay white in front.
- On a gentle beach a thin sheet runs up and back, and a steep one is climbed higher, as measured on natural beaches
  ([Stockdon and others, 2006](https://pubs.usgs.gov/publication/70030520)). At a cliff or a wall the water goes up and down
  the face of it.
- Before a cliff the long waves turn to face it, whichever way the wind blows. Each strikes a whole stretch of it within a
  second or so, is thrown back, and runs out through the next one, so the water there beats in time. A few waves in a row are
  higher, then a few are lower. This begins about two lengths of the longest wave off the cliff, and it takes land at least
  12 metres wide that is steep under the water and over it. A narrower rock before it does not turn the waves. They strike its
  side to the sea first, run round it, and are lower behind it. A rock that stands alone in the open sea, far from any cliff,
  is struck by the waves as they come.
- Water washes over a rock that stands a little over the still water, and leaves it dry between two waves.
- Where a wave runs into steep ground with at least a metre of water in front, it throws spray up and back: once for each
  wave, and higher for one that rises faster. The water at the wall turns white as it rises, and the foam runs out as it
  falls again. A beach has none. The shore's map has to show the rock, so it must be two cells wide.
- A wave leaves things behind that outlast it. Foam drifts with the water and thins out in a few seconds, water runs off
  rocks and down the sand, and wet ground is darker and mirrors the sun and the sky, until it has dried from the top down
  in `ShoreDryTime`. The shine follows the ripples of the ground's own material, so a low sun breaks up into glints on it,
  and gets duller and wider as the sand dries. This works on terrain, meshes and parts alike.
- What floats goes with the same waves, and `GetSurfaceAt` finds no water where the ground is dry at that moment. That
  holds for a cave or a cellar under an island in the box too: it is dry. So is a hollow inland, lower than the sea, behind
  ten metres of ground that no wave climbs.

Ground is everything that stands still and collides, and the smooth terrain, seen from straight above. What moves is no
ground. A bridge or a pier with a closed deck hides the water under it and counts as land, so switch `CanQuery` off on its
parts. The server looks at the ground in turns, a little each tick. It finds what you build or dig within some seconds, and
the new shore takes over from the old one in about four more. Changes under 1.5 cm are left out. A client needs no ground of
its own: it gets the heights with the body.

A map has at most 512 cells a side, of the `CellSize` of the body's `WaterCells` or larger where the box is too wide for
that. A box of 200 m has cells of half a metre at best, and one of 2 km has cells of 4 m, which smooths rocks away. Make the
box as large as the island and its shallows, with about a seventh of it open sea on each side.

**A coast longer than one box.** `ShoreFollowsViewer` lets the box go along with whoever looks, and `Position` X and Z then
say nothing. It moves by an eighth of its width once the viewer is most of such a step off its middle, and the new map takes
over from the old one in eight seconds, so nobody sees it move. Foam and wet sand move with it. That keeps up with a runner
in a box of 512 m; who flies on or is moved far away has a new shore about three seconds after they stop. Each machine looks
at the ground round its own camera, and a client therefore needs the ground there. Two clients see the same surf where their
boxes stand at the same place, and nearly the same elsewhere. A server's box goes along with one of its players, and only
while something loose is near them and low enough for the waves, or once a script has asked for the water. What floats on
another beach rides the waves of the open sea. Studio's goes along with the panel that shows the
world. `Island` has such a sea.

A `Swell` is made for its one direction, and the lee side of an island is calm. With a `WaveSpread` over 45 it comes from
all round, as a `WindSea` does, and there is surf on every coast. Such a sea has four maps, along the axes, so the waves of
a `WindSea` may turn with the wind at once, and no boat jumps. A part that floats in the box costs about half as much again as one at sea: a water step took 29 ms for
1,000 boxes on a shore and 19 ms for 1,000 at sea, with 12 waves, on a Ryzen 9 9900X that was busy with other work.

## Rivers

Each `WaterPoint` is the middle of the surface at one place, with a `Width`, a `Depth` and a `Speed`. The channel is a
smooth line through them. Water turns white where it is steep and fast, so a waterfall is two points close together with
a drop between them. The water leaves the first of them level and falls in an arc to the second, however far the points
before and after them are. Toward the lip it runs faster and sinks, by half its depth in the middle and not at the
banks, so the edge follows the bed. It is clear at the lip, whitens as it falls and tears into strands: early where little
water comes down, late where much does. A sheet a hand deep or less is white from the lip on and over
the ledge it strikes, so steps in a creek join up. Let the way go down a little over such a ledge: whoever stands below it
sees level water edge-on. The rock of a lip is uneven, so more water comes over it in some places than in
others: thick strands hang under the low places, and rock shows through the spray between them. The strands are round, up
to half a metre deep: near ones move before far ones as you walk by, and each has a side in the sun. The middle of the
sheet stands out before its sides by up to half a metre. Drops leave the
sides of a high fall and fly beside it. No two falls run in step. The water is white all
over where it lands, for two to three metres, and the foam floats on from there in broken arcs, as a net that tears
and grows thin with the way. Where a river ends in a lake, its foam floats on over the lake. A long slide with points on its way down is bent only over
its lip and follows its points below that. A rapid is not white all over: riffles break on it with darker pools between.

Drops and mist stand at the foot of a fall. How much depends on the power the water brings down for each metre of width: how
deep and fast it is, times how far it falls. A step in a creek has none, a fall of ten metres in a creek 60 cm deep about
two thirds, and from a megawatt a metre it has all of it.

To dig a bed for it from a script, take the same line: `Spline.new(places, "CatmullRom")` with every `Y` at 0, and the
height, width and depth straight between two points by the same share. `Water.luau` does. Under a fall that bed lies behind
the arc of the water, never in front of it.

A river may be as long as you like. It is made, sent to the graphics card and drawn in pieces, and only those within 4 km of
an eye. A part that floats finds its river through a grid, so many rivers cost it no more than one.

The shape `Terrain` needs no points: one body fills the beds of the rivers and the hollows of the ponds that smooth ground
has of its own. `docs/engine/SMOOTH_TERRAIN.md` says how to get them. `Position`, `Size` and `Level` do not matter to it,
for the water lies where the ground was cut. Rain and floating parts do not raise it, and `AddWater` answers false. The
water of a `Simulated` box runs off into it. When a frame meets new rivers it does not stop for them: they fill some
frames later. `Rectangle`, `Ellipse` and `River` bodies of your own work beside it.

The ground cuts such a bed with one cross-section all along, so the edge of the water would be a drawn line. Up to 60 m from
the eye its rim winds a little, as if stones and mud lay there, and foam thins out before it. It only draws back from the
bank, never over it, and changes nothing about what floats.

## What floats

Every moving part floats or sinks by its density and shape. The water pushes a welded assembly as one body, so a keel is
ballast. A `WaterBody`'s `Density` is the water's own: 1000 for fresh water, 1025 for the sea.

A part's `Density`, in kg/m³, counts only with `CustomPhysicalProperties` on. Without it a part weighs 1 kg whatever its
size, so nearly everything floats high.

Put a `Buoyancy` under a part to change it. `VolumeScale` multiplies the water it pushes aside, `DragScale` multiplies
the drag, and `Enabled = false` lets water pass through it.

A part with a `SurfaceWetness` gets wet where it goes in. A `PhysicalParticleField` whose particles die on what they hit
dies on water too. Any other floats and is carried along, on the level without waves.

## Swimming

A character whose chest is under water swims, in every water that parts float in: pools, lakes,
rivers, simulated and painted water, and the seas, lakes and rivers of a round planet. It asks the
same water that carries the parts, on the server and in a client's prediction, which takes the waves
of the server's tick.

- It floats with its head out and goes up and down with the waves. Crests that are too short and
  steep it swims through.
- It goes where the camera looks: along the surface, or down when the look is more than 30 degrees
  under the horizon. A held jump rises. One that does nothing comes up by itself, slowly.
- The water brakes a fall and a river carries it.
- At an edge up to 1.5 m over the water that it presses against, it climbs out. On a shore it gets
  its feet back and walks.

`Humanoid.SwimSpeed` is how fast, in metres per second. Zero, the default, is half of `WalkSpeed`.
`Humanoid.CanSwim`, on by default, lets a game keep its characters on the bed:

```luau
humanoid.CanSwim = false
```

The state is `Swimming`, in `StateChanged` and for the animation graph, whose clips `SwimIdle`,
`Swim`, `SwimDown` and `SwimUp` are made in code. It begins at a deeper water than it ends at, so a
wave on a shore does not turn it on and off. The rules are in `CharacterController.Motor`, and a
controller of your own reads `ctx.Water`: `Height` (metres of water over the middle of the body),
`Depth`, `Velocity` and `Normal`. It is nil on dry land, and on a character that stands far askew
from the water, as on a wall by `GravityController`.

## Round a planet

A `TerrainPlanet` with `HasSea` has a sea at its `SeaLevel` with no `WaterBody` at all, and each lake of its `Map` has
water at its own level. The rivers of the `Map` run down their valleys into them. To say how they look and move, add a `WaterBody` without a size:

```lua
local sea = Instance.new("WaterBody")
sea.Shape = Enum.WaterShape.Ocean -- its sea. Enum.WaterShape.Terrain is its lakes and rivers
sea.WaveModel = Enum.WaterWaveModel.WindSea
sea.WindSpeed = 12
sea.Parent = planet
```

One under a planet is for that planet, and any other is for all planets without one of their own. `Position` and `Size`
do nothing there. `Level` goes on top of `SeaLevel`.

- Up is away from the middle of the planet. What floats, what gets wet, `GetWaterAt` and `GetSurfaceAt` go by that on
  every side, and `Normal` is a way in the world, not one over a level sea.
- Each wave runs round the ball from one point to the point opposite. It has no seam. Near those two points it dies down,
  and as each wave has two of its own, no place is without waves.
- Near the eye the sea is a surface with waves. From 1500 m off, or 0.15 of the radius on a small planet, it is found
  behind each pixel, up to space.
- A lake whose level is not over the sea is a bay of the sea.
- A river runs where the `Map` says that half a cubic metre of water a second or more comes together, and always down, to a
  lake or the sea. Its width, depth and speed follow from how much that is. The ground is cut for it: a gorge where hard rock
  is steep, a wide valley with a flat floor where the land is low. A river cannot be moved or taken away, but the ground
  over it can be dug and filled.
- What floats on a river is carried down it, slower near the banks. A river has no waves of the wind.
- `Colour`, `Turbidity` and `Absorption` say how its water is without earth in it. A small, steep or cold
  river stays as clear as that and clearer. The wider, slower and warmer one is, the more earth it carries, green-brown and
  then brown and opaque, most of all in a rain forest. An eye in it sees no further than one over it. The net of light on
  the bed shows in clear water within 60 m, and no two copies of its tile lie the same way.
- Where a river comes to the sea or to a lake, the two are one water. The waves die down on the way into the mouth, over 30 m
  for a creek and 220 m for a wide river. The current goes on past the coast, wider and slower. Swimmers and
  boats feel no step there. Close to a mouth the sea has the ripples of the river, whatever wind its own body has.
- Where a river runs out of a lake, the lake bends down along it and ends within a few hundred metres, and the river takes
  over little by little. Such a river leaves no plume.
- The earth of a river goes out with it as a plume: brown first, then green and milky, with torn sides that move slowly. The more
  water and earth a river brings, the longer its plume, up to 9 km or 0.03 of the radius. A clear river has next to
  none. The plume bends along the coast, to the right on the northern half and to the left on the southern half, and stays off
  the land. A diver sees as far in it as an eye above it does. A view shows the eleven largest mouths of each sea or
  lake on its picture. Smaller ones fade.
- Within 4 km of the eye a river is water. The narrow ones change to paint on the ground sooner, and past 50 km from the
  eye, or 0.18 of the radius on a small planet, none is drawn. The sea does not show in the bed of a painted one, so a low
  river keeps its colour from afar.
- Streams that the `Map` is too coarse for are not there. A `Map` of 2048 cells a side knows more of them than one of 1024.

## Levels


With `DynamicLevel` on, `Level` follows the rain on the body and on `Catchment` square metres of land round it, `Inflow`
less `Evaporation`, and any `WaterSource` standing over it. It stays between `LowestLevel` and `OverflowLevel`, and what
is over the second runs off. `Displaced` is what floating parts raise it by, and is read only.

## Floods

A `Simulated` body starts dry, or with `Filled` full up to `Level`, and water runs over whatever ground is in its box:
parts, meshes and terrain that do not move. It pours over dams, piles against walls and pushes what it carries.

- Water comes from `WaterSource` instances in the box, from rain times `RainScale`, from `AddWater`, and from any lake or
  river that reaches in. A lake with `DynamicLevel` pays for what runs out of it.
- `Rate` of a `WaterSource` is cubic metres a second. Below zero it is a drain.
- Ground is found from above, from `Headroom` metres over `Position` down to `Size.Y` under it. A roof or a bridge inside
  that is ground, so keep `Headroom` under it. Ground that changes is looked for again within about a second.
- `CellSize` is the detail, and 256 cells a side is the most. A larger box gets larger cells.
  Halving it is four times the cells and up to twice the steps of each. A box of 20 by 12 m and 4 m deep takes some 40 ms
  of one core a tick at the finest, with cells of 8 cm, and a quarter of one at the usual half a metre.
- `OpenEdges` lets water run off at the sides of the box. Without it they are walls.
- `BedRoughness` slows water along the ground, `Calming` calms its eddies, and `Soak` is what wet ground drinks.

The box stands level with the world's axes. A change of its size, cell size or place starts its water again.

## From a script

| Call | Answer |
|---|---|
| `workspace:GetWaterAt(position)` | The water at a point, or under a point in the air. Nil over dry land and below the bed. Has `Body`, `Height` with waves, `RestHeight` without, `Depth` to the bed, `Normal`, `Velocity`, `Rapids` from 0 calm to 1 white. |
| `body:GetSurfaceAt(position)` | The same for one body. |
| `body:GetVolume()` | Cubic metres in it. 0 for an ocean. |
| `body:AddWater(cubicMetres, position?, radius?)` | Pours water in, or takes it out below zero. Server only. False when there is no room for it. |
| `part:GetWaterContact()` | `Body`, `Submerged` from 0 to 1, `SurfaceHeight` and `Impact`, the speed it met the water at this tick. Nil when it is dry. |

## How it looks

| Property | What it does |
|---|---|
| `Absorption` | Share of red, green and blue lost for each metre of water. High red makes deep water blue. |
| `Color`, `Turbidity` | The light deep water scatters back, and how soon it hides the bed. A shade that falls on turbid water has a soft edge, and a harder one the more turbid the water is. |
| `Foam`, `ShoreFoamDepth`, `FoamColor` | White water at shores, crests, rapids and round moving parts. `ShoreFoamDepth` is the most metres of water that foam at a shore. Waves wash up it no further than one and a half times their height, and a current no further than it could climb, so a calm pond and the banks of a creek stay clear. |
| `Refraction`, `Roughness`, `Ripples` | How far the bed bends, how wide the sun's glitter is, and the waves too small to feel. |
| `Caustics` | The net of sunlight on what lies under the water, 0 to 2. 1 is what the sun would make and 0 turns it off. |
| `CausticsMap`, `CausticsSize`, `CausticsSpeed` | A picture of your own in place of the net, the metres one copy of it covers, 0.1 to 1000 and 4 by default, and the metres a second it moves, -20 to 20 and 0.15 by default. |
| `CausticsLines` | 0 to 1: bright lines under the crests of the body's own waves in place of the net or the picture. |
| `WetShore` | Metres above the water line the ground stays dark and wet. |
| `ShoreShine` | How much ground that `ShoreWaves` left wet mirrors the sun and the sky, 0 to 2. 0 leaves it dark and hardly shining, and 2 is brighter than sand is. |
| `ShoreDryTime` | Seconds until ground that a wave has left is dry again, 55 by default. |
| `Spray` | Drops and mist at the foot of falls and where waves strike rock. 1 is the usual, 2 is twice as much and 0 is none. |

The spray of a fall is lit as a whole. Trees over it take most of its light. Rock, ground or trees between it and the sun, up to
300 m off, take the sun's part and leave the sky's. Both are looked for about every two seconds.

Trees keep the light of the sky from foam and from falls, as they do from the ground, if their plants have a
`CrownShade`. A river then mirrors less of the sky where the picture does not show what stands over it.

A mirrored ray looks for the shore and the boats in the picture already drawn, and for the sky where that has no answer.
A ray that ends behind something no nearer than the water takes the colour of that and not the sky.
Flat water seen through a doorway mirrors what stands there and the glint of its lamps in the same way, so it does not change as the eye goes through. In
a mirror and in a wormhole ball only the sky is mirrored. In a world with a `TerrainPlanet` all three mirror what stands
there, and only its rivers mirror just the sky.
Past the top and the sides of the picture it is taken to go on as it ends there, so a pond in a wood mirrors dark crowns and
no pale sky, and what is off screen has no true image. A pool, a lake and a sea also mirror the falls of rivers. No other
water is mirrored, and a river mirrors no falls. For that the falls in sight are drawn once more, plainer, into a copy of the
picture. A view without a fall, or without other water, does not pay for it. The sun goes by its shadow: water in the shade does not mirror it. Put the ends of a river inside the lake or sea it runs into, at the same height: its
surface fades into the other's over the first four metres. Rain draws rings close to the eye and dulls the mirror further
off.

From below, the surface mirrors the bed that is in the picture, as far as the water lets its light through, so whoever
comes up in half a metre of water sees sand over them. From two metres down to six that goes over into the water's own colour.

Every frame the engine ships draws it, but for the one-pass `forward` frame of a device without the deferred targets. Three
nodes do. `water-simulate` and `water-surface` are the `engine.water` composite, which draws over the lit scene before
volumes of fog and particles. The lit scene has its `FogEffect` already, and the surface adds none to what shows through it
or in it. `water-underwater` runs with the see-through things, for a camera below the surface; `Default2D` leaves that one
out. A pipeline file saved before v0.28 has none of them and draws no water until you add them. The `lit`,
`depth` and `linear-depth` pictures the composite is given must be the same size. In a frame of your own, wire the
`normal` picture to the composite as well: wet sand shines along the ripples in it, and evenly without it.

Mirrors, portals and wormholes show a plainer surface on the same waves. It bends nothing, and most of it
mirrors only the sky, as told above. The bed shows through it in the same colours as in the view, with the net of light on it, so a sea does not
change its colour as you go through a mouth. How deep the bed lies comes from the map of the shore, or from the body's
depth where it has none. So a lake seen in one has no foam along its shore or round what floats in it, and its depth is
a guess close to its edge. The sea and the lakes of a planet are as in the view there, with their bed, their shallows, the
net of light and the air before them, as long as the eye is less than 10 km up. Seen from higher they mirror only
the sky and have the colour of deep water up to the shore, and so have its rivers from any height.

The [traced frames](RENDERING_PRESETS.md) show a box, a rectangle, an ellipse or an ocean behind glass and in mirrors as rays find
it, sides and bed included. So a glass tank holds water you can look into from the side: give it a body the size of its
inside. Rivers and painted water are not seen there.

What waves leave on a shore is drawn over the scene of an eye, and each client keeps its own. Mirrors, portals, wormholes and
traced rays show that ground dry. A shore no eye looks at costs no work, and one that comes into view again begins with
the last nine seconds of its waves. Its images are made once an eye comes within 256 m of it or sees it, over two frames.
While the next map of a shore is still on its way to the device, the surf of the one before stays.
In a world with smooth ground, water is first drawn together with the first ground, so no sea lies where land is on its way.

Foam and wet ground are kept in cells of 25 cm, or larger ones where the box is wider than 256 m. While the clock
stands still, or steps back a little as a client's does when word of its server is late, they stay as they are.

In a frame that is [drawn small and built back up](RENDERING_PRESETS.md#the-upscale-node), `water-motion` draws the surfaces
once more for the upscaler. It writes how far the waves lifted each pixel's water since the last frame, on the clock the
surface is drawn by. Ripples and crests run on over the water faster than that and have no motion to follow, so it also
marks where they are seen and have moved on. There `temporal` and `fsr2` count old frames least, and keep most of the
ripples that `fsr1` does. Calm water, a stopped clock and water too far off to show a ripple are not marked and keep their
history. The raster and traced frames that upscale have the node. In a frame of your own, put it after `water-surface` and
wire its `mark` to `upscale`; without it both methods blur moving water. A current's drift and the rise of a simulated body
are in the mark alone.

### Caustics

Waves gather sunlight into a net of bright threads on the bed and on whatever else is under water, seen from above and
from below. It adds no light: the ground between the threads is as much darker. The deeper the bed, the wider the net,
until the water has scattered the light after some ten metres. It ends in the shade and goes with a sun that is low. The
sky and lamps make none, and none lies on what shines by itself. The net follows the normal map of the bed, and behind a
red pane it is red.

The net lies on the solid thing the light meets in the water, wherever that is: on the bed, on a rock that reaches up into
it, and on ground that was raised into a `WaterVolume`. Ground under a block of water that hangs in the air has none, and
neither has the block's own bottom.

```lua
pool.Caustics = 0 -- a pond that stands still
```

One small tile of the net is drawn each frame for all water, from waves of its own, so it does not follow the waves and
rings on the surface one by one, and calm water has it as well. `Ripples` under 0.5 weakens it and 0 takes it away.
Mirrors, portals and wormholes do not show it.

Not all water throws a net. `CausticsLines` draws the light where the water really rises and falls: a line under each
crest that runs with it, as over ribbed sand in a long swell. The body's waves make the lines, so more `WaveSpread` lets
them cross and a `Calm` body has none. `CausticsMap` takes any other pattern:

```lua
sea.CausticsLines = 1 -- light follows the waves

pool.CausticsMap = "assets/tiles_of_light.atex" -- or a picture you drew
pool.CausticsSize = 3
pool.CausticsSpeed = 0.2
```

- The picture has to repeat. White is most light. It can be coloured, and an output of an Image Composer graph works as
  well as a file.
- Its own brightness does not matter: it is evened out so that no light is made or lost. A little grey between bright
  lines looks better than black.
- Its left to right runs the way a `Swell` goes, so draw crests from top to bottom. On other waves it runs along X.
- The waves bend it and `Ripples` sway it, but `Ripples` at 0 does not take it away.
- Until the picture has come, the net is there.

### Ripples

The wind draws ripples from 90 cm down to 4 cm on the water, and a current stirs up its own and carries them. They are
drawn and never felt: nothing floats higher for them.

- The wind is the `WeatherCompute`'s where the body is. Without weather, a `WindSea` has its own: its `WindSpeed`
  along its `WaveDirection`. A `Calm` or a `Swell` then feels half of what drives the `Clouds`, as plants do. With no
  `Clouds` either, it is smooth unless it has a current.
- `Workspace.GlobalWind` takes the place of the weather's or the clouds' wind here, in metres a second. With
  `Workspace.WindFromWeather` off, a zero there is a calm. They raise no waves and turn no crests white, and a
  `WindSea` without weather keeps its own.
- With no wind the water is a mirror. The first ripples show at 1 to 2 m/s, and they grow with the wind.
- Gusts run over the water with the wind, as patches tens of metres wide that are darker and rougher.
- In a `River` that is fast for its depth, ripples stand against the current and stay where they are, in threads along
  the channel. A creek 20 cm deep shows them from about 0.6 m a second, and a river a metre deep only from about 1.3. The wind has less
  hold on such water.
- On a shore with `ShoreWaves` the wind also raises waves of one to seven metres, for the map of the shore holds only
  longer ones. They ride on the big waves and are as little felt as the ripples.
- Ripples and waves too far off to see one by one widen the sun's path instead, so far water does not flicker.
- `Ripples` scales all of it, rain rings too. 0 takes them away.

An island or a wall gives no shelter. The wind blows as hard behind it, and there is no calm patch there.

## Limits

| What | Most |
|---|---|
| waves on one body | 16 |
| points in one river | 128 |
| cells along one side of a simulated body | 256 |
| simulated bodies in one world | 8 |
| parts that make waves in one simulated body | 64, the largest first. The rest still float. |
| sources feeding one simulated body | 16 |
| oceans with `ShoreWaves` in one world | 2, with one box each |
| bodies with a wake, on one machine | 14, the widest and fastest first |
| falls and rocks that throw spray at a time, on one machine | 48, the nearest and strongest first, within 150 m |
| cells along one side of a shore's box | 512 |

A surface has one height over any place, so waves do not curl over. Blocks of water and painted water may hang over each other
and over a lake.

Round a planet `ShoreWaves` does nothing, so waves do not break on its coasts. Rays of traced light do not find its sea,
lakes or rivers: they are drawn on the screen as without rays. At most 96 of its lakes are drawn at a time, the widest in the picture
first.

## How it is kept true

A maker of engine code needs these. What a change must refuse is in `mono.engine/water/AGENTS.md`.

- **One definition is read twice.** Physics and the picture take the same waves, the same channel and the same clock,
  and neither reads the other's result. `water::EvaluateWaves` (`mono.engine/water/include/engine/water/Waves.hpp`)
  and `WaterWaves` (`engine-water.glsl`) are that definition in two languages.
- **The authority owns water.** It moves levels, pushes bodies and steps the shallow water. A client is sent the
  outcome and draws finer detail over it that nothing depends on.

| Choice | Why |
|---|---|
| a sum of at most 16 trochoidal waves | physics would need the same Fourier transform on the processor each tick |
| wind changes only how high a wave is | a rising wind must not make a wave jump |
| phases worked out in double on the processor | a large time or a large world would shake in a float |
| the sideways reach of a wave is bounded | the surface never folds, so the height over a place has one answer, found by four Newton steps |
| shallow water as square cells with speeds between them, after Stelling and Duinmeijer (2003) | it keeps momentum, so a broken dam runs at the speed theory gives. Virtual pipes, the first plan, do not |
| its bed from rays cast down | bricks, meshes and terrain all work |
| tiles of 16 by 16 cells in steps of 5 mm, at most two a tick | that is what a client is steered by. It steps between them on its own |
| a mirrored picture is the mean of four rays, two on the sea of a planet | one ray jumps between shore and sky from one pixel to the next |
| mirrors, doorways and wormholes draw a plainer surface | the real one would need copies of their picture and their depth |

Refused: loose particles for the body of a lake, as the cost follows the volume and not the surface; a grid of heights
for each lake, as a sea would need one the size of the world; buoyancy from the drawn mesh, as a client would then
decide physics.

### Where ripples go

`water-micro-normal.glsl` is the one place to change them. `WaterMicroNormal` is called once for each pixel of water,
after the waves and before any light, and gives a normal. It is told the place, the normal of the waves, the current,
the channel, the wind at 10 m, the rain, a clock that starts over after 1024 s, the metres a pixel covers and the
strength. `WaterMicroSpread` is the slopes that a pixel cannot show, as a standard deviation. Nothing is felt of
either, so another body of these functions changes no physics.

- How steep a band is comes from the short waves in the spectrum of Elfouhaily and others (1997), as the [Ocean Optics
  Web Book](https://oceanopticsbook.info/view/surfaces/level-2/wave-variance-spectra-examples) restates it. The
  spectrum starts all at once at 2.2 m/s. Ours starts softly, or each lull would have a hard edge.
- The heading and the rate of a ripple never follow the wind, only its height does. A turning wind would otherwise
  throw the whole pattern across the lake.
- Every rate fits the 1024 s of the clock, so nothing jumps when it starts over.
- A band fades before a pixel is too wide for it, and the spread takes over what it leaves. Without that the sun's path
  breaks into separate blobs.

`mono.engine/render/tests/water/WaterRipples.cpp` holds the last three.

## What it costs

On the graphics card, at 1920 by 1080 on a GeForce RTX 4090, `dev` preset, the median of 35 frames of the first water
demo on 2026-12-23. The machine was busy with other work. Shores, wakes and falls came later and are not in it: the
`Oasis` demo at 2560 by 1440 took more, see [Big bottlenecks](../system-plans/BIG_BOTTLENECKS_BRIEF.md), A4 and A8.

| Pass | Above a valley | At the shore | Under the lake |
|---|---|---|---|
| `water-surface`, one mirrored ray | 0.13 ms | 0.22 ms | 0.46 ms |
| `water-surface`, four, as it is now | not timed | 0.46 ms | the same, it casts none |
| `water-underwater` | - | - | 0.13 ms |
| `water-simulate`, 110 by 100 cells | 0.02 ms | 0.02 ms | 0.05 ms |

`water-pictures` is all plainer surfaces of a frame together. Other work moved the clock of the card, so read the
fastest of some 73 frames. The share is steadier.

| What shows the lake | Fastest | Share of `water-surface` in the same frames |
|---|---|---|
| a mirror on the shore | 0.02 ms | 5 to 7 % |
| a doorway, from 2 m | 0.17 ms | 58 % |
| a round mouth, from 3.5 m | 0.11 ms | 37 to 39 % |

On the processor, a Ryzen 9 9900X under load, from `just bench suite.engine.water.bench.water`:

| Step | Time |
|---|---|
| a world without water | 40 ns |
| 100 floating boxes, 8 waves | 0.64 ms |
| 1,000 floating boxes, 8 waves | 6.6 ms |
| 4,000 floating boxes, 8 waves | 26.6 ms |
| one question to a river of 128 points | 0.40 us |
| a simulated body of 128 by 128 cells, one tick | 1.1 ms |

So a box that is awake in water costs about 6.5 us, and 1,000 of them take 40 % of a tick at 60 a second. Boxes that
came to rest sleep.
