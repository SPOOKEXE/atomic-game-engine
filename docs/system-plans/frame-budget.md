# Frame budget plan

**Status: proposed, v0.30.** Branch: new. Checked against 26c60b6b8 on 2026-12-31. E1 to E6 are rules of [light and features](light-features.md), V7 of [video features](video-features.md).

## Goal

A frame that is about to be late gets cheaper where nobody looks, and gets its quality back when there is time.
Two eyes cost little more than one on the processor. On the card each still pays for its pixels, less what both share and the lens hides.

| budget | limit | scene, size, build | today |
|---|---|---|---|
| frames over 90 % of their time, automatic on | 1 in 100, 60 frames after a cut left out `[G]` | `Planet` rain forest, 2560x1440 held to 120 a second, `release` | nothing holds a time: 12.18 ms for 8.33 `[M]` |
| changes of size | 10 in 1,000 frames, 5 of them turns `[G]` | same | 0, the size is fixed |
| error at the lowest size (E1) | 0.02 from the same frame at its own full size, 16 samples a pixel `[G]` | `MirrorRoom`, `Courtyard`, `MixedForest` | 0.015 at half with `temporal`, one scene at 256x160 `[C]` docs. Not `reference-trace`: light that raster lacks hides the change |
| the controller; off, the bytes of before (E4) | 0.05 ms processor, 64 KB, 32 bytes sent a frame `[G]` | all three sizes below | none |
| both eyes, against one eye today | card 1.6, processor 1.2 times `[G]` | rain forest, 2,064 x 2,208 an eye, emulated | about 2 and 2. 1.6: shadow and weather once, 17 % of the pixels hidden by the lens |

Card time, and what holds each frame time (in brackets the usable 90 %, as [Valve leaves 10 % idle](https://alex.vlachos.com/graphics/Alex_Vlachos_Advanced_VR_Rendering_Performance_GDC2016.pdf) `[W]`):

| scene | today | 60 (15.0 ms) | 120 (7.5) | 240 (3.75) | two eyes at 90 (10.0) |
|---|---|---|---|---|---|
| small: 4,001 parts, raster, 1280x720 | 0.26 ms `[C]` docs | held | held | held | held |
| busy: `Planet` rain forest, 2560x1440 | 12.18 ms `[M]` | held | open (U5): 0.73 a side gives 6.5 to 7.9, 0.66 gives 5.3 to 7.0 | open: 0.5 gives 3.0 to 5.3 | not held by size: 7.5 to 13.2 at 0.5 of 30.1. S7 and S9 must give the rest |
| huge: 131,072 things, 1280x720 | 13.8 ms `[C]` docs | held at this size | no: most of it is not pixels | no | no, card scene must land first |

Busy row: the first number is 3.30 ms a million pixels, plants losing detail with size as today; the second holds detail, a quarter of the cost fixed `[G]`. Two eyes are 2 x 2,064 x 2,208 = 9,114,624 pixels, 2.47 times 2560x1440.

Real uses: 165 Hz at 1080p; a headset at 90; a laptop at 60. In [the headset film](light-features.md#the-videos) both eyes in one draw gave 4 to 6 frames a second, one mesh for 119,701 draws 6 to 120 `[W]`: draws come first.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | who turns it on? | off by default. The player's Quality row gets "Automatic"; a headset always has it on | on by default: smoother, and two players no longer see the same picture |
| D2 | how small may the drawn picture get? | half of what the frame asked for each side, never under a third of the window | 0.58: finer leaves, and two eyes at 90 lose their busy scenes |
| D3 | may a game limit the size? | a game sets a floor for its own look, the player's choice wins over it | small print and thin wires in a game have no protection |
| D4 | keep learned costs in a file? | yes, on the machine only, never sent, deleted with the content cache | each start needs seconds to settle |

Assumed, say if wrong: native size stays the default without Automatic; Automatic draws with `temporal` unless another upscaler was picked.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | device time | `mono.engine/render/src/diagnostics/VulkanTimestamps.hpp` | marks by pass, 4 frames deep, read without a wait, Vulkan only | an ordinary client measures **nothing**: `ProfilingTier::Off` unless F9 or `--frame-timings` is on (`mono.client/src/Client.cpp:4895`). Nor with split queues (`ViewRecording.cpp:2114`) |
| K2 | `RenderPassTimes`, `GpuFrameGraph` | `PipelineReaders.hpp:84` | reports for tools | nothing: [a record never decides](../engine/ENGINE_HOOKS.md), the budget needs its own feed |
| K3 | target time | `mono.client/include/client/Options.hpp` | `--max-fps`, `--vsync`; default uncapped | nothing reads the rate of the display |
| K4 | drawn size | `UpscalePlan::Scale`, read at `ViewRecording.cpp:569` | sizes from a fixed list | part of the installed pipeline. A new pipeline (`ViewRecording.cpp:360`) or size (`TemporalIdentity`) drops all history: **each change starts the picture anew**. Targets may be larger than the picture (`ViewRecording.cpp:574`), history may not |
| K6 | detail | `FocalPixels`, `ViewRecording.cpp:572` | ground, plants, coats, impostors ask by the **drawn** height | with a moving size all of these would pop |
| K7 | sizes a player may pick | `FittedRenderScale`, `mono.engine/scene/src/environment/UpscaleOptions.cpp:167` | a list for each upscaler, nearest wins | stays for choices. `neural` draws only exactly half (`Neural.cpp:58`) |
| K9 | two eyes | `mono.studio/src/Editor.cpp:4277` | two `View`s in one submission; world, wetness and weather run once | the sun's maps are drawn again unless both eyes round to one texel (`ViewRecordingFinish.cpp:519`): about 77 times in 100 (computed, eyes 0.225 studs apart, texel 0.32) |
| K10 | SDL | `mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:7455` | one layer a framebuffer, no view mask, no shading rate | two layers need a patch, however they are drawn |

Card ms `[M]`, rain forest at 2560 and 1600 wide (0.39 of the pixels), lower quarter of 554 frames or more: all 12.18 to 4.66, foliage 5.81 to 1.96, shadow 1.18 to 0.92,
terrain 1.15 to 0.52, water surface 0.59 to 0.33, sky 0.59 to 0.24, deferred light 0.15 to 0.07.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does history survive a moving size? | else no size may move | probe is S1 | change of a still pixel over 1.5 times that of a fixed size: size moves at cuts only | AMD's [FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2) and [DLSS](https://github.com/NVIDIA/DLSS) in a range do `[W]`. Ours: open |
| U3 | how much of each raster pass is shading? | a shading rate saves nothing else | S6: passes timed with an empty fragment shader | under 10 % of a frame to win: no patch | plants at waterfalls kept 0.75 of 1.1 ms `[M]` |
| U4 | what do low clocks of the card do to the times? | a card that saves power looks late: why [upscaling](../engine/RENDERING_PRESETS.md#choosing-an-upscaler) left this out | S2: `demo.island.hold-60` (new), clock read beside the times | it reaches 0.95 B by itself: rule 1 also asks for a frame shown late | open |
| U5 | what is lost if detail keeps the held size (K6)? | plants fall faster than pixels | S1: rain forest with both | over 0.5 of the time at 0.39 of the pixels: `plants.far` moves with size, blended | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | device marks | ledger | ms, with their steps | render | 1 to 3 frames late | no clock: the player's fixed choice |
| join | client, or headset by [VR system](vr-and-devices.md) | controller | target ms | client | display, cap or runtime | no target: nothing moves |
| join | [plans of light](light-features.md), each in its last slice | lever table | rows | each its rows, this plan the table | world or pipeline starts | a lever that left is dropped |
| join | [shadow pages](shadow-pages.md) | two eyes | one map set round the middle of the pair, which we pass | they make it | before the pass | a set for each eye, as today |
| join | [card scene](card-scene.md) | two eyes | one sight that holds both, at first priority: out only if outside both | they own the number of sights | before the list | the processor lists it |
| join | [escape menu](escape-menu.md) | controller | Automatic, or a step | escape menu | at once | a fixed choice pins that lever |
| join | controller | [upscaling](../engine/RENDERING_PRESETS.md#choosing-an-upscaler) | drawn size; from there the range it can follow, `MovingRange` (new) | size here, motion and history there | each frame | a range of one size: it stays fixed |
| map | learned costs | file of the user | ratio by step; card, driver, build, frame | client | at exit | another card or build: ignored |

Not touched: all that decides, sound, input.

## Model

**Rule:** a lever moves only what is shown, one lever at a time, to the step that saves the most time for the least added error, judged on counts of timed frames.

**A lever row**, `FrameLever` (new). This is the format every plan hands in, one line a lever, dearest step first:

| lever | helps | steps | ms at each step | error at each step | scene, size, profile | changes |
|---|---|---|---|---|---|---|
| `owner.thing` | card, processor or both | the first is what the author asked for, at most 8 | of the whole frame | distance (E1) to the first step, which is 0 | **one** run gives ms and error; one line for each E1 scene it changes | `Now` with history kept, `Blend` over 12 frames, or `Cut` at a camera cut |

A lever installs no pipeline (K4): it is a value of the view, never of the document. It turns nothing on or off. **A memory limit is no lever.** While playing, ms are learned; the error is the greatest of its lines and is not judged.

| first levers | steps | known today | changes |
|---|---|---|---|
| `render.size` | 1, 0.9, 0.81, 0.73, 0.66, 0.58, 0.5 of what the frame asked for | area 1 to 0.25; at 0.5, still and moving: `temporal` 0.015, 0.015, `fsr2` 0.010, 0.018 `[C]` docs | Now |
| `rays.steps`: a node setting today, becomes a value of the view | no limit, 384, 256 | 1.9, 1.2, 1.0 ms at 1080p, `Island` | Now |
| `bounced.size`, `occlusion.size` | full, half | 3.3, 1.1 ms at 1080p; occlusion 0.18 ms in the forest | Cut |
| `pictures.budget`: mirrors, cameras, doorways, helps both | 1, 0.5, 0.25 of the pixels a frame | later pictures | Now |
| `plants.far`, `casters.far`, `impostors.near`, from slice E4 of the escape menu | High, Medium, Low | its P10: Low 30 % less | Blend |
| `impostors.baked`, processor too | 4, 2, 1 rows a frame | later pictures | Now |
| `shade.rate` | full, half, quarter | S6 | Now |

These numbers come from different scenes and trade nothing: S4 fills the format. The ray **profile is no lever**: two profiles are two pipelines, and they draw at 0.75 and 0.5 a side, the work of `render.size`.

**The controller**, `FrameBudget` (new). Each time is divided by the share of the step it was drawn with, so it stays useful after a change. B is the usable time, 90 % of the frame, and late means over B.

1. Down, after three late frames in a row or with the middle of the last 5 over 0.95 B: at once to the first step foreseen under 0.88 B, at least 8 frames after the last change.
2. Up one step, when the upper quarter of the last 16 is foreseen under 0.85 B, 60 frames after the last change. Back down within 240 frames doubles that wait, up to 960.
3. `render.size` answers first. After 240 frames under 0.73 it is traded, a step at a time, for other levers that save the same time here for less error.
4. Processor late: 5 of 8 frames are late with the device under 0.7 B. Size stays, levers that help the processor move. The rest is draw calls: card scene.
5. Costs are kept as ratios, as the card's clock moves (U4). A cut, a new world or a teleport empties the 16 frames and starts from the step the ledger foresees.
6. A game's levers are a class of their own: they carry no error, as a false 0 would always win, and move after every engine lever for the same side is at its end.
7. Each **shown view** has steps of its own, with the pictures nested in it, so a doorway has no seam. Its passes, from the sampled marks, count against a share of B by its pixels. When nested pictures take over a third of it, `pictures.budget`
moves before its size: one dear mirror coarsens itself. A pinned pane of Studio only takes its time off B.

Rules driven by recorded frame times on the processor, results 3 frames late, a quarter of the cost fixed, budget 0.8 of the middle frame. Late frames, then changes in 1,000 `[M]`:

| | ice palace | quiet traced scene | `Oasis`, card shared | `FloatingIslands`, card shared | film with cuts |
|---|---|---|---|---|---|
| Valve's rules | 1.2 %, 60.5 | 26.0 %, 6.0 | 7.1 %, 122.3 | 12.5 %, 90.0 | 15.5 %, 67.9 |
| these | 1.5 %, 6.0 | 26.1 %, 5.4 | 4.7 %, 5.8 | 7.7 %, 8.5 | 11.7 %, 5.5 |

A wrong guess of the fixed share costs 1 point at most. Another program's work and hard cuts are not foreseen. These rules lose to rare blocks of 2.4 ms on a steady 9.5: 2.7 % late to 0.2.

**Never moved:** anything that decides, exposure, field of view, the interface, seeds.

**Moving size, history kept.** Images are made once at the size the frame asked for and drawn in the corner. The scale leaves the pipeline and becomes `View::DrawnScale` (new). `fsr2` and `temporal` also get the last frame's size. As in AMD's, the jitter count steps by one a frame. Texture bias follows, all detail (K6) asks by the greatest size and has its own lever.
The steps are on no upscaler's list (K7), and D3 of upscaling stays: the list fits what a person picks, the controller moves below that inside `MovingRange`, past `FittedRenderScale`. It ends at the list's least size, for `dlss` where NVIDIA says.
`neural` has half alone: `render.size` has one step there and the other levers move. The upscaler is never swapped. `RayTracedPerformance` draws at half and so keeps 61 MB at 2560x1440, 152 MB for two eyes (66.5 bytes a pixel drawn).

**Rate of shading.** Deferred light is 0.15 of 12.18 ms: nothing to win there. First (S6), with no patch: compute passes (traced and bounced light, occlusion, clouds, fog) at half or quarter, by a mask from contrast of the last picture, motion and distance from the gaze. [Modern Warfare](https://advances.realtimerendering.com/s2020/index.html) shipped the idea `[W]`, numbers not read.
If U3 says 10 %, a patch for [fragment shading rate](https://docs.vulkan.org/features/latest/features/proposals/VK_KHR_fragment_shading_rate.html) from an image, for plants, ground, water and sky. Guess: 1.6 of 12.18 ms.

**Two eyes.** The first headset (v0.29) draws each eye on its own until S7. Then both share shadow maps, one sight and choice of detail (Joins), and what is kept by world: bounced light, clouds' shapes. Reflections rougher than 0.4 `[G]` are traced for one eye and looked up in the other,
which traces only where it alone sees. Each eye keeps its own colour, depth, sharp rays, highlights, and history of upscaler and clean-up.

To draw both:

1. Twice in a row: works today and stays as fallback (E3).
2. **One picture of double width**, twice the instances, the shader picks the eye and clips at the middle. No patch, half the draw calls; but vertices twice, indirect counts doubled, up to 42 vertex shaders to teach.
3. [Multiview](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_multiview.html), a layer an eye. Half the calls, perhaps shared vertex work; but a patch (view mask, two layers), and every pass that reads the picture reads layers.

A mask of the lens' hidden corners goes into depth first: Valve saved [17 % of the pixels](https://alex.vlachos.com/graphics/Alex_Vlachos_Advanced_VR_Rendering_GDC2015.pdf) `[W]`. Then a fixed rate, coarse outside, over
the S6 mask; gaze moves its middle where the player allowed it. Quad views come later.
A Quest 3 has [2,064 x 2,208 pixels an eye and fills 1,680 x 1,760 by default](https://developers.meta.com/vr/documentation/native/android/os-render-scale/) `[W]`. One frame in flight stays.

### Every place (E5)

| place | what moves, what holds | place | what moves, what holds |
|---|---|---|---|
| plants | size; far distance blends. Vertices do not follow size | skinned | size; motion uses the last size |
| smooth ground, planets | size; rings of detail held | glass | size, rays; rate stays full |
| water | size, rate of mirror rays; waves held | mirrors | more frames between pictures |
| fog, clouds | rate by mask; own history keeps its size | doorways, wormholes | the steps of the view they are seen in, no seam |
| fur, shells | size; number of shells held | other worlds | steps of the view that shows them |
| parallel rays | size; detail by held studs a pixel | browser, Metal | no device clock: the player's fixed choice |

### What people touch

Game, on the client only, a server refuses it: `MinimumDrawnScale` (new) and `AddFrameLever` (new).

```lua
game:GetService("Lighting").MinimumDrawnScale = 0.66 -- 0.33 to 1, default 0.5. Junk is an error
local RunService = game:GetService("RunService")
-- At most 16 a world, called once in 60 frames at most.
local lever = RunService:AddFrameLever({
	Name = "Confetti", Helps = "Processor", Steps = { 1, 0.5, 0.25 },
	Apply = function(share) emitter.Rate = 200 * share end,
}) -- lever:Disconnect() ends it
```

A write to anything replicated from `Apply` is refused. A game learns its own step, never the target, the ms or the player's choice.
Engine: `RegisterFrameLever` (new); the choosing step can be replaced in C++ (V7). Record `render.frame-budget` (new), family `render`: target, ms, steps, reason of the last change.
Player, in the escape menu: Quality gets **Automatic**; beside it a frame rate to hold (display, or 60 to 240) and one line, "drawn at 73 %". A row set by hand is pinned.
Studio: a page in F9 with target, times, and a slider for each lever. View mode `ShadingRate` (new) paints the mask.

**Pins.** Setting `render.frame-levers` (new): `off` (default), `auto`, or `name=step`. `render.hold-rate` (new) is the target and caps the client at it. Headless runs are `off` unless the setting is given, as bench entries do in `flags`.
Captures, reference pictures and Studio's edit view always stand at the first step.

## Placement

All only shown. Processor: 64 lever rows, 16 frames of times a shown view, 16 bytes back a frame. View's block: drawn size now and before. Card: the mask, a byte for 8x8 pixels, 58 KB at 2560x1440.
The render thread reads marks and chooses steps before views are planned, `Apply` runs in the next script step. Neither waits.

## Instruments

Counters (new), at the controller: `render.budget.late`, `.changes`, `.turns`, `.device`, `.processor` in ms. At the shadow node: `render.eyes.sun-maps`, maps a frame.

Bench entries (new), each with `render.frame-levers=auto` and a rate in its `flags`: `demo.planet-forest.hold-120`, `demo.island.hold-60`, `demo.lighting.courtyard.hold`, `demo.eyes-island.hold-90`, `demo.eyes-forest.hold-90`. Each reports late frames, changes, turns and ms, and
fails when the ledger (S2) or the controller (from S3) did not run. `suite.engine.render.bench.frame-budget` (new) times the controller. A bench judges no time: the slice names the number to read.

## Goes away

| old part | verdict | proof | in slice |
|---|---|---|---|
| scale as part of an installed document | replace by the view's field; the document says the greatest size | a change of size installs 0 pipelines | S1 |
| `ImpostorPace`, on wall time | replace by the ledger and lever `impostors.baked` | the header is gone | S4 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | size moved by a test, `temporal` and `fsr2` | P1: 240 frames, size changed every 8th: a still pixel changes at most 1.5 times as much as at a fixed 0.73, and the test **fails** when the last size is not passed. P2: 0 history resets, images made, pipelines installed. P3: a fixed size gives the bytes of before. U5 fills the busy row | `just render-check "[moving-size]"` (new tag), `just bench demo.planet-forest suite.engine.render.bench.view-floor` (first new, two fixed sizes) | 0.02 ms | P1 fails for both after 3 tries: size moves at cuts only |
| S2 | device total with profiler off and with split queues; ledger; target; bench entries; report only | P4: total within 5 % of the sum of passes on one queue. P5: added cost read from the view floor. U4 | `just render-check "[frame-ledger]"` (new tag), `just bench demo.island.hold-60 suite.engine.render.bench.view-floor` | 0.05 ms | split queues cannot be timed: automatic turns them off |
| S3 | controller for `render.size`; pins; recorded times as test data | P6: the table of the Model from the C++ code, within 1 point. P7: rain forest at 120 meets the first two budgets, with changes over 0. P8: a load that doubles is answered within 12 frames. P9: a processor that sleeps 12 ms moves size 0 times. P10: with the live view at 0.58, read from its counter, a capture has the bytes of one with levers off | `just render-check "[frame-budget]"` (new tag), `just bench demo.planet-forest.hold-120 suite.engine.render.bench.frame-budget` | 0.05 ms | late frames over 3 in 100 after 3 tries |
| S4 | the first levers but `shade.rate`; rules 3 and 7; file of costs | P11: a line in the format for each lever and E1 scene in [presets](../engine/RENDERING_PRESETS.md). P12: `Courtyard`, `RayTracedQuality`, at a rate that needs `render.size` 0.58 (from S2): two levers moved, less error than by size alone. P13: a second start is within one step of its end in 30 frames. P13b: a mirror at three times its cost moves no size in a second pane | `just render-check "[frame-levers]"` (new tag), `just bench demo.lighting.courtyard.hold suite.engine.render.bench.frame-budget` | 0.05 ms for 64 rows | P12 fails: only size moves, the others stay choices |
| S5 | Automatic in the menu, `MinimumDrawnScale`, `AddFrameLever`, record, Studio page | P14: a script lever gets its 3 steps, after the engine's; a write to a replicated value is refused. P15: a row set by hand moves 0 times in 2,000 frames in which another moved | `just test` (new suite in its report), `just hooks-check`, `just bindings-check` | - | a script lever can change what decides: no script levers |
| S6 | mask and half rate for traced light, bounced light, occlusion, clouds; U3 | P16: `Courtyard` traced light at least 25 % cheaper, 0.005 from its full rate at most. P17: refused, the bytes of before | `just render-check "[shade-rate]"` (new tag), `just bench suite.engine.render.bench.raylighting` for ms and the mask | mask 0.05 ms | under 10 % saved: only for headsets |
| S7 | a pair of eyes: middle for shadow pages, one sight, one choice of detail | P18: over 1,000 frames of a walking head the sun maps are drawn at least once, and never twice in a frame. P19: each eye is within 0.002 RMS of one drawn alone | `just render-check "[eye-pair]"` (new tag) | none added | P19 fails: maps stay shared, sights stay by eye |
| S8 | plants drawn all three ways, then the winner for depth, plants, ground and parts | P20: for these four the second eye adds at most 0.2 of recording time, and card time is at most 0.9 of twice in a row. P21: with it refused, S7's pictures | `just render-check "[eye-pair]"`, `just bench suite.engine.render.bench.eye-pair` (new) | patch under 400 lines | multiview under 15 % better: no patch |
| S9 | corners hidden, fixed rate, gaze from the emulator's mouse; rough reflections shared | P22: `Island` at 90 is late 1 in 100, and the rain forest's two eyes take 1.6 of one. P23: inside 20 degrees round the gaze the masked passes give the bytes of full rate | `just bench demo.eyes-island.hold-90 demo.eyes-forest.hold-90`, `just render-check "[shade-rate]"` | 10.0 ms card time | edges of the rate show: only the hidden corners stay |
| S10 | three rounds of optimisation; levers of landed plans; docs | P24: every budget of the goal, or the number and why | the five `hold` entries, `just bench @big --against` the start, `just check-pr` | - | a round wins under 2 % |

The walk after S5: `Planet`, Escape, Quality to Automatic, hold 120, from the beach into the rain forest, turn round fast ten times. No jump, no tree pops, the size falls and comes back.
After S7 the same in Studio with `vr-standalone`. S6 to S9 do not wait for S4 and S5; S7 waits for shadow pages and the first headset of v0.29.

## Not doing

Made up frames, levers on a server, eye tracking hardware.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| Valve's three rules as they are | 60 to 122 changes in 1,000 frames on 4 of 5 recorded scenes `[M]` | a desktop card is shared | a headset gives clean times: S9 tries both |
