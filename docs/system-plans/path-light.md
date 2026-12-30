# Path light plan

**Status: proposed.** Branch: new. Checked against `1c3e0e945` on 2026-12-31. Rules E1 to E6 and owners: [light features](light-features.md). V1 to V10:
[video features](video-features.md#rules-that-all-eight-plans-keep). v0.30, rays in hardware v0.31.

## Goal

Traced frames with less noise and truer light for the same time, rays that see what the camera sees, still pictures and film that go on until they are
clean, and rays in hardware where the card has them.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| error of `PathTraced`, at rest and sliding | 0.015, 0.036 `[G]` | `Courtyard`, `MirrorRoom`, 1280x720 | 0.018, 0.044 at rest, 0.017, 0.041 sliding `[C]` [table](../engine/RENDERING_PRESETS.md#choosing-a-frame) |
| small, busy: rays of `PathTraced` | today + 0.3 ms `[G]` | `Courtyard`; `NeonHall`, `MixedForest`; 1280x720, RTX 4090, `release` | 2.4; 9.6, 2.7 ms `[C]` |
| huge: whole frame | not over today `[G]` | 131,072 things | 17.6 to 17.8 ms `[C]` |
| memory added, all views | 16 MB guide, 48 MB pages `[G]` | any size | 148 bytes a traced pixel `[C]`: 231 MB at 2560x1440, scale 0.667 |
| sent to the card | 0 bytes in a still scene `[G]` | any | rows that changed |
| a still of 3840x2160 | each tile of 8x8 under 2 % noise, under 150 s `[G]` | `Courtyard`, 8 bounces | 2 % is the mean of the picture |

The other six views of E1 have no error yet in a traced frame: R1 measures them, all eight at 2560x1440 too.

Real uses: a shop interior sold by its picture, a fight by embers in a wet hall, clean and noisy pairs for [training](data-gen.md). From the videos: tiles, a picture
that clears while the camera rests, guiding, halls lit by one opening.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May the traced profiles change their picture where it gets nearer to the reference? | yes, after R1 to R3 pass, each with an off switch | new parts stay off |
| D2 | Who may write a still to disk? | the player's screenshot key, Studio, the command line. A script gets a picture in memory | scripts need a [permission](device-permissions.md) first |
| D3 | Rays in hardware need one more patch of SDL, for Vulkan. Build it in v0.31? | only if the probe H1 halves the time of rays in a wood or in a hall | no patch. Woods in mirrors stay pictures |
| D4 | Bright patterns behind glass (caustics)? | no: water has its light net, and [light through things](light-through-things.md) left them out | one more slice, for stills only, by paths from the sun |

Assumed, say if wrong: a still leaves out the interface; the shutter is for stills and film alone; the two old fake nodes (K11) go.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | one path follower for both uses | `Follow`, `mono.engine/resources/shaders/path-common.glsl` | reference and real time share materials, lamps, doors, water | takes a direction from the guide (R1) |
| K2 | one door to the trees | `TraceScene`, `mono.engine/resources/shaders/ray-scene.glsl` | nearest and any hit, haze, cutouts, glass sums | second body behind it (H2) |
| K3 | light kept by place | `mono.engine/render/src/raytrace/RayCache.hpp:28` | 262,144 cells of 40 bytes, apart for each of 6 ways to face; 36,864 paths a frame | brightness is kept, **direction is not** |
| K4 | the filter | `mono.engine/render/src/raytrace/RayLighting.cpp:84`, `ray-accumulate.glsl`, `ray-filter.glsl` | SVGF with bounded specks whose light is shared round, trends, mirrors followed by their bend. 4 signals | private to one node; raw light cannot be shown |
| K5 | bindings of a ray program | same file, `:142`, `:172` | 8 of 8 read buffers, 8 of 8 written images, 4 of 4 uniforms are used. **Free: 8 samplers, 7 written buffers** | new data goes there |
| K6 | colour of a part with a shader | `mono.engine/render/src/raytrace/SurfaceMeans.hpp:33` | the real shader drawn from 6 sides, 32x32 each, then **only the mean colour is kept** | keep the pictures (R3) |
| K7 | a shader drawn into a mesh's own UVs | `mono.engine/render/src/SurfaceBakes.cpp` | colour, roughness, normal, metal, glow. Used by layer stacks alone | second maker of pages |
| K8 | the reference | `mono.engine/render/src/raytrace/PathTracer.hpp:52` | up to 1,048,576 samples, stops at a mean noise, restarts on any change. Pinhole, no shutter. Used by `builtin_demos/Lighting/MirrorRoom.pipeline` and tests | lens, tiles, button, command (R5) |
| K9 | clouds | `WeatherShadowFactor`, `weather-shadow-lighting.glsl` | drawn frames and `ray-trace` ask it | `path-compose.comp` and `DirectLobes` do not |
| K10 | native Vulkan door | `mono.vendor/patches/sdl/vulkan-queues.patch`, `mono.build/private/AtomicGpuQueues.h` | the open command buffer, one set of extra extensions | no address of a buffer, no second set. The device is made at Vulkan 1.0 (`mono.engine/render/src/Renderer.cpp:718`) |
| K11 | two old nodes, `raytrace` and `pathtrace` | `mono.engine/graph/src/PipelineCatalogue.cpp:385` | guesses from the screen with sine noise | go away |

### The known limits, one by one

| limit | here |
|---|---|
| a part with a shader or ground material is one colour, keeps its old one, cuts no holes, gives no light | R3, R4 |
| smooth ground is the mean of each of its layers | stays |
| clouds do not shadow `PathTraced` | R4 |
| smoke is not in mirrors and not lit | R7, as haze boxes. What the camera sees reads [live light](live-light.md)'s store |
| plants are haze in mirrors, 4 times too light under a closed wood | R7, H2 |
| patterns of light by glass | D4 |
| 4 pairs of doors, no sun through mouths, 6 waters, no rivers | stay, until a demo needs more |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does reuse of paths between pixels still help **after** the filter? | [ReSTIR GI](https://research.nvidia.com/publication/2021-06_restir-gi-path-resampling-real-time-path-tracing): 9.3 to 166 times less squared error, before a filter `[W]` | a room lit through one opening, CPU, our speck rule and 5 blur passes, equal rays | base of R1 | `[M]` **no**, see below |
| U2 | does a guide by place help after it? | same | same | same | `[M]` **yes**: 6 to 27 % less error; within 2 % either way when the sun moves |
| U3 | does U2 hold in the engine, for its time? | the toy has no mirrors, no trends and free cell reads | build R1, equal time | under 8 % in 4 of 8 views: out | open |
| U4 | what does a tile rule save in stills? | the mean hides bad tiles | variance of 510 tiles, same room | whether R5 is worth it | `[M]` at a mean of 2 % the worst tile has 3.7 %. 2.1 to 2.2 times fewer samples for the same worst tile |
| U5 | how many looks need a page at once? | budget of R3 | count distinct shader looks met by rays in 8 views, in R3 | over 256: smaller pages | open |
| U6 | how much of a ray pass is walking the trees? | all that hardware can save | program H1 | yes or no to D3 | `[M]` a mirror ray a pixel walks for 0.5 of 5 ms: a hall may win little. Real plants over 50 ms: a wood may win much |
| U7 | why does haze let in 4 times the light? | R7 | one closed wood, haze of 1, 2 and 4 layers against the reference | the form of haze in R7 | open |

U1 and U2, error after the filter: 48 frames, 240x136, 2 rays a pixel (reuse: 1 path and 1 check), window 0.4, 0.7 and 2 m wide.

| | still | camera slides | sun moves |
|---|---|---|---|
| more paths | 0.034, 0.019, 0.0081 | 0.042, 0.025, 0.0173 | 0.067, 0.055, 0.033 |
| reuse in time and space | 0.038, 0.022, 0.0084 | 0.047, 0.030, 0.0201 | 0.068, 0.058, 0.036 |
| guide by place | **0.030, 0.016, 0.0059** | **0.035, 0.023, 0.0163** | 0.069, 0.056, 0.033 |

Before the filter reuse is best, by up to 3.7 times. But neighbours then share one path, and such errors
["get detected as signal"](https://research.nvidia.com/labs/rtr/publication/lin2026restirptenhanced/lin2026restirptenhanced.pdf) `[W]`. With a sun
that moves, old history rules all three: work for the filter (R2). A toy with one seed: it picks the order of trials, no more.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [live light](live-light.md) store | this | light where a path ends, by one function | they; until then K3 | in the shader | the path goes on |
| join | this | live light store | 64 directions a cell, addressed by the cell's number | rows of the guide: this. Which cells live: they | cleared with the cell | plain cosine choice |
| join | many lights | this | `PickLamp` (new there): lamp, chance, chance of a lucky hit | they | in the shader | today's `DirectLobes` |
| join | this | many lights | glow of a shader, mean and page, as the material's `Emission` | page: this. Glow patches: they | when a page is made | no light, as today |
| join | live light, many lights | filter, or [neural picture](neural-picture.md) in its place | one `RayClean` (new) signal each | door: this | each frame | classic filter |
| map | [cluster geometry](cluster-geometry.md) | trees | one cut of a mesh, its error in metres | cut: they | on a worker | older tree |
| map | this | [look and light](look-and-light.md) L11 | light planes: direct, bounce, mirror, glow, air | sums: this. `.exr`: they | when a still ends | one picture |
| join | [cameras](camera-and-cinematics.md) | still | `Aperture` (new there), focus, shutter, path and playhead of a film | they | for each film frame | pinhole, no shutter |
| link | page | look | key of shader, textures, values and their revision (`StampOf`) | this | - | the mean colour |

The levers go to [frame budget](frame-budget.md)'s table. Not touched: physics, server, replication, sound.

## Model

**Rule:** a ray asks the same questions as the camera (what is here, what does it look like, what light arrives), and each question has one function, whatever answers.

```text
cells: light (K3) + 64 directions --choose--> Follow --hits--> SurfaceAt: maps | page | mean
                 ^------------- what each ray found ------'         |
real time: raw signals -> RayClean (classic | network) -> compose    `- trees: compute | hardware
still:     sums a tile -> tile error -> more samples only where needed -> planes -> file or memory
```

**Guide.** 8 by 8 directions over the half ball of a cell's way to face, a brightness each in 8 bits of a log scale. 64 bytes by 262,144 cells is 16 MB, in a written buffer (K5). Half
the rays go by it, half by the surface, each divided by both chances together: a wrong guide costs noise, never light. A cell is read at a place shifted by chance, so no
cell edge shows. Mirrors and smooth surfaces do not ask. [An earlier guide](https://cg.ivd.kit.edu/publications/2020/tsr_nee_pg_rtpt/paper.pdf) holds its
directions in 32 to 128 bits a cell `[W]`: the smaller form to try in R9.

**Filter.** `RayClean` takes, for each signal: light without surface colour, length of the ray, normal, roughness, distance, and a kind: `Soft`, `Mirror`, `Shadow`, `Glass` with the rules of K4 (64, 8, 6 and 8 frames kept while a pixel moves), and `Lamp` (new) for many lights, whose history is cut where a lamp's shadow changed.
A signal costs 32 bytes a traced pixel `[C]`, 112.5 MB at 2560x1440, so lamps should ask at half size.
Parts of others to try, one at a time: a short second history that bounds the long one (ReLAX), a radius by the length of the ray (ReBLUR). [NRD](https://github.com/NVIDIA-RTX/NRD) itself is not used: 2.55 ms for
two signals at 2560x1440 on an RTX 4080 `[W]`, where ours takes about 1.1 ms `[M]` (size not noted), and its [licence](https://github.com/NVIDIA-RTX/NRD/blob/master/LICENSE.txt) is no open one.

**Pages.** Two makers, one reader: the six sides of K6, kept, for blocks and parts without UVs of their own; K7 for a mesh whose UVs do not overlap. Smooth ground keeps the mean of each layer. A page
holds colour and cut, roughness with metal and normal, glow: 3 images of 8 bits by 4. 64 looks at 256 pixels are 48 MB, and so are 256 at 128. The largest in the picture or a mirror get one, 4 a frame; the rest keep the mean. A look that depends
on the eye is kept as seen square on. A shader that never rests is drawn again every 30 frames.

| rival | why it loses |
|---|---|
| ReSTIR PT, enhanced form | 13.0 to 15.5 ms at best over four scenes against 35.7 before; 128 bytes a pixel `[W]`; U1 |
| run the shader at the hit | 2 textures a graph and no bindless; each new graph would build the path program again |
| sort hits by material and shade in passes | splitting `Follow` gained 0.4 ms at best `[M]`. |

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| ray queries in compute, [`VK_KHR_ray_query`](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_ray_query.html) | H1 passes | ray pipelines, shader tables | a second frame path beside SDL's |
| a tree's 64 bit address, [made a tree in the shader](https://github.com/KhronosGroup/GLSL/blob/main/extensions/ext/GLSL_EXT_ray_tracing.txt) `[W]` | no new binding in SDL | trees of clusters | one maker's extension, and clusters come first |
| micromaps for leaves: [7.90 to 3.58 ms](https://developer.nvidia.com/blog/path-tracing-optimizations-in-indiana-jones-opacity-micromaps-and-compaction-of-dynamic-blass) in a game, RTX 5080, ray pipelines `[W]` | H2 | - | - |

### What an author touches

| thing | values |
|---|---|
| `Lighting.RaytraceGuide` (new) | on in traced profiles after D1 |
| `Material.RayLook` (new) | `Auto`, `Mean`, `Page`: `Page` goes first when memory is short |
| `StillService` (new), client only, `Render(settings)` | width, height 16 to 16,384; `Error` 0.001 to 0.2; `MostSamples` (new) 1 to 1,048,576; `Bounces` 0 to 32; `Shutter` 0 to 360 degrees; `Layers`; `Clean` |
| node `ray-clean` (new) | the filter as a step of the frame's graph, which an author can replace |

```luau
local job = game:GetService("StillService"):Render({ -- (new)
	Width = 3840, Height = 2160, Error = 0.02, MostSamples = 16384, Layers = { "Bounce", "Mirror" },
})
job.Done:Connect(function(picture) -- a picture in memory, never a path on disk
	print(job.Samples, job.WorstTile, picture.Size)
end)
```

Junk is refused with the range. **Hook:** `render.still` (new) in the family `render`: one record for each doubling of samples and one at the end. No new family, so the mask
stays. **Studio:** a Still button with size, error, lens and a map of tile noise; view modes for raw light, pages and guide. **Command line:** `client --still` (new), `--film` (new). **Escape menu:** nothing
new.

### Levers (E6)

| lever | steps | cost | error |
|---|---|---|---|
| profile | PathTraced, Quality, Performance | 1.17, 0.89, 0.55 ms, 4,001 parts, 1280x720 `[C]` | `Courtyard` 0.018, 0.016, 0.019 `[C]` |
| `bounce-steps` | all, 384, 256 | 1.9, 1.2, 1.0 ms at 1080p `[C]` | R1 |
| guide | on, off | 0.2 ms `[G]` | off: 6 to 37 % more, toy `[M]` |
| blur passes | 5, 3 | R2 | R2 |
| pages | 256, 128, mean | 48, 12, 0 MB for 64 looks | R3 |

### Places (E5)

| place | what happens |
|---|---|
| plants | guide yes, by the ground's cell. In mirrors: their impostor picture (R7), real leaves in stills and by hardware |
| smooth ground | mean of each layer, as now; guide by the cells of its rough copy |
| water | six bodies, as now; its bed has cells |
| fog, clouds | air in the planes of a still; clouds shadow all paths (R4) |
| fur, skinned | the skin in the coat's mean colour; posed trees as now, pages by UV bend along, else the mean |
| glass, mirrors | no guide; coloured shadow; real materials in mirrors are the main gain of R3 |
| doorways, wormholes | a path past a mouth uses the cells on that side |
| other worlds, planets | the other world's picture, as now; cells follow the eye |
| parallel rays | as now; no lens in stills |
| browser, Metal | compute trees; guide and pages take one written buffer and one sampler more |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| guide | device, one a view | rays | 0 | shown |
| pages | device, one array for all views | stamp of the look | 0; the mean comes back, 16 bytes a look | shown |
| sums of a still | device, a tile of 1024x1024 at a time, 16 MB a plane | - | tile error, then the finished tile, after its work is done | shown |
| hardware trees (v0.31) | device | the changed rows of today | 64 bytes for each changed thing | shown |

A still runs in slices of at most 15 ms (K8) and no frame waits for it. Its files are written by a background worker.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `rays.guided`, `rays.pages`, `rays.pages-waiting` (new) | `RayLighting`, `SurfaceMeans` | count | the part is on, so no gate passes with it off |
| `still.samples`, `still.worst-tile` (new) | `PathTracer` | count, share | R5 |
| rms of the shown value in 8 views, at rest, sliding, light moving, and frame to frame | `just bench suite.engine.render.bench.ray-error` (new) | rms | E1 |

Off costs 0 passes and 0 bytes. Times come from `path-trace.rays` and `path-trace.denoise`, which exist.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| nodes `raytrace` and `pathtrace`, their shaders, `RaytraceDemo.pipeline` and `PathtraceDemo.pipeline` | delete; the demo shows the real nodes | `just test`, `RenderFeaturesDemo` | R4 |
| mean-only `SurfaceMeans` | modernise: same drawing, pictures kept | mean of a page equals the old mean within 1 of 255 | R3 |
| filter inside `RayLighting` | replace by `RayClean` | equal to the byte | R2 |
| mean noise as the stop of K8 | replace by the worst tile; `noise-target` keeps its name | R5 | R5 |
| compute trees | keep: E3, browser, Metal | they judge H2 | - |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| R1 | the judge, then the guide on K3 as it is | P1: a table of 8 views, 4 profiles, 3 motions; two runs within 2 %. P2: error 8 % lower or more in 4 views and nowhere over 2 % higher, at **equal time**. P3: a white furnace keeps its energy within 1 % with the guide on, `rays.guided` over 0. P4: off is equal to the byte | `just bench suite.engine.render.bench.ray-error` (new), `just render-check "[ray-guide]"` (new tag; 0 cases run is a fail) | 0.3 ms at 1280x720, 16 MB | U3 fails: guide goes out, one try of reuse with a check for copies, then none |
| R2 | `RayClean` as node and function, raw light shown; short second history; radius by length | P5: moved code equal to the byte. P6: error with moving sun 20 % lower, still ones not over 1 % higher. P7: three signals of made-up noise come out within 0.01 of their mean | same two | +0.15 ms | P6 under 10 %: keep the door, drop the trial |
| R3 | pages by six sides, then by UVs; `RayLook` (new) | P8: a checked shader block and a mesh with a graph, in a mirror, within 0.02 of the same by plain maps; P9: over 64 looks: none grey, `rays.pages-waiting` 0 after 120 frames. P10: a still scene draws 0 pages | `just render-check "[ray-pages]"` (new tag) | 0.3 ms with 4 new looks, 0 at rest, 48 MB | reading costs over 0.2 ms in `NeonHall`: mirror rays alone read them |
| R4 | shader glow as emission; clouds over all paths; old nodes out | P11: a glowing graph on a wall lights the floor within 5 % of a plain glowing part of the same mean. P12: ground under a cloud in `PathTraced` within 0.01 of `RayTracedQuality` | `just render-check "[render][gpu][raytrace]"` | 0.05 ms | many lights' patches land first: P11 goes through them |
| R5 | stills: worst tile, samples where needed, tiles, lens, `StillService`, button, command | P13: worst tile at the asked error, with even sampling needing 1.7 times the samples or more. P14: a still in tiles equals the whole one to the byte. P15: a point at twice the focus distance blurs to the circle of the lens formula within 1 pixel. P16: 7680x4320 under 300 MB on the device. P17: no frame of the game over 15 ms longer | `just test-pr`, suite `render.still` (new) | table above | seams, or a mean off by 0.5 % from early stops: counts fixed after a first even part |
| R6 | film: shutter as whole world states, planes, frames from the recorder | P18: a moving ball smears as the mean of 256 sharp stills within 0.01, with 16 states. P19: planes add up to the picture within 1 %. P20: two runs of 48 frames equal to the byte | `client --film` (new), suite `render.still` | 1080p, 256 samples: 2.3 s a frame, 55 minutes for a minute at 24 frames, computed from 1.0 ms at 640x360 and 3 bounces `[C]` | the recorder is not there: numbered stills from a script's camera |
| R7 | haze that is as dark as the wood; impostor pictures in mirrors; smoke as haze boxes, 1,024 at most | P21: light under a closed wood within 1.5 times of the reference, 4 times today. P22: a wood in a mirror shows trunks and crowns, error half of haze. P23: smoke in a mirror within 0.05 of the camera's | `just render-check "[render][gpu][raytrace]"` | mirror before 7,200 trees: 5.1 ms, as today | atlases do not fit 4 samplers: haze keeps the colour of its species |
| H1 | v0.31: probe without SDL: a Vulkan device of its own, triangles and rays saved from 4 views, our walk against ray queries | P24: a table: `Courtyard`, `NeonHall`, `MixedForest` with real plants, a crowd of 1,000: ms to walk, build, refit, and MB. Hits equal but for ties | `just ray-hardware-probe` (new) | 3 days, no change of the engine | under 2 times in both hall and wood: D3 is no, H2 falls |
| H2 | the patch, the second body of `TraceScene`, then real plants in mirrors with micromaps where offered | P25: "the device finds the hits the CPU finds" passes both ways, distance within 0.0001 of its length. P26: refused extension: all tests pass by compute. P27: E1 error equal within 1 %. P28: mirror before 7,200 trees, with leaves, under 8 ms | `just test-pr`, `just render-check "[ray-hardware]"` (new tag) | walk time half or less; trees 1.5 times today's memory `[G]` | a driver fault that needs a second patch. P28 over 12 ms: R7 stays |
| R9 | v0.30, after R7: three rounds of optimisation, levers filled in, docs, skill, plan pruned | P29: first table holds. P30: guide in 8 bytes a cell tried and noted | `just bench @light`, both ray benches | first table | a round under 3 % |

R6 needs R5, H2 needs H1 and D3; the rest stand alone. Many lights and neural picture wait for R2, look and light L11 for R6.

**Walks.** R5: Studio, `Lighting`, Still, 3840 by 2160, 2 %, f/2, focus on a ball. It clears tile by tile while another viewport goes on; Cancel leaves no file; error 0 is refused. R3: a mirror in `Materials` follows a turned `amount` of `Dissolve` in 30 frames.

**H2, the patch.** A second set of extensions and features beside K10, addresses of buffers, two more uses of them (build input, tree), Vulkan 1.1. Our shader check is for 1.0
(`mono.engine/render/src/resources/ShaderAdmission.cpp:76`), so ray queries need their own. A mask has [8 bits](https://docs.vulkan.org/refpages/latest/refpages/source/VkAccelerationStructureInstanceKHR.html), ours
uses 11 (`ray-scene.glsl:81`): the three of haze stay in a small compute tree, and exactly 8 are left. For leaves and glass the shader reads alpha or colour of each candidate, and it must ask for
[micromaps](https://docs.vulkan.org/features/latest/features/proposals/VK_KHR_opacity_micromap.html) itself. The RTX 4090 here offers all of it (driver 620.73.04) `[M]`; other
makers' cards are untried. Metal and Direct3D 12 later, by the same gates.

## Not doing

Light inside wax and skin along paths, displaced waves in rays, hardware rays in the browser, stills on a server without a card.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| ReSTIR GI before our filter | after it 4 to 16 % worse than a second path at rest, 12 to 21 % sliding `[M]` toy | neighbours share their error | R2 or a network takes light that hangs together, or R1 stops |
| blue noise over neighbours | 5 to 8 % on raw light, 0 after `[M]` | the filter eats it | the network keeps it |

`/goal Build docs/system-plans/path-light.md, R1 to R7 and R9, by its gates`
