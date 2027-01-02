# How planets work

A `TerrainPlanet` is a round world that one sees whole from space, flies down to without a loading screen, and walks on
anywhere. This page is for whoever changes that. To use one, read these:

| For | Read |
|---|---|
| the instance, its map, moons, baking, climate, edits | [Smooth terrain](SMOOTH_TERRAIN.md#planets) |
| which way is up, and how things fall | [Gravity](GRAVITY.md#on-a-round-world) |
| air, clouds, rain and snow | [The sky of a planet](SKY_FROM_SPACE.md) |
| sea, lakes and rivers | [Water](WATER.md#round-a-planet) |
| trees, biomes, woods from afar | [Vegetation](VEGETATION.md#on-a-planet) |

What is still missing is in [the planets plan](../system-plans/planets.md).

## The rule

**The coarse shape is data, the fine shape is a pure function of that data, the seed and the place, and a change is a
brick. Nothing else is kept.**

```text
once        plates -> climate -> rain and valleys -> lakes, rivers -> the map, a file
on approach map + seed -> height(place) -> chunks, colliders, plants, stones     thrown away when far
on a change bricks over that ground -> saved, sent
on a frame  sky, clouds, sea and far light from the map and the eye
```

The bake may use sine, floats of any kind, a card or a model, since only its file counts. The fine function runs on
servers and clients and must give equal bits: `+ - * /`, `floor` and the root, as in
`mono.engine/scene/src/terrain/GroundNoise.hpp`. Refuse a sine or a power there.

## The parts

| Part | Where | Keep in mind |
|---|---|---|
| bodies, up and pull | `mono.engine/scene/include/engine/scene/planets/Planets.hpp` | `UpAt` is the way out of the nearest body and +Y in a flat world. Ask it, and never take +Y |
| the map | `PlanetMap.hpp` beside it | six faces of 64 to 8192 cells a side, equal angles, 8 bytes a cell. It smooths by distance on the ball and not by rows, so edges and corners leave no seam |
| the bake | `PlanetBake.hpp` | five steps: plates, shape, climate, rain, water. The same numbers give the same map with one worker and with many |
| fine ground | `PlanetGround.hpp` | ridges along the folds, furrows, dunes, plains, shelf and trench, each by a weight of the map and none by an "if" |
| rivers | `PlanetRivers.hpp` | one net for the whole body, made once from the map. The bed is cut and the water laid by the same net, so no machine can differ |
| biomes | `PlanetBiomes.hpp` | a biome is a wish for warmth and wetness with soft ends. A place has shares of several that add up to one. Ground, plants and `GetBiomeAt` read one table |
| woods from afar | `FarWoods.hpp`, `terrain-woods.glsl` | one function says how thick a wood stands, so trees, fur and dark patches agree where one takes over |
| clouds, rain and snow | `PlanetWeather.hpp` | the same numbers in `planet-cloud-cover.comp`, `planet-cloud-noise.comp` and `planet-cloud-field.glsl`. Change both, `engine.render.planetclouds` compares them |
| waiting for a map | `PlanetWait.hpp` | bodies near it are held, with their speed, until the land is known. Where a thing ends must not hang on how fast a file was read |

**Ground is one field, also for a ball.** The distance at a place is `length(place - middle) - radius - height(way
out)`, in doubles, and the least of all bodies. It has no faces, so it has no seams, and digging, caves and building
go on every side.

**A chunk asks blocks before corners.** `RoundBlocks` in `mono.engine/scene/src/terrain/TerrainSurface.cpp` asks
blocks of 16 corners, then 4, then 2, and reads a corner only near the ground. Whether a block counts as far depends
on the block alone, so two chunks that meet decide alike. A block must be 1.5 of its widths off the ground, a large
one 2: with 1.0 a test skipped 10 corners a chunk that were needed.

**Altitude in a shader** is `a + (2(R + a)t + |p|²) / (sqrt((R + a)² + 2(R + a)t + |p|²) + R + a)`, with `a` the
altitude of the eye, `p` the place from the eye and `t = dot(p, up)`. Length less radius in floats is wrong by up to
half a metre on Earth. A radius of 0 is a flat world with +Y up.

**Edits** lie in the world's lattice as on flat ground. The ones far from all players go to `TerrainPack`s on disk,
and a client is sent those near it ([The edits of a planet](SMOOTH_TERRAIN.md#the-edits-of-a-planet)).

**The origin of the world follows the players**, since a float is coarse far out. Weather, a `GpuBodyField`, a model
far away and a wormhole to another world hold it still (`mono.engine/scene/src/streaming/WorldOrigin.cpp`).

## Decided

| | |
|---|---|
| The planet stands still | sun and stars turn round it. A turning one would carry every part, body and player on it |
| The map is a file | sent once like any asset. Baking on each machine would ask each to wait, and the whole bake to give equal bits |
| 1,000 km is the planet we judge by | Earth's size has to work as well |
| A world is flat or has planets | at most 8 bodies, all within the 134,217 km of its lattice |
| Generated caves, roads, pads and islands | not on a planet. Caves are what somebody digs |

## How fine a map is

| Radius | Metres between cells, faces of 2048 |
|---|---|
| 10 km | 7.7 |
| 100 km | 77 |
| 1,000 km | 767 |
| 6,371 km, Earth | 4,900. Faces of 8192 bring 1,220 |

A map of 2048 is 45.6 MB as a file and 201 MB in memory. One of 1024 is 13 MB as a file.

## What it costs

Measured on 2027-01-01 in a `bench` build at 2560 by 1440 on a GeForce RTX 4090, with other work on the machine, from
`just bench demo.planet.orbit` and its neighbours:

| View | Middle | 1 in 100 takes longer than |
|---|---|---|
| orbit, 240 km up | 6.2 ms | 10.5 ms |
| shore | 4.6 ms | 6.8 ms |
| forest | 6.7 ms | 7.7 ms |
| the flight | 10.5 ms | 14.7 ms |

| | |
|---|---|
| the first view of a mountain from 2 m, whole | 2.4 s |
| a height on a mountain | 0.7 us alone, 0.2 to 0.3 as one of eight together |
| ground on the card | 200 MiB at most |
| a bake with faces of 2048, 24 threads | 47 to 85 s, 1.4 GB |

More than 64 ground tasks at once, or more than 4 MiB sent to the card in a frame, gained nothing.

## How its looks are judged

From eight pictures of one planet, by whoever changed it, and all eight again after each mend.

- From space the eye stands 2.5 radii out and looks at the middle: over both poles, over the equator at 90 degrees
  east and west, and over 45 degrees north and south at longitudes 0 and 180. The sun stands behind the eye, and for
  sky and clouds once more at the side.
- On the ground or in the air the eye stays in one place and looks the eight ways of the compass.

| Look for | It fails when |
|---|---|
| seams | a line on an edge or corner of the baked faces, or where chunks or waves meet |
| holes | sky or black shows through ground or sea |
| plates | land is round blobs, mountains have no direction, or no chain follows a coast or a join of continents |
| climate | no ice at a cold pole, no dry belt, or a biome that ends in a hard line |
| water | a river that stops, climbs or crosses another, or a lake that is not level |
| repeats | the same shape twice |
| one side | one of the eight looks clearly worse than the others |

## Tried and refused

| | Why |
|---|---|
| six bent faces of height tiles | twelve edges and eight corners in mesher, brushes, colliders and rivers, and a second kind of ground for caves |
| turning the world so that up is always +Y near the player | parts change their place as one walks, two players need two frames, and a rock of 500 m is still wrong |
| reading every corner of a chunk | 11.7 ms a chunk, where blocks of four within 1.5 came to 4.8 by reckoning |
| tiles of heights that chunks share | two levels then disagree where they meet. Look again if a height costs over 1 us |
| a map of 1 km for the whole Earth in memory | 4.8 GB |
| rivers from noise | they run uphill |

The plates are after Cortial, Peytavie, Galin and Guérin,
[Procedural Tectonic Planets](https://perso.liris.cnrs.fr/eric.galin/Articles/2019-planets.pdf), 2019. The sky is after
Hillaire, [A Scalable and Production Ready Sky and Atmosphere Rendering
Technique](https://diglib7.eg.org/bitstream/handle/10.1111/cgf14050/v39i4pp013-022.pdf), 2020.

## The demo

`builtin_demos/Planet` is one world with four kinds of body. Real distances do not fit: our own moon is 384,400 km away.

| Body | Radius | Where | Shows |
|---|---|---|---|
| Aurelia | 1,000 km | the world's zero lies on it | plates, climate, rivers, sea, clouds, forest |
| Khepri, a moon | 270 km | 60,000 km off, as large in the sky as our moon | craters, no air, a black sky by day, a third of the pull |
| up to six asteroids | 250 to 800 m | 3,000 km from Khepri | walking round a body, a tunnel through it |
| small rocks | 1 to 50 m | round them | instances, only to look at |

Travel asks for the ground first. A small camera, the scout, stands where the eye will stand, and the eye goes once
the ground within 200 m is as fine as it gets. After 5 s the eye goes 2 km higher, where coarse ground will do, and
comes down when the rest is there. So it never arrives under the ground or over a hole.

Tests: the flight and travel in `mono.engine/render/tests/e2e/PlanetSystem.cpp`, walking round and through an asteroid
in `mono.engine/game/tests/RoundCharacters.cpp`, edits in the three files named `PlanetEdits.cpp` under `scene`,
`game` and `replication`.
