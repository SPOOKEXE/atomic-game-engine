# Features from the reference videos

**Status: proposed.** Written 2026-12-31. Nothing on this page is built by itself: it says what 14 reference videos show,
what the engine already has of it, which plan holds the rest, and the rules that all of those plans keep.

The videos are in `Everything/Atomic-Game-Engine/engine-videos` on the user's drive. Nine have speech and subtitles. Five
have none: the sun loop, the Icarus planet, the caustics, the terrain water and the Unreal 5.2 short were read from their
pictures, after a speech search found no words in them (the caustics video is silent).

## The plans

| plan | gives | version |
|---|---|---|
| [placement graph](procedural-generation.md#part-b-placement-graph) | things placed by rules that answer to water, slope, paths and buildings, a million at a time | v0.30 |
| [layered generation](procedural-generation.md#part-a-layered-generation) | endless worlds made in layers that depend on each other: land, wear by water, places, paths | v0.30 |
| [plant graph](plant-graph.md) | plants grown by a graph of steps, branches made of branches, and cards baked from them | v0.30 |
| [foliage look](foliage.md) | soft crowns, painted looks, plants that give way to what is built | v0.29 |
| [sound fields](audio.md) | the sound of a forest, a shore or a crowd from thousands of points for the cost of a few voices | v0.29 |
| [water look](water.md) | light nets from the real surface, pools that answer to touch, shallow and braided water, depth colour | v0.29 |
| [look and light](look-and-light.md) | light from a panorama picture, colour grading, rim light, building photography, picture layers | v0.29 |
| [game feel](camera-and-feel.md) | hit stop, squash, late jumps, soft cameras and followers, for one hero or ten thousand | v0.29 |

## Video by video

| video | shows | engine today | goes to |
|---|---|---|---|
| How I made better foliage than 99 % of games | up normals, colour by noise and a ramp, clump normals, faded edge-on cards, inner shade, grass cut under buildings, chunks and levels | batches, levels, wind, `CrownShade`, impostors ([foliage](../engine/FOLIAGE.md)) | `foliage` |
| Supercharging my procedural mountain forest | dependent layers, paths to places, chunks that double in size, an erosion filter, whole-number coordinates to 8,000 km, a view of running tasks, wrapped light, leaf sound from points, haze that turns white | impostors, chunk levels, roads, rivers for one island, wear by furrows inside two generators, places to 134,217 km | layered generation, `foliage`, `audio`, `look-and-light` |
| Procedural terrain, improved water | erosion changed live, gullies and fans of gravel, shallow braided rivers, milky pools, wet ground under a low sun | rain cuts the valleys of `Isles`; rivers and ponds ([water](../engine/WATER.md)) | layered generation for the land, `water` for the picture |
| Fast rendering of sun light caustics through water | a pool that a ball and a hand stir, light folded by that very surface on the floor and on the ball | `WaterBody.Caustics` | `water` |
| Hyper realistic water in 3D graphics | water as a volume: refraction, absorption by depth, a tint, two crossed light nets, a tiled pool | `WaterVolume`, `Caustics` | `water` |
| 3D rendering of the sun with liquid reflection | a large low sun, its broken mirror in slow water, glow over both | glint path, `BloomEffect` | `water`, `look-and-light` |
| Procedural Plant Generator Demo | leaves along a spline by curves, a branch as the leaf of the next branch, atlas and cutout baking, low and high versions | recipes with numbers, grown over a skeleton that no script can reach ([vegetation](../engine/VEGETATION.md)) | `plant-graph` |
| Quixel Megaplants, Procedural Vegetation Editor | a graph over a plant's skeleton: carve, gravity, growth to light, remove, slope, mesh, bones, foliage palette, distributor | the same | `plant-graph` |
| Unreal Engine 5.2 Procedural Content Generation | rock pillars dressed with trees, creepers, pebbles and logs, that dress themselves again when moved | painted masks, vegetation layers, scatter | placement graph |
| Blender Geometry Nodes, procedural landscape | one asset with few numbers: size, water height, grass, rocks. Plants leave when the water rises | `WaterLevel` of a layer, but a new one grows the whole layer again | placement graph |
| Exploring a procedural planet in Icarus Galaxy | sharp eroded peaks from above, then a meadow from inside the grass | the [planets plan](../engine/PLANETS.md) | nothing new, a picture to judge by |
| 25 words to make your AI game look better | 25 named techniques, from panorama light to hit stop | most of the picture ones | `look-and-light`, `camera-and-feel` |
| 7 elements of a great render | light, material, lens, surroundings, scale, finish, story | cameras, probes, post effects | `look-and-light` |
| Every video game engine explained | a survey of seven engines | - | nothing. Its two gaps have homes: very dense meshes in the residency line of v0.29, films in [cameras and cinematics](camera-and-feel.md) |

## Rules that all eight plans keep

The user asked for large simulations, speed, batches, hooks and customisation. This is what that means here. A plan names a
rule by its number and says only what is special to it.

| # | rule | how it is checked |
|---|---|---|
| V1 | **One definition, many rows.** An author makes a kind: a graph, a recipe, a profile. The world holds rows of plain numbers that name a kind. Cost follows kinds and rows that change, never instances, objects or scripts for each row | a scene of 1, 1,000 and 1,000,000 rows of one kind, with draw calls and passes counted |
| V2 | **Three sizes are stated.** 1,000, 100,000 and 1,000,000 rows, or the largest that makes sense with the reason. Each has a time and a memory limit in a `release` build, and says what happens past it: refused or thinned, counted, said once in the log | `just bench` with an id for each |
| V3 | **The writer marks the change.** Nothing compares to find out. A still scene costs no upload, no dispatch and no pass | counters of a still view read 0 |
| V4 | **Decide or show.** What a script reads, a body touches, or a save holds is worked out on the CPU, in the tick, equal for every number of workers, and a server without a graphics card has it. What is only seen may be worked out on the card, and nothing waits for it or reads it back into the tick | a state hash at 1, 3 and all workers |
| V5 | **Scripts work on batches.** An API takes and gives buffers or a table of settings. No engine loop calls a script for each row, pixel or sample | no per-row callback in the API table |
| V6 | **Two sorts of hook, kept apart.** *Records* tell what happened: named, bounded, copied after the work, in a family that is off by default ([engine hooks](../engine/ENGINE_HOOKS.md)). *Steps* change what happens: a graph node, a shader, or a script function that is called once for a batch at a named point, with a limit. In front of a result that decides, the limit is a **count** of batches a tick, never a time, or a slow machine would make another world. Only shown work may be cut off by time. A record never steers | `just hooks-check`, and a test that adds a step of its own |
| V7 | **Every built-in step can be replaced.** The shipped behaviour is a document of the same kind that an author writes, so it can be opened, copied and changed. Graphs run on `ang`; none brings a runtime of its own | the default loads from its own document |
| V8 | **Seeds come from names and whole numbers**, never from order, workers or time. The same inputs give the same rows on every machine | the same hash on two runs and two presets |
| V9 | **Near and far are the same thing.** Each plan says what drops with distance, and that nothing pops: a level changes over a distance or over time | frames either side of a change, compared |
| V10 | **Counters before claims.** Each slice adds its counter or span at the shared dispatch point before its change, and its line in `just bench`. The last slice of a plan is three rounds of optimisation | the bench report |

What the ladder of V2 is measured on: Ryzen 9 9900X, RTX 4090, `release`, 2560 by 1440, nothing else running. The limits in
the plans are targets until a slice measures them, and each plan marks them so.

## Who owns what two plans touch

| thing | owner | the others |
|---|---|---|
| what stands on the ground: rows, keys, hand edits, also a felled tree | the layer that made the row, in [placement](procedural-generation.md#part-b-placement-graph) or `VegetationLayer` | [plant graph](plant-graph.md) makes only the falling `Model` |
| "nothing grows under me": `PlantBlocker`, `IsBlocked` | [foliage look](foliage.md) | placement keeps the rows and lets them be hidden. What it hands out that decides (trunks, `GetRows`) asks `IsBlocked` |
| how a plant leaves, comes back or changes its size step in the picture | foliage look: one way, one time | placement and plant graph use it |
| land, wear, flow, deposit and the **height of still water** of an endless land, read on the CPU | [layered generation](procedural-generation.md#part-a-layered-generation) | placement and [water look](water.md) read them |
| roads and pads by square | layered generation, once its paths stand. Until then `TerrainWorks` as it is | placement's `to_road` |
| whether Luau gives equal bits on x64 and arm64 | the probe in layered generation | until it is answered, a script step may not stand in front of colliders or ground. In front of what the authority alone makes it may |
| contact records of plants | foliage look, once a frame | [sound fields](audio.md) turns them into strikes |
| the width of the sun | [look and light](look-and-light.md): one number for sky, shadow, water and glow | water look reads it. The sky that is blurred for fill light has no sun in it |
| haze, and what makes light into a picture | look and light | water look |
| damping, shake and comfort as mathematics | [game feel](camera-and-feel.md) | [cameras](camera-and-feel.md) owns rigs, and takes the first version over with its slice C1 |
| what a player chose for comfort | [escape menu](escape-menu.md) | the engine applies it last. No game script reads it |

**Hook families.** Five exist and `core::HookMask` has 8 bits (`mono.engine/core/include/engine/core/Hooks.hpp`). These plans add
`generation`, `placement`, `vegetation`, `sound` and `feel`, so the ninth would be lost without a word. Whichever slice adds a family
first makes the mask and `HookSwitch` 32 bits wide, adds a `static_assert` on the count, and changes the test that runs
every mix of families (`mono.complexsims/suites/physics/tests/Observation.cpp`) to none, each alone, and all.

## Order

The placement graph and layered generation meet in one place: a layer hands points to the placement graph, and the graph
reads fields from a layer. Either can be built first, because both already have a source without the other: painted masks
and the ground. `plant-graph` and `foliage` meet at the vertex channels of a plant mesh. The other four can start alone.
Three slices wait for another plan: sheets of water over gravel for the flow of layered generation, plant strikes in sound
for the contact records of foliage look, and the mirror of a wide sun for the sun's width of look and light.
