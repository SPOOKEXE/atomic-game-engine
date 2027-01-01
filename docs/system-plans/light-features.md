# Better light: what the second set of videos shows, and who plans what

Thirteen videos about Nanite, Lumen, path tracing, neural rendering and a renderer for a headset. Much of what they show is
in this engine already, by other means. Eight plans take what is missing. This page holds what they share.
Nothing here is built.

## What there is

Rays in compute shaders over trees of our own, light kept in cubes by place, screen traced bounced light, baked probes,
three maps of the sun, octahedral impostors, far cells as one mesh, indirect draws of plants and smooth ground, four upscalers and one of them
a network of ours. [Rendering profiles](../engine/RENDERING_PRESETS.md), [bounced light](../engine/BOUNCED_LIGHT.md),
[shadows of the sun](../engine/SUN_SHADOWS.md), [impostors](../engine/IMPOSTORS.md) and [far cells](../engine/HLOD.md) say how, with their limits.

## Plans

| plan | in one line | version |
|---|---|---|
| [card scene](card-scene.md) | the world as rows on the graphics card, which picks what to draw by itself and can make rows of its own by the million | v0.29 |
| [shadow pages](shadow-pages.md) | shadows of sun and lamps as sharp as the picture needs at every distance, drawn only where something moved | v0.29 |
| [live light](live-light.md) | bounced light and reflections that know what is out of view, in every frame, with no bake | v0.29 |
| [many lights](many-lights.md) | thousands of lamps and glowing things, each with a shadow, for a fixed cost | v0.30, one table of a world's lamps v0.29 |
| [cluster geometry](cluster-geometry.md) | meshes of any size, drawn at about a triangle a pixel and loaded piece by piece | v0.30 |
| [path light](path-light.md) | path traced frames with less noise, true materials in the rays, still pictures without limit, and rays in hardware | R0 to R2 v0.29, the rest v0.30, hardware v0.31 |
| [frame budget](frame-budget.md) | a frame that holds its time, light spent where it is seen, and two eyes for little more than one | v0.30 |
| [neural picture](neural-picture.md) | networks that clean and finish the picture, ours or a maker's, under the author's control | v0.31 |

## The videos

| video | what it shows | goes to |
|---|---|---|
| A Deep Dive into Nanite Virtualized Geometry | the engineer's own account: a graph of clusters, one error for all, two passes against hidden things, small triangles in compute, a picture of ids, shadow pages | cluster geometry, card scene, shadow pages |
| How Nanite REALLY Works in UE5 | the same in short | cluster geometry |
| The Truth About UE5 Nanite, Streaming and Real Performance Costs | what loading, overlap and cut-out materials cost | cluster geometry: its limits are gates |
| What Do We Need to Render BILLIONS of Polygons | why levels made by hand fail, and each step from there | cluster geometry, card scene |
| Nanite: Everything You Should Know, NANITE Full Tutorial, How Good is Nanite | what an author sees: a switch, views of clusters and overdraw, a coarse stand-in | cluster geometry: the Studio side |
| Live Nanite, 16 million bodies | clusters on bending animals, 476 billion asteroids and voxel land that the card makes itself, 175 to 330 frames a second on their label. No speech | card scene, cluster geometry |
| Stop Guessing: How Lumen Actually Works | screen rays, distance fields, kept surfaces, final gather, and where light leaks and flickers | live light |
| Lumen in UE5 Under 10 Mins | the settings that cost and what each saves | live light, frame budget |
| The Path to Real Time Path Tracing | from the offline tracer to one in real time: trees, hardware, thousands of lamps, denoising | path light, many lights |
| Dark Souls III With Path Tracing and DLSS 5 | a dark, high contrast world lit by few openings, shafts and embers, with a neural finish that can be turned off. No speech | neural picture, path light, [look and light](look-and-light.md) |
| I Optimized My VR Graphics Engine | from 1 to 240 frames a second in a headset: both eyes in one draw, faces in batches, blocks cut to the view | frame budget, card scene |

Read from subtitles: eleven. The Lumen and Nanite shorts and the headset film have machine made Arabic or Dutch ones. The other two hold no speech, by a
voice detector, and were read from pictures.

## Rules

V1 to V10 of [the first set](video-features.md#rules-that-all-eight-plans-keep) hold here too: one definition with many rows, batches for scripts,
hooks counted by rows and not by time, steps that can be replaced, equal seeds, near as far, counters before claims, three rounds of optimisation. For light there
are six more:

| # | rule | how it is proven |
|---|---|---|
| E1 | **The reference decides.** Better light is light nearer to `reference-trace`, at rest and moving. Each plan names views of the demos and the error before and after | root mean square of the displayed value, as in [the table of profiles](../engine/RENDERING_PRESETS.md#choosing-a-frame), and the change of a still pixel from frame to frame |
| E2 | **One way to ask, several to answer.** A question ("is the sun seen from here", "what light comes from there") has one function in the shaders. Maps, screen, cubes and rays answer behind it | a search finds no second function for a question |
| E3 | **Everything runs without the newest card.** What needs a patch of SDL or a feature of the card has a second answer that runs on every device, or says why it does not run | the tests pass with the feature refused |
| E4 | **No world changes unasked.** A frame with the new part off is the frame of before, to the byte. Default frames change only by a decision in the plan | a picture compared with one of before |
| E5 | **Every place counts.** Plants, smooth ground, water, fog, fur, skinned things, glass, mirrors, doorways, wormholes, other worlds, planets, parallel rays, the browser: each plan says for each what happens there | the plan's table of places |
| E6 | **A cost has a ceiling and a lever.** Each plan names its limit in ms and bytes and the settings that trade light for time, with the error of each step, so that the frame budget can choose | the ladder of the plan, measured |

Errors are measured in the scenes `MirrorRoom` and `Courtyard` of `Lighting`, `BouncedLight`, `IceThrone`, `Oasis`, `MixedForest`, `Concert` and
`Planet`. Speed is measured on a Ryzen 9 9900X with an RTX 4090 in `release`, nothing else running, at 2560 by 1440 unless a plan says why not.
Numbers with no run beside them are targets.

## Who owns what two plans touch

| thing | owner | the others |
|---|---|---|
| the rows of the world on the card, what is culled, what is hidden, indirect draws | card scene | clusters, shadow pages and mirrors ask it with views of their own. Plants and smooth ground keep their own path until card scene has a slice that moves them |
| the number of sights (eyes, shadow areas, lamp faces, mirrors) the card lists in a frame | card scene: one number, filled by priority, each sight with a mask for still, moving or both. What does not fit is listed by the processor and counted | shadow pages, mirrors, two eyes and neural captures ask with a priority |
| the picture of depth at smaller sizes that culling reads | card scene, which keeps it even if its own two passes are dropped | foliage look, cluster geometry |
| the pieces of 64 triangles of today (`MeshClusters`) | card scene stops their cost, cluster geometry deletes them | - |
| rows the card makes itself, and the function `Place` | card scene | [placement graph](procedural-generation.md#part-b-placement-graph) writes rows that last, and its late step (PG8) is this function. Such rows never decide anything |
| the shape of a dense mesh: clusters, levels, streaming, memory of geometry | cluster geometry | the tree of a mesh for rays is built from one of its cuts. Textures stay with [texture detail](../engine/TEXTURE_LOD.md) |
| leaves and crowns | [foliage look](foliage.md), [plant graph](plant-graph.md), impostors | clusters may draw wood and rock |
| what blocks the sun and a lamp, as maps | shadow pages | live light, water, fog and clouds ask by E2 |
| which lamps and glowing things count at a place, and by what chance one is picked | many lights | live light and path light pick through it |
| whether a lamp's shadow is a page or a ray, and how much a lamp matters | many lights | shadow pages gives the pages, sets the size of a face, builds the small maps of far lamps in a slice of its own, and deletes the lamp maps of today. Many lights deletes only the choice of the nearest 16 |
| the lamps of a world, for rays | many lights: one table for a world and not the 16 of a view. This part of it comes first, in v0.29 | the reference picture, live light |
| glow of a surface | many lights says for each patch whether it is picked as a lamp. A ray that hits a picked patch adds nothing for it | live light, path light. What glow a material has comes from path light's pages |
| what a ray meets and what it sees there: trees, materials, plants, water, and what it costs when many things arrive at once | path light | live light and many lights trace through it. Nobody builds a second scene for rays |
| the free slots of a ray program: read buffers and uniform blocks are full today | path light, in one table: written buffers for the cubes, the guide, the lists of lamps and their tiles | live light, many lights, shadow pages (clouds) |
| rays in hardware | path light | all others get them behind the same function |
| light kept by place, for a world and not for a view | live light | path light ends its paths there, fog and particles read it |
| cleaning noise: which kinds of light there are (lamp light is one), at what size, in how many bytes | path light | live light and many lights hand their light to the same filter. Neural picture may stand in its place, for the kinds and sizes it was trained on |
| the judge of rule E1 | live light builds it in its first slice, `just light-check VIEW` (new) in the render module's tests, which already link the demos. It fails when a limit is passed | all plans name their views and limits in it |
| motion, history and inputs of upscalers | [upscaling](../engine/RENDERING_PRESETS.md#choosing-an-upscaler) | neural picture adds inputs to it |
| which lever moves when a frame is late, and what two eyes share | frame budget | each plan hands in the rows of its levers in its last slice. A memory limit is no lever. One set of shadow maps serves both eyes: shadow pages makes it round the middle of them. [VR system](vr-and-devices.md) owns devices, eyes and lenses, [escape menu](escape-menu.md) what a player chose |
| exposure, grade, width of the sun, haze, lumens | [look and light](look-and-light.md) | all read them |
| a shared field of distances | nobody yet | only once two plans here have measured a need. Live light runs the first probe |

**Patches of SDL.** SDL's graphics layer has indirect draws and no hardware rays, no mesh shaders, no picture for two eyes and no 64 bit
atomics on images, and its authors
have no immediate plans for such features (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`). We keep patches already (`mono.vendor/patches/sdl`). One plan owns each new one: path light the rays, frame
budget the two eyes and the rate of shading, cluster geometry whatever its small triangles need. A patch is asked for only after the plan has measured the way
without it, stands alone, and works on Vulkan first.

**New bits of `RenderFeature`.** Bit 12 (4096) and up are free. The rim light of look and light starts on, the finish of neural picture starts off, and whoever
lands first takes the lower bit. Bits 32 to 256 stay unused, as saved worlds hold them.

**Gates.** `just render-check TAG` passes or fails, and measures no time. Times come from `just bench ID`, which fails nothing by itself, so a slice names the
number to read. `just test NAME` does not pick a suite by name today. A gate about light also proves that the new part ran.

## Order

Two rows that can be built side by side. The first draws: card scene CS1 to CS4, shadow pages up to its lamps and small maps, the rest of card scene, many lights M4, then
clusters. The second lights: many lights M1 (the lamps of a world), live light L1 and L2, path light R0 (many things arriving at once) to R2, the rest of live light, many lights M5 and M6, then
the rest of path light, and neural picture last. The frame budget can start with the levers that exist and takes in each plan's as it lands. Its
two eyes come after the first headset of v0.29, which draws each eye on its own until then.

These plans take over three lines of the roadmap: the renderer residency program, the frame-budget policy, and the custom version of Lumen.
Textures stay with that program, as [texture detail](../engine/TEXTURE_LOD.md) already loads by level.
