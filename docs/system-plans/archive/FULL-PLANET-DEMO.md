# Full planet demo

**Status: built since 2026-12-31**, as slice P12 of the [planets plan](PLAN-procedural-planets.md).

The engine makes the ground, the sky, the sea and the pull of a planet. This page holds only the scene that shows them, and
what a player does in it.

## Goal

One world with a small star system. You fly from deep space to a low orbit and down to the ground with no loading screen, walk
about, and fly off to the next body. `Tab` opens a map from which you travel anywhere.

Three views it is judged by:

1. Low orbit: a glowing limb, the night side, stars and a far sun.
2. The map: whole bodies, their names and places to go to.
3. Near the ground: craters or valleys, haze over the distance, and a scale you can feel while you fly fast.

## The system

| body | radius | where | what it shows |
|---|---|---|---|
| Aurelia, a planet | 1,000 km | the world's zero lies on it | plates, climate, rivers, sea, clouds, forest |
| Khepri, a moon | 270 km | 60,000 km from Aurelia, as large in the sky as our own moon | craters, no air, a black sky by day, a third of the pull |
| Belt, up to six asteroids | 250 to 800 m | 3,000 km from Khepri | walking right round a body, digging a tunnel through it |
| Small rocks | 1 to 50 m | round the belt | instances, only to look at |
| Star | a disc and a light | a direction | day, dusk and night |

Eight round bodies is the most a world holds, and all of them lie within its 134,217 km. Our own moon is 384,400 km away, so
real distances do not fit into one world. They would need a world for each body and a wormhole between them, and that comes
after the planets plan.

The bodies stand still, and the sun and stars turn. Ground that moves would carry every part and player on it (D3 of the
planets plan).

## How it is built

`builtin_demos/Planet` is replaced by this demo and keeps its name. It is a script on the server, a script on the client,
and one map file for Aurelia. Khepri and the asteroids need no map: they are a ball of noise with craters.

| part | does | stands on |
|---|---|---|
| bodies | makes one `TerrainPlanet` (new) for each row above | P1, P4, P5 |
| ground look | `TerrainLayer` and plant species with the climate they like | P5, P10 |
| sky and sea | sets `Atmosphere`, clouds and water of each body | P6, P7, P9 |
| flight | free camera with six ways to move. The wheel changes its speed from a walk to 1,000 km a second | the scriptable `Camera` that exists |
| walk | step out of the flight onto the ground and back | P2 |
| map | whole bodies in a `ViewportFrame`, a list of places beside it | exists |
| travel | see below | P1 |
| readings | height, speed, body, chunks shown and missing, milliseconds | the counters of the planets plan |

### Travel

1. A place is a body with latitude, longitude, height and a way to look. It is turned into a place in the world by `PointAt`.
2. The ground there is asked for before anybody moves. The map stays open and shows how much is there.
3. When the ground under the camera is there in a coarse form, and at full detail within 200 m, the camera moves, and with it
   the world's origin.
4. After 5 s it moves anyway and stands 2 km higher. It never arrives under the ground or over a hole.

## Done when

| # | what | how it is shown |
|---|---|---|
| F1 | one flight from 60,000 km to a stand on Aurelia's shore, with no hole and never more than 2 levels too coarse for over 1 s | `mono.engine/render/tests/e2e/PlanetSystem.cpp`, along the demo's own flight |
| F2 | travel to Khepri and back 20 times: the camera is over the ground each time, and memory ends within 5 % of where it was after the first | the same suite; the memory by hand, in the client |
| F3 | a player walks right round an asteroid and falls through a tunnel dug through its middle | `mono.engine/game/tests/RoundCharacters.cpp` |
| F4 | a hole dug on Aurelia is there after travel, after a save and for a player who joins later | travel in the first suite, saving in `mono.engine/game/tests/PlanetEdits.cpp`, a player who joins later in `mono.engine/replication/tests/PlanetEdits.cpp` |
| F5 | the budgets of the planets plan | `just bench demo.planet` in `release`, reported and not a gate |
| F6 | the three views, and Aurelia and Khepri from eight sides | the [eight pictures](PLAN-procedural-planets.md#instruments) and their list, checked by the builder |

## Not in it

Survival, vehicles, creatures, landing gear, trade, building, and planets that break. City lights and eclipses come after F6 if
the pictures ask for them.

## What changed since the first version

| first version | now | why |
|---|---|---|
| a planet from six bent faces, each with a tree of patches, all of it in Luau | the engine's own ground, asked for with one instance | one field already gives levels, digging, collision and rays |
| Earth's size and distances | 1,000 km, and a moon at 60,000 km | the map is finer, and both fit into one world |
| turning bodies on orbits | bodies stand still | above |
| shaders, passes and compute kernels for scripts, as things to build first | not needed here | sky, sea and clouds belong to the engine. Material graphs and buffer compute exist for scripts by now |
| floating origin and large coordinates, as things to build first | exist | `mono.engine/world/include/engine/world/WorldOrigin.hpp` |
