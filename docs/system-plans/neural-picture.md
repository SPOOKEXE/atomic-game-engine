# Neural picture plan

**Status: proposed.** Branch: new. Checked against ba7c98526 on 2026-12-31. Part of [better light](light-features.md), rules E1 to E6.

## Goal

A traced frame is cleaner and steadier than its filter makes it today, and an author may add a trained finish with masks and strength. Nobody
gets either unasked. The four parts are not worth the same:

| part | worth having? | why |
|---|---|---|
| **a. cleaning traced light and building up size together** | **yes, first** | makers and an open project all do it, and `neural` shows that a small one of ours runs in plain shaders |
| **b. frames in between** | **a little, late** | smoother, but later. For screens of 120 Hz and up. Never a way to reach a target |
| **c. a finish towards a trained look** | **a maker's: not now. Ours: only if it beats rays** | no public SDK, one maker's newest cards only. A picture does not hold the light that is out of view, and rays do |
| **d. an author's own network** | **only with c** | the same socket and the same file |

Limits, RTX 4090, `release`, 2560x1440 shown from 1280x720 drawn. A network works by pixels, so each scene costs the same:

| scene | whole traced frame today, 1280x720 native `[M]` | a: cleaner M `[G]` | b `[G]` | c `[G]` | bytes sent a frame |
|---|---|---|---|---|---|
| small: 4,001 parts | 1.17 ms | 2.0 ms, 240 MB | 1.5 ms, 90 MB | 1.3 ms, 60 MB | under 4 KB of numbers |
| busy: `Concert` | not measured | same | same | same | same |
| huge: 131,072 things | 16.9 ms | same | same | same | same |
| **a card of a third the speed** | | 6.0 ms, or 3.4 ms at 1920x1080 | 4.5 ms | 3.9 ms | the same |

The cleaner replaces filter and upscaler, together about 1.4 ms today (U2).

Real uses: a moving lamp in `MirrorRoom`, torches in a dark hall, a forest at noon with one ray a pixel.

**The film** (Dark Souls III, on and off in turn, no speech). It is a mod, not the maker's own integration. Of four pairs `[M, 8 frames]`: mean
brightness moves by 1.0 to 1.5 of 255. Contrast between 1 and 32 pixels goes up by 0 to 15 %, most in leaves, least in the sunlit hall. Cloth shows its weave, gaps
get darker, metal glints harder. No new things, no moved edges, no face in view. We take small, local changes with a strength.
**The talk on path tracing** (from 36:09): nothing of it is possible without a good denoiser, fed with colour, depth, albedo and normals before any other effect.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | whose cleaner? | ours on every Vulkan card, NVIDIA's Ray Reconstruction as an optional build like `dlss`. The open one is the yardstick only | shipping the open one is sooner, but needs Vulkan 1.2 and matrix hardware, and its release is due on 2027-03-31 |
| D2 | frames in between at all? | yes, last, off, and only the player can turn them on | N7 goes, nothing else changes |
| D3 | a finish? | first an experiment outside the engine. Built only if it beats rays at equal cost (N5), or once a maker's SDK is public | a socket now, with nothing to put in it |
| D4 | is a finish in screenshots and films? | no, unless the caller asks. Nor in what an agent or a data set sees | shared pictures match the screen, data is no longer the renderer's |
| D5 | may a game bring its own network? | yes, as a file of numbers with fixed limits, only in the finish socket | only ours: the format stays private |

Assumed, say if wrong: author sets, player may switch off, no world changes by itself. Licences that forbid commercial use are out.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | `neural` | `mono.engine/render/src/upscale/Neural.cpp:58`, [upscaling](upscaling.md) | 13,752 multiply-adds a drawn pixel in 0.73 ms at 1440 lines `[M]`. Answers weights only, never a colour that was not drawn. Refused in the browser | nothing |
| K2 | its training | `scripts/neural-upscaler/capture.py:28`, `demos.py:15` | runs a demo twice in step and writes what the `upscale` node read | it strips every ray profile, so **`neural` has never seen traced noise**. `Oasis` and `MixedForest` of E1 are in its training set: a new split |
| K3 | the classic filter | `mono.engine/render/src/raytrace/RayLighting.cpp:604` | diffuse, mirrored, sun and glass light apart, history, up to 6 passes. Runs inside `path-trace`, before fog, water, glass and particles | at least one pass always runs (`std::max(settings.Passes, 1u)`): **the raw signal cannot be drawn today** |
| K4 | hints | `mono.engine/resources/shaders/path-compose.comp` | light divided by albedo, and the mirrored albedo (`LayerReflectance`) | give both as images on request |
| K5 | `dlss` | `mono.engine/render/src/upscale/Dlss.cpp` | optional build, Vulkan, own patch of SDL | a second feature of the same runtime |
| K6 | the judge | node `reference-trace`, `mono.engine/render/src/nodes/ReferenceNodes.cpp` | any number of paths | plants stand still, patterns are averaged: it cannot teach |
| K7 | the teacher | node `path-trace`, `mono.engine/graph/src/PipelineCatalogue.cpp:436` | up to 64 paths a pixel, 16 bounces, `seed` | nothing |
| K8 | order of a frame | `engine.upscale`, `engine.post`, `engine.output` in `mono.engine/graph/src/PipelineLibrary.cpp` | glow and grade after `upscale`, interface in an image of its own | a place for `finish` (new) |
| K9 | presenting | `mono.engine/render/src/Renderer.cpp:795`, `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:40` | 1 to 3 frames in flight, 1 in use | SDL has no "show at this time" |
| K10 | masks | `mono.engine/scene/include/engine/scene/content/RenderFeatures.hpp:15`, `InstanceMask.hpp` | 12 of 32 bits used, by world, camera and part. An image of marks by part | one more bit |
| K11 | other views | `mono.engine/render/include/engine/render/View.hpp:318`, `SceneCapture`, `DataCapture` | each capture is its own `View` | a flag: a person watches |

**Error today** at 1280x720, still and moving `[M, RENDERING_PRESETS.md]`, and wanted `[G]`:

| view | drawn | `RayTracedQuality` | `PathTraced` | wanted from a |
|---|---|---|---|---|
| `MirrorRoom` | 0.427, 0.428 | 0.039, 0.037 | 0.044, 0.041 | 0.035, 0.033 |
| `Courtyard` | 0.075, 0.077 | 0.016, 0.017 | 0.018, 0.017 | 0.014, 0.014 |
| the other six of E1 | N1 measures | | | a fifth less than classic |

Path light will move this base. Gates are against its filter of that day.

**What others publish** (read on 2026-12-31):

| thing | facts | for us |
|---|---|---|
| [NVIDIA DLSS SDK 310.9.16](https://github.com/NVIDIA/DLSS), 2026-10-16 | Ray Reconstruction has a Linux library and Vulkan headers. RTX 20 and later. RTX 4090: 0.77, 1.24, 2.64 ms at 1080, 1440, 2160 lines from half size. RTX 3060: 5.83, 10.27, 22.92. Fixed sizes. Takes noisy colour before tone mapping with the hints of K4. Replaces the upscaler. Its frame generation: RTX 40, 1.78 ms at 1440, also holds back the real frame | N4. Files stay out of the repo ([upscaling](upscaling.md), D5) |
| [Open Image Denoise, branch `oidn3`](https://github.com/RenderKit/oidn/tree/oidn3), alpha 2026-12-24 | Intel's. Cleans and builds up 1 to 3 times in one, weights and training scripts open, Apache-2.0. Intel cards only so far. [Milestones](https://github.com/RenderKit/oidn/milestones): beta 2027-02-01, release 2027-03-31 | yardstick of N1 |
| [its unofficial Vulkan port](https://github.com/ZDisket/oidn3-vulkan), 2026-12-25 | 118,830 multiply-adds an output pixel, pruned 35,298. RTX 5090 at 2160 lines: 4.34 and 2.30 ms. Tried on NVIDIA only | too big for plain shaders, see the last table |
| [FidelityFX SDK 1.1.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), 2025-05-08 | frame interpolation and optical flow as GLSL, MIT | base of N7, as with FSR 2 |
| [DLSS 5](https://www.nvidia.com/en-us/geforce/news/dlss-5-3d-guided-neural-rendering/), 2026-09-01 | colour and motion in, one frame out. Two strengths, masks. RTX 50 only. **[No public SDK](https://forums.developer.nvidia.com/t/official-dlss-5-neural-rendering-plugin-access-for-unreal-engine-5-8-2/382731)**, said on 2026-11-09. [8.3 ms on an RTX 5090 at 2160 lines](https://www.notebookcheck.net/First-DLSS-5-game-tested-DLSS-5-humbles-RTX-5090-with-over-50-performance-loss.1391978.0.html), 2026-09-08 | the socket, no more. Our card could not run it. [Critics](https://engadget.com/2252797/nvidia-dlss-5-why-internet-people-upset-issues): smooth faces, art direction lost. So: strength, masks, off |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | how much of today's error is noise and blur, not missing light? | a cleaner mends only that | N1: 1,024 paths a pixel through `path-trace` against `reference-trace` | the most a can win. Under 25 % of the error: stop a | |
| U2 | classic filter at 1440 lines, in ms? | the network replaces it | `just bench suite.engine.render.bench.raylighting`, read `path-trace.denoise` | the time M may take | 1.1 ms noted at rest, size of picture not recorded |
| U3 | are two runs of a traced demo equal? | truth is averaged over runs | the same demo twice with one `seed`, compared by byte | no: average in one run, camera still | |
| U4 | do 16 bit numbers help? | SDL can ask the driver for them | the shaders of `neural` with 16 bit, timed by `passes.py` | under 15 % gain: stay at 32 bit | |
| U5 | layers in buffers, not images? | a pass writes 8 images, 4 in the browser | one layer both ways | whether the browser gets it | |
| U6 | do two presents in one turn land one refresh apart? | N7 has no other clock | 1,000 frames of plain colour at 120 Hz with vertical sync, timed | over 1 ms off in 1 of 100: drop N7 | |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [path light](path-light.md)'s filter | the cleaner | raw light by kind, K4, normal, roughness, distance, length of the mirrored ray | path light owns the door | each traced frame | classic filter, reason said once |
| join | [live light](live-light.md), [many lights](many-lights.md) | the same door | their raw light | path light | the same | classic filter |
| join | cleaner | `upscale` | features of the first half | [upscaling](upscaling.md): motion, history | same frame | the upscaler of today |
| join | [look and light](look-and-light.md) | `finish` | strength as a channel of a view, exposure | look and light | each view | the author's own number |
| join | `finish` | glow, exposure, grade | changed light | this plan | before them: the grade has the last word | light passes on |
| join | [frame budget](frame-budget.md) | a, b, c | which rung of the ladder. Real frames only | frame budget moves, this plan measures | between frames | the rung stays |
| join | [escape menu](escape-menu.md) | `PlayerSettings` | three rows, below | escape menu | on change | game's choice |
| join | [headset](vr-system.md) | b | "never", unless asked by name | headset plan | at start | off |
| map | trained numbers | a file `.net` (new) | layers, sizes, 16 bit numbers, version | this plan | at load | refused with a reason, light passes |

**Paused work on `neural`** (uncommitted, not touched) tells it the camera: 5 images of hints for 4, 14,616 multiply-adds for 13,752. If it lands, the second half starts
from it. Nothing waits for it.

Not touched: physics, replication, sound, server scripts.

## Model

**Rule:** a network says how much of what was drawn to use, never what to draw. Its answer is only shown, and a view nobody watches is made without it unless asked.

```
trace -> [classic filter | cleaner, first half] -> fog, water, glass, particles -> [upscaler | cleaner, second half]
      -> finish (off) -> glow, exposure, grade -> [frame in between] -> interface -> screen
```

**a. The cleaner.** Two halves: traced light must be clean before fog and glass go over it, and size is built up after.
- First half, drawn size, three levels (full, half, quarter): reads K4, a history and how sure it is. Answers for each kind of light nine weights a level and the share of history. Albedo comes back after, so texture is never blurred.
- Second half, shown size: that of `neural`, with the features of the first half added.
- **S**: 13,752 multiply-adds a drawn pixel, 0.73 ms. **M**: up to 36,000, 1.91 ms, a third the speed 5.73 `[computed from K1]`. At most 32 channels a layer: 8 images, the SDL limit.
- Truth: K7 at four times the size each way, light cache off, 16 paths a small pixel, 4 seeds: 1,024 paths a shown pixel, drawn over the same surfaces in the same tick.
- Fallback for browser, untried Metal, a refused shader: the classic filter, with the reason in log and settings as upscalers have it.

**b. Frames in between.** Newest frame N is ready, the one halfway to it is shown first, N one refresh later. So N comes half a real frame late, plus the work: 60 real and
120 shown gives 8.3 + 1.5 = 9.8 ms more delay. Points of both frames are moved by depth and motion. Where neither has the point, the nearer pixel stays. The interface of
N is laid over both, never bent. Left out: after a cut, a teleport or a doorway, below 40 real frames a second, without vertical sync, in windows with no screen.

**c and d. The finish.** Reads linear light, exposure, depth, normal, albedo, mask and motion. Answers two ratios a pixel: **tone** (made at a quarter of the size) and **detail** (what is left), each held
within 0.5 to 2 times the drawn light. Shown = drawn x tone^a x detail^b, with a and b from 0 to 1. At 0 the pass does not run.
- Ours would learn drawn frame in, path traced frame out. It cannot know a lamp behind the camera, so N5 may well say no.
- An author's file is data, no code: at most 8 layers of a fixed list, 32 channels, 40,000 multiply-adds a drawn pixel, 1 MB. More is refused and says which. The engine writes the shader.

Rivals: the makers' form, noisy colour carried to one network at the end, needs a big one, so only Ray Reconstruction is wired so. A network that paints
the picture invents.

**Use** the hook of `scripts/neural-upscaler`: N1 and N2 then need no change of the engine. **Avoid** weights as shader text (163 KB for S already) and matrix extensions (more than SDL gives).

## What an author touches

| where | what | start |
|---|---|---|
| both ray nodes, `RaytraceOptions` | `RaytraceCleaner` (new): `Default`, `Classic`, `NetworkSmall` (new), `Network`, `RayReconstruction` (new) | `Default`, today's filter |
| `NeuralFinish` (new) under `Lighting` or a `Camera` | `Network` (file), `Tone` and `Detail` 0 to 1, `Captures` | none, 0, 0, false |
| a part, camera or world | bit `NeuralFinish` of `RenderFeatureDisableMask` | on where a finish is |
| a place, a time | channels `finish.tone`, `finish.detail` (new) of a look | no opinion |
| a mask of one's own | a `RenderPass` that writes the image `finish-mask` (new) | white |
| a step of one's own | a node with the ports of `finish` in its place | |

```luau
-- NeuralFinish and its bit are new.
local finish = Instance.new("NeuralFinish")
finish.Network = "nets/dusk.net"
finish.Tone, finish.Detail = 0.2, 0.6
finish.Parent = Lighting
hero.RenderFeatureDisableMask = bit32.bor(hero.RenderFeatureDisableMask, FINISH_BIT) -- the face stays as it was made
```

Junk: numbers are clamped, not a number is 0, a missing file passes light on and warns once.
Hooks, in the `render` family of today: `render.neural-pass` (new) one row a pass: name, size, multiply-adds, rung, reason of a fallback. `render.frame-shown` (new) with real or between.
Studio: views of mask and ratio (grey is 1), before and after by a dragged line.

Escape menu: **Light cleaner** (game's choice, or one that runs here), **Trained finish** (game's choice, off: never forced on), **Frames in between** (off, on, with the delay in ms). The counter shows "60 real, 120 shown".

## Places

| place | a. cleaner | b. between | c. finish |
|---|---|---|---|
| plants | wind has motion. Gate: thin | thin leaves may tear: gate | most of the change |
| smooth ground | as any surface | by depth | as any surface |
| water | drawn after. Its own mirrored light: classic filter | mirrored things move wrongly, so more of N | tone only |
| fog, clouds | after the first half | moved with what is behind | tone only |
| fur, shells | gate `Tuft` | by depth | detail 0 until N5 shows gain |
| skinned | motion exists | motion exists | mask for faces, as above |
| glass | own kind of light, one level | as water | tone only |
| mirrors | length of the mirrored ray moves history | as water | the mirror's view has none, the pane has it once |
| doorways, wormholes | history by view, as `upscale` has | off for the frame of a crossing | once, in the outer view |
| other worlds | each brings its choice | follows the window | the same |
| planets | distances as ratios | camera of the planet | as any |
| parallel rays | own case in the test | the same | as any |
| browser, Metal | classic, unless U5 opens it | no | browser no, Metal when tried |

## Levers

Cost at 1440 lines on the RTX 4090. Error against the classic filter of the day, targets until N2.

| rung | ms | error |
|---|---|---|
| classic filter and `fsr2` | about 1.4 (U2) | 1.00 |
| S | 0.73 | 0.95 or less, or S is not shipped |
| M | up to 2.0 | 0.80 |
| Ray Reconstruction, NVIDIA only | 1.24 `[W]` | N4 measures |

Frame budget may move between S and M and between sizes, never turn b or c on.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| numbers of a network, up to 1 MB | card, one buffer a file, shared by views | file version | 0, once at load | only shown |
| layers, about 18 images of 7.4 MB | card, shared by views | each frame | 0 | only shown |
| history, about 10 such images and 1 of 29.5 MB | card, by view | camera cut | 0 | only shown |
| strengths, sizes, jitter | uniforms | each view | under 4 KB | only shown |

Sum of a: 28 x 7.37 + 29.5 = 236 MB at 1440 lines, 133 MB at 1080, 531 MB at 2160. A second eye adds 103 MB of history.

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| read a `.net`, write its shader | worker | disk | one file |
| passes | graphics queue, compute, in the frame's command buffer | the node before | one layer at one size |
| second present of b | render thread | the next refresh | one frame |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `neural.passes`, `neural.multiply_adds` (new) | the one function that sends a layer | count | off is 0, cost is by count and not by clock |
| `neural.fallbacks` (new) | choice of cleaner and finish | count, reason | E3 |
| GPU spans `path-trace.clean`, `finish`, `between` (new) | as `path-trace.denoise` | ms | the limits |
| `frames.real`, `frames.between` (new) | present | count | no target is met by frames that were not drawn |

Counts are always on, `just bench` prints both.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| classic filter | keep: it is the fallback, and path light's | runs in the browser | none |
| `neural` | keep for frames without rays, gather and last step shared with a | equal to the byte | N3 |
| weights in the text of `neural-first.comp`, `neural-middle.comp`, `neural-last.glsl` | replace by the `.net` file, if not slower than 0.73 ms | one loader for all networks | N3 |

## Slices

`judge.py` is `scripts/neural-picture/judge.py` (new), run in its folder. It fails when a limit is missed, on views no network learnt from: **still and moving
error**, **flicker** (change of error from frame to frame), **sparks** (pixels over twice the brightest true neighbour), **lag** (error in the 8 frames after a lamp moves), **thin** (error on fences, wires, `Tuft`, text on signs).

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| N1 | raw light of traced demos, taken by the hook of K2. A split with all views of E1 in the test set. Floor (U1), classic filter with `fsr2`, the open network in both sizes | P1: a table of 8 views and 5 measures for 4 ways. P2: two runs equal or U3 answered | `uv run judge.py --compare` (new) | 60 GB, one night, engine unchanged | the big open network is under 15 % better than classic: a ends, N4 stays |
| N2 | networks S and M trained and judged | P3: M has 20 % less error still and moving. P4: flicker, sparks, lag and thin at most equal, in each view | `uv run judge.py M` (new) | 36,000 multiply-adds | after 3 trainings under 10 %: ship no network, keep N4 |
| N3 | the cleaner in the engine, `.net` loader, choice, reasons, hook, menu row | P5: `Classic` equal to the byte. P6: shaders and PyTorch differ by under 1 of 255. P7: networks refused: all frames draw, `neural.fallbacks` over 0 | `just render-check filter="[neural-picture]"` (new tag, 0 cases run counts as failed) | 2.0 ms, 240 MB | over 2.5 ms after one round: ship S |
| N4 | Ray Reconstruction in the optional build: raw light carried to `upscale`, drawn sizes 0.5, 0.58, 0.67. It wants 32 places of jitter: 32 today at half, 18 at 0.667 `[C]` | P8: in the table of N1, with ms. P9: a build without the SDK has the same frames | `uv run judge.py --compare` (new) | 1.4 ms | worse than M in 5 of 8 views |
| N5 | the finish as an experiment outside the engine: raster frame in, path traced frame out | P10: with raster, `RayTracedPerformance` and baked bounced light at **equal ms**, the finish has the least error in 3 of 8 views, and flicker is not above raster | `uv run judge.py --finish` (new) | 24,000 multiply-adds, 1.3 ms | P10 missed: c and d end, numbers go in the last table |
| N6 | only after N5, or once a maker's SDK is public: node `finish`, `NeuralFinish`, masks, channels, authors' files, Studio views | P11: strength 0 equal to the byte and 0 passes. P12: screenshot, `SceneCapture`, `DataCapture` equal to a world with no finish. P13: a masked part has 0 changed pixels inside its edge. P14: 6 broken files refused, each with its reason | `just render-check filter="[neural-finish]"` (new tag) | 1.5 ms | a mask leaks over 1 pixel |
| N7 | frames in between, after U6 | P15: interface pixels equal to those of N. P16: 0 frames between in captures, headless, headset and after a cut. P17: error against the true halfway frame at most half of the old frame's, in 8 views | `just render-check filter="[between]"` (new tag), `uv run judge.py --between` (new) | 1.5 ms, 90 MB, delay half a real frame + 2 ms | thin things tear in over 2 views |
| N8 | three rounds of optimisation: fewest passes, 16 bit and packing, tiles that rest. Then this page is cut to what is true | P18: each round has a number before and after. P19: M at most 1.6 ms | `just bench suite.engine.render.bench.neural-picture` (new) | none | a round gains under 3 % |

Walks: **N3** pick the network cleaner in the menu, walk through `Lighting`. **N6** set `Detail` in Studio, mask a statue, take a screenshot without it.
**N7** on a 120 Hz screen turn it on, read the delay, spin, open a menu: the text stands still.

## Not doing

- A copy of DLSS 5, or a hook into it from outside. Shapes, faces or colours that are not in the frame.
- More than one frame in between, or one as an answer to a late frame. Frames guessed ahead of N: wrong whenever input turns.
- Training on the player's machine. Networks that decide anything.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| the open network in our plain shaders | 25 ms full, 7.5 ms pruned at 1440 lines `[computed]` | needs matrix hardware | its release runs on all makers' cards |
| blue noise before the filter | 5 to 8 % on raw light, nothing after it `[M]` | the filter eats it | N1 shows that a network keeps it |
| AMD's Ray Regeneration | ["Vulkan is currently not supported"](https://gpuopen.com/manuals/fsr_sdk/), 2026-10-28 | no way in | the SDK says otherwise |
