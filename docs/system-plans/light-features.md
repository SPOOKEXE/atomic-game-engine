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
| [many lights](many-lights.md) | thousands of lamps and glowing things, each with a shadow, for a fixed cost | v0.30 |
| [cluster geometry](cluster-geometry.md) | meshes of any size, drawn at about a triangle a pixel and loaded piece by piece | v0.30 |
| [path light](path-light.md) | path traced frames with less noise, true materials in the rays, still pictures without limit, and rays in hardware | v0.30, hardware v0.31 |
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
| rows the card makes itself | card scene | [placement graph](placement-graph.md) writes rows that last, and its late step (PG8) uses the same door. Such rows never decide anything |
| the shape of a dense mesh: clusters, levels, streaming, memory of geometry | cluster geometry | the tree of a mesh for rays is built from one of its cuts. Textures stay with [texture detail](../engine/TEXTURE_LOD.md) |
| leaves and crowns | [foliage look](foliage-look.md), [plant graph](plant-graph.md), impostors | clusters may draw wood and rock |
| what blocks the sun and a lamp, as maps | shadow pages | live light, water, fog and clouds ask by E2 |
| which lamps and glowing things count at a place, and by what chance one is picked | many lights | live light and path light pick through it |
| whether a lamp's shadow is a page or a ray | many lights | shadow pages gives the pages |
| what a ray meets and what it sees there: trees, materials, plants, water | path light | live light and many lights trace through it. Nobody builds a second scene for rays |
| rays in hardware | path light | all others get them behind the same function |
| light kept by place, for a world and not for a view | live light | path light ends its paths there, fog and particles read it |
| cleaning noise | path light | live light and many lights hand their light to the same filter. Neural picture may stand in its place |
| motion, history and inputs of upscalers | [upscaling](upscaling.md) | neural picture adds inputs to it |
| which lever moves when a frame is late, and what two eyes share | frame budget | each plan lists its levers. [VR system](vr-system.md) owns devices, eyes and lenses, [escape menu](escape-menu.md) what a player chose |
| exposure, grade, width of the sun, haze, lumens | [look and light](look-and-light.md) | all read them |
| a shared field of distances | nobody yet | only once two plans here have measured a need. Live light runs the first probe |

**Patches of SDL.** SDL's graphics layer has indirect draws and no hardware rays, no mesh shaders, no picture for two eyes and no 64 bit
atomics on images, and its authors
have no immediate plans for such features (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`). We keep patches already (`mono.vendor/patches/sdl`). One plan owns each new one: path light the rays, frame
budget the two eyes and the rate of shading, cluster geometry whatever its small triangles need. A patch is asked for only after the plan has measured the way
without it, stands alone, and works on Vulkan first.

## Order

Card scene comes first, as clusters and shadow pages both draw through it. Live light can start at once: its scene for rays exists. Many lights
follows live light, path light follows many lights, and neural picture comes last. The frame budget can start with the levers that
exist and takes in each plan's as it lands.

These plans take over three lines of the roadmap: the renderer residency program, the frame-budget policy, and the custom version of Lumen.
Virtual texturing stays with that program, as [texture detail](../engine/TEXTURE_LOD.md) already loads by level.
