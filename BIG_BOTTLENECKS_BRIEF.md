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

- [_] **E1** Opening a tick, which clears the marks of what changed: 8.5 ms a tick on one thread in ClothBench, 4.5 in StressPhysics. The largest cost in one place.
  - CPU: `tick prepare` 8.54 (clothbench)
- [_] **E2** Walks at the start of each tick over rows that did not change.
  - CPU: `physics.editable-mesh` 0.59 (stressphysics), `scene.gravity` 0.53 (stressphysics), `capture-previous` 0.28 (stressphysics), `watch scene rows` 0.27 (stressmirrors)
- [_] **E3** Gathering the instances, with spikes when the list is made anew (SurvivalIsles 3.4 ms).
  - CPU: `collect-instances` 6.87 (stressphysics), `world view collect` 3.45 (stressphysics), `interpolate` 2.92 (stressphysics), `publish draw list` 2.77 (survivalisles), `source changes` 2.02 (stressphysics), `update draw frames` 0.68 (stressphysics), `update draw frames.loose query/join` 0.67 (stressphysics), `instance groups` 0.27 (survivalisles)
- [_] **E4** Packing them for a view.
  - CPU: `pack instances` 6.04 (stressphysics), `resolve resident instances` 4.89 (stressphysics), `resident.scene` 4.79 (stressphysics), `resident.scene.parallel probe` 2.60 (stressphysics), `resident.scene.parallel finish` 2.05 (stressphysics), `entity nodes` 1.65 (stressphysics), `order scene` 1.56 (stressphysics), `ensure instance capacity` 1.25 (stressphysics), `resident.scene.rebuild serial` 0.90 (stressmirrors), `group looks` 0.84 (stressphysics), `resident.scene.serial probe` 0.72 (stressmirrors), `choose part impostors` 0.69 (stressphysics), `classify/filter mesh rows`, `partition surfaces`, `hide by distance`, `resident.scene.serial finish`
- [_] **E5** Recording and sending them.
  - GPU: `mesh-residency` 0.38 (clothbench), `group-cull` 0.06 (concert), `delta-upload` 0.03 (wildforest)
  - CPU: `gbuffer` 2.38 (stressphysics), `draw slots` 2.34 (stressphysics), `mesh-residency` 0.94 (stressphysics), `record world residency` 0.93 (stressphysics), `graph.cull-bound` 0.82 (stressphysics), `cull-bound.kept boxes` 0.79 (stressphysics), `texture demand` 0.77 (stressphysics), `stage resident instances` 0.45 (stressphysics)
- [x] `presentation signature` no longer walks every row: 0.28 to 0.01 ms in StreamedTown (dbd8c3d50). StressPhysics had 1.24 and is not measured again.
- [x] Odd and mirrored rows no longer force the culling to one thread, seen in IceThrone (d17a5887c).

## F. Cloth, soft bodies and strands

Times are ms a frame on the frame thread of the optimised client, before and after in turns, on a busy machine. The cost of a whole frame of ClothBench did not change beyond the noise.

- [x] **F1** Shape of a cloth that casts a shadow. Each tick raised the revision of the mesh, so it was simplified anew for the wide sun maps, about 1000 times for each of 15 meshes in 20 s, and every copy sent all of them again. A mesh that moves now casts itself until it has rested for 60 updates (3f58cbb12). Cloth demo: drawing the views 3.8 to 1.8, `pick sun casters` 0.6 to 0.03, workers 4 to 5 ms less. No frame waited for the long bars: they were workers without a core.
- [x] **F2** Finishing cloths and soft bodies: the worker that solved one now also works out how it is drawn (dbe0737f5). ClothBench: `cloth finish` 2.07 to 0.49, `soft body finish` 0.94 to 0.28.
- [x] **F3** Strands: no lever found. Solving the sets side by side took 0.63 and not 0.55, so it was taken out.
- [x] **F4** Meshes sent again: those that moved are written into the mesh table side by side (26d84d751). `editable meshes` 5.2 to 3.5 in ClothBench, for about 5 ms of worker time. Splitting `mesh deform poll` gained nothing.
- [_] **F5** `soft body solve` waits for one item, the trampoline. An eight wide form of two of its loops may save 0.5 ms (estimate), and needs code chosen by the kind of processor.
- [_] **F6** `mesh deform record` and `device cloth`: SDL sets a barrier for every buffer that a pass binds, also when it is read before and after. A patch exists and saves 0.4 to 1.0 ms; it is not landed, since all that includes SDL compiles again.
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
- [_] **J4** Rows on their way to the card: `draw slots` 71 / 5.7, `order scene` 9.6 / 2.8, `resident.scene.parallel finish` 4.8 / 2.3, `ensure instance capacity` 3.1 / 0.45 (stressphysics)
- [x] **J5** Particles, unoptimised and after G1 to G3: `emitters.claim` 2.25 to 1.16, `particles.stage` 2.73 to 1.83, `particles.draw plan` 0.87 to 0.18 a call. Emitters on one part asked it the same things, curves were read again for emitters that had only moved, and the plan tested every emitter alone (a4fb8edd1, 6582c657b). The whole client takes 158 million instructions a frame and not 205 (stressparticles).
- [x] **J6** Script calls. The column of a component was found by a search in each call: `IsA` 25 % fewer cycles and 8 % in the optimised build, `BulkMoveTo` 22 % and none (afd63c27f). Arguments of a vector made a value with room for two whole sequences: `SetVertexPosition` 11 % fewer instructions (722d92c09). `scene.StepCellSimulation` 21 times fewer for players without a character (4904c01bb). What is left in these calls is thin accessors. The numbers of SurvivalIsles compared loading with play.
- [_] **J10** `GetPlantsNear` 6.2 / 0.48 (wildforest) is the search for the plants itself. With `Standing` it was not measured, nor was `vegetation.sites-generated` 1.3 / 0.08.
- [x] **J7** Plants: `build authored lod` see A5. `foliage gather` walks a field only when a mesh or impostor of its species came, no lever.
- [x] **J8** SurvivalIsles is still loading after 35 s in this build, for it does the same work as the optimised one at about a fifth of the speed. Two things were done again and again: each mesh that arrived had the physics gather all 5,500 still colliders (155 gathers a load, now 1; 2.6 s less, 0.19 s optimised; bb443d764), and the description of the ground was made for every question (`FindGround` 9.2 to 6.5 s, 1.75 to 1.2 s optimised; fcf4e1b37). The load as a whole is not measurably faster: most of it is placing plants, meshing the terrain and baking shores.
- [_] **J11** The shores of SurvivalIsles are baked twice in a load (`water.shores.bake`). The cause was not looked for: water is the work of another session.
- [_] **J12** `PlantsNear` in the vegetation module walks the tables of layers in each call. Another session has that module.
- [_] **J9** Skins: `build skin palettes` 2.1 / 0.2, `scene resolve bones` 0.39 / 0.10 (concert)

## K. What a property wakes when it is written

A look must not wake the physics, and a thing the physics reads must not wake the picture. A value written again must wake nothing.

- [_] **K1** Measure for each property of a part, of what hangs on it and of the interface which readers wake and how many rows they go through, for one part and for 1,000 in a world of 20,000.
- [_] **K2** `Color` and `Transparency` are in one component with the mesh, which the fit of colliders follows. Find how far that goes in the physics.
- [_] **K3** Setters that mark a component although the value is the same, as `CanTouch` does.
- [_] **K4** Shadow maps, ray tracing, mirrors and replication: what a write of a look alone costs there.
- [_] **K5** A test with a table of properties and the readers each may wake.
