# Neural picture plan

**Status: proposed for v0.29, nothing of it is built.** N1 to N8 are open, and two makers' upscalers. Branch: new. Written against ff11eac87 on
2026-12-31, checked against 8ef3b6cb4 on 2027-01-02. Part of [better light](light-features.md), rules E1 to E6.

## Goal

A traced frame is cleaner and steadier than its filter makes it today, and an author may add a trained finish with masks and strength. Nobody
gets either unasked. The four parts are not worth the same:

| part | worth having? | why |
|---|---|---|
| **a. cleaning traced light and building up size together** | **yes, first** | makers and an open project do it, and a small one of ours (`neural`) runs in plain shaders |
| **b. frames in between** | **a little, late** | smoother, but later. For screens of 120 Hz and up |
| **c. a finish towards a trained look** | **a maker's: not now. Ours: only if it beats rays** | no public SDK, one maker's newest cards. A picture lacks the light that is out of view, rays have it |
| **d. an author's own network** | **only with c** | the same socket and the same file |

Limits, RTX 4090, `release`, 2560x1440 shown from 1280x720 drawn. A network works by pixels, so each scene costs the same:

| scene | whole traced frame today, 1280x720 native, median `[C]` docs | a: cleaner M `[G]` | b `[G]` | c `[G]` | bytes sent a frame |
|---|---|---|---|---|---|
| small: 4,001 parts | 1.17 ms | 2.0 ms, 370 MB | 1.5 ms, 90 MB | 1.3 ms, 60 MB | under 4 KB of numbers |
| busy: `Concert` | not measured | same | same | same | same |
| huge: 131,072 things | 17.6 to 17.8 ms (fastest 16.9) | same | same | same | same |
| **a card of a third the speed** | | 6.0 ms, or 3.4 ms at 1920x1080 | 4.5 ms | 3.9 ms | the same |

The cleaner replaces filter and upscaler, together about 1.4 ms today (U2).

Real uses: a lamp that moves, torches in a dark hall, a forest at noon.

**The film** (Dark Souls III, a mod, on and off in turn). Four pairs `[M, 8 frames]`: mean brightness moves by 1.0 to 1.5 of 255, contrast between 1 and 32 pixels rises by 0 to 15 %, most in leaves.
Cloth shows its weave, gaps get darker, metal glints harder. No new things, no moved edges, no face in view. We take small, local changes with a strength.
**The talk on path tracing** (from 36:09): nothing of it is possible without a good denoiser, fed with depth, albedo and normals before any other effect.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | whose cleaner? | ours on every Vulkan card, NVIDIA's Ray Reconstruction as an optional build like `dlss`. The open one is the yardstick only. With ours on, `PathTraced` draws half of each side and not 0.667 | the open one is sooner, but needs Vulkan 1.2 and matrix hardware |
| D2 | frames in between at all? | yes, last, off, and only the player can turn them on | N7 goes, nothing else changes |
| D3 | a finish? | first an experiment outside the engine. Built only if it beats rays at equal cost (N5), or once a maker's SDK is public | a socket now, with nothing to put in it |
| D4 | is a finish in screenshots and films? | no, unless the caller asks. Nor in what an agent or a data set sees | shared pictures match the screen, data is no longer the renderer's |
| D5 | may a game bring its own network? | yes, as a file of numbers with fixed limits, only in the finish socket | only ours: the format stays private |

Assumed: author sets, player may switch off, no world changes by itself, no licence that forbids commercial use.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | `neural` | `mono.engine/render/src/upscale/Neural.cpp:58`, [guide](../engine/RENDERING_PRESETS.md#the-network-of-neural) | 13,752 multiply-adds a drawn pixel in 0.73 ms at 1440 lines `[M]`. Answers weights only. **Exactly twice the size, or it refuses.** Not in the browser | nothing |
| K2 | its training | `scripts/neural-upscaler/capture.py:28`, `demos.py:15` | runs a demo twice in step and writes what a node read | it strips every ray profile, so **`neural` never saw traced noise**. It learnt from `Oasis` and `MixedForest` of E1: a new split |
| K3 | the classic filter | `mono.engine/render/src/raytrace/RayLighting.cpp:604` | diffuse, mirrored, sun and glass light apart, history, up to 6 passes. Runs inside `path-trace`, before fog, water, glass and particles | one pass always runs (`std::max(settings.Passes, 1u)`) and lone bright rays are cut (`ray-accumulate.glsl:302`), so **no raw light comes out today** |
| K4 | hints | `mono.engine/resources/shaders/path-compose.comp` | light divided by albedo, and the mirrored albedo (`LayerReflectance`) | give both as images on request |
| K5 | `dlss` | `mono.engine/render/src/upscale/Dlss.cpp` | optional build, Vulkan, own patch of SDL | a second feature of the same runtime |
| K6 | the truth | node `reference-trace`, `mono.engine/render/src/nodes/ReferenceNodes.cpp` | any number of paths | plants stand still, patterns are averaged |
| K7 | the teacher | node `path-trace`, `mono.engine/graph/src/PipelineCatalogue.cpp:436` | up to 64 paths a pixel, 16 bounces, `seed`, `brightest-ray` to 65,000, `history` 1 | filtered, see K3: path light's raw way out |
| K8 | order of a frame | `engine.upscale`, `engine.post`, `engine.output` in `mono.engine/graph/src/PipelineLibrary.cpp` | glow and grade after `upscale`, interface in an image of its own | a place for `finish` (new) |
| K9 | presenting | `mono.engine/render/src/Renderer.cpp:795`, `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:40` | 1 to 3 frames in flight, 1 in use | SDL has no "show at this time" |
| K10 | masks | `mono.engine/scene/include/engine/scene/content/RenderFeatures.hpp:15`, `InstanceMask.hpp` | 12 of 32 bits used, by world, camera and part. An image of marks by part | one more bit |
| K11 | other views | `mono.engine/render/include/engine/render/View.hpp:318`, `SceneCapture`, `DataCapture` | each capture is its own `View` | a flag: a person watches |

**Error today** at 1280x720, still and moving `[M, RENDERING_PRESETS.md]`, and wanted `[G]`:

| view | drawn | `RayTracedQuality` | `PathTraced` | wanted from a |
|---|---|---|---|---|
| `MirrorRoom` | 0.427, 0.428 | 0.039, 0.037 | 0.044, 0.041 | 0.029, 0.029 |
| `Courtyard` | 0.075, 0.077 | 0.016, 0.017 | 0.018, 0.017 | 0.012, 0.012 |
| the other six of E1 | N1 measures | | | a fifth less than classic |

Wanted is a fifth under path light's own aim, 0.036 and 0.015. Gates are against its filter of the day.

**Published** (read on 2026-12-31):

| thing | facts | for us |
|---|---|---|
| [NVIDIA DLSS SDK 310.9.16](https://github.com/NVIDIA/DLSS), 2026-10-16 | Ray Reconstruction on Linux and Vulkan, RTX 20 and later. 1440 lines from half size: 1.24 ms on an RTX 4090, 10.27 on an RTX 3060. Fixed sizes. Takes noisy colour before tone mapping with the hints of K4, replaces the upscaler. Its frame generation: RTX 40, 1.78 ms, also holds back the real frame | N4. Files stay out of the repo ([guide](../engine/RENDERING_PRESETS.md#dlss)) |
| [Open Image Denoise, branch `oidn3`](https://github.com/RenderKit/oidn/tree/oidn3), alpha 2026-12-24 | Intel's. Cleans and builds up in one, weights and training open, Apache-2.0. Intel cards only so far, [release due 2027-03-31](https://github.com/RenderKit/oidn/milestones) | yardstick of N1 |
| [its unofficial Vulkan port](https://github.com/ZDisket/oidn3-vulkan), 2026-12-25 | 118,830 multiply-adds an output pixel, pruned 35,298 | see the last table |
| [FidelityFX SDK 1.1.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), 2025-05-08 | frame interpolation as GLSL, MIT | base of N7 |
| [DLSS 5](https://www.nvidia.com/en-us/geforce/news/dlss-5-3d-guided-neural-rendering/), 2026-09-01 | colour and motion in, one frame out. Two strengths, masks. RTX 50 only. **[No public SDK](https://forums.developer.nvidia.com/t/official-dlss-5-neural-rendering-plugin-access-for-unreal-engine-5-8-2/382731)**, said on 2026-11-09. [8.3 ms on an RTX 5090 at 2160 lines](https://www.notebookcheck.net/First-DLSS-5-game-tested-DLSS-5-humbles-RTX-5090-with-over-50-performance-loss.1391978.0.html), 2026-09-08 | the socket, no more. Our card could not run it. [Critics](https://engadget.com/2252797/nvidia-dlss-5-why-internet-people-upset-issues): smooth faces, art direction lost |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | how much of today's error is noise and blur, not missing light? | a cleaner mends only that | N1: 1,024 raw paths a pixel through `path-trace` against `reference-trace` | the most a can win. Under 25 % of the error: stop a | |
| U2 | classic filter at 1440 lines, in ms? | the network replaces it | `just bench suite.engine.render.bench.raylighting`, read `path-trace.denoise` | the time M may take | 1.1 ms at rest, size not noted |
| U3 | are two runs of a traced demo equal? | truth is averaged over runs | the same demo twice with one `seed`, compared by byte | no: average in one run, camera still | |
| U4 | do 16 bit numbers help? | SDL can ask the driver for them | `neural` with 16 bit, timed by `passes.py` | under 15 % gain: stay at 32 bit | |
| U5 | layers in buffers, not images? | a pass writes 8 images, 4 in the browser | one layer both ways | whether the browser gets it | |
| U6 | do two presents in one turn land one refresh apart? | N7 has no other clock | 1,000 frames of plain colour at 120 Hz with vertical sync, timed | over 1 ms off in 1 of 100: drop N7 | |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [path light](path-light.md)'s filter | the cleaner | `RayClean` (new there): raw light of `Soft`, `Mirror`, `Shadow`, `Lamp`, with K4, normal, roughness, distance, length of ray | path light: door, kinds, sizes | each frame of `path-trace` at scale `full` | classic filter, reason said once |
| join | [live light](live-light.md), `ray-trace` | the classic filter | their light, traced at a half or a quarter of a side | path light | each frame | never comes to the cleaner |
| join | [many lights](many-lights.md) | the same door | `Lamp`, at drawn size, which is half of the shown one | path light | each traced frame | zeros |
| join | cleaner | `upscale` | features of the first half | [the `upscale` node](../engine/RENDERING_PRESETS.md#the-upscale-node): motion, history | same frame | the upscaler of today |
| join | [look and light](look-and-light.md) | `finish` | strength as a channel of a view, exposure | look and light | each view | the author's own number |
| join | `finish` | glow, exposure, grade | changed light | this plan | before them: the grade has the last word | light passes on |
| join | [frame budget](frame-budget.md) | a, b, c | row `traced.cleaner` (new): M, S. `scene.size` is pinned at a half while either runs. Real frames only | they move, this plan measures | N8 | M stays |
| join | [escape menu](escape-menu.md) | `PlayerSettings` | three rows, below | escape menu | on change | game's choice |
| join | [headset](vr-and-devices.md) | b | "never", unless asked by name | headset plan | at start | off |
| map | trained numbers | a file `.net` (new) | layers, sizes, 16 bit numbers, version | this plan | at load | refused with a reason, light passes |

**Work on `neural` that goes on:** its passes can tell the camera (`20eb85bdd`). The network that reads it, 14,616 multiply-adds, is not in the tree. If it lands, the second half starts from it.
**Until then that work is waste:** `neural-gather.comp:112` makes and stores `featureE` for each drawn pixel in each frame, and `neural-first.comp` has no
sampler for it (`:8` to `:12`). `Neural.cpp` binds it all the same. At 1280x720 drawn that is an image of 7.37 MB and its work for nobody. Land the network, or
take the image out and bring it back with N3.

Not touched: physics, replication, sound.

## Model

**Rule:** a network says how much of what was drawn to use, never what to draw. Its answer is only shown, and a view nobody watches is made without it unless asked.

```
trace -> [classic filter | cleaner, first half] -> fog, water, glass, particles -> [upscaler | cleaner, second half]
      -> finish (off) -> glow, exposure, grade -> [frame in between] -> interface -> screen
```

**a. The cleaner.** For `path-trace` alone. Two halves: traced light must be clean before fog and glass go over it, and size is built up after.
- **Size**: forced to a half, trained and judged there. At 0.667 M costs 1.78 times as much, 3.4 ms `[computed]`, and needs a second network. Time saved on rays (0.56 of the pixels) may go into more of them.
- First half, drawn size, three levels (full, half, quarter): reads K4, a history and how sure it is. Answers for each of four kinds nine weights a level and the share of history: 40 numbers. The shader that makes them uses them and writes none, as with the 44 of `neural-resolve.comp:25`, so 8 images do not limit them. `Lamp` is in from the first training. `Glass` stays classic. Albedo comes back after.
- Second half, shown size: that of `neural`, with the features of the first half added.
- **S**: 13,752 multiply-adds a drawn pixel, 0.73 ms. **M**: up to 36,000, 1.91 ms, a third the speed 5.73 `[computed from K1]`. At most 32 channels a kept layer: 8 images, the SDL limit.
- Truth to learn from: K7 raw (history 1, blur 0, no cut), cache off, four times the size each way, 16 paths, 4 seeds: 1,024 paths a shown pixel. **Asked of path light, with R2.** Until then: `reference-trace` with the world held at a tick, pixels it draws otherwise (plants, patterns) left out and their share printed.
- Fallback for browser, untried Metal, a refused shader: the classic filter, with the reason in log and settings.

**b. Frames in between.** Newest frame N is ready, the one halfway to it is shown first, N one refresh later. So N comes half a real frame late, plus the work: 60 real and
120 shown is 8.3 + 1.5 = 9.8 ms more. Points of both frames move by depth and motion, else the nearer pixel stays. The interface of
N lies over both. Left out: after a cut, a teleport or a doorway, below 40 real frames a second, without vertical sync, in windows with no screen.

**c and d. The finish.** Reads linear light, exposure, depth, normal, albedo, mask and motion. Answers two ratios a pixel, **tone** (made at a quarter of the size) and **detail** (what is left), each
0.5 to 2. Shown = drawn x tone^a x detail^b, a and b from 0 to 1. At 0 the pass does not run.
- Ours would learn drawn frame in, path traced frame out. It cannot know a lamp behind the camera: N5 may say no.
- An author's file is data, no code: at most 8 layers of a fixed list, 32 channels, 40,000 multiply-adds a drawn pixel, 1 MB. More is refused. The engine writes the shader.

Rival: noisy colour carried to one network at the end needs a big one. Only Ray Reconstruction is wired so.
**Avoid** weights as shader text (163 KB for S already) and matrix extensions (more than SDL gives).

## What an author touches

| where | what | start |
|---|---|---|
| `path-trace` node, `RaytraceOptions` | `RaytraceCleaner` (new): `Default`, `Classic`, `NetworkSmall` (new), `Network`, `RayReconstruction` (new) | `Default`, today's filter |
| `NeuralFinish` (new) under `Lighting` or a `Camera` | `Network` (file), `Tone` and `Detail` 0 to 1, `Captures` | none, 0, 0, false |
| a part, camera or world | bit `NeuralFinish` of `RenderFeatureDisableMask` | starts off. A `NeuralFinish` turns it on for its view, a part refuses. Lowest free bit on the day |
| a place, a time | channels `finish.tone`, `finish.detail` (new) of a look | no opinion |
| a mask of one's own | a `RenderPass` that writes the image `finish-mask` (new) | white |
| a step of one's own | a node with the ports of `finish` | |

```luau
-- all new
local finish = Instance.new("NeuralFinish")
finish.Network = "nets/dusk.net"
finish.Tone, finish.Detail = 0.2, 0.6
finish.Parent = Lighting
hero.RenderFeatureDisableMask = bit32.bor(hero.RenderFeatureDisableMask, FINISH_BIT) -- the face stays as it was made
```

Junk: numbers are clamped, not a number is 0, a missing file warns once and changes nothing.
Hooks, family `render`: `render.neural-pass` (new), a row a pass: name, size, multiply-adds, rung, reason of a fallback. `render.frame-shown` (new): real or between.
Studio: views of mask and ratio, before and after by a dragged line.

Escape menu, for its table:

| page | setting | choices | default | applies |
|---|---|---|---|---|
| Graphics | Light cleaner | Game's choice, Classic, Network small, Network, Ray Reconstruction. What cannot run is grey with its reason | Game's choice | now, N3 |
| Graphics | Trained finish | Game's choice, Off | Game's choice | now, N6 |
| Display | Frames in between | Off, On. Needs vertical sync, shows the added delay in ms | Off | now, N7 |

## Places

| place | a. cleaner | b. between | c. finish |
|---|---|---|---|
| plants | wind has motion. Gate: thin | thin leaves may tear: gate | most of the change |
| smooth ground | as any surface | by depth | as any surface |
| water | drawn after, classic filter | mirrored things move wrongly: more of N | tone only |
| fog, clouds | after the first half | moved with what is behind | tone only |
| fur, shells | gate `Tuft` | by depth | detail 0 until N5 shows gain |
| skinned | motion exists | motion exists | mask for faces, as above |
| glass | classic | as water | tone only |
| mirrors | length of ray moves history | as water | on the pane, once |
| doorways, wormholes | history by view, as `upscale` has | off for the frame of a crossing | once, in the outer view |
| other worlds | each brings its choice | the window's | each its own |
| planets, parallel rays | distances as ratios, own case in the test | the same | as any |
| browser, Metal | classic, unless U5 opens it | no | browser no, Metal when tried |

## Levers

| rung | ms, 1440 lines, RTX 4090 | error against classic, targets until N2 |
|---|---|---|
| classic filter and `fsr2` | about 1.4 (U2) | 1.00 |
| S | 0.73 | 0.95 or less, or S is not shipped |
| M | up to 2.0 | 0.80 or less |
| Ray Reconstruction | 1.24 `[W]` | N4 |

Frame budget may move between M and S, never turn b or c on.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| numbers of a network, up to 1 MB | card, one buffer a file, shared by views | file version | 0, once at load | only shown |
| 12 layers, 7 hints and boxes, 5 of coarse levels: 24 images of 7.37 MB, 1 of 29.5 | card, shared by views | each frame | 0 | only shown |
| history: 8 of light, 6 of state, 2 of 29.5 MB | card, by view | camera cut | 0 | only shown |
| strengths, sizes, jitter | uniforms | each view | under 4 KB | only shown |

Sum of a: 38 x 7.37 + 3 x 29.5 = 369 MB at 1440 lines, 207 at 1080, 829 at 2160. `neural` alone holds 25 and 3 of them today, 273 MB `[C]`. The classic filter's 181 MB (`Soft`, `Mirror`, `Lamp`, `Shadow` and its guides, 196 bytes by 921,600 pixels, by path light's table) are not made then. A second eye adds 162.

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| read a `.net`, write its shader | worker | disk | one file |
| passes | graphics queue, in the frame's command buffer | the node before | one layer at one size |
| second present of b | render thread | the next refresh | one frame |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `neural.passes`, `neural.multiply_adds` (new) | the one function that sends a layer | count | off is 0, on is over 0 |
| `neural.fallbacks` (new) | choice of cleaner and finish | count, reason | E3 |
| GPU spans `path-trace.clean`, `finish`, `between` (new) | as `path-trace.denoise` | ms | the limits |
| `frames.real`, `frames.between` (new) | present | count | no target is met by frames not drawn |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| classic filter | keep: it is the fallback, and path light's | runs in the browser | none |
| `neural` | keep for frames without rays, steps shared with a | equal to the byte | N3 |
| weights in the text of `neural-first.comp`, `neural-middle.comp`, `neural-last.glsl` | replace by the `.net` file, if not slower than 0.73 ms | one loader for all networks | N3 |

## Slices

**Error**, still and moving, of what the engine draws: `just light-check VIEW` (new, live light's L1), which fails over a limit. `judge.py` is `scripts/neural-picture/judge.py` (new), run in its folder: the same formula
for pictures made outside the engine, and **flicker** (change of error by frame), **sparks** (pixels over twice the brightest true neighbour), **lag** (error in the 8 frames after a lamp moves), **thin** (fences, wires, `Tuft`, text). Gates in the
engine also ask for the slice's counter over 0. No network learnt from the views. Order: after path light R2 and many lights M5.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| N1 | raw light, truth. A split with all views of E1 in the test set. Floor (U1), classic filter with `fsr2`, the open network in both sizes | P1: a table of 8 views and 5 measures for 4 ways, each with drawn size and ms. P2: two runs equal or U3 answered | `uv run judge.py --compare` (new) | 60 GB, one night | the big open one is under 15 % better than classic: a ends, N4 stays |
| N2 | networks S and M trained and judged | P3: M at a half has 20 % less error, still and moving, than `PathTraced` at 0.667 for no more ms. P4: flicker, sparks, lag and thin at most equal, in each view | `uv run judge.py M` (new) | 36,000 multiply-adds | under 10 % after 3 trainings: no network, N4 stays |
| N3 | the cleaner in the engine, `.net` loader, choice, reasons, hook, menu row | P5: `Classic` equal to the byte. P6: shaders and PyTorch differ by under 1 of 255. P7: networks refused, or scale not `full`: all frames draw, `neural.fallbacks` over 0. P3 again in the engine | `just render-check "[neural-picture]"` (new tag, 0 cases is a fail), `just light-check VIEW` (new). Read `path-trace.clean` in `just bench suite.engine.render.bench.raylighting` | 2.0 ms, 370 MB | over 2.5 ms after one round: ship S |
| N4 | Ray Reconstruction in the optional build: raw light carried to `upscale`, drawn sizes 0.5, 0.58, 0.67. It wants 32 places of jitter: 32 today at half, 18 at 0.667 `[C]` | P8: in the table of N1, with ms. P9: a build without the SDK has the same frames | `just light-check VIEW` (new), `uv run judge.py --compare` (new) | 1.4 ms | worse than M in 5 of 8 views |
| N5 | the finish outside the engine: raster frame in, path traced frame out | P10: with raster, `RayTracedPerformance` and baked bounced light at **equal ms**, the finish has the least error in 3 of 8 views, and flicker is not above raster | `uv run judge.py --finish` (new) | 24,000 multiply-adds, 1.3 ms | P10 missed: c and d end |
| N6 | after N5, or a maker's public SDK: node `finish`, `NeuralFinish`, masks, channels, authors' files, Studio views | P11: strength 0 equal to the byte and 0 passes. P12: screenshot, `SceneCapture`, `DataCapture` equal to a world with no finish. P13: a masked part has 0 changed pixels inside its edge. P14: 6 broken files refused, each with its reason | `just render-check "[neural-finish]"` (new tag) | 1.5 ms | a mask leaks over 1 pixel |
| N7 | frames in between, after U6 | P15: interface pixels equal to those of N. P16: 0 frames between in captures, headless, headset and after a cut. P17: error against the true halfway frame at most half of the old frame's, in 8 views | `just render-check "[between]"` (new tag), `uv run judge.py --between` (new) | 1.5 ms, 90 MB, delay half a real frame + 2 ms | thin things tear in over 2 views |
| N8 | three rounds of optimisation: fewest passes, 16 bit and packing, tiles that rest. The row `traced.cleaner` goes to frame budget. This page is cut to what is true | P18: each round has a number before and after. P19: M at most 1.6 ms. P20: the row holds ms and error of M and S in 8 views, measured | `just bench suite.engine.render.bench.neural-picture` (new) | none | a round gains under 3 % |

Walks: **N3** pick the cleaner in the menu, walk through `Lighting`. **N6** set `Detail`, mask a statue, take a screenshot. **N7** at 120 Hz spin, open a menu: the text stands still.

## Upscalers of other makers

Left from the choice of upscalers that was built for v0.28. Neither is asked for, and both wait for somebody who can test on Windows.

| upscaler | why not yet |
|---|---|
| FSR 4 | [AMD's SDK 2.4](https://gpuopen.com/amd-fsr-sdk/) has Vulkan, as signed Windows libraries. It could follow the road of `dlss` on Windows, and nobody could test it here |
| XeSS | the same: libraries for Windows |

A drawn size that follows the frame time belongs to [frame budget](frame-budget.md).

## Not doing

- A copy of DLSS 5, or a hook into it from outside.
- More than one frame in between, one as an answer to a late frame, or one guessed ahead of N.
- Training on the player's machine. Networks that decide anything.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| the open network in our plain shaders | 25 ms full, 7.5 ms pruned at 1440 lines `[computed]` | needs matrix hardware | its release runs on all makers' cards |
| blue noise before the filter | 5 to 8 % on raw light, nothing after it `[M]` | the filter eats it | N1 shows that a network keeps it |
| AMD's Ray Regeneration | ["Vulkan is currently not supported"](https://gpuopen.com/manuals/fsr_sdk/), 2026-10-28 | no way in | the SDK says otherwise |
