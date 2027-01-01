# Path light plan

**Status: proposed.** Branch: new. Checked against `19244aa73` on 2026-12-31, after one cold review. Keeps E1 to E6 and the owners of [light features](light-features.md), V1 to V10 of
[video features](video-features.md#rules-that-all-eight-plans-keep). **R0 to R2 v0.29, the rest v0.30, rays in hardware v0.31.** MB are millions of bytes.

## Goal

Less noise and truer light in traced frames, worlds that stream in without a stutter, stills and film that go on until clean, and rays in hardware.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| error of `PathTraced`, at rest and sliding | 0.015, 0.036 `[G]` | `Courtyard`, `MirrorRoom`, 1280x720 | 0.018, 0.044 at rest, 0.017, 0.041 sliding `[C]` [table](../engine/RENDERING_PRESETS.md#choosing-a-frame) |
| rays of `PathTraced` | today + 0.8 ms busy, + 0.5 at rest `[G]`: R1 0.3, R2 0.15, R3 0.3 while pages are made, R4 0.05 | `Courtyard`; `NeonHall`, `MixedForest`; 1280x720, RTX 4090, `release` | 2.4; 9.6, 2.7 ms `[C]` |
| 1,024 new things a frame | 1 ms in the middle, 8 at worst, drawing thread `[G]` | 100,000 and 262,144 things, `release` | 19 and 177 ms at 131,072, development build, busy machine `[C]` |
| memory added | guide 34.9 MB a world, pages 50.3 `[G]` | any size | filter: 242.7 MB at 2560x1440 |
| a still of 3840x2160 | each tile of 8x8 under 2 % noise, under 150 s `[G]` | `Courtyard`, 8 bounces | 2 % is the mean of the picture |

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May the traced profiles change their picture where it gets nearer to the reference? | yes, after R1 to R3, each with an off switch | new parts stay off |
| D2 | Who may write a still to disk? | the screenshot key, Studio, the command line. A script gets a picture in memory, at most 512 MB | scripts need a [permission](vr-and-devices.md#device-permissions) first |
| D3 | Rays in hardware need one more patch of SDL, for Vulkan. Build it in v0.31? | only if H1 halves the time of rays in a wood or in a hall | no patch. Woods in mirrors stay pictures |
| D4 | Bright patterns behind glass (caustics)? | no: water has its light net, and [light through things](../engine/LIGHT_THROUGH_THINGS.md) left them out | one more slice, for stills only |

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | one path follower | `Follow`, `mono.engine/resources/shaders/path-common.glsl` | shared by reference and real time | takes a direction from the guide (R1) |
| K2 | one door to the trees | `TraceScene`, `mono.engine/resources/shaders/ray-scene.glsl` | nearest and any hit | second body behind it (H2) |
| K3 | light kept by place | `mono.engine/resources/shaders/ray-cache.glsl` | 262,144 cells, one for each of 6 ways to face. Finished light and this frame's sums lie apart | brightness is kept, direction is not |
| K4 | the filter | `mono.engine/render/src/raytrace/RayLighting.cpp:84`, `ray-accumulate.glsl` | SVGF with bounded specks, trends, mirrors followed by their bend | private to one node. One pass always runs (`:604`) and bright rays are cut, so no raw light comes out |
| K6 | colour of a part with a shader | `mono.engine/render/src/raytrace/SurfaceMeans.hpp:33` | the real shader drawn from 6 sides, 32x32 each, then only the mean is kept | keep the pictures (R3) |
| K8 | the reference | `mono.engine/render/src/raytrace/PathTracer.hpp:52` | up to 1,048,576 samples in slices of 15 ms, stops at a mean noise | lens, shutter, tiles, command (R5) |
| K9 | clouds | `WeatherShadowFactor`, `weather-shadow-lighting.glsl:9` | drawn frames and `ray-trace` ask it. Brings a sampler and a block of 112 bytes | paths do not ask, and have no block free (R4) |
| K10 | Vulkan door | `mono.vendor/patches/sdl/vulkan-queues.patch`, `mono.build/private/AtomicGpuQueues.h` | the open command buffer | no address of a buffer; Vulkan 1.0 (`mono.engine/render/src/Renderer.cpp:718`) |
| K11 | two old nodes, `raytrace` and `pathtrace` | `mono.engine/graph/src/PipelineCatalogue.cpp:385` | guesses from the screen with sine noise | go away |
| K12 | things that arrive | `RayScene::Sync`, `mono.engine/render/src/raytrace/RayScene.cpp:242` | read meshes, tree links (256), moves (8,192) and builds are bounded by counts | **not bounded:** every changed row is placed at once by one thread (`:287`); all that waits is tried each frame; all glowing things are gathered when anything moves (`:1499`); a new tree is sent whole, 16.8 MB at 262,144 things |
| K13 | what a scene of rays holds | `mono.engine/render/src/raytrace/GeometryScene.hpp:54` | 4,194,304 triangles, 262,144 things | past it a newcomer is refused |

Limits that stay: 4 pairs of doors, no sun through mouths; 6 waters, no rivers.

More limits that stay, from [light through clear things](../engine/LIGHT_THROUGH_THINGS.md#limits): rays go by a
torus, a cylinder and thick shapes, which only a long march knows. Lamps are not aimed through mouths either: each
would be asked for once a door, and a ball leaves no straight way. A ray that leaves a mouth within glass does not
know that glass. Foam and simulated cells are not in the ray scene.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does reuse of paths between pixels still help **after** the filter? | [9.3 to 166 times](https://research.nvidia.com/publication/2021-06_restir-gi-path-resampling-real-time-path-tracing) less squared error before it `[W]` | a room lit through one opening, CPU, our speck rule and 5 blur passes, equal rays | base of R1 | `[M]` **no** |
| U2 | does a guide by place help after it, in the bytes below? | same | same | same | `[M]` **yes**: 4 to 25 % less error; up to 2 % more when the sun moves |
| U3 | does U2 hold in the engine, for its time? | the toy reads cells for free | build R1, equal time | under 8 % in 4 of 8 views: out | open |
| U4 | what does a tile rule save in stills? | the mean hides bad tiles | variance of 510 tiles, same room | whether R5 is worth it | `[M]` 2.1 to 2.2 times the samples; at a mean of 2 % the worst tile has 3.7 % |
| U5 | how many looks need a page at once? | memory | count them in 8 views, R3 | over 256: smaller pages | open |
| U6 | how much of a ray pass is walking the trees? | all that hardware can save | program H1 | decides D3 | `[M]` a mirror ray a pixel: 0.5 of 5 ms. Real plants: over 50 |
| U8 | which part of K12 costs most in `release`? | order of work in R0 | the `ray scene` spans that exist | what R0 mends first | open |

U1 and U2, error after the filter: 48 frames, 240x136, 2 rays a pixel (reuse: 1 path and 1 check), window 0.4, 0.7 and 2 m wide, middle of 3 seeds.

| | still | camera slides | sun moves |
|---|---|---|---|
| more paths | 0.034, 0.019, 0.0080 | 0.040, 0.025, 0.0172 | 0.068, 0.055, 0.0325 |
| reuse in time and space | 0.038, 0.023, 0.0084 | 0.044, 0.030, 0.0189 | 0.072, 0.058, 0.0356 |
| guide, stored as below | **0.031, 0.016, 0.0060** | **0.035, 0.024, 0.0165** | 0.069, 0.056, 0.0327 |
| same, a cell writes 1 frame in 8 | 0.034, 0.018, 0.0068 | 0.038, 0.025, 0.0164 | 0.069, 0.057, 0.0326 |

Before the filter reuse is best, but neighbours then share one path, an error that filters take
["as signal"](https://research.nvidia.com/labs/rtr/publication/lin2026restirptenhanced/lin2026restirptenhanced.pdf) `[W]`. A toy only picks the order of trials.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [live light](live-light.md) | this | `CachedLight`, light where a path ends; how many cubes the world has | they; until then K3 | in the shader | the path goes on |
| join | this | live light | what a ray meets; `rays.waiting` (new), things not yet met | this | R0 | late things give no light |
| join | [many lights](many-lights.md) | this | `PickLamp`; `GlowPicked`: a hit on a patch they pick **adds nothing** (both new there) | they | in the shader | `DirectLobes`; the ray adds the glow |
| join | this | many lights | glow of a shader, mean and page, as the material's `Emission` | page: this. Patches: they | when a page is made | no light, as today |
| join | live light, many lights | filter, or [neural picture](neural-picture.md) in its place | `RayClean` (new), one signal a kind | door, kinds, sizes: this | each frame | classic filter |
| join | [shadow pages](shadow-pages.md) | this | `SunSeen` (new there), asked for clouds alone | they | R4 | `WeatherShadowFactor` |
| map | [clusters](cluster-geometry.md) | trees | one cut of a mesh, its error in metres | they | on a worker | older tree |
| map | this | [look and light](look-and-light.md) L11 | light planes: direct, bounce, mirror, glow, air | sums: this. `.exr`: they | when a still ends | one picture |
| join | [cameras](camera-and-feel.md) | still | `Aperture` (new there), focus, shutter, playhead of a film | they | for each film frame | pinhole, no shutter |

## Model

**Rule:** a ray asks what the camera asks (what is here, how does it look, what light arrives), and each question has one function.

```text
cells: light + 64 directions --choose--> Follow --hits--> SurfaceAt: maps | page | mean
                 ^------- what each ray found ------'         |
real time: raw signals -> RayClean (classic | network) -> compose   `- trees: compute | hardware
still:     sums a tile -> tile error -> more samples only where needed -> planes -> file or memory
```

**Slots** of a ray program (`RayLighting.cpp:172`), one table for all plans:

| kind | limit | today | to come | left |
|---|---|---|---|---|
| samplers | 16 | 8 | pages 1 (R3), impostor atlases 4 (R7), clouds 1 (R4), sky by roughness 1 (look and light) | 1 |
| read buffers | 8 | 8 | none. Rows of many lights take the place of `lights`; its M6 frees `distribution` | 0 |
| written images | 8 | 8 | none: lamp light is traced in a pass of its own | 0 |
| written buffers | 8 | 1, the cubes | guide 1 (R1), lists of lamps 1, their tiles 1 (many lights M5) | 4 |
| uniform blocks | 4 | 4 | none. The 112 bytes of clouds go into `LightingValues`, by the switch `WEATHER_SHADOW_INLINE_STATE` that exists | 0 |

**Guide.** 8 by 8 directions over the half ball of a cell's way to face. Half the rays go by it, half by the surface, each divided by both chances together, so a wrong guide costs noise and never light.
Mirrors and glass do not ask. A cell is read at a place shifted by chance, so no edge shows.

- *Kept, for each cell:* 64 brightnesses of 8 bits, a logarithm with 12 steps a doubling, and one word that names its sums: 68 bytes.
- *Sums of this frame:* 65,536 places of 64 sums and a count, 32 bits each: 260 bytes. The first ray of a frame to meet a cell takes a place by a compare and swap.
- *Many paths, one sum:* a ray adds its light over its chance in whole parts, rounded by chance, by `atomicAdd`. The greatest is 1,023 parts, or 4,294,967,295 over the rays of the frame if that is less (over 4,198,404 rays): no sum can run over.
- *Settling,* once a frame, for places taken: kept = 0.95 kept + 0.05 (sum over count), stored rounded by chance; the place is cleared. A floor of a fiftieth of the mean keeps each direction alive. A cell given up is cleared.
- *More cells than places:* cells take turns by their number, 1 frame in n, n = cells asking last frame over 65,536, rounded up. The last row of the toy is n = 8.

One table a world, sized with its cubes: 262,144 are 17.8 + 17.0 = 34.9 MB, 524,288 are 35.7 + 17.0 = 52.7 MB. [Another](https://cg.ivd.kit.edu/publications/2020/tsr_nee_pg_rtpt/paper.pdf) takes 32 to 128 bits a cell `[W]`: R9 tries it.

**Filter.** `RayClean` takes light without surface colour and the length of its ray, with normal, roughness and distance:

| kind | from | traced at | history at rest, moving | bytes a traced pixel |
|---|---|---|---|---|
| `Soft` | path tracing; live light | its scale (`PathTraced` 0.667 a side); a quarter or an eighth a side | 32, 64 | 48 |
| `Mirror` | same | same | 32, 8 | 48 |
| `Shadow` | `path-trace` | its scale | 32, 6 | 28 |
| `Glass` | same | same | 32, 8 | 64, only with glass in view |
| `Lamp` (new) | many lights | **half of each side shown**; with neural picture that is the drawn size | 32, 64; cut where the lamp's shadow changed | 48 |
| guides and work, for each size in use | - | - | - | 24 |

`PathTraced` at 2560x1440: 148 bytes by 1,639,680 pixels are 242.7 MB; `Lamp` adds 72 by 921,600, 66.4 MB, only with many lights.
**Raw way out:** `history` 1, `blur` 0 (new, 1 is the least today) and `brightest-ray` 0 (new: no cut) skip the filter and its speck rule. Neural picture learns from it.
To try: a short second history that bounds the long one, a radius by the length of the ray.

**Arrivals.** All limits are counts, never time.

- Rows that are gone leave at once. New and changed ones wait in one queue; 1,024 are placed a frame, half by size over distance, half by age, so none starves. What waits is not tried again until then.
- A new tree over things is built beside the old one as now, but sent 1 MB a frame into the second half of its buffer (16.8 MB more) and shown by one number. The switch reads what changed meanwhile, not all things.
- A glowing thing keeps its rows; only changed ones are written.
- **Past 262,144 things** the largest over distance hold the places. A newcomer needs 1.25 times the weight of the least, 256 change a frame. **Past the triangles** far meshes get coarser, as now, up to 64 times; then the same order decides.
  What is left out is drawn, met by no ray, counted in `rays.left-out` (new) and said once.

**Pages.** Two makers, one reader: the six sides of K6, kept, for blocks and parts without UVs of their own; `mono.engine/render/src/SurfaceBakes.cpp` for a mesh whose UVs do not overlap. A page
holds colour and cut, roughness with metal and normal, glow: 3 layers of 4 bytes in one array. 64 looks at 256 pixels are 50.3 MB, and so are 256 at 128. The largest in sight get one, 4 a frame; the rest keep the mean. A shader that never rests is drawn again every 30 frames.

| rival | why it loses |
|---|---|
| ReSTIR PT, enhanced form | U1; 128 bytes a pixel. Its 13.0 to 15.5 ms against 35.7 are **whole frames**, mean of four scenes, 1080p, RTX 5880 Ada `[W]` |
| ray pipelines | a second frame path beside SDL's. [`VK_KHR_ray_query`](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_ray_query.html) works in our compute programs |

### What an author touches

| thing | values |
|---|---|
| `Lighting.RaytraceGuide` (new) | on in traced profiles after D1 |
| `Material.RayLook` (new) | `Auto`, `Mean`, `Page`: `Page` goes first when memory is short |
| `StillService` (new), client only, `Render(settings)` | width, height 16 to 16,384; `Error` 0.001 to 0.2; `MostSamples` (new) 1 to 1,048,576; `Bounces` 0 to 32; `Shutter` 0 to 360 degrees; `Layers`; `Clean` |
| node `ray-clean` (new) | the filter as a step an author can replace |

```luau
local job = game:GetService("StillService"):Render({ -- (new)
	Width = 3840, Height = 2160, Error = 0.02, MostSamples = 16384, Layers = { "Bounce", "Mirror" },
})
job.Done:Connect(function(picture) print(job.WorstTile, picture.Size) end)
```

A picture and each layer take 8 bytes a pixel, and a script's stills together at most 512 MB: 3840x2160 with 5 layers is 398, 7680x4320 without one 265. More is refused with the sum. Studio and the command line write finished tiles to the file, so
16,384 squared (2.1 GB a plane) is open to them alone. **Hook:** `render.still` (new): one record a doubling of samples, one at the end. **Studio:** a Still button with a map of tile noise;
view modes for raw light, pages and guide. **Command line:** `client --still` (new), `--film` (new).

### Levers (E6)

| lever for [frame budget](frame-budget.md) | steps | cost | error |
|---|---|---|---|
| `rays.steps` | all, 384, 256 | 1.9, 1.2, 1.0 ms at 1080p `[C]` | R9 |
| `rays.blur` (new) | 5, 4, 3 passes | R9 | R9 |

Profile, guide and size of a page are choices, no levers.

### Places (E5)

| place | what happens |
|---|---|
| plants | guide by the ground's cell. In mirrors: impostor pictures (R7), real leaves by hardware |
| smooth ground, water | mean of each layer; guide by the cells of the rough copy and of the bed |
| fog, clouds | air in the planes of a still; clouds shadow all paths (R4) |
| fur, skinned | the coat's mean colour; pages by UV bend along |
| doorways, wormholes, other worlds | a path past a mouth uses the cells on that side |
| browser | **no rays:** they need 9 storage buffers and 8 written images, WebGPU promises 8 and 4. Metal: not tried |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| guide | device, one a world | rays | 0 | shown |
| pages | device, one array for all views | `StampOf` the look | 0; 16 bytes a look come back | shown |
| sums of a still | device, a tile of 1024x1024 at a time, 16.8 MB a plane | - | tile error, then the finished tile | shown |
| things for rays | both | changed rows | at most 1,024 rows, 1 MB of tree | shown |

A background worker writes the files of a still.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `rays.waiting`, `rays.placed`, `rays.left-out` (new) | `RayScene::Sync` | count | R0 |
| `rays.guided`, `rays.pages`, `rays.pages-waiting` (new) | `RayLighting`, `SurfaceMeans` | count | the part is on, so no gate passes with it off |
| `still.samples`, `still.worst-tile` (new) | `PathTracer` | count, share | R5 |
| error in 8 views | `just light-check VIEW` (new), which live light's L1 builds; R1 adds rows for the traced profiles and a moving sun | rms | E1 |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| nodes `raytrace` and `pathtrace`, their shaders and `.pipeline` files | delete; the demo shows the real nodes | `just test`, `RenderFeaturesDemo` | R4 |
| mean-only `SurfaceMeans` | modernise: keep the pictures | mean of a page equals the old within 1 of 255 | R3 |
| filter inside `RayLighting` | replace by `RayClean` | P5 | R2 |
| mean noise as the stop of K8 | replace by the worst tile | P13 | R5 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| R0 | v0.29, stands alone, before a level of live light is a default: arrivals | P31: at 100,000 and 262,144 things, 1,024 new a frame, then 1,024 that jump, then 1 that comes or goes: 1 ms in the middle, 8 at worst. P32: `rays.placed` never over 1,024, `rays.waiting` 0 within 120 frames of the last, then the same hits as a scene settled at once. P33: with 300,000 boxes the nearest is met and `rays.left-out` is 37,856 | P31: read `just bench suite.engine.render.bench.rayarrival`, sizes added, `release`. P32, P33: `just render-check "[ray-arrival]"` (new tag) | first table | worst still over 8 ms after U8's three dearest parts: 512 a frame |
| R1 | v0.29, after live light L1 and L2: the guide | P1: rows for 8 views, 3 traced profiles, 3 motions; two runs within 2 %. P2: error 8 % lower or more in 4 views and nowhere over 2 % higher, **at equal time**: the side without gets more pixels for the guide's ms. P3: a white furnace keeps its energy within 1 %, `rays.guided` over 0. P4: off is equal to the byte. P34: 8,294,400 rays into one cell run no sum over | `just light-check all` (new), `just render-check "[ray-guide]"` (new tag); read `path-trace.rays` in `just bench demo.lighting.courtyard` | 0.3 ms, 34.9 MB | U3 fails: guide goes out, one try of reuse with a check for copies, then none |
| R2 | v0.29: `RayClean` as node and function with kind `Lamp`; the raw way out; short second history; radius by length | P5: moved code equal to the byte. P6: error with moving sun 20 % lower, still ones not over 1 % higher. P7: made-up noise comes out within 0.01 of its mean in each kind. P35: a lamp's shadow that moves off a floor leaves under 2 % after 4 frames, and as `Soft` over. P36: raw, a lone pixel of 1,000 comes out as 1,000 and its neighbours as 0 | same, `just render-check "[ray-clean]"` (new tag) | +0.15 ms without `Lamp` | P6 under 10 %: keep the door, drop the trial |
| R3 | pages by six sides, then by UVs; `RayLook` (new) | P8: a shader block and a mesh with a graph, in a mirror, within 0.02 of plain maps. P9: over 64 looks: none grey, `rays.pages-waiting` 0 after 120 frames. P10: at rest 0 pages are drawn | `just render-check "[ray-pages]"` (new tag) | 0.3 ms with 4 new looks, 50.3 MB | over 0.2 ms to read in `NeonHall`: mirror rays alone read them |
| R4 | shader glow as emission; clouds over all paths; old nodes out | P11: a glowing graph on a wall lights the floor within 5 % of a plain glowing part of the same mean, **once**, with its patch picked or not. P12: ground under a cloud in `PathTraced` within 0.01 of `RayTracedQuality` | `just render-check "[render][gpu][raytrace]"` | 0.05 ms | P12 fails by the packed block: clouds in `path-compose.comp` alone |
| R5 | stills: worst tile, samples where needed, tiles, lens, `StillService`, button, command | P13: worst tile at the asked error, with even sampling needing 1.7 times the samples or more. P14: a still in tiles equals the whole one to the byte. P15: a point at twice the focus distance blurs as the lens formula says, within 1 pixel. P16: 7680x4320 under 300 MB on the device; a script's 16,384 squared is refused. P17: no frame of the game over 15 ms longer | `just test-pr`, suite `render.still` (new) | first table | a mean off by 0.5 % from early stops: counts fixed after an even part |
| R6 | film: shutter as whole world states, planes, recorder | P18: a moving ball smears as the mean of 256 sharp stills within 0.01, with 16 states. P19: planes add up to the picture within 1 %. P20: two runs of 48 frames equal to the byte | `client --film` (new), suite `render.still` | 1080p, 256 samples: 2.3 s a frame, computed from K8 | no recorder yet: numbered stills from a script's camera |
| R7 | haze as dark as the wood, first why it lets in 4 times the light; impostor pictures in mirrors; smoke as haze boxes, 1,024 at most | P21: light under a closed wood within 1.5 times of the reference. P22: a wood in a mirror: error half of haze. P23: smoke in a mirror within 0.05 of the camera's | `just render-check "[render][gpu][raytrace]"` | mirror before 7,200 trees: 5.1 ms, as today | atlases do not fit 4 samplers: haze stays |
| R9 | after R7: three rounds of optimisation, docs, skill, plan pruned; **lever rows, ms and error in one run, go to frame budget** | P29: first table holds. P30: guide in 8 bytes a cell tried and noted. P37: both rows stand in its table | `just bench @light`, `just light-check all` (new) | first table | a round under 3 % |
| H1 | v0.31: probe without SDL: a device of its own, triangles and rays saved from 4 views, our walk against ray queries | P24: a table for `Courtyard`, `NeonHall`, `MixedForest` with real plants, a crowd: ms to walk, build, refit, and MB. Hits equal but for ties | `just ray-hardware-probe` (new) | 3 days, no change of the engine | under 2 times in hall and in wood |
| H2 | the patch, `TraceScene` on it, real plants in mirrors | P25: hits equal the CPU's, distance within 0.0001 of its length. P26: refused extension: all tests pass by compute. P27: error equal within 1 %. P28: mirror before 7,200 trees, with leaves, under 8 ms | `just test-pr`, `just render-check "[ray-hardware]"` (new tag) | walk time half or less; trees 1.5 times today's memory `[G]` | a driver fault that needs a second patch. P28 over 12 ms |

Zero cases run is a fail. R6 needs R5, H2 needs H1 and D3. Many lights M5 and neural picture wait for R2, look and light L11 for R6.

**Walk.** Studio, `Lighting`, Still, 3840 by 2160, f/2, focus on a ball. It clears by tiles while another view goes on; Cancel leaves no file.

**H2, the patch.** Addresses of buffers, two more uses of them, Vulkan 1.1. A tree is [made from its address in the shader](https://github.com/KhronosGroup/GLSL/blob/main/extensions/ext/GLSL_EXT_ray_tracing.txt) `[W]`, so no slot is needed. Our shader check is for 1.0
(`mono.engine/render/src/resources/ShaderAdmission.cpp:76`). A mask has [8 bits](https://docs.vulkan.org/refpages/latest/refpages/source/VkAccelerationStructureInstanceKHR.html), ours 11. Leaves by [micromaps](https://docs.vulkan.org/features/latest/features/proposals/VK_KHR_opacity_micromap.html) where offered. Only the RTX 4090 here is known to offer all of it `[M]`.

## Not doing

Light inside wax and skin, displaced waves in rays, stills on a server.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| reuse (U1) before our filter | 5 to 20 % worse than a second path at rest, 10 to 21 % sliding `[M]` toy | neighbours share their error | R1 stops |
| fewer waves for a ray | 16 or 12 waves: the same time `[M]` | the cost is that rays part, not the sum | a body with more than 16 waves |
| the higher index rules where clear things overlap | none, by thought | ice, 1.31, would vanish in water, 1.33 | never |

`/goal Build docs/system-plans/path-light.md, R0 to R7 and R9, by its gates`
