# RaySynapse ideas plan

**Status: proposed.** Branch: harden. Checked against `e2bd553dc` on 2027-01-02.

Source: [RaySynapse](https://github.com/georgevibing/raysynapse), a C++23 renderer and game kit under the MIT licence, read at its commit `e72f4f012` of 2027-01-01. We take ideas and measured lessons, no code and no trained data. Everything marked `[W]` is its own claim from its own pages. Nothing of it was built or run here.

Tags: `[M]` measured here, `[C]` read in our code, `[U]` you said it, `[W]` their pages, `[G]` a guess that has a probe.

## Goal

An engine that says what it did and why, can be checked from a script with pictures, and gains six things players see or hear: roofs that open, people who shade the ground, eyes that look, lips that follow speech, sounds that do not repeat themselves, and HDR screens.

Most of its feature list is here already: terrain, water, weather, particles, vehicles, breaking things, ragdolls, streaming, upscaling, outlines through walls, builds compared in turns, triangles ordered for reuse. What is left falls into three groups.

| group | worth taking | slices |
|---|---|---|
| tools | a scripted walk with pictures and numbers, a check for floating things, reasons for everything left out, hitches in words, a lost card that names its pass, debug shapes that can be looked back at | RS1 to RS6 |
| features | openings in roofs, shade of bodies, gaze, lips from sound, sound helpers, HDR | RS7 to RS12 |
| speed | cheaper solid surfaces, and measured lessons for five plans that own the area | RS13, RS14 |

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| all tools, switched off | 0.02 ms of processor a frame, 0 on the card | `demo.streamedtown`, 1080p, 4090, `release` | not built |
| debug shapes, 300 lines kept | 0.05 ms, 16 MB | same | not built; theirs 0.01 ms, 10 MB `[W]` |
| openings in roofs | 0.05 ms with four open, 0 with none | `ForestVillage` | not built |
| shade of bodies | 0.35 ms for 32 people, 0 with none in view | `demo.crowdstress` | not built; theirs 0.43 ms in a forward pass `[W]` |
| lips | 0.1 ms of a worker for 16 speakers, 0 on the audio thread | test | not built; theirs 100 s of speech in 0.2 to 0.4 s `[W]` |
| solid surfaces | 15 % less `gbuffer`, or dropped | `demo.streamedtown`, `demo.oasis` | U4 |

Real uses: an agent or a person builds a scene and has to know without playing whether a crate floats (RS1, RS2). A game seen from above walks its hero into a house (RS7). A character talks while music plays (RS9 to RS11).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | What comes first? | RS1 to RS5: tools. They judge the rest | RS7 and RS8 first: nicer sooner, checked by hand |
| D2 | May we train a small table of our own for lips? It means a download of about 5 GB of public recordings (CC BY 4.0 and CC0 `[W]`) and credits in our notices | yes | the mouth only opens with loudness |
| D3 | Is HDR on by itself on an HDR screen? | no, a setting of the player. It changes how every world looks | on by default: every demo is judged again |
| D4 | Lamps that light only chosen things (16 layers `[W]`)? | not now. All 8 colour targets are taken (K8), so it costs a lookup for each pixel | a probe and a slice of its own |
| D5 | Physics saves and rewind (1,000 bodies in 0.3 ms `[W]`)? | leave it with "Deterministic simulation and rollback" in the roadmap. Joints, cloth and scripts have to follow too | a plan of its own |

### Improvements I would make, not applied

These go further than RaySynapse does. None is in the slices. Each waits for your yes, also where the last column says yes.

| # | on | theirs | better | costs | I would |
|---|---|---|---|---|---|
| I1 | RS2 | a list of faults | `--fix` moves what floats or is sunk onto the ground, as one step that can be undone | a day; can move what hung on purpose | yes, never by itself |
| I2 | RS1 | compares by eye | keep a run and compare the next with it: pictures, numbers, pass times side by side | small: `just bench` keeps builds already | yes |
| I3 | RS3 | graphics and sound | also scripts, network and streaming: why a part is not here yet, why a remote was dropped | one line at each refusal | yes |
| I4 | RS6 | shapes go back, the game does not | the same bar also winds the world back, from a server recording | waits for the time travel item in the roadmap | later |
| I5 | RS7 | each object is marked by hand | the camera finds what hides the player and opens it. It finds the blocker already (K6) | a ray that exists; may open walls a game wants shut | yes, as a choice of camera mode |
| I6 | RS7 | a cut wall shows its hollow inside | close the cut with a flat dark face | one more draw for cut parts | try it, keep if a judge prefers it |
| I7 | RS7 | the pointer still hits the roof | a choice: clicks go through the opening | small | yes |
| I8 | RS8 | bodies with a skin | also vehicles and moving parts, as boxes | the same pass, more shapes | yes, after RS8 holds its budget |
| I9 | RS10 | lips worked out while it plays | work them out once at bake and keep them beside the sound: nothing to pay at play time. Live voice stays as theirs | a new record in baked sounds | yes |
| I10 | RS9 | look at one point | people choose by themselves: who speaks, who is near, what moves | needs taste and a judge | later |
| I11 | RS5 | the report is in memory | write it to disk, show it at the next start | small; stays on the machine | yes |
| I12 | RS11 | evens out loudness by itself | only suggest the level in Studio. `audio-system.md` rules out the automatic kind | small | yes |

Assumed, say if wrong: debug shapes and reasons are seen only by people who may use debug tools, never by all players. Shade, openings, gaze and lips are drawn by each client and decide nothing in the game. Worlds that exist look the same until they turn something on.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | pictures without a window | `mono.client/app/main.cpp:125`, `mono.client/app/main.cpp:298`, `mono.client/app/main.cpp:304` | `--headless --frames`, `--capture`, `--capture-sequence` with the camera of each frame `[C]` | no stops, no numbers about the picture, no verdict |
| K2 | made and recorded input | `docs/engine/AUTOMATION.md`, `mono.engine/inputactions/include/engine/inputactions/Trace.hpp:46` | `AutomationService` presses, clicks and holds; `InputTrace` `[C]` | nothing |
| K3 | planes of a picture | `mono.engine/render/include/engine/render/capture/DataCapture.hpp:97` | `DataCaptureChannel`: depth, normal, colour, ids, motion `[C]` | not choosable by name while playing |
| K4 | frame graph | `mono.engine/core/include/engine/core/FrameGraph.hpp:419` | `FrameTrigger` stops the graph when a span is over its limit. Used by Studio only `[C]` | no memory of what is usual, no sentence |
| K5 | lost card | `mono.engine/render/src/RendererState.hpp:3938`, `mono.engine/render/src/presentation/FrameBatch.cpp:102` | `DeviceLoss` holds the driver's words; `FrameBatchSubmitFailure` loses it on purpose `[C]` | names no pass. No engine file calls SDL's debug groups (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:3030`) `[C]` |
| K6 | the camera and walls | `mono.engine/script/defaults/StarterPlayerScripts/PlayerModule/CameraController.luau:78` | pulls the eye in, or fades the whole blocker; tag `IgnorePoppercam` `[C]` | no opening in one part |
| K7 | pixels left out by share | `mono.engine/resources/shaders/reveal.glsl:8`, `mono.engine/render/src/presentation/InstancePacking.hpp:83` | `RevealHides`, read by the opaque shaders. Of its five bits the value 16 is never written `[C]` | the share must also come from a place |
| K8 | colour targets | `mono.engine/render/src/nodes/GeometryNodes.cpp:621` | 8 of 8 taken; 16 lamps a view `[C]` | nothing may ask for a ninth |
| K9 | shapes of a body | `mono.engine/scene/include/engine/scene/characters/Ragdoll.hpp:85` | `RagdollLimb`: bone, place, size `[C]` | boxes, read as capsules |
| K10 | faces | `mono.engine/scene/include/engine/scene/characters/Faces.hpp:112`, `mono.engine/scene/src/characters/FacePoses.cpp:66` | `FaceController`: expressions, blinks, timed `FaceCue`. Cues are sent, weights are not `[C]` | no eyes that look, no cues from sound |
| K11 | sounds | `mono.engine/scene/include/engine/scene/Sounds.hpp:53`, `mono.engine/audio/include/engine/audio/Graph.hpp:58`, `mono.client/src/Sounds.cpp:564` | `SoundPlayback`, `SoundGroup`, five kinds of node; the audio thread may not wait or allocate `[C]` | no variation, no ducking, no reason for silence |
| K12 | screen | `mono.engine/render/src/RendererState.hpp:3925` | always `SDL_GPU_SWAPCHAINCOMPOSITION_SDR`. SDL also has an extended linear and an HDR10 kind, `mono.vendor/sdl/include/SDL3/SDL_gpu.h:1371` `[C]` | ask, choose, map tones to the peak |
| K13 | solid surfaces | `mono.engine/resources/shaders/opaque-eligibility.glsl` | `gbuffer.frag` can `discard` for every part, also solid ones `[C]` | a solid kind that cannot |
| K14 | depth first | `mono.engine/graph/src/PipelineCatalogue.cpp:1047` | a `depth-prepass` node that no pipeline of ours uses `[C]` | U4 |
| K15 | adornment lines | `LineHandleAdornment` | an instance for each line, stays until destroyed `[C]` | too heavy for thousands a frame |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what does shade by capsules cost in a deferred pass? | theirs runs once for each triangle edge, ours once for each pixel | one pass over `demo.crowdstress`, 8 and 32 bodies in made-up places, read by `just bench` | over 0.5 ms for 32: half size | open `[G]` 0.3 ms |
| U2 | does SDL offer an HDR screen here under KWin, and on Windows? | no offer, no RS12 | ask SDL's check for a swapchain kind for both, printed by the test of RS12 | no on both: drop RS12 | open |
| U3 | do openings fit into the free value of K7, and into the light block? | a new word for each instance costs every scene | a test that packs 16 and reads it in each of the shaders that include `reveal.glsl`; the size of `LightingUniforms` | no: the four places go into a storage buffer | open |
| U4 | does a solid shader without `discard` gain anything on our cards? | theirs fell 28 to 65 % in D3D12 `[W]`. We run Vulkan, and a depth pass to skip hidden things was slower here (`docs/PROFILING.md:345`) | build the kind, 5 pairs of `just bench demo.streamedtown` and `just bench demo.oasis` | under 15 % in both: delete it | open |
| U5 | is a small table good enough for lips? | theirs is right 77.6 % of the time in English `[W]` | train, then test on speakers left out of the training | under 70 %: loudness only | open |
| U6 | how often is a thing on the ground called floating by mistake? | a list with false faults is not read | run RS2 on 20 demos, a person marks 100 lines | over 1 in 10 wrong: stricter rule | open |
| U7 | what does naming each pass cost? | always on, or only on request | debug groups on and off, 5 pairs of `just bench demo.island` | over 0.02 ms: only with `--gpu-names` (new) | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | RS1 | `AutomationService` (K2) | steps of a walk | the client | each tick | an unknown step stops the run with its line |
| join | RS3 | every place that leaves something out | `Reason` (new): what, asked, got, why, how to fix it | `core` keeps it, the place that refuses writes | once for each change | a cause without a text fails a test |
| join | RS4 | K4 | usual and now for each span | `core` | end of a slow frame, off the main thread | under 120 frames seen: no sentence |
| link | RS7 | the thing in the middle | an entity | the client | each frame | gone: the opening closes |
| link | RS8 | `RagdollLimb` and the drawn bones | 16 capsules for each body | the client | after the pose of the frame | no limbs: one upright capsule from its bounds |
| link | RS9 | what is looked at | an entity or a place, sent like cues | who owns the character | as it changes | gone: eyes go back to the middle |
| map | RS10 | `FaceCue` | sound to mouth shapes, lossy | the client, off the audio thread | 114 ms ahead `[W]` | no sound data yet: closed mouth |
| join | RS11 | [audio plan](audio-system.md) | that plan owns voices, buses and effects | the audio plan | RS11 writes values that exist, adds no node | when its phase 5 lands, RS11 calls it |
| join | RS12 | tone mapping, screenshots, text | white of the interface at 203 nits `[W]`; pictures on disk stay normal | `render` | when the window moves to another screen | not offered: as today, with a `Reason` |
| map | RS14 | five plans below | numbers, no code | each plan | when it is built | |

What RS14 hands over, all `[W]`, 4090 at 1080p:

| to | lesson |
|---|---|
| [card-scene](card-scene.md) CS7 | skipping what was hidden halved their town (2.53 to 1.32 ms in a street) and gained nothing in a grove or a field (3.20 to 3.25). Their cure: a view that gains nothing rests for 7 frames before it tries again. Ours doubled `gbuffer`, so the rest rule matters more than the test |
| [shadow-pages](shadow-pages.md) | each page picks the detail of its own casters by its own texels: shadows 1.10 to 0.46 ms in the town, 5.66 to 1.06 in scanned models. A second layer keeps what stands still, so 30 moving people cost 0.08 ms whether the scene has 0.6 or 8.9 million triangles. A caster that lies wholly inside a finer level is left out of the wider one |
| [cluster-geometry](cluster-geometry.md) | do levels and hidden things first: they took the scanned town from 10.73 to 2.71 ms, clusters from there to 1.77. Mesh shaders were not needed. A full list walks again with twice the error in the same frame, so there is never a hole |
| [browser-client](browser-client.md) | the browser adds a counter to each loop it cannot prove to end: plain counted loops avoid it. Do not write a buffer the last frame still reads, keep two. Smaller shader kinds with unused parts left out took a laptop from 9.6 to 7.8 ms |
| [frame-budget](frame-budget.md) | a card clocks down when idle, so a faster way can look slower. Automatic quality skips 45 frames, looks at 90, and steps down when over 5 % are late |

Not touched: physics, replication, saving, terrain, water, weather, plants, worlds and doorways, VR. In doorways and mirrors openings stay shut (Model).

## Model

**Rule:** a thing that is shown, left out or made simpler leaves one readable reason; a thing that only helps the eye decides nothing in the game.

So: a shadow of a roof stays whole while the roof is open. A mouth that lags never delays the sound. A tool that is off costs nothing but one test.

```
walk script -> client, fixed step, no window -> stop -> picture + state + reasons -> verdict
refusal, fallback, budget -> Reason -> Studio list, control server, script, `just shot` (new)
```

Rivals: taking RaySynapse in as a library (a second renderer and a second world, and its card code is for D3D12, WebGPU and its own Vulkan), or a slice for each of its pages (most exist here).

How each feature behaves:

- **Openings.** Up to four soft holes, each a cone from the eye to a place. Only marked things open. The share of left out pixels depends on the place alone, with no timer, so nothing pops. Sun, lamps, mirrors and probes keep the whole roof.
- **Shade of bodies.** Each body is at most 16 capsules. Sky light is taken away by a closed formula, the light of lamps without a shadow map by a half shadow. Beyond about 40 m a body is one capsule. At most 64 bodies, nearest first, and the ones left out get a `Reason`.
- **Gaze.** Eyes jump in 20 to 80 ms, the head follows on a damped spring, lids follow the eyes, a wide jump often blinks. It stops when the eyes are under 5 pixels apart.
- **Lips.** 28 bands of sound go into a small table that gives 15 mouth shapes, 50 times a second. Lips lead by 50 ms, as real ones do.
- **Sound helpers.** `vary`: numbered takes, never the same twice in a row, a little higher or lower. `drive`: loops follow a value such as engine speed. `duck`: music steps back under speech and returns. `hold`: a ceiling for a group.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `RevealHides` (K7) | openings | sorting roofs as see-through | the order of glass, and no depth for the light |
| one list of a frame's lines, drawn in one call | over 20 lines | `LineHandleAdornment` for debug | an instance each (K15) |
| the median of the last 120 frames as "usual" | hitches in words | a fixed limit in ms | wrong on each other machine |
| lists of bodies by ground square of 1 m `[W]` | over 8 bodies | every pixel asking all bodies | 64 times 16 tests |
| a walk at a fixed step | pictures that can be compared | a clock | two runs differ |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| reasons | `core`, 256 kept, equal ones counted | who refuses | 0 to the card | shown |
| debug lines, 48 bytes each | processor, ring of 20 s and 64 MB at most | scripts, engine | 14 KB for 300, upload only what is shown | shown |
| four openings | light block of a frame | client | 64 | shown |
| capsules | processor to card | pose of the frame | 32 KB at most: 64 bodies, 16 of 32 bytes | shown |
| gaze | `FaceController` | owner of the character | nothing while it rests | shown |
| mouth shapes | worker, then `FaceCue` | sound block | 0 | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| a sentence about a hitch | worker | nothing | one slow frame |
| gather capsules | worker, after poses | poses | one body |
| lips | worker | sound that is decoded | 20 ms of sound |
| shade | card, after `gbuffer`, before light | depth | one dispatch |
| names of passes | the thread that records | nothing | one pass |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `body-shade` (new) | its node, by `RenderPassTimes` | ms | RS8 |
| `debug.lines`, `debug.kept` (new) | the flush of a frame | count, bytes | RS6 |
| `reasons.kept` (new) | the list | count | RS3: no growth in a still scene |
| `lips.late` (new) | the worker | count | RS10 |
| `gbuffer` | exists | ms | RS7, RS13 |

Off: one test for each. On: the budgets above. `just bench` and `just bottlenecks` print the spans.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `DeviceLoss` text alone | modernise: the same words and the passes | the three tests of `mono.engine/render/tests/presentation/RefusedSubmissionsGpu.cpp` pass | RS5 |
| log lines for a fallback without a cause | replace by a `Reason` | P6 | RS3 |
| fading of the whole blocker (K6) | keep: other look, other use | | |
| `LineHandleAdornment`, Viewport Diagnostics | keep: they are for editing | | |
| `depth-prepass` (K14) | use or delete | U4 | RS13 |

## Slices

Each stands alone unless it says so. The recipes `just shot` (new) and `just lips-train` (new) come with their slices.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| RS1 | a walk in a file: wait, go, look, press, stop. Each stop writes a picture, the camera, what is in view, light numbers (mean, darkest and brightest tenth, share burnt out or black) | P1: three stops in `Island` give 3 pictures and 3 states. P2: two runs of one build give the same numbers. P3: a picture of black, of white and of nothing is called so | `just shot Island` | 60 s for 3 stops | the loading of a world cannot be awaited |
| RS2 | the scene check at each stop: floats, sunk, two copies in one place, two flat tops at one height, a camera inside a thing, a place that is not a number. Each fault has a code, a place, a fix; 20 lines at most | P4: a made scene with one of each gives 6 codes, a clean one 0. P5: U6 is under 1 in 10 | `just shot --check` and `just test "[scene-check]"` | 1 s for 10,000 things | U6 fails twice |
| RS3 | `Reason` at each fallback and refusal of graphics and sound, seen in Studio, over the control server and from scripts | P6: each cause in a list in the test has a text. P7: a sound out of reach says its distance and its reach. P8: 0 new entries in 1,000 still frames | `just test "[reasons]"` | 0.01 ms a frame | a cause is only known to the driver: say so in its text |
| RS4 | hitches in words: "frame 812 took 64.0 ms, usually 16.7: load 47.1, usually 0.0"; the last 32 are kept | P9: a wait of 40 ms put into one span is named, with its time within 1 ms. P10: it says processor, card or screen | `just test "[hitch]"` | 0.01 ms a frame | over 1 in 5 hitches have no span that grew: more spans first |
| RS5 | each pass has a name for outside tools, and a lost card names what ran, what was done and what was still to come. One call asks RenderDoc for a capture if it is there | P11: a card lost on purpose in a named pass names that pass. P12: the capture shows the names of our graph | `just render-check "[refusal]"` | U7 | a mark cannot be read after the loss: names of the last submission only |
| RS6 | `DebugDraw` (new) for scripts and C++: line, arrow, ray, box, sphere, text, value; how long it stays, a channel, faded behind walls. The last 20 s can be looked back at frame by frame | P13: 65,536 lines in one call. P14: 100 frames back shows the lines of that frame. P15: memory never over 64 MB | `just test "[debug-draw]"`, `just render-check "[debug-draw]"` | as budget | over budget after two rounds: look back only when switched on |
| RS7 | openings in roofs: `Cutaway` (new) on a part or model, and a place, radius and softness on the camera | P16: in ten rings the share left out is within 0.03 of the formula. P17: outside the hole and in the shade of the roof 0 pixels differ. P18: two eyes of one frame agree | `just render-check "[cutaway]"`, then `just shot ForestVillage` | 0.05 ms | U3 needs a new word for each instance |
| RS8 | shade of bodies: `BodyShade` (new) on `Lighting`, off in worlds that exist | P19: the formula is within 0.05 of rays on 200 poses. P20: U1. P21: nobody in view costs 0 passes | `just render-check "[body-shade]"`, `just bench demo.crowdstress` | 0.35 ms | over 0.5 ms at half size |
| RS9 | gaze: a target on `FaceController`, for eyes with bones or with shapes | P22: eyes are within 2 degrees of the target after 0.3 s and never beyond the limits of the lids. P23: 200 people in view under 0.1 ms | `just test "[gaze]"`, a film for a judge | 0.1 ms | the judge finds it worse than none twice: blinks only |
| RS10 | lips from sound, needs D2 | P24: U5. P25: mouth shut in 95 % of pauses. P26: the audio thread does 0 more work. P27: the table can be made again from a script | `just lips-train`, `just test "[lips]"` | 0.1 ms on a worker | U5 under 70 % |
| RS11 | `vary`, `drive`, `duck`, `hold` as one Luau library over values that exist, and `why` for a sound by RS3 | P28: 1,000 steps never repeat a take twice in a row. P29: music is 9 dB down within 0.15 s of speech and back within 1.2 s of its end | `just test "[sound-helpers]"` | 0.05 ms for 64 sounds | it needs a new node: give it to the audio plan |
| RS12 | HDR screens, needs D3 and U2 | P30: white of the interface is 203 nits by the written value. P31: pictures on disk are the same with it on and off. P32: a move to a normal screen and back works 10 times | `just render-check "[hdr]"`, and your eyes on an HDR screen | 0.05 ms | U2 says no on both |
| RS13 | a solid kind of `gbuffer.frag` without `discard`, and depth first only below a count of triangles for each pixel | P33: 0 pixels differ in 20 demos. P34: U4 | `just bench demo.streamedtown`, `just bench demo.oasis` | 1 more pipeline | U4 under 15 %: delete both |
| RS14 | the five rows of lessons go into the plans that own them, with their source | P35: each of the 5 plans names this source once | `just docs-site` | no code | a plan has an open edit of somebody else: wait |
| RS15 | three rounds on the budgets, then this file is cut to what is true | P36: all rows of the budget table are met or changed with a reason | `just bench @core` | the budgets | three rounds done |

Order: RS1, RS2, RS3, RS4, RS5, then RS6, RS7, RS8, RS13, RS9, RS10, RS11, RS12. RS10 needs RS9 only for a shared judge film. RS14 can go at any time.

What a person sets, and what nonsense does:

| slice | who | settings | zero and nonsense |
|---|---|---|---|
| RS6 | authors | seconds to stay 0 to 60, channel on or off | 0 is one frame; not a number is refused by name |
| RS7 | game scripts | radius 0 to 50 m, softness 0 to 1, strength 0 to 1, four places | radius 0 is off; a fifth place is refused with a `Reason` |
| RS8 | game scripts, and the player by quality | strength 0 to 1 | 0 is no pass |
| RS9 | owner of the character | target or none, how far eyes and head may turn | a target inside the head: straight ahead |
| RS11 | game scripts | takes, pitch to 12 half tones, duck to 60 dB | one take: it repeats, and a `Reason` says so |
| RS12 | the player | on or off, brightness of white 80 to 500 nits | not offered: greyed, with the reason |

Walks: RS7, the hero of a game seen from above goes into a house of `ForestVillage`, the roof opens, the floor stays in shade, he leaves and it shuts. RS10, a character with shape keys says a recorded line beside music, and a judge who hears it finds no lip that moves in a pause.

## Not doing

- Their terrain, water, weather, smoke, vehicles, destruction, films, navigation and node-free materials: ours do as much or a plan owns them ([look-and-light](look-and-light.md), [card-simulation](card-simulation.md), [navigation](navigation-ai-system.md), [cameras](camera-and-cinematics.md)).
- Their shaders, meshes, trained table and text.
- A second console with named settings. Studio, scripts and the control server set them already.
- A made-up card for tests. The graph checks its order before it draws, and our tests draw on a real one.
- Improvements I1 to I12 until you say so.

## Changed from the note

| you said `[U]` | this plan | why |
|---|---|---|
| port features, optimisations, tooling, not code | 13 slices of ours, lessons to five plans | most features exist here |
| ask before improving | I1 to I12 stand apart and no slice contains one | |

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| skip hidden things, here | twice the `gbuffer` in Oasis and StreamedTown | blockers chosen on the processor, a second pass for 8 targets | CS7 of card-scene |
| mesh shaders and drawing small triangles by compute, theirs `[W]` | would save 0.2 of 1.9 ms | not worth a second way | cluster-geometry measures it here |
| packing limbs tighter, skipping lamps under 1 %, for body shade, theirs `[W]` | no gain | | U1 is over 0.5 ms |

To build it: `/goal build RS1 to RS5 of docs/system-plans/raysynapse.md, each promise shown by its command, improvements only those marked yes`
