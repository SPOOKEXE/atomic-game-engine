# Planets plan

**Status: round planets are built, in v0.28. Open: a world for each group of players (P13), the budgets that were
missed, and the limits below.** Checked against `3b9f0a18b` on 2027-01-02. The code was read; no number was measured
again.

How they work, what was decided and how looks are judged is in [How planets work](../engine/PLANETS.md). The star that
lights them is the [star plan](star-light.md), and generated land in layers is [layered
generation](procedural-generation.md#part-a-layered-generation).

Marks: `[M]` measured on 2027-01-01, at 2560 by 1440 on an RTX 4090 in a `bench` build where nothing else is said, while
other work used the machine. `[U]` said by the user.

## P13: a world for each group of players far apart

`[U]` Decided on 2026-12-30: first all players are within 8 km of each other, or walk on coarse ground. Groups come
later.

One origin serves everybody today, so those farther than 4 km from it stand on coarse places.

| | |
|---|---|
| what | a world for each group of players far apart, with one store of edits |
| done when | two players on two sides, each exact to 1 mm; they meet and see each other |
| command | `just test`, suite `engine.game.planetgroups` (new) |
| limit | 10 ms a tick for 4 groups |
| stop when | the worlds disagree about an edit |

Real distances between planets want the same: a world for each body and a wormhole between them. Today such a wormhole
holds the origin still (`mono.engine/scene/src/streaming/WorldOrigin.cpp`), and that has to end first.

## Budgets that were missed `[M]`

| # | what | is | goal |
|---|---|---|---|
| B1 | orbit, the slowest frame in 100 | 10.5 ms | 8.3. A quiet machine has to show it first. One round of optimisation was done and not three, as the middle fits |
| B2 | open sea that fills the picture; a shallow sea from 12 m | 1.97 and 2.39 ms | 1.5 |
| B3 | a river mouth from 2 m; a lake with an outflow, on top; a brown river that fills the picture | 2.7, 0.15 and 1.56 ms | 1.5, 0.1, none set |
| B4 | sending edits to 64 players who walk, a tick | 0.63 to 0.77 ms, 1.1 to 1.5 at p95 | 1 |
| B5 | all 64 jump at once | the longest tick 2.7 ms, once 4.3; colliders up to 265 ms in one tick | 1 on average |
| B6 | a ball of 4 m dug on a mountain, its colliders | 0.5 and 1.3 ms at p95 | 2 for both |
| B7 | a ball of 100 m by a script, with three workers | holds a tick for up to 38 ms | none set |
| B8 | rivers, for each height | 0.09 us, 0.18 on a mountain | 0.1 |
| B9 | a look up of biomes, with the height | 1.0 to 1.2 us, 4.1 | 1 for all |
| B10 | low plants from afar, at 1280 by 720: meadow, savanna, desert, tundra | 0.37, 0.22, 0.14, 0.55 ms | 0.3 |
| B11 | woods as patches, from 500 m and from 4 km | 0.17 and about 2 ms | 0.1 |
| B12 | scripts of the animals in the demo | 0.30 ms, 0.67 at p95 | 0.5 |
| B13 | `weather-shadow-map` ([B9 of the bottlenecks](BIG_BOTTLENECKS_BRIEF.md)) | 1.05 ms | none set |

## Faults in the picture

- One place of the map hangs 14.8 m over its land `[M]`.
- Biomes differ by up to 0.23 over 100 m beside lakes, where 0.05 is the goal. 99 % of the places there keep it `[M]`.
- At 50 m a second a savanna was bare in 16 of 1,079 looks `[M]`.
- From 1,000 m up the crowns of the two temperate forests are 13 to 15 of 255 off from real trees. Other woods are
  within 9 `[M]`.
- The white of steep rivers was the weakest in four rounds of judges, 6 of 10 at last.
- One coral on a dive comes late, at 64 m.
- Ground that was cleared or dug grows back from afar when it is under 8 m in radius. Only the 16 places that look
  widest in a view stay bare.

## What does not work round a planet

| what | today |
|---|---|
| weather | clouds drop rain and snow, but the ground gets neither wet nor white, and no wind, hail or lightning comes with them. `WeatherCompute` stays a flat box that holds the origin |
| mirrors, doorways, wormholes | no clouds in them. Their rivers mirror only the sky. Above 10 km their sea shows no bed. Water in them gets no shadow of a cloud |
| clouds elsewhere | not in views with parallel lines, in light from all round or in traced light |
| air | that of one planet at a time. What lies before water, glass and particles is not shaded by clouds |
| night | no light from the moon or the stars. Belongs to the [star plan](star-light.md) |
| traced rays | find neither the sea, lakes and rivers of a planet nor its far woods |
| `ShoreWaves` | does nothing, so no wave breaks on a coast |
| a placed `WaterBody` | lies level along +Y |
| lakes | at most 96 are drawn at a time |
| `ReadHeights`, `ReadWater` | go by X and Z, so they find nothing |
| a box on a `Part` of the shape `Ball` | touches at one place, rocks, and does not fall asleep |

Each is worth a slice when a game needs it. None has been asked for yet.

## The demo

City lights and eclipses come only if its pictures ask for them.

## Not doing

- A turning planet, and orbits that bodies feel. That carries every part and player with it and is a plan of its own.
- Generated caves (T5 of the [terrain plan](terrain-system.md)), lava, glaciers that flow, seasons.
- Weather that is simulated round the whole planet. The clouds follow the climate.
- Ground made on the card. It could only be shown: the server needs the same ground, and workers suffice.
- Generation on clients that the server trusts.
