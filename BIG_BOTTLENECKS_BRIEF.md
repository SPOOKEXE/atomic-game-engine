# Big bottlenecks

The dearest bars of the CPU and the GPU frame graph, to investigate and to make faster where possible.
`- [_]` is open, `- [x]` is investigated, with what came of it. Found on 2026-12-31 at e0a15381a.

## How it was measured

- `just bottlenecks ID` dumps both graphs of a demo and lists its bars. It takes the last five seconds of a run of 26, and of each
  second the longest reading of each bar: the panels at `1 s` and `max`. `just bottlenecks --parse` reads the dumps again.
- 20 demos without a window at 2560x1440 and at most 240 frames a second, optimised build, RTX 4090, plus Studio and two servers.
- **CPU** is the middle of the five longest readings in milliseconds, in the demo where the bar is slowest. A bar holds the bars below it.
- **GPU** is the median of the frames the pass ran in, because other sessions used the card in nearly every run. Their blocks of
  1 to 4 ms land in any pass, so the longest reading of a GPU bar said nothing. The medians may still be too high: Rally first read
  7.82 ms for `foliage` and 1.09 in a quiet run. **Measure again before you change anything.**
- Every CPU bar that reached 0.25 ms and every GPU bar that reached 0.02 ms is below, other than those that only hold others, such as
  `simulation` and `execute graph`.

## A. Plants and ground on the card

- [x] **A1** Grass and trees. Two kinds of beech missed the limit for the area of an impostor by half a hundredth, so 40,615 far ones were drawn as meshes of 1,400 triangles, 11 pixels tall (7f12944e2), and the depth of the ground is drawn ahead of the plants now, so hidden ones are thrown out early (340bc3efe). Triangles of plants 62.8 to 10.8 million a frame in Island, `foliage` 7.90 to 2.31 ms, in WildForest 0.92 to about 0.6. The Ridge view of Island is 0.29 of 255 brighter, with slightly smoother crowns.
- [x] **A2** Plants that move are drawn again for the motion picture, for a ninth target is one more than there can be. With fewer triangles `velocity` takes 0.37 and not 0.67 ms in WildForest (7f12944e2).
- [x] **A3** The ground shader weighed layers that others cover. It goes from the top layer down now: `terrain` 2.10 to 1.42 ms in WildForest, 1.98 to 1.64 in Island (50d3098fe).
- [x] **A5** Recording plants on the processor. The clusters of two parts that had not changed were listed anew in each frame: `build authored lod` 0.07 to 0.01 ms, unoptimised 2.1 to 0.02 (317a07157). The rest is 0.05 to 0.17 ms, no lever. `decals` was not looked at.
- [_] **A4** `water-surface` 1.75 ms in Oasis: 1.34 without rays for reflections, 1.54 with two of four, 0.71 with one plain colour. The lever is fewer rays and costs looks.
- [_] **A8** Oasis takes about 0.7 ms more of the card than before this round, 129 to 146 and now 116 to 131 frames a second at 2560x1440. It comes from what is drawn since, not from this round. Waves are thrown back off cliffs, which this demo has (573a2f5bc against the commit before it, timed twice): `water-pictures` 1.33 to 1.95 ms and `water-surface` 1.93 to 2.21, of which later commits took back about half. `wormholes.cubes` 1.93 to 2.3 came between 15:26 and 16:26 on 31 December, when plants and name plates came to show in the balls (guess: 37c2bb006, not proved).
- [_] **A6** Occlusion culling of plants: 92 % of the plant triangles of Island stood behind what is drawn before them (measured ahead of A1). It is P2 of `docs/system-plans/foliage-look.md`.
- [_] **A7** Weighing the layers of the ground still costs at most 0.9 ms in WildForest.

## B. The picture: solid parts, light and what comes after

- [x] **B1** Solid parts: no lever found. Leaving out four of the eight targets of `gbuffer` saves 0 to 0.05 ms, taking `discard` out of its shaders nothing, and drawing depth ahead of dear surfaces helps the Orrery (1.21 to 1.13) and harms the Ice Throne (0.92 to 1.03).
- [x] **B2** Shadows. Built-in shapes cast with the 8 corners of a cube and not the 24 of its picture, through a pipeline that cuts no holes: `shadow` 1.08 to 0.26 ms in StressPhysics, `shadow.far` 0.10 to 0.03 in StreamedTown (44c88844b). The wide maps of the sun were drawn anew for what does not show in them (59716a6ce): `.outer` and `.far` of WildForest rest in 19 of 20 frames, `.middle` of SurvivalIsles is drawn in 31 % of them and was in all. For that, plants of the engine's own shader stand still in the wide maps, and the shade of a thing that rocks can lag by up to 12 cm where a texel is 1 m.
- [x] **B3** Lamps and reflections. Rays that turn back to the eye are no longer followed, 0.469 to 0.455 ms in the Ice Throne (cba8b5d05). `depth-linearise` is the time of other programs: it reads 0.00 in a fifth of the frames when the planet runs alone. Skipping lamps by their cone gained nothing in the Concert.
- [x] **B4** `tonemap` in Rally was the film shader of the demo: ten reads turned at random for each pixel missed the cache. Neighbours share the places they read now, 0.81 to 0.30 ms, and single specks of the grain lie a little closer together (542514ff5). `upscale` takes 0.42 ms in WildForest, the rest of its bar was other programs.
- [x] **B5** The aurora of the Orrery adds nothing up between its curtains, `sky` 0.77 to 0.70 ms (fb716e6da).
- [x] `sun casters.near` looks only at the rows that were written: 0.12 to 0.01 ms in Rally (dbd8c3d50).
- [_] **B6** `transparent-passes` 0.61 ms in SurvivalIsles is the cloud shader of the demo's sky. Not worked on, nor were the clouds of the engine.
- [_] **B7** While woods grow in, `shadow.middle` and `shadow.outer` are drawn in most frames, up to about 5 ms each. Waiting a few frames would make new shade come later.
- [_] **B8** Shadow maps of lamps are drawn in each frame: 0.065 ms on the card and 0.29 on the processor in the Ice Throne. Keeping them needs storage for each lamp.
- [_] **B9** `weather-shadow-map` 1.05 ms (planet) belongs to the work on planets.

## C. Mirrors, wormholes and traced light

- [x] **C1** Mirrors on the processor. The ball of StressMirrors turns in each tick, so all of its 435 or so visible mirrors are captured anew, and each capture walked every part and pane on one thread. What a mirror draws is now found ahead on all cores and gaps no longer split draws (e3d8e4fbf), slots are numbered once a frame and not three times (07cc1fa15), the overlay works out its light and camera once (533c8c387), views are collected in the order of their panes (189ccc5f2), and outlines are no longer moved into the world each frame (6e4df7240). A frame takes 93 million instructions and not 124, in the unoptimised build 706 and not 933. `capture surfaces` 8.5 to 3.6 ms by the first commit. The pictures are the same.
- [x] **C2** Wormhole cubes: no lever that keeps the picture. A mouth's own cube has 3 to 5 faces its ball hardly shows, and drawing those in turns was tried on a flight of 600 frames past both mouths of Oasis: the sand in a ball jumps in one frame, for the lens reads a cube by where the ray meets the world and not by the direction it leaves. A count of faces that is nearly safe saves 0.6 to 1.6 % of them on the flight, and about 0.2 of 3.3 ms before a still camera (estimate). Not built.
- [x] **C3** Pictures the water keeps are shaded once in each face of a cube, so they hung on C2: no lever found.
- [x] **C4** Ray tracing and its denoiser: no lever found. Leaving out the sun filter where all is plain sun or shade saved 0.01 of 1.53 ms, so it was taken out. Not tried: denoising passes that overlap.

## D. Bodies

Measured on a replay of the 100,000 blocks and on servers, old and new build in turns. The machine was loaded all day, so ticks a second are not proved.
`docs/system-plans/physics-performance.md` lists what was tried and dropped.

- [x] **D1** Contact solver: bodies were linked to their contacts on one thread before the preparation. `physics.solve-prepare` 5.0 to 4.1 ms on the replay (c8862995a). The client shows no gain.
- [x] **D2** Fast bodies: one thread joined pairs into islands. `physics.continuous.islands` 2.7 to 2.2 ms (b691db762).
- [x] **D3** Marking what moved ran on one thread. `physics.publish-structural` 1.24 to 0.45 ms (99389b401).
- [x] **D4** Every grid cell of a box was a cache miss of its own. `physics.query` 4.6 to 3.6 ms (8bcfa9da5).
- [x] **D5** One still part that came or went had all still parts looked at again. `physics.sync-statics` 2.6 and 4.4 to 0.5 ms with 20,000 parts, 0.75 to 0.28 in SurvivalIsles (0d406cc34).
- [x] **D6** The server of 100,000 blocks: 377 to 360 ms of processor time a tick, 8 % fewer cycles. More ticks a second, or shorter frames of the client: not proved.
- [x] **D7** `physics.publish-velocity` wrote one body after the other on one thread: 1.14 to 0.27 ms, unoptimised 6.7 to 1.7 (f023c27ae). All of `physics.publish` 8.6 to 6.0 ms. Rows of `Motion` that changed are listed in the order of the table now and not by id.
- [x] **D8** `physics.publish-events` sorted bodies that were awake: 0.19 to 0.04 ms unoptimised (stressmirrors, 703f0e86f). `physics.editable-mesh` on workers saved nothing and `physics.solve-order` is thin accessors.
- [x] **D9** `physics.statics-edit` worked out the surfaces of a box twice: 5 % fewer instructions in StressMirrors, 11 % unoptimised (67f8787b5, whose message says a tenth for both). `physics.index-dynamic`: no lever.
- [_] **D10** MidairCollision ends in another state in 5 to 20 of 100 runs. The cause is proved: Luau starts its next collection by the wall clock (`getheaptrigger` in `lgc.cpp`), the time of a collection changes the order in which `for name, shot in shots` goes through a table that lost keys, and the script destroys its bodies in that order. With the trigger at the heap goal 1,152 of 1,152 runs end alike. That would be a patch of one line in `mono.vendor/patches/luau`; what it does to the size of the heap and to pauses is not measured. Any script that loops over a table after it took keys out can be hit.
- [_] **D11** `physics.count-local` (tuft) walks 584 local colliders again whenever the tree of instances changes. What changes the tree was not found.

## E. The store, and rows on their way to the card

StressPhysics if not said otherwise, 100,000 blocks. Optimised, and unoptimised in brackets. Two or three rounds in turns on a busy machine.

- [x] **E1** `tick prepare` was mostly the update profiler, which `--profile-seconds` turns on: 9.2 to 0.55 ms in ClothBench. Without it each written entity was looked up once for each reader and now once for all: 1.49 to 0.20 ms, one round (67ed2f7dc).
- [x] **E2** Gravity ran on one thread, 0.70 to 0.19 ms (67ad19e40). The draw list was compared again in each frame, `source changes` 2.9 to 0.01 (d0ae5604b).
- [x] **E3, E4, E5** All 100,000 rows were gone through again although they had only moved (d0ae5604b, 9a618fb76). All render views 24 to 9.2 ms (62.8 to 14.0): `draw slots` 4.5 to 0.68 (36.8 to 5.6), `resident.scene` 5.3 to 2.3 (7.0 to 1.9), `order scene` 3.0 to 0.002, `entity nodes` 2.5 to 1.2, `ensure instance capacity` 0.51 to 0.18.
- [x] **E6** `publish draw list` looked up for each instance what its parent hands down: 2.63 to 1.34 ms a rebuild in SurvivalIsles (41400f7a4).
- [x] **E7** `world view collect` copied all rows of about 400 bytes in each frame. Each of its three slots knows now what was written since it was filled: 3.0 to 0.5 ms (b36b5902b). `presentation signature` rises by 0.3, for it is the first now to read the rows from memory.
- [_] **E8** `presentation signature` 1.2 ms hashes all rows. The cheap way breaks its rule that it depends on the rows alone.
- [x] The whole frame of StressPhysics at 320x180, without its waits: 44.1 ms at 397fac5eb, which held E1, gravity and a part of E3 already, and 33.3 after E7. Three rounds in turns.
- [_] **E9** No lever tried yet: `record world residency` 1.0, `cull-bound` 0.9, unoptimised.

## F. Cloth, soft bodies and strands

Times are ms a frame on the frame thread of the optimised client, before and after in turns, on a busy machine. The cost of a whole frame of ClothBench did not change beyond the noise.

- [x] **F1** Shape of a cloth that casts a shadow. Each tick raised the revision of the mesh, so it was simplified anew for the wide sun maps, about 1000 times for each of 15 meshes in 20 s, and every copy sent all of them again. A mesh that moves now casts itself until it has rested for 60 updates (3f58cbb12). Cloth demo: drawing the views 3.8 to 1.8, `pick sun casters` 0.6 to 0.03, workers 4 to 5 ms less. No frame waited for the long bars: they were workers without a core.
- [x] **F2** Finishing cloths and soft bodies: the worker that solved one now also works out how it is drawn (dbe0737f5). ClothBench: `cloth finish` 2.07 to 0.49, `soft body finish` 0.94 to 0.28.
- [x] **F3** Strands: no lever found. Solving the sets side by side took 0.63 and not 0.55, so it was taken out.
- [x] **F4** Meshes sent again: those that moved are written into the mesh table side by side (26d84d751). `editable meshes` 5.2 to 3.5 in ClothBench, for about 5 ms of worker time. Splitting `mesh deform poll` gained nothing.
- [_] **F5** `soft body solve` waits for one item, the trampoline. An eight wide form of two of its loops may save 0.5 ms (estimate), and needs code chosen by the kind of processor.
- [x] **F6** `mesh deform record` and `device cloth`: SDL sets a barrier for every buffer that a pass binds, also when it is read before and after. A patch leaves those out and saves 0.4 to 1.0 ms of these bars, but four rounds in turns of ClothBench and of SurvivalIsles show no frame that is shorter, so it was not landed.
- [_] **F7** `editable mesh convert`, 0.9 ms: it is the Ladder of ClothBench, 12,600 vertices whose tint shows the stress and changes in each tick. Colours decide the runs a mesh is drawn in, so it is never a patch of vertices. Patching colours alone would leave the rays with old runs, and rounding the tint changes the picture a little. Not built.
- [_] **F8** Recording the deform passes on a worker with its own command buffer: 2 to 4 ms of the frame thread in ClothBench (estimate).

## G. Particles and what is see-through

StressParticles, ms a tick or a call, optimised. Of its 5,135 emitters 1,125 move in a tick, and all were gone through.

- [x] **G1** `particles.stage` reads again only the emitters that changed: 0.66 to 0.39 (68c7f3b76), then 0.40 to 0.22 at 320x180 (6582c657b, a4fb8edd1).
- [x] **G2** `collect effects.resident` copies only the rows that changed, 0.55 to 0.15 (fd1297e7d). `particles.draw plan` 0.25 to 0.06 at 320x180; it is made once a frame and not for each face of a wormhole.
- [x] **G3** Emitters whose part stands are no longer asked in each tick: refresh 0.57 to 0.31 (d4cc56a9d, whose message says 2,000 move where it is 1,125).
- [x] **G4** Layers of see-through particles. The 1.59 ms of the Orrery was the time of other programs, it takes 0.09 to 0.15. Smoke in two spells lies up to 31 layers deep and 40 % of it is empty: such texels leave before lamps and fog now, 0.32 to 0.29 ms (8c194ca91).
- [x] `emitters.changed-parents` no longer walks every `Transform` each tick: 0.26 to 0.01 ms in SurvivalIsles (3ee86f958).
- [x] **G5** An emitter that kept moving was never culled. Its box holds the places of its last lifetimes now (022eb3232): `transparent` 0.117 to 0.045 ms with the camera turned away from the field of StressParticles, 0.279 to 0.238 over it. Emitters that trail other particles are still drawn wherever the camera looks while they move.

## H. Scripts, interface and stalls

- [x] **H1** Script time and the bindings below it. `GetChildren`, `Name` and `FindFirstChild` asked for each child again who may see it: 1.9 to 1.1 ms for one pass over 2,900 children (0f3dbcb3b). The script of ClothBench is native code now, about 40 % less script time on a server (5d81099b1).
- [x] **H2** Spikes of scripts. StreamedTown counted all its houses again and again, the longest step of a second goes from 1.97 to 0.17 ms (54bf613a4). Five modules of Tuft are native code, `script tasks` 1.61 to 1.07 ms in two rounds (0f6684056).
- [x] **H3** Cells of a streamed world. The step that follows bodies ran for all of them, 0.4 to 0.09 ms a look (27fc8f69b), and the search for a spawn walked the whole tree, 1.4 to 0.3 ms a look (4904c01bb). `content.demand.references` reads only what changed already.
- [x] **H4** Interface that is compiled again. One changed label takes 17.1 million instructions and not 23.4 (58b82780e). The list of the world camera is copied only when it was made anew, 0.056 to 0.035 ms a frame (ca5458757).
- [x] **H5** Pictures sent within a frame. A page of glyphs sends the rows that were written, 1.4 to 0.46 ms each time (384ad40b8). Images that are edited keep their buffer and texture, 1.08 to 0.33 ms an edit in the Space Demo (a13fcec4b, e3afca587).
- [_] **H6** Handing a frame to the driver: the NVIDIA driver works 2 to 3 ms on every 1,024th submit, in an empty Vulkan program too. The other slow ones were threads without a core. Only fewer submits, or submits off the main thread, would help, and that needs a plan of its own.
- [_] **H7** The long steps left in Tuft are its plants, country, coat and the upload of its meshes. More pauses make them shorter and the building longer.
- [_] **H8** `interface groups` in `InterfacePass` was not looked at: another session had the file.

## I. The profilers and Studio itself

- [x] **I1** The frame graph showed in every reading because `--profile-seconds` opened it. A timed run without a window draws it only with `--graph` (870297319), and drawing it takes 1.2 ms and not 1.75 (1a5cfa7ee).
- [x] **I2** Studio stood still at the first `biome preview` and `strand preview`: their shaders were compiled on the frame. They are made in the background now (3013ee8d4). Longest frame with an empty driver cache 8372 to 207 ms, with a warm one 364 to 28 ms, one run each.
- [x] **I3** Studio, playing Island: thumbnails are read and decoded off the frame, longest 14.4 to 0.07 ms (70a02cfe2). `sample frame` waited for the lock of the folded stacks, only in runs with `--profile-folded`: longest 5.6 to 0.04 ms (5495dc928, whose message names the client too, which is wrong). `present views` and `build interface` are many places of 0.1 ms or less.
- [x] **I4** `water.rivers` when a world starts: no frame of a client waits for it. The world that owns the simulation waits once on purpose, 22 ms, so that things that float do not sink.
- [x] **I5** The Material and Vegetation previews are made behind the frames too (5a26d5209). Longest frame in the unoptimised build with an empty driver cache: 1.3 to 2.3 s before, 24 to 86 ms after. The first picture of a plant then takes 4.4 to 7 s to appear, where Studio stood still for 2.
- [_] **I6** `replication links`: one `GetMutable` marks a type as changed out of sight for good, so five types are compared row by row in each pass. The cure is `GetMutableImmediate` in about 77 places, for 0.15 to 0.19 ms a frame at most in Island (estimate).

## J. The unoptimised build

An optimised build can inline wasteful code and hide it. Own time a drawn frame at 320x180, `dev` against optimised, before most of the changes above. A bar counts here when it can do less work, not when it only has thin accessors.

- [x] **J1** Bodies: see D7 to D9. `physics.publish-velocity` 6.7 to 1.7 and `physics.statics-edit` 10.7 to 9.1. A lookup for each body went from `physics.continuous` and `physics.solve-bodies-fallback`, without a proved gain (d84dce6ef). `physics.index-dynamic`, `physics.solve-order`, `physics.statics-list` and the helpers of the solver are thin accessors.
- [x] **J2** Cloth, in million instructions a frame of ClothBench, unoptimised and optimised: pieces of a moved mesh are bounded only when a view reads them, 124 to 35 and 22 to 6.5 (b6a4ba7ee). The search for the nearest face keeps its distances, 565 to 443 and 25 to 22 (3b2f524f5). Particles out of reach of a shape are left out early, 57 to 11 and 4.6 to 1.4 (c89b4c2f8). Strands move their mesh and do not replace it in each tick, 26 to 6.5 unoptimised (d8da47856). The whole optimised client takes about 7 % fewer. The solvers are thin accessors, and `sun caster shape` in Tuft runs only while it loads.
- [x] **J3** Mirrors, before and after C1, with all that is below each bar: `capture surfaces` 46 to 17, `compose capture opaque panes` 12.5 to 5.7, `gather surface slots` 3.8 to 1.7, `world camera scene` 5.5 to 4.1. `aim surface cameras` 4.6, `plan surface captures` 4.4 and `gather surface panes` 2.0 are matrix work and thin accessors, no lever found (stressmirrors).
- [x] **J4** Rows on their way to the card: see E3 to E5. Finding a column by its number and not by a search takes 1.2 % off the unoptimised server (da6f30c74).
- [x] **J5** Particles, unoptimised and after G1 to G3: `emitters.claim` 2.25 to 1.16, `particles.stage` 2.73 to 1.83, `particles.draw plan` 0.87 to 0.18 a call. Emitters on one part asked it the same things, curves were read again for emitters that had only moved, and the plan tested every emitter alone (a4fb8edd1, 6582c657b). The whole client takes 158 million instructions a frame and not 205 (stressparticles).
- [x] **J6** Script calls. The column of a component was found by a search in each call: `IsA` 25 % fewer cycles and 8 % in the optimised build, `BulkMoveTo` 22 % and none (afd63c27f). Arguments of a vector made a value with room for two whole sequences: `SetVertexPosition` 11 % fewer instructions (722d92c09). `scene.StepCellSimulation` 21 times fewer for players without a character (4904c01bb). What is left in these calls is thin accessors. The numbers of SurvivalIsles compared loading with play.
- [_] **J10** `GetPlantsNear` 6.2 / 0.48 (wildforest) is the search for the plants itself. With `Standing` it was not measured, nor was `vegetation.sites-generated` 1.3 / 0.08.
- [x] **J7** Plants: `build authored lod` see A5. `foliage gather` walks a field only when a mesh or impostor of its species came, no lever.
- [x] **J8** SurvivalIsles is still loading after 35 s in this build, for it does the same work as the optimised one at about a fifth of the speed. Two things were done again and again: each mesh that arrived had the physics gather all 5,500 still colliders (155 gathers a load, now 1; 2.6 s less, 0.19 s optimised; bb443d764), and the description of the ground was made for every question (`FindGround` 9.2 to 6.5 s, 1.75 to 1.2 s optimised; fcf4e1b37). The load as a whole is not measurably faster: most of it is placing plants, meshing the terrain and baking shores.
- [_] **J11** The shores of SurvivalIsles are baked twice in a load (`water.shores.bake`). The cause was not looked for: water is the work of another session.
- [_] **J12** `PlantsNear` in the vegetation module walks the tables of layers in each call. Another session has that module.
- [x] **J9** Skins: `build skin palettes` about 30 % fewer instructions, the optimised time is within the noise (3e72a01ea, concert). `scene resolve bones` is thin accessors.

## K. What a property wakes when it is written

A look must not wake the physics, and a thing the physics reads must not wake the picture. A value written again must wake nothing.

Counted with 20,366 still parts, 60 bodies that move and 200 that sleep, on a client without a window and on a server with one player.

- [x] **K1** Measured for 83 kinds of write. A new `Color` wakes the picture only and draws no shadow map anew, a new `Size` the picture, the collider and the shadows, a new `CFrame` the pose, the collider and the shadows, and `CanCollide`, `CanTouch`, `CanQuery` and the collision shape the physics only.
- [x] **K2** A new `Color` goes no further than a look at the row of the part in the physics: it makes no collider anew.
- [x] **K3** A value written again marked its component in 41 of 83 kinds of write and went on to physics, the picture or the effects in 17. None does now (8e0127638, whose message says 27 of 47). Some setters also left a pointer that had the server compare every row from then on: 103,055 rows a tick to 21,558 with nothing written.
- [x] **K5** Tests with a table of properties and what each may wake: `PropertyWakes.cpp` (physics), `PropertyDamage.cpp` (render), `Changes.cpp` (script). The audit of properties names a setter that marks a value written again.
- [x] **K6** `.Changed` told every property of a component: a new `Color` tells one name and not 8, a new `Size` one and not 9 (6eeaa7671).
- [x] **K7** Too little was woken, too: a new grip or density of a still part left the bodies asleep on it asleep (d918df76b).
- [x] **K8** A new `Transparency`, `CastShadow`, `AlphaMode` or `Shape` of one part had all rows ordered again and every caster picked anew. One row moves now: 684 to 34 slots written, view preparation 1.23 to 0.90 ms for one part and 3.21 to 1.80 for 100, in a world of 20,366 (35c70fe93). For 1,000 parts at once no gain is proved.
- [x] **K9** A new `Visible` or `LODHideDistance` of one part built all rows again. One row comes or goes now: 2.80 to 1.10 ms for one part, 5.12 to 1.86 for 100 (35c70fe93).
- [x] **K14** Which of two parts with faces in one plane shows no longer hangs on other parts (c8c8a8d0a): it could flip once when a lamp elsewhere first blinked, before K8 already. Rows are ranked by their look and their source. With a mirror in the frame that costs some of K8 and K9: 4.2 to 5.5 ms of `Renderer::RenderView` for one hidden part in 20,366, and 4.4 to 7.2 for 100.
- [_] **K16** A mirror could sort a list of its own and win that back. It needs `DrawInstances` built differently.
- [_] **K17** With the sun on, 232 pixels of soft shade change when a lamp far off is hidden, before this round too. Perhaps the reach of the shadow map follows what casts (guess).
- [_] **K18** A fault and not a cost, older than this round: the test "a refused submission ends in an error" crashes in some runs (11 of 20 before K8, 2 of 40 now) after the driver has no memory for a fence. No usable stack yet.
- [x] **K15** The boxes of the rows and the receivers of lamps follow a list that got longer or shorter (c1969228d, by another session). With K9 the list of SurvivalIsles is never built anew after loading, where it was in about 2 % of the frames.
- [x] **K10** A new `Name`, `OutlineColor3`, `OutlineThickness`, `CornerSize`, `Active`, `TextXAlignment` or `ZIndex` in an interface runs no layout any more, where one write took 6,002 rows of it. `Name` no longer has the weather compiled in a world without a storm (cf1f49c6b to 6c71c1d5a). `Locked` ends at the row the picture would write.
- [x] **K4** Read by the code and counted: a new `Color` builds no geometry for the rays anew, mirrors, water and trampled plants start on no property, and a property of a light touches the lamps only.
- [x] **K11** The server keeps the bytes it signed and signs only the rows that differ: 600 to 100 us a tick with 23,842 still entities (one run after). It still reads the rows of `Transform` each tick, for about 20 places hand it out to be written.
- [_] **K12** The draw list and the mesh of a whole `ScreenGui` are built again for a new `Name` or another look, and not one byte of the mesh may differ.
- [x] **K13** `Anchored` fired no `.Changed` when a part was fixed, and none at all on clients, for it shows whether a component is there and only written ones were listened to. Told once a change now, on both sides, and `Mass` with it (d6c63c0b4).

## L. On a laptop with a small card

An i5-1135G7 with only its built-in Iris Xe, 1920x1080, release build, on mains, 8f9e49980 against 1a04f1e1e by turns, three rounds each. The card is the limit in all four demos: the main thread waits for it 80 to 96 % of a frame. What ran later is said in the point itself. Every frame, pass, picture and flame graph lies on that laptop in `~/Documents/atomic-game-engine/laptop-profiles`.

| Demo | Before | After | After, with the demo files of before |
|---|---|---|---|
| Planet | 2.03 fps | 1.32 fps | 1.31 fps |
| Rally | 7.57 fps | 7.65 fps | 7.64 fps |
| Tuft | 6.60 fps | 6.57 fps | 6.48 fps |
| Fur | 2.10 fps | 4.05 fps, for its camera stands further off | 1.91 fps |

- [x] **L1** Planet was 35 % slower there with the same picture: `water-surface` 375 to 557 ms and `terrain` 92 to 177, while the RTX 4090 showed nothing of it. Shaders had grown past the registers of that card and spilled. The seas of a planet keep no rows of waves and lamps any more (ca1f3604a, by another session): 3,529 spills became 199. At a91035d2c a frame takes 126 ms of the card where it took 537 before this round, `water-surface` 27 and `terrain` 79. Which commit made the ground fast again was not found.
- [_] **L2** The fur is about 10 % slower on the same scene: `gbuffer` 464 to 512 ms. Kinds of hair that the scene never uses (e14cbd8eb) cost registers all the same. Flat branches win back 70 % of it there, but the rabbit gets 17 % slower, so that was not landed. The same shader also runs at two speeds 20 % apart, and nobody knows why. A program for each kind of hair would be the way (guess).
- [x] **L3** Island: 0.95 to 1.13 fps in two counted runs each, `foliage` 616 to 556 ms, `water-surface` 270 to 179. An earlier 2.10 fps did not come back.
- [_] **L4** The first start of a big world compiles shaders for minutes: Island drew one frame in 120 s before and none after.
- [_] **L5** `foliage` of Rally hardly follows the size of the picture: 31 ms at 1080p and 23 at 360p, so a smaller picture does not help it.
- [x] **L6** Found on the way: a shader that was edited did not reach a program that is one file, because ccache before 4.14 gave back the object with the old ones (632273841).
