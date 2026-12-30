# Water look plan

**Status: proposed.** Branch: modernise. Checked against `28d68eb75` on 2026-12-31. Nothing here is built. Rules V1 to V10 are those of the
[video features page](video-features.md). It keeps both rules of the [water plan](native-water-and-fluid-sim.md).

Tags: `[C]` read in the code, `[M]` measured for this plan, `[U]` asked for, `[W]` a page or paper, `[calc]` worked out, `[G]` a guess with a probe.
All of Known is `[C]` unless marked.

## Goal

Light on a pool's floor, on a ball in it and on the wall over it is folded by the waves you see, and by those your hand just made.
A river over gravel is centimetres deep, splits and joins. Water has a name, such as glacier milk, and its colour at every depth follows `[U]`.

All limits are targets until a slice measures them. `release`, 2560 by 1440, RTX 4090, Ryzen 9 9900X, one eye.

| budget | limit | scene | today |
|---|---|---|---|
| light net, in and out of the water | 0.6 ms card, 12 MB | pool, ball, wall, sun at 45 degrees | the painted net, not timed alone |
| stirred waves | 0.25 ms card, 0.4 ms processor, 4 MB an eye | 1,000 crates and 9,000 rows from a script | none: 16 streaks of foam |
| whole water picture | 1.5 ms card | the same | 0.13 to 0.46 ms, dev, 1920 by 1080 (water plan) |
| still pool, still eye | 0 rows, 0 steps, 0 folds | nobody in it for 10 s, no wind | the painted net is drawn each frame |

**Sizes (V2):**

| rows | small | middle | large | past it |
|---|---|---|---|---|
| disturbances a second | 1,000: 0.10 ms card, 0.3 KB a frame | 100,000: 0.13 ms, 27 KB | 1,000,000: 0.25 ms, 256 KB | 16,384 rows a frame. Those outside every window go first, then an even share, counted, said once in the log |
| bodies of water in a world | 1: 0.6 ms, 12 MB | 100: the same | 1,000: 0.7 ms | the 64 largest in its windows; others keep the painted net |
| square metres of sheet in view | 1,000: 0.2 ms, 2 KB | 100,000: 0.4 ms, 0.2 MB | 1,000,000: 0.6 ms, 2 MB | tiles past 1 km drop to 8 m cells |

References, from the videos page: the caustics pool (stir, floor, ball, wall), the terrain video (sheets, milk, threads of foam, wet ground), water as a volume
(depth, tint), the sun loop (one disc in slow water). Left out: the one hero pool. Proof scene: `WaterLook` (new), a station for each.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do stirred waves also lift crates and boats? | no. They are seen, not felt; crates ride the body's own waves as today | the server steps and sends a grid: 8 pools a world, not any water |
| D2 | Do worlds made before this get the real net? | yes, near the eye. A truly flat pool then has even light, until wind or a hand moves it | only bodies that ask; most water keeps the painted net |
| D3 | May authors write their own water shader? | yes, as the last slice, over the named waters | numbers alone; W9 goes |

Assumed, say if wrong: the shipped demos keep their colours; sheets deeper than 10 cm push bodies like any river; slow cards and the browser keep the painted net.

## Known

Files without a folder are under `mono.engine/`; each name is there once.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | painted net | `WaterNodes.cpp:234` and `water-caustics.vert:23` | one 512 by 512 tile a frame from 14 waves of its own | follows no body, ring or crate; calm water has it too |
| K2 | where it falls | `water-surface-main.glsl:323`, `SunShareOf` | on the sun's share of what is seen under water: bed, ball and wall already | nothing above water, in mirrors or rays |
| K3 | an author's say | `CausticsMap`, `CausticsLines`, `CausticsSize` of `WaterBody.hpp` | an author's picture, lines under crests | keep |
| K4 | what answers a touch | `WaterRegion.hpp:27` | 8 `Simulated` boxes a world, 256 by 256 cells, 64 bodies | all other water gets foam: `WATER_MAXIMUM_WAKES` 16, `water-common.glsl:8` |
| K5 | who is in the water | `WaterStep.hpp:40`, `WetBody` | place, speed, radius, water pushed aside, on every machine | read |
| K6 | physics of floaters | water plan, "6.6 ms for 1,000" | 10,000 awake ones take some 66 ms a tick `[calc]` | nothing: so many must sleep, or be script rows |
| K7 | seam for ripples | `water-micro-normal.glsl:318`, `WaterMicroNormal` | seven bands and rings of rain, seen only, for surface, pictures, rays and the upscaler's mark | stirred slopes join here |
| K8 | murk | `water-surface-main.glsl:641`, `water-underwater.frag:73`, `path-water.glsl:9` | absorption by colour, one grey number for scatter | scatter by colour |
| K9 | light on the way | `water-lighting.glsl`, `WaterSunlightWithin` | 6 steps of shade in the water a pixel looks through | times the net: that is a shaft |
| K10 | shallow water | `water-surface.vert:80`, kind `WATER_CELLS` | draws rows of bed, depth and motion | only a stepped box fills it |
| K11 | thin edge | `water-surface-main.glsl:90` | `FILM` 4 cm fades out | a sheet of 3 cm is a ghost |
| K12 | wet shine on sand | `WaterGpu.hpp:256`, `water-shore-ground.frag` | a mirror left by a wave | only on 2 seas with `ShoreWaves` |
| K13 | the sun in water | `water-surface-main.glsl:294`, `water-lighting.glsl:142` and `:242` | the sky's image in 4 mirrored rays, **and** a point light on top | two suns; a wide disc shows as 4 ghosts |
| K14 | widths of the sun | `Atmosphere.hpp:219`, `RaytraceOptions.hpp` | 0.025 (1 less the cosine: 13 degrees to its soft edge) drawn, 0.53 degrees for shadows, 0.25 (a sine) in water | the mirror reads the drawn one, the net the one for shadows |
| K15 | slots | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29` | 16 samplers, 4 uniform blocks, 8 storage images, 8 buffers a stage. The water surface has **all 16 and all 4**, no storage image, 2 buffers | the net lives in `deferred-lighting.glsl`, where 12 to 15 are free. Water reads net and stir as storage images, mixed by hand, windows in a buffer |
| K16 | maps in the sun's space | `sun-tint.glsl`, `docs/engine/SUN_SHADOWS.md` | lit things read a coloured map by their place in the shadow map; 96 m at 9 cm, a fine one at 1 cm | the net is read the same way |
| K17 | order | `PipelineLibrary.cpp:792` | `water-simulate` runs after lighting | goes before it |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does the bend of the surface at one place give the light below? | no mesh, no map | true light against that formula, waves of 0.15 to 1.2 m, slope 0.1 | likeness over 0.9 to 4 m | **no** `[M]`: 0.97 at 0.5 m, 0.86 at 1 m, 0.39 at 4 m; mirrored up a wall 0.57 at 0.25 m, 0.12 at 1 m. Light must be followed |
| U2 | can light out of water sit on a few planes? | walls differ in distance | two planes, a factor of 2 apart, mixed halfway | likeness over 0.8 | **in calm water** `[M]`: slope 0.02 gives 0.82 to 0.99 from 0.7 to 5.6 m. Slope 0.05: 0.80 at 1.4 m, 0.69 at 2.8 m. Rougher misses lines, at a contrast of 0.4 |
| U3 | may a shaft read the net of the floor? | a net for each depth costs four times | the net at 1.5 m against that higher up | over 0.8 | **yes, if weakened by depth** `[M]`: 0.90 halfway, contrast 0.28 against 0.64. At 4 m only 0.72 |
| U4 | how fine must the mesh be? | 1.6 M triangles a frame | 256, 512 and 1,024 points a side for a map of 256 | error under 0.05 | points: 0.11, 0.03, 0.005 `[M]`. Triangles should do with one a texel `[G]`: W2 measures |
| U5 | does one wave speed for each octave look like water? | it is the whole trick of W4 | a dropped ball beside exact deep-water waves, on the processor | a person picks the wrong one in 3 of 10 pairs | open, start of W4 |
| U6 | who knows the level of a braided river? | [layered generation](layered-generation.md) gives flow and deposit at 16 m, not level | level = ground blurred over 12 m, plus a depth from flow; four pictures beside the video | strands join within 300 m in 3 of 4 | open, start of W7. Else ask that plan for a level |
| U7 | is the alpha of the sky's image free? | the disc can move there | `environment.comp:187` writes 1; list its readers, run the sky tests with 0 | no picture changes | open, start of W8 |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | K5 | stir | rows: where water was given and taken since the last step | `water` | each step, moving bodies only | still water |
| join | surface, stir | net, then `deferred-lighting.glsl` | slope and height as the sun sees them, then two images in its space | `render` | before lighting | painted net |
| join | [layered generation](layered-generation.md) | sheets | flow and deposit of a tile. That plan cuts the land and its fans, this one lays the water | that plan | a tile first stands | a script writes rows |
| join | sheets | `CurrentWater` | the same rows, read by physics | `water` | tile stands | dry |
| join | [light and look](look-and-light.md) | big sun | bloom and haze over disc and mirror | that plan | - | crisp disc, no glow |

Rays get a profile's numbers as [light through things](light-through-things.md) packs them. Not touched: wave sets, buoyancy, levels, replication, planets' seas from orbit, rings of rain.

## Model

**Rule:** the surface that is drawn is the one that bends the light: it is seen once from the sun, folded once into a map, and read wherever the sun's shadow is read. None of it reaches a tick.

```
wet bodies, script rows > stir > surface seen from the sun > net > lighting > water
                                       '> mirrored planes > walls, hulls, bridges
```

**The net** ([Shah and others, 2007](https://stars.library.ucf.edu/facultybib2000/7635) `[W]`; triangles by their area as in
[Ray Tracing Gems II, 30](https://developer.download.nvidia.com/ray-tracing-gems/rtg2-chapter30-preprint.pdf) `[W]`). Three windows round the eye, 10, 40 and
160 m wide, 512 by 512: texels of 2, 8 and 31 cm. Each is a mesh laid on the water, waves, stir and ripples included. A corner moves by the bent ray **less the ray through flat
water**, times its way to the first thing the sun meets in the shadow map. Its light is its area before over its area after. So flat water is exactly 1, shadows stay
put, and what one place wins another loses. The map also holds the water's height, so dry things read 1. The sun's width blurs by depth. Under a sun lower than 10 degrees
it fades out. In the last fifth of the windows the painted net takes over.

**Out of the water** the same mesh is mirrored instead of bent, and lands on five planes, 0.5, 1, 2, 4 and 8 m along the mirrored ray. A lit place that faces the water goes back along the ray,
mixes two planes and multiplies by the mirror's share. What stands between is not known.

**Stir.** Five squares of 256 by 256 cells round the eye, of 3, 6, 12.5, 25 and 50 cm: 8 to 128 m. Each holds the waves 4 to 8 cells long and moves them at the speed that length has in deep water, so
long ones outrun short ones. A row says how much water a thing takes and gives, so a crate at rest does nothing. Rivers carry the waves with their flow; edges of a body throw them back.
A map says which body lies on top; a row at another height is dropped. `Simulated` boxes take only levels finer than their own cells. Heights stay under 12 cm; under 0.5 mm
the steps stop. 60 steps a second, at most 2 a frame. Nothing is sent.

**Named waters.** A `WaterProfile` (new) holds what is in the water: tannin, silt, algae, or absorption and scatter for each colour. One function in `scene` turns it into loss a metre and the colour
of the deep, about 0.33 times back-scatter over absorption ([Morel and Prieur, 1977](https://frouingroup.ucsd.edu/Aw_Chl/REFRENCES/Morel_and_Prieur_LO_77.pdf) `[W]`), levelling off for milk. Surface, pictures, fog under water and rays read these six
numbers. Without a profile the body's own numbers count.

| shipped | loss a metre: red, green, blue | from |
|---|---|---|
| pool | 0.26, 0.057, 0.009 | pure water, [Pope and Fry](https://omlc.org/spectra/water/data/pope97.txt) `[W]` |
| open sea | 0.24, 0.051, 0.023 | Jerlov I, in [this report](https://web.stanford.edu/class/ee367/Winter2020/report/deng_report.pdf) `[W]` |
| coast | 0.39, 0.26, 0.38 | Jerlov 5C, same |
| tannin | 0.72, 1.1, 4.4 | pure, plus 5 a metre at 440 nm `[calc]`; the [Rio Negro](https://www.mdpi.com/2072-4292/16/4/613) has 1.9 to 20 `[W]` |
| glacier milk, silt | pure, plus scatter of 10 and 30 a metre | `[G]`: no measured scatter found; set by eye against the video |

**Sheets.** A new `WaterShape` value, `Sheet` (new), keeps a smooth **level**, a depth and a flow, 8 bytes for each 2 m. The ground pokes through it: gravel bars split the water at every pixel.
Far off a cell shows its wet share. Under 4 cm the film still mirrors and only the bend of light fades. Ground up to 15 cm over the level is dark and shines. Foam runs in threads where strands meet.

**Big sun.** The sky's image keeps the disc apart (U7). Water mirrors the rest and adds the disc once: its width against the slopes a pixel hides
([Bruneton and others, 2010](https://hal.archives-ouvertes.fr/inria-00443630v3) `[W]`). Oily water gives a few lobes with sharp edges, rough water a long path, of the same light.

**Rivals.** *Wave particles* ([Yuksel, 2007](https://cemyuksel.com/research/waveparticles/) `[W]`) cost by crate and second, and no river carries them. *A grid for each body* costs by body. *Splats in the picture* miss what the eye does not.

**Use** script rows for leaves and bullets, not a part for each (K6); a named water, not `Absorption` by hand: the demos hold some 20 mixes. `Simulated` is for floods that boats must feel.

### Scripts and Studio

```luau
local milk = Instance.new("WaterProfile")
milk:LoadStock("GlacierMilk")      -- a copy of a shipped document, all open to change
milk.Silt = 1.4                    -- times the stock amount
river.Profile = milk

-- 20 bytes a row: x, y, z, radius, metres pushed down. Client only; a server drops them.
workspace:StirWater(rows, count)

-- 8 bytes a cell: level over the body and depth in 1/256 m, flow x and z in 1/64 m a second
fan:WriteSheet(corner, 2, 256, 256, cells)
pool.CausticsSource = Enum.WaterCausticsSource.Pattern -- the painted net, or your CausticsMap
```

New here: `LoadStock` (new), `StirWater` (new), `WriteSheet` (new), `CausticsSource` (new), `WaterCausticsSource` (new). Studio: a profile's page shows its colour at 0.2, 1, 3 and 10 m over white sand, live;
view modes *Water light* and *Water stir*.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| profile | world, saved, sent once | writer | 0; 32 B on change | shown |
| sheet rows | processor and card; only written ones are saved and sent | tile or script | 0 still; 512 KB a new tile | decides (level, flow) |
| stir rows | ring on the processor | moving body or script | at most 256 KB | shown |
| stir squares, 3.9 MB an eye | card | rows, window | 0 | shown |
| net 4.2 MB, planes 2.6, scratch 3.1 | card | sun, window, moving water | 0 | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| gather rows | render's preparation | nothing: the wet list is a copy | 1,000 rows, 20 µs |
| stir, net, planes | card, before lighting | shadow map | one pass a window |
| level of a sheet tile | background worker | its ground | 256 by 256 cells, under 5 ms |

No value comes back from the card. At most 4 eyes have squares; more get the painted net.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `water.stir.rows`, `water.stir.dropped`, `water.stir.steps` | upload of rows, step | count | V2, V3 |
| `water.net.folds`, `water.net.bodies` | draw of a window | count | V1, V3 |
| spans `water-stir` (new), `water-net` (new), `water-mirror-net` (new) | their nodes | ms | budgets |
| `water.sheet.bytes` | upload of a tile | bytes | 0 when still |

They join the record `render.water` of `docs/hooks.toml`; off costs one branch. Report: `just bench demo.waterlook` (new).

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| painted net, K1 | keep, for far water and slow cards | past 160 m equal to the byte | W2 |
| the 16 wakes, `PackWakes`, `WakeCover` | replace: foam reads the stirred squares. It fades at their edge | a boat's trail beside the old one | W5 |
| grey scatter in three shaders | replace by three colours; old bodies hold three equal ones | all water pictures equal to the byte | W6 |
| `DISC` and the clamp of `SunGlitter` | delete | one disc in the picture | W8 |
| `shoreMemory` and `shoreDrift` as two slots | one image of two layers: a free slot for W9 | shore tests equal | W6 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| W1 | `WaterLook`, counters, today's numbers | P1: three sizes of each row run and are written down | `just bench demo.waterlook` | 0 | a station needs a new engine part: leave it out |
| W2 | surface from the sun, net, K17 | P2: flat water is 1 within 1/255 at every texel; the mean over a window is 1 within 2 %. P3: waves of 1 m, 5 cm from rest to crest, focus at 2.0 m `[calc]`, within 10 %. P4: the net on ball and wall moves with the crest over it. P5: a moving eye over frozen water changes no place by over 2 % | `just test`, suite `engine.render.water-net` (new) | 0.45 ms | U4 fails at two triangles a texel |
| W3 | light out of water, shafts | P6: walls 1 to 4 m off carry moving lines, a wall that faces away none. P7: light on planes plus light in water is never over what came | `just test`, picture | 0.15 ms | U2's likeness under 0.7 at slope 0.02 |
| W4 | stir, fed by wet bodies | P8: a ring from a ball is within 10 % of its true radius after 1 and 3 s. P9: a crate at rest leaves 0 after 10 s, and steps are 0. P10: no line where two squares meet, over 1/255 | `just test`, suite `engine.render.water-stir` (new) | 0.15 ms | U5 fails twice |
| W5 | script rows, foam from stir, records | P11: 1,000,000 rows a second hold the budget; the dropped count is exact. P12: a state hash of the world is equal with stir on and off | `just bench demo.waterlook`, `just hooks-check`, `just bindings-check` | 0.25 ms, 0.4 ms processor | over 0.5 ms |
| W6 | named waters, six numbers in all readers | P13: a white tile at 0.5, 2 and 8 m has the colour of the table within 3 %, from above, from below and in traced frames. P14: old bodies equal to the byte | `just test` | 0.03 ms | P14 fails twice |
| W7 | sheets, wet ground, foam | P15: the drawn waterline and `GetWaterAt` agree within 2 cm at 1,000 places. P16: the wet share of a tile changes under 3 % from 5 m to 500 m. P17: U6's pictures | `just test`, `just bench demo.waterlook` | 0.6 ms for 1 km2 | U6 fails twice |
| W8 | one sun, any width | P18: calm water shows one disc as wide as the sky's, within 5 %. P19: slopes of 0, 0.05 and 0.2 send the same light, within 5 % | `just test` | 0 ms more | U7 says no: a second small sky image |
| W9 | author's shader over a profile | P20: the shipped look, opened as a graph, gives the same picture to the byte | `just shader-check`, `just test` | 0.1 ms | two more slots are needed |
| W10 | three rounds of speed, docs, this page cut down | every budget and size above in `release` | `just check-pr`, `just bench demo.waterlook` | - | a round gains under 5 % |

W1 first. W3 needs W2, W5 needs W4, W9 needs W6. The rest need W1 alone.

Walk in `WaterLook`: throw the ball, drag a hand (`Stir` 0 to 2), look at floor, ball and wall. Fill the pool with `Tannin`, dive, look up. At the gravel raise `Level` by 5 cm: bars drown one by one.
At the cove set `SunSize` from 0.001 to 0.05.

## Not doing

- A sea by Fourier transform (the water plan says why), waves that push crates (D1), spray or breaking from stir, stir on sides of a `Box` or on falls.
- The real net in mirrors, doorways, wormholes and second hits of rays: none there today, and none after.
- Bent shadows: a ball's stays where the straight ray puts it. Colour fringes: 2 mm at 2 m depth `[calc]`.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| light from the bend at one place | likeness 0.39 at 4 m | U1 | only water under 0.5 m |
| a net for each depth of a shaft | 4 times the cost | U3 | deep clear seas look wrong |
| net as a sampler of the water's shader | 16 of 16 used | K15 | SDL allows more |
