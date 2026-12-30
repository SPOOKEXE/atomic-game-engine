# SurvivalIsles

Islands to survive on, a new one for every seed. `client --script SurvivalIsles.luau --stats` starts it, and several players on a server share one island.

| Key | Pad | |
|---|---|---|
| W A S D, mouse | sticks | Walk and look |
| Shift, Space, C | left stick pressed, A, none | Run, jump, crouch |
| E | X | Take, open, drink, whatever the line in the middle says |
| Left button | right trigger | Swing the axe, once you found one |
| L | Y | Lantern on and off |
| B | | Build a fire from wood |
| 1, 2 | | Eat, drink |
| Escape, H | | Let the mouse go, hide the panel |

Attributes of the script start it as you like, such as `--flag demo.attributes=Seed=12,Hour=20,Place=Harbour`:

| | |
|---|---|
| `Kind` | `Green isle`, `High isle`, `Skerries`, `Sheep moor`, `Deep wood` or `Fishing towns`: sets the land and the people below, unless they are given too |
| Land | `Seed`, `Radius` (400 to 2500 m), `Height`, `Mountains`, `Ruggedness`, `Lowland`, `Coast`, `Cliffs`, `Woods` |
| People | `Towns` (0 to 8), `TownSize` |
| Air | `Hour`, `Pace` (hours in a minute), `Clouds`, `Mist`, `Wind`, `Season` (0 spring, 0.25 summer, 0.5 autumn) |
| `Place` | `On foot`, or a place of the panel such as `Street`, `Lookout` or `Creek`, with `_` for a space |

## How an island is made

| Library | |
|---|---|
| `IslePlan` | Reads the land and says where people would have lived: the harbour where the sea is near and the ground is level, hamlets by water, the lighthouse on the cape, the lookout on a top. Roads look for the easiest way between them, footpaths lead from doors to the street and along the beach, the pier stands where the sea is deep enough for boats at its head and stays over the sea all the way, and you come ashore where a town, the lighthouse or another house is in view. The same seed gives the same plan. |
| `IsleTown` | Puts a plan on the ground: a `TerrainPad` under each house but not under its yard, so that grass grows up to the walls, a `TerrainRoad` for each road, and the houses nearest to you first. |
| `IsleKit` | Builds the houses, see below. |
| `IsleStrew` | Ledges and boulders on slopes, tops and capes, and stones, driftwood and wrack on the beaches: some ten thousand points of six `InstanceGroup`s. Keeps off houses and roads. Only large rocks have a shape to bump into. |
| `IsleBoats` | Rocks the boats at a pier and their buoys with the waves, on the player's machine: the water is asked at the bow, the stern and both sides of each. |
| `IsleLamps` | From dusk till dawn, on the player's machine: windows, lanterns, camp fires and the beam of the lighthouse. |
| `IsleLife` | Hunger, thirst, warmth, what lies in a house, fires and felled trees. The server decides all of it. |
| `IsleHands`, `IsleHud` | Axe and lantern in view, and the panel. |

`Wildwood` (plants and sea), `WildSky`, `WildSound`, `WildWalk` and `WildScout` in `builtin_demos/shared/libraries` are shared with `WildForest`.

## Buildings

`libraries/IsleKit` puts old houses together from modelled pieces by rules. A seed changes bays, storeys, roof, porch, paint, decay, furniture and
yard, and the same seed gives the same building.

```lua
local house = IsleKit.Build("Farmhouse", CFrame.new(20, 4, -8), 7, workspace)
local pier = IsleKit.Build("Pier", CFrame.new(0, 1.2, 30), 3, workspace, { Length = 18, Depth = 4 })
local axe = IsleKit.Tool("Axe", workspace)
```

| Lots | `IsleKit.Buildings` |
|---|---|
| To live in | `Cabin`, `Farmhouse`, `TrapperCabin`, `Camp`, `Croft` (a ruin) |
| To work in | `Barn`, `Sawmill`, `Smokehouse`, `Boathouse`, `WaterTower` |
| To find the way by | `Chapel`, `Lighthouse`, `RadioStation`, `Lookout`, `Wreck` |
| Over water | `Pier`, `Bridge`, as long as `Length` says |

Each entry tells its `Footprint` in metres, the `Body` of it that has to be level, where its `Door` is, how often it should come (`Weight`) and whether it needs a `Shore` at its -Z side.
The options of `Build` are listed at the top of `libraries/IsleKit/init.luau`: `Scale`, `Ground` for land that is not level, `Yield` to spread the
work over frames, and more. Under `Anchor` a building holds attachments: `Loot` where something may be found, its attribute `Loot` says in what, and
`Way` with an `Order` for the walk from the door through the rooms and up the stairs. A `Pier` of 20 m and more has boats at it and on the beach beside its foot. Told
`Adrift = true`, it marks what floats (`Float`, `Line`) and leaves it to `IsleBoats`. A `Landing` is one of five scenes: a rowing boat, an upturned hull with a fire place,
a fishing boat on her side, a raft, or old ribs and new cargo.

`IsleKit.Tools` names what `Tool` makes: axe, lantern and the things to find. The first two have their pivot in the hand, the others at their foot.

### Lamps

`Lit = true` builds a house somebody is in: a lantern hangs by its door. Attachments named `Lamp` under `Anchor` say where light comes from, and their
attribute `Lamp` what kind it is: `room`, `door`, `post`, `table`, `fire` or `tower`. The kit makes no lights itself. `IslePlan` chooses by the seed who
is at home, and `IsleLamps` lights those houses by the attribute `Hour` of `Lighting`, each at a time of its own. Panes and flames glow as
surfaces and are seen from far away. Six real lights go to the lamps nearest to the eye, and two of them throw shadows.

### What it costs

A farmhouse is about 570 parts and takes some 6 ms to make, a cabin 230 and 3 ms, so give `Yield` when people are already there. The 24 houses round a
street of the demo are 3200 to 3700 parts, and all parts with one mesh, look and colour share a draw: 452 sets of 3181. On an RTX 4090 they take about
0.4 ms, mostly shadows, and some 3 ms of the processor, measured while the machine was busy.

- Take a mesh, a look and a colour that is there already before you add another: a new set costs, one more of an old set hardly does.
- Leave `AutoLodEnabled` off. It draws each part of many triangles by itself, and twelve houses went from 1339 draws to 20 469.
- Small things indoors get a `Far` in `FACTS` and are gone from there on.

### Adding a piece

Everything here is made by scripts of this folder, and nothing is downloaded.

1. Write a function with `@piece("group/name")` in `source/kit`. `shell.py` has walls, floors, roofs, windows and doors, `works.py` piers, bridges, the
   lighthouse, masts and fences, `props.py` furniture and gear, `rocks.py` rocks, `tools.py` what a hand holds. `kitlib.py` explains the shapes. One unit is a
   metre, Y is up, and the outside of a wall looks to +Z.
2. Run `uv run --with numpy builtin_demos/SurvivalIsles/source/kit/make.py group/name`. It writes one mesh for each material and the list `Manifest.luau`.
   `source/kit/look.py` makes a quick picture of pieces in Blender.
3. Use it in a rule: `Place.Piece(set, "group/name", frame)`, or `Things.Put` when it blocks the way or holds loot, with a line in the `FACTS` of
   `Things.luau`. People touch the boxes of `Place.Collider` and never the meshes. A step they climb needs a ramp (`Shell.Ramp`).

The materials are image graphs written by `source/surfaces.py`. `Surface.luau` lays paint, rust and moss over them, so one picture of wood serves new
paint and bare boards. `Materials.luau` lists the looks.

`builtin_demos/IsleKitTests` holds the rules to their word.
