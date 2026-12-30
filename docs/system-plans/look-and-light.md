# Look and light plan

**Status: proposed.** Branch: new. Checked against `ab0c3e5ad` on 2026-12-31. Nothing here is built. Keeps rules V1 to
V10 of [the video page](video-features.md).

Tags: `[C]` read in our code, `[M]` measured here, `[U]` asked for, `[W]` from the web, `[G]` a guess with a probe. Every
limit in ms or MB is a **target** until slice L1 measures it, unless it says `[M]`. Paths are written by their unique end.

## Goal

An author names a look ("Cave", "Dusk", "Film"), and a world, a place, an hour or a camera puts it on. Walking from one
place to the next changes it without a step. A panorama photo becomes sky, fill light and sun in one import `[U]`.

| rows | few | many | most | past it |
|---|---|---|---|---|
| zones, 16 views, CPU a frame | 1,000: 0.03 ms, 0.1 MB | 100,000: 0.05 ms, 9 MB | 1,000,000: 0.08 ms, 90 MB | refused, counted, said once in the log |
| lamps with a temperature, CPU a frame while still | 1,000: 0 ms | 100,000: 0 ms, 0.8 MB | 1,000,000 makes no sense: a view shades 16 (K9) | the 16 strongest, as today |
| shown views, each with a look that changes, GPU a frame | 1: 0.08 ms, 0.3 MB | 16: 1.3 ms, 4.2 MB | 64 (K8): 5 ms, 17 MB | the view keeps its last table, counted |

| more budgets | limit | today |
|---|---|---|
| still view, fixed exposure | 0 tables made, 0 bytes sent, 0 passes more | no grade |
| world without a look | equal to the byte, 0 ms | - |
| panorama of 4096 by 2048 | import under 5 s, 13 MB on the card | none can be read |

Real uses: the Space Demo (`DerelictShow/Looks.luau`, 9 looks of 25 fields) and Rally (`RallyWeather/Look.luau`) built this
by hand. 97 demo scripts write ambient, sun or hour, 29 bring passes of their own (counted by search) `[M]`.

### What the videos name, and what the engine has

Good today, nothing to plan `[C]`: ambient occlusion `scene/Services.hpp:150`; bounced light
`scene/environment/BouncedLight.hpp:36`; PBR, normal maps, noise and wear `scene/materials/SurfaceAppearance.hpp:36`,
[material graphs](../engine/MATERIAL_GRAPHS.md); [light through skin and leaves](../engine/LIGHT_SCATTERING.md); decals
`effects/ProjectedDecals.hpp:82`; instancing `scene/meshes/InstanceGroup.hpp:100`; [vertex wind](../engine/FOLIAGE.md); waves, foam
and caustics `scene/environment/WaterBody.hpp:72`; planar reflections `SurfaceCamera`, `scene/Components.hpp:1127`; particles
`scene/environment/GpuParticleField.hpp:70`; fog in the air, `FogVolume`; glow, depth blur
and god rays `scene/environment/LightingEffects.hpp:15`.

| word | today `[C]` | how good |
|---|---|---|
| panorama as sky and light | six 8 bit faces, `scene/environment/Atmosphere.hpp:131`. No reader for `.hdr` or `.exr` | none: L5, L6 |
| fill light by direction | one colour from below, one from above, `shaders/ambient-lighting.glsl` | part: L6 |
| shadows as soft as the weather | traced: `RaytraceSunSize`. Raster: one fixed width | part: checker warns |
| sky on dull metal | sharp, and only with `ScreenSpaceReflections` on | none by roughness: L6 |
| tone mapping | one fixed ACES curve, `shaders/tonemap.frag:15` | part: L2 |
| colour grading | node `exposure-grade` (it stays) in a hand-written frame, or an own shader | part: L2 |
| automatic exposure | a node kind with nothing behind it (K2) | none: L4 |
| rim light | by hand in each material graph | none for a crowd: L9 |
| haze, blue then white | `FogEffect` has one colour, `scene/environment/LightingEffects.hpp:139`. Round a planet the air is real | none on flat worlds: L8 |
| lamps by kelvin and lumen | `Light` has colour and `Brightness`, `scene/Components.hpp:1404` | none: L7 |
| lens in millimetres, upright walls | `FieldOfView` only, no shift | none: L10 |
| thirds, real sizes | no guide, no check | none: L10, L12 |
| picture layers | 23 planes, `render/capture/DataCapture.hpp:97` | no reflection, bounce, air, or file for an editor: L11 |

Taken `[W]`: fade distance and priority from
[Unreal volumes](https://dev.epicgames.com/documentation/en-us/unreal-engine/post-process-effects-in-unreal-engine) (proof L3);
[nine colours for light from all sides](https://cseweb.ucsd.edu/~ravir/papers/envmap/), 1 % off on average (L6); noon sun of
105,000 lux, lumens over 4 pi, metering by histogram and a sky blurred by roughness from
[Filament](https://google.github.io/filament/Filament.md.html) (L4, L6, L7).

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | A real 800 lumen bulb is about 1,600 times weaker at 1 m than noon sun. Do lamps follow that? | both: `Brightness` stays free, `Lumens` is honest and needs automatic exposure | only kelvin: real rooms stay guesswork |
| D2 | Does the eye adapt by itself in worlds that exist? | no. Only where a look asks. The template for new places asks | every demo changes and must be judged again |
| D3 | A player turns post processing off. What goes? | glow, blur, vignette and grain. Exposure and grade stay, as tone mapping does today | a night turns bright, an advantage in a game |
| D4 | Does a sun in a photo take over from the clock? | yes while the look says so: the shadow must fit the sky one sees. The day cycle then stands still | shadows that point elsewhere than the sky |

Assumed, say if wrong: a server never works out a look. One panorama a world at a time; two never mix.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | world light | `LightingOf`, `scene/src/environment/Sunlight.cpp:88` | one `WorldLighting` a world | stays the lowest layer |
| K2 | last step | `render/src/nodes/ShadingNodes.cpp:2877`, `graph/src/PipelineCatalogue.cpp:1935`, `graph/src/PipelineCatalogue.cpp:2101` | curve and glow. Declares inputs `exposure` and `lut` that nothing reads | read both |
| K3 | sun | `SolarDirection` from `ClockTime` and latitude. The resource `Sun` can override it, `scene/src/environment/Sunlight.cpp:221` | direction | scripts cannot aim it |
| K4 | sky picture | `graph/src/PipelineLibrary.cpp:88`, `shaders/environment.comp` | already a panorama, 1024 by 512, `RGBA16F`, kept while still | a third source |
| K5 | light of one view | `render/View.hpp:654`, set at `render/src/presentation/FrameBatch.cpp:478` | own numbers for each view, now. Mirrors and doorways hold raw light | the mixer writes here |
| K6 | table size | our curve through a table, 300,000 colours, 13 stops from -8 to 5 `[M]` | 32 a side, 262,144 bytes: mean 0.11, worst 1.1 of 255 | - |
| K7 | search among zones | a plain loop over boxes of 32 bytes, one core `[M]` | 10,000: 18 us a view. 100,000: 290 us. 1,000,000: 3.2 ms | too slow past 10,000 with 16 views: `spatial/HashGrid.hpp` |
| K8 | how many views | 16 `RenderCamera` rows a world, 4 drawn a frame (`render/presentation/RenderCameras.hpp:39`), 64 viewport frames (`render/src/interface/ViewportFrames.cpp:26`), 12 doorways | the bound of the views row | - |
| K9 | lamps | `scene/src/environment/LocalLight.cpp:12`; `render/SceneLight.hpp:36` | one place turns a lamp into light. 16 a view | read the new row |
| K10 | bits of a part | `scene/content/RenderFeatures.hpp:23`, 12 of 32 used, already on the card | a bit costs 0 bytes a row | one more, off by default |
| K11 | fog share | `FogShare`, `shaders/fog.glsl:9`. Some 20 shader lines mix the colour themselves | share in one place | colour too |
| K12 | lens | `ProjectionOf`, `scene/src/cameras/ActiveCamera.cpp:105`, tilted for mirrors by `SurfaceProjection` | all matrices. 48 files name the angle, tests left out | shift |
| K13 | change signature | `FoldWorldLighting`, `render/src/presentation/WorldPresentation.cpp:574` | says when a picture may be kept | fold the look |
| K14 | document in a property | `Source` of `MaterialGraph`, `scene/src/content/Shaders.cpp` | saves, replicates, undoes | same way |
| K15 | picture reading | `imagecodec/docs/ImageCodec.md`: PNG and JPEG, 8 bit, 1920 by 1080. Assets hold `RGBA16_FLOAT`, `assets/Texture.hpp:64`. No BC6H | a home for readers | `.hdr`, `.exr`, BC6H |

## Unknown

| # | question | matters because | probe | settles |
|---|---|---|---|---|
| U1 | time of a 32 table and of a histogram on the card | the views row | L1: bare compute passes, 64 times a frame | over 0.1 ms: meter every fourth pixel |
| U2 | build time and bytes of `HashGrid` for 1,000,000 boxes of mixed size | the zones row | L1: a CPU suite, no card | over 200 ms or 50 MB for the grid alone: boxes wider than 512 m go to the plain list |
| U3 | which code reads the angle where it needs the matrix | shift breaks picking or culling | read the 48 files of K12, test a click with shift 0.4 | more than 10 places: shift only for shown pictures and captures, not play |
| U4 | is there a BC6H packer we may ship | 8 MB or 67 MB for a panorama | read `mono.vendor/`, time one picture | none: 2048 by 1024 in half floats, 17 MB |
| U5 | many panoramas have a [clipped sun](https://blog.polyhaven.com/what-is-clipping/) `[W]` | the sun taken out is then too weak | 6 free photos, compare with 105,000 lux | a flat top of over 4 texels is clipped: the author gives the strength, and the import says so |
| U6 | can traced frames give planes | L11 | ask `GetCaptureChannels` under each profile | no, as a first reading suggests `[G]`: raster frames only, said in the panel |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| reads | `Lighting`, weather scripts, last the [escape menu](escape-menu.md) (D3) | mixer | K1 | the game, the player | once a frame | as today |
| yields | `Lighting.PostProcessShader` | mixer | a game's own last step keeps the finish: grade and exposure do not run | the game | - | said once in the log |
| takes | [cameras and cinematics](camera-and-cinematics.md) | L10 | `FocalLength`, `SensorHeight`, exposure offset, by that plan's names | this plan | - | - |
| leaves | the same, [game feel](game-feel.md) | - | aperture, focus, rigs, blends, films; camera motion. Both write `Camera.Look` | those plans | - | - |
| gives | L4 | [upscaling](upscaling.md) | exposure of the view, on the card | the view | same frame | 1 |
| records | mixer | [engine hooks](engine-hooks.md) | `look.zone` (new): view, zones in and out | mixer, off by default | after mixing | nothing |
| place | portals, doorways | mixer | the eye, moved through the doorway | render | per view | outer view's numbers |

Not touched: rendering profiles, the planets' air, clouds, probes, water.

## Model

**Rule:** a look is a sparse list of channels, and a channel belongs either to the world (sky, sun, shadows: made once a
frame) or to a view (plain numbers and one table). Zones and cameras may set only channels of a view.

So cost follows shown views, never zones.

- **One C++ table of channels** (`LookChannels` (new)): name, type, range, start, world or view, scene or finish, and
  whether it sets, scales or adds to the layer below. Parser, Studio, scripts, docs and mixer all read it.
- **`LookProfile` (new)** is a document in text, `Source`, as K14. A channel it does not name has no opinion. Up to 24 blocks
  `at <hour>` mix by `ClockTime`, round midnight. The shipped `Neutral`, `Film`, `Night` and `Overcast` are such documents (V7).
- **`LookVolume` (new)**: a box or ball with a profile, `Fade` in metres outside it, `Priority`, `Weight`. One volume may
  hold many boxes from a buffer (V1). Boxes stand in a grid, built again when written; up to 256 that move stand in a plain
  list. At most 8 mix in a view: highest priority first, then smallest box, then the name (V8).
- **Order of layers:** `Lighting`, the world's look, its hour, zones, `Camera.Look` (new) with `LookWeight` (new), the player.
- **Scene and finish.** Haze, fill light and rim follow the eye that draws a picture, so a mirror in a cave shows cave air.
  Exposure, grade, glow, blur, vignette and grain run only in the shown view; mirrors pay nothing.
- **Grade.** White balance, lift, gamma, gain, contrast, saturation, curves, a `.cube` table and the ACES curve are worked
  into one 32 table on the card, found again by hash of its inputs. Exposure multiplies before it, so an eye that
  adapts makes no table. A fade makes one a view a frame.
- **Exposure.** A histogram of the shown view, the darkest and brightest shares left out, eased over seconds, kept in one
  texel on the card. No readback. A cut (`LookCut` (new) count of the camera) takes the target at once.
- **Sky.** `SkyPanorama` (new), beside `SkyboxTextures`: picture, turn, strength. A world's look names one.
- **Units.** Engine light 1 is 100,000 lux. `Lumens` is a second view of `Light.Brightness`, not a second stored number.

Rivals: one object with every field (a zone overwrites what it has no opinion on); a sky for each zone (cost follows zones);
the grade worked out per pixel (8 steps, for a result that changes once a minute).

```luau
local dusk = Instance.new("LookProfile")
dusk.Source = [[
look 1
exposure auto -2 6        # stops
haze 0.42 0.55 0.78 1500  # near colour, metres
haze.far 0.93 0.94 0.96 9000
at 17
  temperature 5200
at 20
  temperature 3400
  rim 1.0 0.8 0.6 0.5 4   # colour, strength, power
]]
game.Lighting.Look = dusk

local caves = Instance.new("LookVolume")
caves.Profile, caves.Fade, caves.Priority = cave, 6, 10
caves:SetBoxes(rows)      -- a buffer: middle, half size, turn. 40 bytes a box

camera.Look, camera.LookWeight = film, 0.7
lamp.Temperature, lamp.Lumens = 2700, 800
hero.RimLight = true
```

**Studio.** A Look panel: sliders with a tick for "has an opinion", curves, an hour strip, a picture split in with and
without, and the zones that mix at the eye with their shares. Zones draw as wire boxes. `.cube`, `.hdr` and `.exr` are dropped on
the panel. The Check panel lists findings; a click selects the thing.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| a rim bit on characters | they must stand out from a busy ground | on the ground itself | everything outlined is nothing outlined |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| profiles, boxes, grid | CPU | the writer of the property | 0 | only shown |
| numbers of a view | uniform | mixer, by K13 | 0 still, 256 a view that changes | only shown |
| grade tables | card, at most 64 | hash of the inputs | 512 a new table | only shown |
| exposure | card, 1 texel a view | the picture | 0, no readback | only shown |
| panorama, blurred levels | asset, then card | import | 0 | shown. Sun direction is on the CPU |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| grid | worker; the old one serves meanwhile | nothing | whole |
| mix, then table and histogram | view preparation, then graphics queue | nothing | a view |
| import, layer file | background lane | disk | a picture |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `LookZonesTested` (new), `LookZonesMixed` (new) | mixer | count a frame | cost follows near zones |
| `LookTablesMade` (new), `LookTablesKept` (new) | `Count(RenderCounter::...)` at the table pass | count | 0 while still |
| spans "look mix", "grade table", "exposure" | CPU and GPU frame graphs | us | the budget rows |

Off costs one branch a view. The F9 panel shows the exposure in stops, read late. `just bench demo.lighting.lookladder` (new)
prints all, with 1,000 to 1,000,000 zones by flag.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| node kind `exposure`, ports `exposure` and `lut` (K2) | modernise: they do what they say | L4 | L2, L4 |
| second copy of the curve, `shaders/surface-shading.glsl:226` | delete, one include | same picture to the byte | L2 |
| the grade code of both demo libraries | replace with profiles | pictures side by side, script lines counted | L13 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | ladder scene, spans, counters | U1 and U2 have a number from 3 runs that differ by under 5 % | `just bench suite.engine.scene.bench.look` (new) | a minute a run | both rows miss by 4 times |
| L2 | channels, `LookProfile`, grade table, `.cube` | no look: equal to the byte. Neutral: no pixel off by over 2 of 255. Still: 0 tables. A file of 33 a side loads | `just test` | 0.03 ms a table | worst error over 2 after 48 a side |
| L3 | zones, cameras, hours | 100 steps over a border: each frame within 2 of 255 of the last, in the mean. 1,000,000 zones in the budget row | `just bench demo.lighting.lookladder` | budget row | U2 |
| L4 | automatic exposure | cave to noon: within 0.1 stop of its target after 3 s, equal at 30 and 240 frames a second. 16 views: 16 numbers | `just test-pr` | 0.05 ms a view | flicker over 0.05 stop in a still scene |
| L5 | `.hdr` and small `.exr` reader, sky, sun taken out | made-up sky: sun within 1 degree, energy within 5 %. Broken files: 0 crashes in 20,000 runs | `just content-fuzz` | import 5 s | U4, U5 |
| L6 | fill light in 9 colours, sky blurred by roughness in 6 levels | grey ball under 3 skies: within 5 % of a path traced one. Still sky: 0 passes | `just test-pr` | 0.1 ms a view, 6 MB | gain under 2 % against two colours: keep two |
| L7 | `Temperature`, `Lumens` | 6,500 K is white within 2 %. 800 lm gives 2.5 lux at 5 m, within 5 % (at 1 m our falloff gives half). 100,000 still lamps: 0 ms | `just test` | 8 bytes a lamp | a still lamp costs over 0 |
| L8 | second haze colour | unset: equal to the byte. No seam between ground, water, plants and impostors at 2, 5 and 9 km | `just test-pr` | 0.02 ms | a shader over its uniform limit |
| L9 | rim bit | 10,000 characters: 0 draws and 0 bytes more | `just bench demo.crowdstress` | 0.05 ms | the bit needs a new row |
| L10 | millimetres, shift, thirds guide | 35 mm on 24 mm: 37.8 degrees. Walls upright within 0.1 pixel at shift 0.4, and a click hits what it shows | `just test` | 0 ms | U3 |
| L11 | planes for reflection, bounce and air, layered `.exr` | sum of the light planes gives the picture within 1 %. A second reader opens the file | `just test-pr` | 2 s a picture, off the frame | U6 |
| L12 | Check panel | 12 planted faults: 12 found, 0 more in 5 demos known to be right | `just studio-smoke` | 2 ms a frame while open | over 10 % false findings |
| L13 | Space Demo and Rally on profiles, skill and docs | at least 300 script lines gone, frames no slower | `just bench @big` | - | a shot looks worse side by side |
| L14 | three rounds of optimisation | each takes at least 3 % off a budget row | `just bench demo.lighting.lookladder` | - | a round under 3 % |

L2 needs L1; L3, L4, L8 and L9 need L2; L6 needs L5; L13 needs L3. L7, L10, L11 and L12 stand alone.

**L2 to L4.** Actors: eye, zones, hour. Exposure -16 to 16 stops, temperature 1,000 to 40,000 K, contrast 0 to 4, saturation
0 to 4, lift -1 to 1, gamma 0.1 to 10, gain 0 to 16. Not a number counts as unset. An unknown channel
stays in the text, is skipped, and is named with its line. The walk: noon meadow, cave, mirror, out at 20:00, in two views.

**L5.** `.hdr` as [Radiance writes it](https://paulbourke.net/dataformats/pic/) `[W]`; `.exr` as scan lines, half or float, plain
or zip, nothing else. The sun is the connected spot round the brightest place; what it has above the sky beside it becomes
`SunColor`, strength and `Lighting.SunFrom` (new), and leaves the photo, or the sun would light twice as
[Unity warns](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@6.5/manual/Environment-Lighting.html)
`[W]`. No spot over 20 times the mean: overcast, no sun. Behind a scene the photo itself shows; K4 is too soft for that and
serves light and mirrors.

**L9.** Added to the emission of a pixel, in the raster G-buffer and the forward path: `(1 - facing)^power`, times colour,
strength and the light of that view, so a rim is dark at night. It does not know shadows.

**L10.** 8 to 800 mm. `SensorHeight` 24 mm at the start. `FieldOfView` is what is saved. `LensShift` (new) -1 to 1 picture heights.

**L11.** Layers are channels with [names such as `air.R`](https://openexr.com/en/latest/TechnicalIntroduction.html) `[W]`. Linear, no
grade; the grade lies beside it as `.cube`.

**L12.** Rules are a text document that a team edits: tag or name, axis, least, most. Shipped: door 2.0 to 2.2 m,
table 0.72 to 0.78, ceiling 2.3 to 3.2, person 1.5 to 2.0. Light: lamp stronger than the sun at 1 m by day, hard shadow under an
overcast sky, sun over 5 degrees from the photo's, `Lumens` without automatic exposure, `Fade` under 0.5 m. A finding can be hushed.

## Not doing

Aperture (camera plan), lens flares. Motion blur: its node kind has nothing behind it either, and wants a plan of its own. Wide
raster shadows: the sun margin would need new tuning. Panoramas round a planet, whose air is worked out.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| table of 16 a side | worst 2.8 of 255 `[M]` | banding in dark skies | memory of 64 views matters more |
| table over 9 stops | worst 27 of 255 `[M]` | both ends cut off | never |
