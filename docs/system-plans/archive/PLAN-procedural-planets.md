# Procedural planets plan

**Status: built, in v0.28.** P1 to P12 are done but for the misses in the next paragraphs; P13 is for later. The `Planet` demo flies from space to the ground on F, and every slice was looked at on that flight. Branch: new.
Checked against `f664672a7` on 2027-01-01.

Frame times `[M]`, 2560x1440, RTX 4090, `bench` build, `just bench demo.planet.orbit` and the like, middle and p99 on the card: orbit 6.2 and
10.5 ms, shore 4.6 and 6.8, forest 6.7 and 7.7, flight 10.5 and 14.7. All keep their limits but the p99 of orbit (8.3). Others used 6 to 10 % of the card or
the processor meanwhile, so the bench calls the runs void and a quiet machine still has to show that p99. An earlier flight on a quiet one took 10.0 and 12.8.
There was one round of optimisation and not three, since the frames fit: ground that looks once for its body, 3.9 to 3.0 ms from orbit. `just check-pr` as a
whole does not pass, for formatting, source and type checks in files of other work; the suites of this plan do.

The first view of a mountain at 2 m is whole after 2.4 s on a quiet machine, and the ground within 200 m after 1.4 (goal 6) `[M]`. On a busy
one it takes 3.4 to 4.1 s, where it took 6.2 to 7.7 before eight heights were worked out at a time. More ground tasks at once than 64, or more
than 4 MiB sent to the card in a frame, gain nothing.

A single height on a map's mountain costs about 0.7 µs and one of eight together 0.2 to 0.3 (goal 1) `[M]`.

Missed `[M]`: a picture full of open sea costs 1.97 ms at 2560x1440 and a shallow sea from 12 m 2.39 (goal 1.5, which a shore holds with 0.87). Sending edits
costs 0.63 to 0.77 ms a tick on average with 64 players who walk and 1.1 to 1.5 at p95 (goal 1). If all of them jump at once the longest tick takes 2.7 ms, 4.3
once, the last has the edits near it after 1 s, and their colliders can still take one tick 265 ms. A ball of 4 m dug on a mountain takes 0.5 ms of the tick at p95 and its
colliders 1.3 (goal 2); one of 100 m by a script lands in 1.2 ms ten ticks later, its colliders over some 40 ticks more, and with three workers it holds the tick up for as much as 38 ms. Rivers cost a height 0.09 µs on average and 0.18 on a mountain (goal 0.1), and a brown one fills the picture for 1.56 ms. One place on the map still hangs 14.8 m over its land.
Biomes differ by up to 0.23 over 100 m beside lakes (goal 0.05, which 99 % of the places there hold and 99.9 % of all land), and a look up of biomes takes 1.0 to
1.2 µs, 4.1 with the height (goal 1 for all). Plants keep up with an eye at 50 m/s, in woods and meadows
also on six threads, but a savanna was found bare there in 16 of 1,079 looks. Clouds drop rain and
snow, but the ground gets neither wet nor white, and there is no wind, hail or lightning with them.

Mirrors, doorways and wormholes show the woods from afar and the sea as the eye would see them there `[M]`. One doorway takes 4.1 ms
at 2560x1440 in a desert and 6.4 in a Boreal Forest, 0.4 and 0.9 more than without the far woods; one full of sea at a beach takes about
0.9 more again. They show no clouds, rivers in them mirror only the sky, and from above 10 km their sea shows no bed. Ground cleared of
trees or dug stays bare from afar if it is 8 m in radius or wider, the 16 such places that look widest in each view.

Low plants from afar cost 0.37 ms over a meadow, 0.22 over a savanna, 0.14 over a desert and 0.55 over a tundra (goal 0.3), at 1280x720. Crowns
from afar are beside real trees, seen from 350 m up, up to 9 of 255 off
in the three wet forests and up to 6 in the dry woods and the savanna. From 1,000 m the two temperate forests are 13 to 15 off.
Rivers run into the sea and out of lakes without a line, and silty ones leave a plume `[M]`. The water pass of a wide river at its mouth
takes 2.7 ms from 2 m. A lake with an outflow in view costs 0.15 more than without (goal 0.1), and the white of steep rivers was the weakest in four rounds of judges (6 of 10 at last).
Woods as patches cost 0.17 ms at 500 m and about 2 ms at 4 km (goal 0.1). One coral on a dive comes late, at 64 m.
Animals take 0.30 ms of script time, 0.67 at p95 (goal 0.5, measured on a busy machine).

[Terrain](terrain-system.md) owns flat ground and the node graph, and the [planet demo](FULL-PLANET-DEMO.md) owns
the scene that shows this plan. Marks: `[M]` measured here, `[C]` read in the code, `[U]` said by the user, `[W]` from a
paper or page, `[calc]` worked out from those, `[G]` a guess.

## Goal

A world can have a round planet. You see it whole from space, fly down without a loading screen, and walk on it anywhere,
with down towards its middle. Continents, mountain chains, sea trenches, climate, lakes and rivers come from a simulation
that runs once. Everything finer is made from the seed as you come near, and is the same each time you come back. Only
what players change is kept.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| frame from orbit | 8.3 ms | 240 km up, 2560x1440, RTX 4090, `release` | 6.2 ms `[M]`; reference: 16.5 ms, its size and machine unknown |
| frame on the ground | 16.7 ms | 2 m up, forest and shore, the same | 6.7 ms in the forest, 4.6 on the shore `[M]`; reference: 43 to 63 ms |
| descent | no hole, and never more than 2 levels coarser than wanted for over 1 s | 240 km to 2 m in 60 s, the same | reference: 154 to 525 patches missing on the way |
| bake | 180 s, 4 GB | faces of 2048 cells, 24 threads | 47 to 85 s, 1.4 GB `[M]` |
| first view | 6 s | from nothing to all ground shown at 2 m, coarse ground first | 2.4 s on a mountain, quiet machine `[M]` |
| ground on the device | 320 MB | standing on a planet of Earth's size | at most 200 MiB `[M]`, U4 |
| planet file | 60 MB | the same map, packed | 45.6 MB `[M]`, U5 |

Real uses: a survival world you can walk all round; a space game with a planet and a moon; an asteroid of 500 m to stand on.

### What the reference shows

Eleven pictures of another person's planet, sent by the user on 2026-12-30. Their title bar gives height, frame time, patches drawn
and patches missing. The bars are small, so a digit may be misread.

| seen | take | leave |
|---|---|---|
| 2,316 km and 243 km up: whole disc, ice cap, blue limb, red dusk line, clouds lit from the side | all of it | clouds smear into streaks at the limb, and are all one size of blob |
| 176 km and 7.7 km up: coasts, shelf and deep water differ in colour | sea colour from depth | bare tan land with one wall of a cliff |
| 6.7 km and 2.5 km up, low sun: folded ranges, one river down a valley, haze lit by the sun | ranges with a direction, rivers in valleys that fit them | |
| 960 m and 73 m up: forest ends in a soft edge of dry grass | the blend of biomes | trees change to green lumps on the ground at one distance |
| 2 m up: grass, stones, foam, a far shore | all of it | |

The width of the disc at 2,316 km fits a planet of 4,100 to 6,800 km radius if its lens is 55 to 70 degrees high `[calc]`.
So it is about as large as Earth.

**About "1 km is baked".** `[U]` On a planet of Earth's size that is 601 million cells, 4.8 GB at 8 bytes each `[calc]`. The
reference says it holds 67 MB, so either that map is streamed from disk or it is coarser than 1 km. Here a face of 2048 cells
gives:

| radius | metres between cells |
|---|---|
| 10 km | 7.7 |
| 100 km | 77 |
| 1,000 km | 767 |
| 1,300 km | 1,000 |
| 6,371 km (Earth) | 4,900. A face of 8192 brings 1,220, and is an offline job |

## Decisions for you

`[U]` All six were answered on 2026-12-30 with the recommended option.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | How large is the planet we judge by? | 1,000 km. Mapped every 767 m, and the horizon is 1.9 km off at eye height. Earth's size is a second test that must also pass | Earth first: rivers and valleys under 5 km come from the fine step alone, so it looks rougher until P8 |
| D2 | Is the baked map a file, or does each machine bake it? | A file, sent once like any asset. The simulation may then use any maths and later the GPU or a neural model | Each machine waits up to 3 minutes, and all of the bake must give equal bits everywhere |
| D3 | Does the planet turn? | No. It stands still, and the sun and stars turn round it. A moon to land on stands still as well; one only to look at may move | A turning planet carries every part, body and player with it. That is a plan of its own |
| D4 | Players far apart in one server? | First: all within 8 km of each other, or coarse. Later: a world for each group (P13) | P13 comes first and moves the demo back |
| D5 | Own gravity for each thing (the gravity controller of the roadmap)? | Comes forward: P2 builds it for all, planets are its first user | P2 waits, and so do P3 and all that follows it |
| D6 | The node graph and terrain diffusion, both v0.29 lines? | After P8. The graph then wraps bake steps that work, and diffusion is one more way to fill the map | The graph first: nothing round is seen for longer |

Assumed, say if wrong:

- Flat worlds stay as they are, to the bit. A world has flat ground or planets, not both.
- One world may have up to 8 round bodies, all within the 134,217 km of its lattice. Real distances between planets would need a
  world for each and wormholes between, and today such a wormhole stops the origin from moving (K6).
- The first planet's middle is at (0, -Radius, 0), so the world's zero is at its sea level with +Y up, and parts near zero stand
  as in a flat world. How high the land is there depends on the map, so a spawn asks for the ground.
- Caves are what somebody digs. Generated caves are left to the terrain plan. Roads, pads and `Island` are for flat ground, and a
  planet refuses them with a warning.
- Digging needs no more than 1 m voxels. Nobody splits a planet in two.
- Living things, towns and roads round a planet are not part of this.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | Field | `mono.engine/scene/src/terrain/TerrainVolume.cpp:212` | height over (x, z), and bricks of 16 corners a side where edited | the height becomes a function of the place. A brush works out one height for a column and shares it |
| K2 | Mesher | `mono.engine/scene/include/engine/scene/terrain/TerrainSurface.hpp` | closed ground over levels, in any direction, with caves | it reads one height for a column, and a ball has no columns |
| K3 | Level choice | `mono.engine/scene/src/terrain/TerrainLevels.cpp:13` | an octree round the eye | keeps a slab between two heights. 16 levels, and a planet needs 20 |
| K4 | Lattice | `mono.engine/scene/include/engine/scene/terrain/TerrainVolume.hpp:51` | whole numbers to 134,217 km at 1 m | nothing |
| K5 | Drawing | `mono.engine/render/src/terrain/TerrainChunks.cpp:117` | places relative to the eye, worked out in doubles | frustum squares use x and z, horizon at most 500 km |
| K6 | World origin | `mono.engine/world/include/engine/world/WorldOrigin.hpp` | whole steps in 64 bits, exact to 4 km round it | off by default, one a world. Four things stop it: weather, body fields on the device, far stored models, a wormhole to another world (`mono.engine/scene/src/streaming/WorldOrigin.cpp:555`). It follows characters first, so a free camera leaves it behind (`:342`) |
| K7 | Gravity | `mono.engine/scene/src/environment/Gravity.cpp` | one vector a world | ten more files read it: `Continuous`, `OwnedStep`, `PlatformStand`, `WaterStep`, `WaterRegion`, `ClothSystem`, `ClothEnergy`, `mono.engine/render/src/bodies/CollectBodies.cpp`, `CharacterController`, and the client's `Replicated` |
| K8 | Characters | `mono.engine/physics/src/MoveCharacter.cpp:591` | floor, slope and snap by `normal.Y` | an up of their own. `mono.engine/script/src/CharacterController.cpp:56` sets a yaw about +Y and undoes any tilt |
| K9 | Camera and walk input | `mono.engine/scene/src/characters/LocalIntent.cpp:191` | the walk uses the body's own up already | the camera's `basis` has to follow it |
| K10 | Rain that cuts valleys | `mono.engine/scene/src/terrain/IsleMap.cpp` | flood, drain, balance and creep on a grid | one flat square of at most 641 corners with sea all round, 20 bits for a corner (`:114`), all land scaled to one height by `Lift` (`:300`), which would undo the plates |
| K11 | Rivers and ponds | `mono.engine/scene/src/terrain/RiverNetwork.cpp` | streams, falls and beds, one network a world | 150 km square round zero, no lake filled to its rim. Water ends only in the sea or a kept pond (`:290`), the height is a plain function of (seed, x, z), and `GroundRecipe` has no key for a basin |
| K12 | Atmosphere | `mono.engine/scene/include/engine/scene/environment/Atmosphere.hpp:304` | `PlanetRadius`, `Height` and `Samples` exist | **no shader reads them.** The sky is one picture by direction, the same at every height: `mono.engine/resources/shaders/environment.comp` |
| K13 | Clouds | `mono.engine/resources/shaders/weather-clouds.glsl` | marched volume, camera may be above it, shadows | a flat box, at most 262 km round the eye. A planet has a shell of its own since P9, `planet-clouds.comp` |
| K14 | Water | `mono.engine/water/src/WaterField.cpp:106` | waves equal on CPU and GPU, shores, foam, lakes at their own heights | one height over (x, z); `mono.engine/render/src/water/WaterGpu.hpp` draws it flat to 1,000 km |
| K15 | Plants | `mono.engine/vegetation/src/Sites.cpp:289` | seeded sites, climate, up to 48 species a layer, far trees to 4 km | cells in x and z, up is +Y, a climate that the ground does not share |
| K16 | Ground layers | `mono.engine/resources/shaders/terrain-weights.glsl:134` | 16 layers by slope and height, 4 blended | up is +Y, no climate |
| K17 | Shaders that take +Y for up | 74 files, 168 lines `[M]` | | one shared up and altitude |
| K18 | Edits | `mono.engine/scene/src/terrain/SmoothTerrain.cpp:250` | saved and sent as `TerrainRegion` | 65,536 bricks a world, which is 17 km² of ground at 1 m; every client gets all; a script can ask `GetDistance` at a place, but cannot take the bricks out. Since P11 a planet keeps 4,194,304, of which a place file holds about 300,000 |
| K19 | Ground that collides | `mono.engine/scene/src/terrain/TerrainStreaming.hpp:123` | 512 squares of 32 voxels | squares become cubes |
| K20 | Rays past the ground | `mono.engine/resources/shaders/path-common.glsl:392` | an endless flat plane | a ball |
| K21 | Smaller things that take +Y for up | `mono.engine/scene/src/environment/FallHeight.cpp:47`, `mono.engine/game/src/WeatherGround.cpp:38`, `mono.engine/script/src/RainExposure.cpp:14`, `mono.engine/physics/src/Vehicles.cpp:216`, `mono.engine/game/src/WaterSpray.cpp:148`, the shore builder | falling out of the world, where rain lands, steering, spray | `UpAt`. Falling out becomes a depth under the body's surface |

Count of K17: `grep -rnE "normal\.y|vec3\(0\.0, 1\.0, 0\.0\)|direction\.y|vec3\(0, 1, 0\)" mono.engine/resources/shaders | wc -l`.

### Measured for this plan

Small programs of their own on 2026-12-30, `-O2`, one thread, 24-thread desktop with a load of 22. The octree rule is that of K3
with a `Detail` of 3 and 1 m voxels, on a planet of 6,371 km, less what is behind the horizon.

| height of the eye | chunks the ground passes through | time to choose |
|---|---|---|
| 2 m | 3,874 | 0.9 ms |
| 2 km | 2,559 | 1.0 ms |
| 10 km | 2,114 | 0.4 ms |
| 243 km | 910 | 0.1 ms |
| 2,316 km | 275 | under 0.1 ms |

| one chunk | heights asked for | time at 291 ns a height (12 octaves of 3D noise) |
|---|---|---|
| flat ground today, a column | 1,681 | 0.5 ms |
| every corner | 42,875 | 11.7 ms |
| only corners a vertex reads | 5,551 | 1.6 ms |
| blocks of 4 cells within 1.5 blocks of the ground | 16,403 | 4.8 ms `[calc]` |

The last row skipped no corner that was needed and had no wrong sign in 72 chunks. With 1.0 blocks it skipped 10 a chunk.

| map | cells | fill lakes and order the flow | gather water | one step of erosion |
|---|---|---|---|---|
| faces of 1024 | 6.3 M | 0.29 s | 0.01 s | 0.02 s |
| faces of 2048 | 25.2 M | 1.68 s | 0.09 s | 0.10 s |

With the 64 rounds of K10, coarse to fine, that is about 20 s for faces of 2048 `[calc]`.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Does the lattice of K1 to K3 cover a ball at a fair price? | it decides between one field and six bent faces | the program above | over 20 s of all workers to fill the first view: use faces | **Yes.** 3,874 chunks. First view 18 s of one thread, 64 s if a height costs 1 µs. Background work gets half the pool (`mono.engine/parallel/src/Jobs.cpp:839`), 11 workers here: 1.7 to 5.8 s `[calc]` |
| U2 | Do plates give land that looks right at 100,000 samples? | it is the point of the bake | P4 with the numbers of the paper, the eight pictures below | the pictures still fail after two rounds of new numbers: draw the uplift by hand rules on fixed plates | settled: the eight pictures pass on seeds 1, 2, 3 and 7, with no hand rules |
| U3 | What does the finished height cost? | it multiplies U1 | time 1 million places in P5 | over 1 µs: heights go into tiles that chunks share, see Tried | open. Tight: `Isles` costs 0.96 µs today and `Island` 1.3 µs ([terrain](../../engine/SMOOTH_TERRAIN.md#islands)) |
| U4 | Do 3,874 chunks fit? | device memory | count vertices in P1 | over 320 MB: `Detail` falls with the height of the eye | yes: at most 3,510 chunks and 200 MiB seen `[M]` |
| U5 | How small does the map pack? | what a joining player downloads | pack the P4 map | over 60 MB: send faces of 512 first and finer squares as one comes near | settled: 45 MB at 2048, 13 MB at 1024 |
| U6 | Do waves run over a ball without a seam? | K14 takes the phase from x and z | P7: two frames that fade into each other, wave height along the join | a dent of over 5 % of the wave: waves fade out at a join | open |
| U7 | Do the baked courses do for rivers, or must basins be worked out finer near the eye? | basins meet at divides and crossings | count cells and levels on the map | too coarse: basins | they do: 112,063 cells of seed 1 carry 1 m³/s or more, and among the 49,605 with 5 or more no water rises and none ends in nowhere `[M]` |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | bake | ground, plants, sky, water | `PlanetMap` (new), read only | an asset named by its content | at load | no map: a plain ball of noise, and a warning |
| join | map, seed | fine ground | `GroundAt` (new), a pure function | `scene/terrain` | when a chunk is made | none, it has no state |
| join | map | river net | the course, level, width and bed of each river | the map | when the ground is made | no map: no rivers |
| join | river net | ground and water | one bed and one surface | `PlanetGround` | always, it is a pure function | the net takes 0.9 s to make on 12 workers, once for a map, and the ground is awaited until then |
| join | climate | layers, plants, clouds, snow | `ClimateAt` (new) on the CPU, the same map as a cube picture on the GPU | the map | always | temperate |
| join | gravity | bodies, characters, water, cloth, particles, prediction | `GravityAt` (new) and `UpAt` (new) | `scene` | at the start of a tick, once a body | the world's vector |
| join | up | K21, shores, plants | `UpAt` | `scene` | as each runs today | +Y |
| join | up and altitude | shaders | `engine-place.glsl` (new) | render | each frame | radius 0 is flat, with +Y |
| join | origin | clouds, water, plants | places in doubles from the world's zero | `world` | when it moves | a feature that cannot move holds the origin, and planets refuse it with a message |
| link | edit | ground | brick key in the world's lattice | `TerrainRegion` | as today | as today |
| map | direction | cell of the map | face by name (`+X` to `-Z`) and two numbers, equal angles | the map | exact at corners, along edges from both faces | version in the file, an unknown one is refused |
| map | cells of a face | plants | face, x, y, seed | vegetation | per chunk | spacing changes by up to 1.41 over a face, so density goes by true area |

Not touched: audio, UI, input, animation clips, delivery, the browser client, split worlds (they refuse a moving origin), hybrid
grid ground, navigation (it is not built).

## Model

**Rule: the coarse shape is data, the fine shape is a pure function of that data, the seed and the place, and a change is a
brick. Nothing else is kept.**

```text
once        plates -> climate -> rain and valleys -> drainage, lakes -> the map, a file
on approach map + seed -> height(place) -> chunks, colliders, plants, stones     thrown away when far
on a change bricks over that ground -> saved, sent
on a frame  sky, clouds, sea and far light from the map and the eye
```

So the bake may use sine, floats of any kind, a GPU or a model, since only its file counts. The fine function runs on servers and
clients and must give equal bits: `+ - * /`, `floor` and the root only, as in `mono.engine/scene/src/terrain/GroundNoise.hpp`.

**Ground.** One field, as now. For a planet the distance at a place `p` is `length(p - middle) - radius - height(direction)`, in
doubles, and the least of all bodies in the world. There are no faces in it, so there is no seam, and caves, digging and
building go on any side. A chunk asks its blocks of 4 cells first and reads corners only where the ground is near. Whether a
block counts depends on the block alone, so two chunks that meet decide alike.

**Up.** `UpAt(place)` is the way out of the nearest body, and +Y in a flat world. Altitude in a shader is
`a + (2(R + a)t + |p|²) / (sqrt((R + a)² + 2(R + a)t + |p|²) + R + a)`, with `a` the eye's altitude, `p` the place from the eye and
`t = dot(p, up)`. Length less radius in floats is wrong by up to half a metre on Earth.

**Bake.**

1. Plates. 60,000 to 100,000 places spread evenly, 20 to 40 plates, steps of 2 million years, 250 million years. Subduction lifts
   chains and arcs, continents fold where they meet, new sea floor sinks as it ages, plates rift. After Cortial and others, 2019
   `[W]`, who give the constants in a table and time a step at 0.19 s for 60,000 places, with 0.8 s more where floor is made or a
   plate rifts.
2. Climate. Temperature by latitude and height, winds by latitude in three belts a side, water carried from the sea and dropped
   as it climbs.
3. Rain. The method of K10 on six faces: uplift from step 1, water from step 2, hard and soft rock. It keeps the heights the
   plates gave, and its order does not depend on the number of workers.
4. Drainage. Every hollow is filled to its rim. A dry climate leaves it a basin with no lake, or a smaller salt one.

A cell is 8 bytes: height and water level (16 bits each); moisture; flow; way of the flow with the kind of rock; way of the fold
with its age. Temperature is worked out from latitude and height, so it is not kept.

**Fine ground.** The map gives a smooth base. On it go ridges along the fold (young chains sharp, old ones round), furrows down the
slope as in `mono.engine/scene/src/terrain/IslandGround.cpp`, dunes, plains, shelf and trench, each by the map's weights and none
by an "if", so one kind of land goes over into the next. Coasts choose beach or cliff by slope and rock.

**Biomes.** No list of biomes with borders. A `TerrainLayer` and a plant species each say the temperature and moisture they like
and how softly it ends, and both read `ClimateAt`. Sand, dry grass, bush and forest then thin out into each other in the ground
and in the plants at the same place. The far colour of a forest is the same density without its trees.

A biome has a name all the same, for scripts, plant lists and maps. It is a wish for a temperature and a moisture with soft ends, like
that of a species, so a place has shares of several and they add up to one. One table in `scene` holds them, and the ground, the
plants and `GetBiomeAt` (new) read it. The numbers below are a first guess `[G]`: tune them until each covers 1 % of the land of
seed 1 or more.

| biome | mean °C | moisture | ground | what stands there |
|---|---|---|---|---|
| Ice | under -12 | any | ice, bare rock | nothing |
| Tundra | -12 to -2 | any | moss, gravel | knee-high shrubs, moss, heather |
| Boreal Forest | -4 to 6 | over 0.3 | needles, moss | narrow cones |
| Cold Steppe | -2 to 10 | 0.12 to 0.35 | short pale grass | grass, lone low trees |
| Temperate Forest | 6 to 18 | 0.4 to 0.75 | leaves, earth | wide round crowns |
| Temperate Rain Forest | 6 to 18 | over 0.75 | moss, fern | very tall trees, moss on them |
| Meadow | 5 to 20 | 0.25 to 0.45 | green grass | flowers, trees in groups |
| Dry Scrub | 14 to 24 | 0.2 to 0.45 | pale earth | low crooked trees, bushes |
| Desert | over 10 | under 0.15 | sand, stone | cactus, thick stems that hold water |
| Savanna | over 20 | 0.15 to 0.45 | tall yellow grass | flat crowns far apart |
| Dry Tropical Forest | over 20 | 0.4 to 0.7 | red earth | light crowns, swollen trunks |
| Rain Forest | over 20 | over 0.7 | dark earth, fern | tall trunks with buttress roots, closed roof |
| Wetland, Tropical Shore | by water | wet | mud, sand | reeds and stilt roots, palms |

**Forest from afar** `[U]`. One wood is drawn three ways, and all three ask one function how thick it stands at a place, so nothing moves
or changes colour where one takes over. How far each reaches is a matter of pixels `[calc]`, for trees of 20 m at 1080 lines:

| from the eye | what is drawn | why there |
|---|---|---|
| to `FarDistance`, 1.6 km in the demo | the trees, far ones as pictures | as today |
| on to about 20 km | fur: the ground again in a few slices, each with only the crowns that reach there, as far grass is (`terrain-turf`) | past it 20 m is under a pixel, and slices would cost and show nothing |
| on to space | dark woods on the ground itself: edges, clearings, stands of different green, rough light | at 141 km a pixel is 150 m wide |

**Trees of its own.** A planet's seed also makes tree species that no other planet has. An invented species is a `SpeciesRecipe` like
any other, a pure function of the seed, the biome and its number in that biome, and the biome bounds it: cold gives needles and
narrow cones that shed snow, dry gives small leaves and thick stems, wet and warm gives height and wide leaves. Height, trunk, crown
and spacing go together as they do in real trees, so none is a stick or a lollipop. The built-in species stay the default: a
`VegetationLayer` says how much of its wood is invented and how strange it may be, and only those two numbers are saved. A species needs up to
six far pictures and a view has room for 64, so a temperate forest alone fills it `[M]`. How they are shared out belongs to P10c.

**Rivers.** One net for the whole planet, made from the map's flow when the ground is made. Course, level, width and bed are pure
functions of the map and the place, and the height of the ground has the valley cut into it. So there are no divides, no crossings and
nothing to wait for, and server and client cannot differ. Courses wind by slope and flow, valleys widen with flow and soft rock. Near
the eye K11's ribbons are laid along the same points. The finest brook is as wide apart as the map's cells, 1.5 km at 1,000 km.

Rivals: six bent faces of height tiles are cheaper by the 3 to 10 times above, but bring twelve edges and eight corners into
the mesher, brushes, colliders and rivers, and a second kind of ground for caves. Turning the world so that up is always +Y near the
player saves K7 to K17, but parts would change their coordinates as one walks, two players would need two frames, and a 500 m
asteroid would still be wrong.

### What a script sees

```lua
local planet = Instance.new("TerrainPlanet")   -- a class of its own, beside TerrainIsland
planet.Radius = 1_000_000                      -- metres
planet.Position = Vector3.new(0, -1_000_000, 0) -- its middle; this is the default
planet.Seed = 7
planet.Map = "demoassets/Planet/planet/aurelia.planet" -- or published content; empty: a ball of noise
planet.SeaLevel = 0
planet.Gravity = 9.81
planet.Parent = workspace.Terrain
```

All of `TerrainPlanet` (new) and its `SeaLevel` (new) is saved and sent as any instance. `Terrain:FindGround`, `FillBall`, `DigBall` and
the others work as they do. `ReadHeights` and `ReadWater` go by x and z, so a planet refuses them. New: `workspace:GetUpAt(p)`, `workspace:GetGravityAt(p)`,
`TerrainPlanet:GetClimateAt(p)`, `GetAltitudeAt(p)`, `PointAt(latitude, longitude, altitude)`; and for saving,
`Terrain:GetEditedRegions()`, `ReadRegion(key)`, `WriteRegion(key, buffer)` and the event `RegionChanged` (new).

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| Hillaire's sky, 2020 `[W]`: small tables on the ground, a direct march from space | always. 0.31 ms at 1280x720 on a GTX 1080, 0.5 ms from space | tables with four axes | 250 ms to renew them `[W]` |
| Priority flood | lakes and flow order in one pass, measured above | rivers from noise | they run uphill |
| Shore, wave, river and plant code as it is, in a flat frame near by | within 4 km the ground falls 1.3 m on Earth, 8 m at 1,000 km | one flat frame on a body under 10 km | the tilt is over 20 degrees |
| Terrain Diffusion `[W]` as a bake step for one region: 23 km map in, 90 m heights out, its code is MIT | 0.66 s for 46 km a side on an RTX 3090 Ti: all land of a 1,000 km planet in about 20 min `[calc]` | it in play, or as something each machine runs | it promises equal output for a seed, not equal bits on two cards. The licence of its weights was not found |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| map | file, memory (201 MB raw at 2048) | never changes | 0 | decides |
| temperature, moisture and rock for shaders | device, cube picture with half the map's cells along a face, 34 MB with its smaller sizes | load | 0 | shown |
| chunks | device | recipe over their area, bricks | at most 4 MiB, as now | shown |
| colliders | server, and clients near by | same | 0 | decides |
| river net | memory | never changes | 0 | decides |
| sky tables, cloud steps | device | sun, eye | 0 | shown |
| bricks | world | brush | what changed | decides |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| bake | Studio, server or tool, all workers | nothing in play | one step, can be stopped |
| chunk | background workers | nothing | one chunk, about 5 ms |
| up and gravity | the tick | nothing | with the walk over bodies |

A server without a GPU does all that decides.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `planet.heights` (new), `planet.height-time` (new) | chunk mesher | count, ns a sample | U3, and the blocks rule |
| `planet.levels-behind` (new) | where a chunk set is shown | levels, ms | descent |
| time of each bake step | bake | s, MB | bake budget |
| device passes for sky, clouds, sea | the render graph's own timers | ms | frame |

Counters are always on; `just bench demo.planet` prints them once P12 has replaced that demo. It runs at 2560x1440 and reports on one
machine, so it gives the numbers and is never a gate (`docs/PROFILING.md`). Suites decide pass or fail.

**The eight pictures.** `[U]` Looks are judged by whoever builds the slice, from eight pictures of one planet, and nobody waits for the
user. They come from the hidden client at 2560x1440 and are kept with the notes of the slice.

- From space: the eye 2.5 radii up and looking at the middle, over N and S (the poles), E and W (the equator at 90 degrees each way),
  NE and SE (45 degrees north and south at longitude 0), NW and SW (the same at longitude 180). Every place on the globe is then
  within 55 degrees of the point under some eye `[calc]`. The sun stands behind the eye. P6 and P9 take a second set with it at the side.
- From the ground or the air: the eye in one place, looking the eight ways of the compass.

| look for | fails when |
|---|---|
| seams | a line on an edge or a corner of the baked faces, or where chunks or waves meet |
| holes | any sky or black seen through ground or sea |
| plates | land is round blobs, mountains have no direction, or no chain follows a coast or a join of continents |
| climate | no ice at a pole that is cold, no dry belt, or a biome that ends in a hard line |
| water | a river that stops, climbs or crosses another; a lake that is not level |
| repeats | the same shape seen twice |
| one side | any of the eight looks clearly worse than the others |

Each picture gets pass or fail for each line, with what was seen. A fail is mended and all eight are taken again.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| six-face heightfield contract of this file | deleted here | this page | done |
| `builtin_demos/Planet` (a 70 m ball built in Luau) | replace | the new demo has three bodies too, and keeps the crack test `mono.engine/examples/tests/e2e/Planet.cpp` | P12 |
| the example of a quadsphere face in the terrain skill | replace with a `TerrainPlanet` example | `just skills-check` | P1 |
| `PlanetRadius`, `Height`, `Samples` that nothing reads | modernise | a picture changes with each | P6 |
| one gravity vector read in eleven files | replace with `GravityAt` | no other reader is left | P2 |
| hold of the origin by weather | keep for `WeatherCompute` | its storm is a flat box in one place, and moving that is a slice of its own | none |
| flat ground, `Island`, `Isles` | keep | their suites pass unchanged | all |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| P1 | Round ground: `TerrainPlanet` with noise, blocks of corners, shell and horizon in the octree, colliding cubes, `FindGround`, digging | closed mesh at 6 axes, 8 diagonals and 20 random places over 3 levels; a tunnel through a 500 m ball; flat suites unchanged; flight from 2,316 km to 2 m has no hole | `just test`, suite `engine.scene.terrainplanet` (new) | first view 6 s, 320 MB | first view over 20 s: height tiles |
| P2 | Up and gravity: `GravityAt`, `UpAt`, characters, seats, vehicles, camera, prediction, falling out of the world; origin on for planets, and it follows a free camera | a walk once round a 500 m ball ends within 0.5 m of where it began; 100 boxes come to rest on all sides; a replay of a flat world is equal to the bit | `just test`, suite `engine.physics.roundworld` (new), `just determinism` | 0.1 ms a tick at 10,000 bodies | flat replays differ |
| P3 | `engine-place.glsl` in the shaders of K17, light by local up | the same scene at zero and on the far side of the planet gives pictures equal within 2 of 255; flat pictures unchanged | `just test-pr`, suite `engine.render.roundworld` (new) | 0.1 ms a frame | a flat picture changes |
| P4 | Bake and map file, tool and Studio panel with a globe preview | same input gives the same file with 1 and with 24 workers; every land cell drains to sea or a lake; land share within 2 % of `LandShare` (new); the eight pictures of the bare globe pass | `just planet-bake` (new) | 180 s, 4 GB, 60 MB file | U2 |
| P5 | Fine ground and blended layers from the map and climate | no two neighbour metres differ in a layer's weight by over 0.05 where slope is level; 10,000 heights equal to the bit to a table kept in the suite, on each platform CI builds; 1 million heights timed | `just test`, suite `engine.scene.planetground` (new) | 1 µs a height | U3 |
| P6 | Sky: air from ground to space, dusk line, haze, stars and moon by place | the eight pictures pass from space, and from 2 m, 10 km and 243 km; the mean of the picture never steps by over 2 of 255 in a 60 s climb | `just test-pr`, suite `engine.render.planetsky` (new) | 0.6 ms | over 1.5 ms: half size, built up |
| P7 | Sea and lakes as shells, waves, shores, floating, under water | a boat floats level at the equator and at both poles within 1 degree; lakes stand at their rim; the eight pictures pass from space and from a shore, with no seam in the waves | `just test`, suite `engine.water.roundworld` (new) | 1.5 ms | U6 |
| P8 | Rivers from the map as one net, cut into the ground | every river falls all the way to sea or lake, on two maps; no step over 0.1 m along a course, at a lake or at a mouth; no pop on the flight; the eight pictures pass from 10 km over a confluence | `just test`, suite `engine.scene.planetrivers` (new) | 0.1 µs a height | U7 |
| P9 | Cloud shell from the climate, seen from above and below, with shadows | the eight pictures pass from space, with no streak at the limb; clouds stay over their place as the eye goes from 243 km to 2 m | `just test-pr`, suite `engine.render.planetclouds` (new) | 2 ms | over 4 ms: painted shell above 20 km |
| P10 | Plants, stones and far forest on the ball | density by true area within 3 % at a face's middle and corner; trunk within 1 degree of up; no jump in colour over 10 of 255 where trees end; the eight pictures pass from 73 m at a forest's edge | `just test`, suite `engine.vegetation.roundworld` (new) | 16.7 ms a frame at 2 m | 6 chunks of plants a tick cannot keep up at 50 m a second |
| P10b | Biomes by name: the table above, `GetBiomeAt` (new), plants chosen from it over a whole planet | shares add up to 1 within 0.001 and differ by under 0.05 over 100 m of level ground at 10,000 places; each biome covers 1 % of the land of seed 1 or more; one picture on foot and one from 300 m in each biome passes | `just test`, suite `engine.scene.planetbiomes` (new) | 1 µs a place | a border shows as a line |
| P10c | More kinds of tree, and species invented from a seed | 1,000 seeds in each biome give recipes inside all bounds and `PLANT_TRIANGLES`; same bits on every machine; one sheet of trees a biome, in which a stranger can tell the biomes apart and no tree looks broken | `just test`, suite `engine.vegetation.invented` (new) | 2 ms a species, the leaf budget of today | over 64 atlases in one view |
| P10d | Forest from afar: fur past the last tree, woods as patches from space, one density for all three | no frame over twice its neighbours on the flight, and the mean of the picture never steps by over 2 of 255 where one takes over; the share of ground under crowns in pictures of the three is within 5 % at the same place; the eight pictures show woods | `just test-pr`, suite `engine.render.farforest` (new) | 1 ms at 2560x1440 for fur, 0.1 ms for patches, no wood code in ray programs | fur over 2 ms with 6 slices: patches with height from the light alone |
| P10f | Low plants from afar: the ground draws coarse grass, herbs and shrubs from the table of the far woods, and the real ones take their place where they are drawn | no ring where plants end: mean colour of a ring of painted plants is within 13 of 255 of real ones drawn out to 250 m, in four biomes (neighbour rings of real plants differ by as much, since the ground does); cover within 5 % of the real plants; ground that was just reached is never bare | suite `engine.render.farforest` (new), Meadow from 60 m up before and after | 0.3 ms at 1280x720, 0 without planets | a shell over 0.3 ms: colour and normal alone |
| P10e | Animals by biome, one library each on one kit, and life in sea, lakes and rivers | same seed gives the same herds at 200 places; feet within 5 cm of the ground and under 5 cm of slide at a walk; one picture for each of the 14 biomes and each dive view in which the kind is known from its outline at 60 m; scripts of all life under 0.5 ms a frame at p95, pictures under 0.4 ms at 1280x720 | `~/.cache/planets/life/check.sh BIOME` (new), `just bench` with `Animals` on and off | sea animals and biome animals want two ways to choose who lives where: stop, one way only |
| P11 | Edits: sent only to who is near, read and written by scripts, saved in a file, a data store or a place | 200,000 edited bricks on disk with 65,536 in memory; a player who joins gets only those within reach; written, wiped, read back equal; hostile bytes refused | `just test`, suite `engine.scene.planetedits` (new) | 1 ms a tick on average for 64 players | joining takes over 10 s |
| P12 | Demo, docs, skills, three rounds of optimisation against the budgets, this page cut down | `just check-pr` passes, and all budgets of the first table are met in `release` | `just check-pr`; numbers from `just bench demo.planet` | the first table | three rounds gain under 5 % each |
| P13 | Later: a world for each group of players far apart, with one store of edits | two players on two sides, each exact to 1 mm; they meet and see each other | `just test`, suite `engine.game.planetgroups` (new) | 10 ms a tick for 4 groups | the worlds disagree about an edit |

P1 and P4 do not wait for each other. P2 needs P1, P3 needs P2, P5 needs P1, P3 and P4. P6 needs P3. P7, P10 and P11 need P5. P8
needs P7. P9 needs P5 and P6. P12 comes last.

**Settings.** `Radius` 250 m to 10,000 km. `SeaLevel` minus 11,000 to 9,000 m, or none. `Gravity` 0 to 100, 0 is none. The bake takes
`Seed`, `Plates` 2 to 64, `LandShare` 0 to 1 and `Age` 0 to 500 million years. Junk becomes the default. A map of another radius is stretched, with a warning. With several bodies the pull of each falls with the square of the
distance from its middle, and up is that of the nearest surface.

**Who meets it.** Player on foot, in a vehicle, in a boat, floating in space; free camera; a server with no GPU; somebody who joins
late; Studio with a brush; a script. Loose parts far from any player sleep, since the ground there does not collide.

**The walk.** Open Studio, add a planet, press Bake, see the globe turn in the panel, press Play, stand on a beach, dig a hole,
fly up until the planet is a ball, land on the other side, come back: the hole is there.

## Not doing

- A turning planet, orbits that bodies feel, real distances between planets.
- Generated caves, lava, glaciers that flow, seasons.
- Weather that is simulated round the whole planet. The shell follows the climate; the storm code stays regional.
- Ground made on the GPU. It could only be shown, the server needs the same ground, and U1 says workers suffice.
- Generation on clients that the server trusts.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| read every corner of a chunk | 11.7 ms a chunk | the blocks rule does it in 4.8 `[calc]` | never |
| blocks within 1.0 of their width | 10 corners a chunk skipped | a wrong corner is a dent | steeper ground than the test had needs more than 1.5, and P1 tests cliffs |
| tiles of heights shared by chunks, and coarser noise for far chunks | up to 10 times fewer heights | two levels then disagree where they meet, and the mesher needs a rule for it | a height costs over 1 µs |
| the 1 km map of Earth's size held whole | 4.8 GB | | a planet is one offline product |

## Sources

- Cortial, Peytavie, Galin, Guérin: [Procedural Tectonic Planets](https://perso.liris.cnrs.fr/eric.galin/Articles/2019-planets.pdf), 2019. Read.
- The same: [Real-Time Hyper-Amplification of Planets](https://hal.science/hal-02967067), 2020. Only the abstract could be read.
- Hillaire: [A Scalable and Production Ready Sky and Atmosphere Rendering Technique](https://diglib7.eg.org/bitstream/handle/10.1111/cgf14050/v39i4pp013-022.pdf), 2020. Read in part.
- Goslin: [Terrain Diffusion](https://arxiv.org/abs/2512.08309) and its [code](https://github.com/xandergos/terrain-diffusion). Read in part.
- Patel: [Planet generation](https://redblobgames.com/x/1843-planet-generation). Known from a search summary only.
