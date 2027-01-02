# Star light plan

**Status: planned for v0.29** `[U]`, not started. Branch: modernise, with a new class. Checked against `8b4acc6b1` on 2026-12-31. Nothing here is built. Keeps E1 to E6 of [better light](light-features.md) and V1 to V10 of [the first set](video-features.md).
`[M]` measured or worked out here, `[C]` read in code, `[U]` asked for, `[W]` web, `[G]` guess with a probe. Paths are written by their unique end. "The clock's sun" is the sun of today, turned by `Lighting.ClockTime`.

## Goal

You put a `Star` (new) at a place in the world. Day, night, shadows, sky and the glitter on water all follow from that place, for one star or several at once `[U]`.

| budget at 2560x1440, RTX 4090, `release` | limit | today, one sun |
|---|---|---|
| a world with no `Star` | equal to the byte, 0 ms more | - |
| one `Star` in place of the clock's sun, `demo.planet.forest` | 0.1 ms more | 6.8 ms a frame `[M]` |
| second star; four stars there | 1.5; 3.5 ms more | not possible |
| memory of maps, from the second star on | 44 MiB more | - |

**Uses.** A planet and its moon with own days and eclipses. A desert under two suns. An arena with a burning ball 100 m over it.

## Decisions for you

D1 and D4 are decided as recommended `[U]`, 2026-12-31. The others are open.

| # | question | recommended | if not |
|---|---|---|---|
| D1, **decided** | And `ClockTime`, `GeographicLatitude`, `Brightness`, `SunColor` of `Lighting`? | A world with no `Star` keeps them and looks as before. With a `Star`, even one switched off, they make no light, and Studio says so | both shine: every old template lights twice |
| D2 | Do new places made in Studio begin with a `Star`? | Yes | few people find the star |
| D3 | How many stars throw shadows? | Four, the strongest where you stand. Weaker ones join sky light, which today also reaches floors indoors in a flat world | two: 1.8 ms less than four |
| D4, **decided** | Does a star get weaker with distance? | Not by itself: you can move it up without the ground going dark. `FalloffDistance` (new) switches true falloff on | always true falloff: each move needs a new `Brightness` |
| D5 | Planet demo: the sun jumps when you travel to a biome. With a real star half the biomes lie in the night | The star rests on the flight. Travel asks "by day" (the start, moves the star along its circle) or "now" | always "now": half of all places are dark |
| D6 | May the second star's shadows be half as sharp? | Yes: 1 texel covers 2 to 4.4 pixels, a quarter of the memory | as sharp as the first: 128 MiB for each star |

Assumed, say if wrong: a star pulls nothing and burns nothing, and only a script moves it.

## Known

| # | part | where `[C]` | gives | must change |
|---|---|---|---|---|
| K1 | where the sun is made | `LightingOf`, `scene/src/environment/Sunlight.cpp:88` | one direction and colour a world, in a flat one times the sine of its height | also reads stars |
| K2 | second maker | resource `scene::Sun`, line 221 there | C++ override, also in `script/src/DataSceneService.cpp:2835`. Only tests set it | goes |
| K3 | shader readers | 61 files, 377 lines, below | | one function |
| K4 | C++ readers | 67 files, 244 lines, below | most pass on `WorldLighting::Direction`, `Direct`, or `State->Sun` | a set of stars |
| K5 | scripts | 94 demo files set one of the four properties. `Planet/libraries/PlanetFlight/init.luau:171` must solve for a clock and latitude to aim the sun | | stay valid, D1 |
| K6 | numbers for a place | `PlaceRowsOf`, `render/src/sky/AirModel.cpp:266`: rows for each eye, in the `Beams` block that lit passes bind. `PlaceTable` has 48 rows and uses the fourth number of 3 (`engine-air.glsl:47`) | **45 numbers are free, already sent, in rays too** (`path-common.glsl`, `TraceValues`) | rows of stars go there |
| K7 | light left by air and ground | `SunThroughAir`, `engine-air.glsl` | dusk and night of the **nearest** body alone, and of a perfect ball | for each star; other bodies as below |
| K8 | later scattering, light of the sky | `AirTables`, `AirModel.hpp` | **the same table serves any number of stars** | nothing |
| K9 | width of the sun | five: `AirModel.cpp:19` (0.53 degrees), `RaytraceSunSize`, `SkyboxCompute.SunSize`, `water-lighting.glsl:142`, soft edges of maps | | one a star |
| K10 | shadow of a leaf's own crown | one channel of the stored surface, for one sun: `SurfaceSunlit`, `surface-planes.glsl:42` | full (K12 of [many lights](many-lights.md)) | the strongest star has it |
| K11 | cloud shadows | flat: `weather-shadow.comp`; planets: `planet-cloud-shadow.comp`, up to 4 cascades, kept while the sun rests | one map a world | one a star, two at most |
| K12 | surfaces of authors | `ShadeAuthored`, `engine-surface-main.glsl:55`, calls `Light` once with `IsSun`, then for each lamp. 7 demo files read `lighting.Direct` or `lighting.Direction` by hand | | a call a star. Both fields stay, filled by the strongest |
| K13 | pictures from another process | `PortalCaptureLighting`, `portal/PortalExchange.hpp`, version 21 | one direction and colour | up to 4 rows, next version |
| K14 | flat sky | `environment.comp`: a picture by direction, disc painted in | | the `sky` pass draws the disc |
| K15 | places of planets | `TerrainPlanet::Position`: floats from the world's zero, not from its moving origin | never shifted. Shifted 10,000 times, a float at 1.5e11 m ends 606 km off, 0.0002 degrees `[M]` | `Star.Position` does the same |

**Counts** `[M]`. Shaders: surfaces and maps 17, water 12, clouds and fog 12, plants and far woods 9, air and sky 7, rays 4.

```sh
A='[Ss]unThroughAir|[Tt]oSun|AIR_SUN\b|AIR_LIGHT|Sun(Direction|Colour|Level|Highlight|Facing|Cascade|Tint|WideLit|Glitter|light|Through|Disc|Share|Scatter|Buried|Margin|Receiver)|sunl(evel|ight)|PictureSun|(lighting|pass|uniforms|frame|fallback|Rows)\.Direct(ion)?\.|\.Sun\b'
B='State->(Sun|Direct)\b|ighting(\(\))?\.Direct(ion)?\b|niforms\.Direct(ion)?\b|\blight\.Direct\b|ToSun\b|HeldSun|\bLightingOf\(|BorrowedSun|SunPlace|WideSunContent|SunCasters|SunTint|SUN_(HALF|DIRECTION)\b'
grep -rlE "$A" mono.engine/resources/shaders | wc -l # 61
grep -rlE "$B" mono.engine/*/src mono.engine/*/include mono.client/src mono.studio/src | wc -l # 67, and 144 in tests and benchmarks
grep -rlE "Lighting\.(ClockTime|GeographicLatitude|Brightness|SunColor)" builtin_demos | wc -l # 94
```

**Published** `[W]`. Unreal: "Two atmosphere lights are supported at any time" ([lights](https://dev.epicgames.com/documentation/en-us/unreal-engine/directional-lights-in-unreal-engine)),
and "multi-scattering is not evaluated for the second" ([sky](https://dev.epicgames.com/documentation/en-us/unreal-engine/sky-atmosphere-component-in-unreal-engine)).
Hillaire's model, which ours is, sums over any number of lights with one table
([paper](https://sebh.github.io/publications/egsr2020.pdf), equation 11). An even ball lights what faces it by the inverse square of the distance to its **middle**, whatever its size
([Frostbite notes](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf), section 4.7.2.2).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Are floats exact enough for a star at 1.5e11 m? | the whole model | the formula below, 32 bits against 64 | over 0.01 degrees: rows in two floats | `[M]` **yes**: at most 0.000007 degrees at 1.5e11 m, 0.00005 at 100 m |
| U2 | From where on are parallel shadow maps right? | when ST5 is needed | shade of a thing of height h, against a texel | nearer than that: ST5 | `[M]` from 1,024 h, **at every level alike**: 61 km for trees of 60 m, 1,024 km for mountains of 1 km |
| U3 | What does the second star cost in the march through the air? | the largest guess | ST3 begins with it: the march with 2 rows, `demo.planet.forest` | over 0.5 ms: second star at half the steps | `[G]` 0.35 |
| U4 | Does one star as a row slow old frames? | P1 | ST2, `just bench demo.planet.forest demo.lighting.courtyard` | over 0.1 ms: a build of each shader without the loop | open |
| U5 | Is a half as sharp second set enough for equal suns? | D6 | ST4, view `Two Suns` against `reference-trace` | error over 1.5 times that of the first star's shade: full set | open |
| U6 | Under a low star: how many pages end as the eye walks, and are 16 bits of depth enough? | near stars | ST5 counts pages at 5 m/s, star at 100 m and 1 km | over 200 pages a frame: six lamp faces from there on | open |
| U7 | How wrong is one shade of the own crown for the second star? | K10 | ST4: a tree between two stars against rays | over 4 of 255: second channel asked of extreme foliage | open |

## Model

**Rule:** all sunlight comes from rows of stars. A row says where a star stands as seen from the eye, and the way, strength and width of its light are worked out **at the place that is lit**.

```text
Star instances ----\
                    > StarSet (new), a world, doubles --eye--> 4 rows a view --> StarAt(row, place) (new) --> every shader
the clock, if none / \-> CPU: Star:GetLightAt(place) (new)
```

### One formula, near and far

A row is 9 numbers: `way` (3, unit, from the eye), `near` (1 over the distance, in doubles before it is rounded), `light` (3), `half` (sine of half its width), `fall` (whether strength follows distance).
For a place at `d` metres from the eye:

```glsl
vec3 to = row.way - d * row.near;       // the star's distance times this is the true way
// way = normalize(to); strength = 1 / dot(to, to) if it falls; width = half / length(to)
```

At 1.5e11 m `d * near` is nothing and light is parallel by itself. **No shader asks which case it has.** The clock's sun has `near` 0 and returns `way` untouched: old frames keep their bits.
Four rows are 36 of the 45 free numbers (K6); two bodies that stand before a star take 8 more. **No new slot, block or byte sent.** Passes with blocks of their own (clouds, fog, water, far woods) get the rows there.

**Which four.** `StarRowsOf` (new) sorts by strength at the eye, before air and ground. A star keeps its rank until another is 1.25 times as strong. Under 1/256 of the strongest, or past the fourth, its light joins the sky's by its height,
and its disc is still drawn, for up to 16 stars. More are ignored and named in Studio.

**Units.** `Brightness` means what `Lighting.Brightness` means: light on a surface that faces the star. Engine light 1 is 100,000 lux ([look and light](look-and-light.md)). With `FalloffDistance` it holds at that many metres.

### Day, night and eclipse

- Each surface turns away from each star by itself, so two bodies have their own day at once. Across Aurelia the way to a star turns by 0.0008 degrees at 1.5e11 m, 0.1 at 1e9 and 11.5 at 1e7 `[M]`.
- **Eclipse.** The processor picks (from `PlanetsOf`) up to 2 other bodies whose half shade can touch what is in view. The shader takes the share of one disc that another covers (the lens of two circles).
  A disc darker at its edge would differ by at most 0.04 `[M]`; [eclipse maps](https://cgvr.cs.uni-bremen.de/papers/cgf25/paper1037_CRC-1.pdf) `[W]` have that and need a texture, for which no slot is free.
- In the planet demo Khepri is 0.52 degrees wide from Aurelia and the star 0.53, so its shadow is 544 km in radius and leaves 3 % of the light in its middle. Aurelia is 1.9 degrees wide from Khepri: night at noon `[M]`.
- `Star.Sets` (new) fades a star out under the horizon of a flat world, or it lights walls from below. Off is for open space.

### Shadows

[Shadow pages](shadow-pages.md) draws and keeps them; here is who gets how much. All sets lie in **one image**, so one sampler still serves.

| rank | levels | texels a side | swaying levels | taps | memory, shown and still |
|---|---|---|---|---|---|
| first | 11 or 12 | 2,048 | 4 | 8 + 12 | 96 + 32 MiB, as planned there |
| second | 11 | 1,024 | 2 | 6 + 8 | 22 + 8 |
| third, fourth | 10 each | 512 | none | 4, hard | 10 + 4 together |

The image grows from 8,192 x 6,144 to 8,192 x 8,192 with the second star, and back 300 frames after it is gone. A star that is down or fully eclipsed for all in view gives up its maps.
The 384 and 512 pages a frame are shared, first star first. Stars that swap rank draw both sets anew, as after a camera cut.

| how near the star is | maps |
|---|---|
| 1,024 times the height of what casts, or more | parallel |
| nearer, and it stands over all that casts | the same levels, texels lie on a **fixed plane** seen from the star: a perspective matrix a level. Kept pages stay valid until the eye sees the star 20 degrees further round |
| among or under things | six faces of a lamp, first in the queue of lamps |

**Soft edges** come from the width in the row: a nearer star throws softer shade. **The planet's own night** is K7, for each star. **Clouds**, flat and round: a map each for the first two, the mean of cover for the others.
Coloured glass, light nets on a bed, light shafts, the own crown (K10): the first star alone, others plain. Contact and micro shadows: the first two. Water asks the maps for each star. Trees and far woods: levels to 8 km, past them the wood's own darkening, a term a star.

### Sky and air

One march through the air. Density is worked out once a step; each star adds its first scattering, the body's shade and two reads of the shared table (K8). So each sun reddens at its own dusk.
`OutdoorAmbient` is the sky under the strongest star overhead; the others add their share by strength. Night stars go out by the light of the whole sky. Automatic exposure (L4 of look and light) sees the sum; until then two equal suns are twice as bright.

### The star itself

The `sky` pass draws a disc for each star with the angle of its true ball, `asin(Radius / distance)`, darker and redder at its edge, in its colour, against the drawn depth: a moon before it covers it, and it covers one behind it. That is right at every distance outside the ball.
Its glow is bloom. Inside, the picture is its colour. A ball over 5 degrees wide lights past the edge of night by the tilted sphere of the Frostbite notes.

### Rivals

| rival | why it loses |
|---|---|
| a directional light instance with an index, as in Unreal | no origin; one night for all bodies |
| a very strong `PointLight` | a `Range`, six maps, no sky; at 1.5e11 m a texel of a face of 1,024 is 292,000 km |

## What an author touches

| `Star` (new), anywhere under `Workspace` | range | start | zero and junk |
|---|---|---|---|
| `Position` | 1e12 m each way, from the world's zero | where the clock's sun stands at 14:00, 1.496e11 m off | not a number: refused |
| `Radius` | 0 to 1e11 m | 0: 0.53 degrees wide from everywhere, or `sun.width` | a ball the eye stands in: all light |
| `Brightness` | 0 to 1,000 | 1 | 0: a dark disc, no light |
| `Color`, `Temperature` | colour; 1,000 to 40,000 K | white; 0: not used | clamped |
| `FalloffDistance` | 0, or 1 to 1e12 m | 0: the same everywhere | never brighter than at its own surface |
| `Shadows`, `Enabled`, `Sets` | on, off | on | |

```luau
local star = Instance.new("Star") -- (new)
star.Position, star.Color = Vector3.new(4e10, 1.2e11, 8e10), Color3.new(1, 0.93, 0.85)
star.Parent = workspace
local towards, share = star:GetLightAt(rootPart.Position) -- (new): the way to it, and 0 to 1 left by horizon and eclipse
```

`Star:GetLightAt` (new) runs on the processor in doubles, so a server may decide by it. It knows no clouds and no walls. A day of 24 minutes sent 20 times a second steps by 1/43 of the sun's width `[M]`.

**Studio.** A star is dragged over the dome of the sky at its distance, or by its own handles when near. "Make a Star of this sun" gives the same picture. A paint of the view says which star lights a pixel, by which map.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | `StarSet` (new) | every reader of `WorldLighting` | up to 16 stars, sanitized | `scene` | world is entered | one row of the clock |
| join | here | [shadow pages](shadow-pages.md) | rank, matrix kind, width. **Its lines that change:** `SunSeen` takes a star; "12 areas for the sun" becomes 16 for all stars; at most 264 MiB in place of 220; a turning sun counts for each star | they draw, we rank | each frame | first star only |
| join | here | [card scene](card-scene.md) | row 2 of its sights: 12 becomes 16, so rows 1 to 4 are 64 of 64 | they | each frame | processor lists |
| join | here | [many lights](many-lights.md) | a near star asks for six faces before its 32 lamps; when traced, its `PickLamp` always holds stars 2 to 4 | they | ST5, ST6 | - |
| join | here | [live light](live-light.md), [path light](path-light.md) | rows of `PlaceTable`; cubes add all stars up; "the sun stays a map" means all stars | they | in shaders | - |
| join | here | [light through things](../engine/LIGHT_THROUGH_THINGS.md) | the coloured sun shadow is that of the first star | they | in shaders | white |
| join | look and light | here | `sun.width` is for the clock's sun and stars of `Radius` 0; `Lighting.SunFrom` for the clock's sun alone | they | on change | 0.53 |
| link | star | its maps | instance, stamp | here | rank given | drawn anew |
| map | `Star` | save, wire, portal message (K13) | by name; version 22 | `scene`, `render` | on write | old ones: one row |

[Planets](../engine/PLANETS.md#decided) keep their rule: the ground stands still, the star moves. In [its demo](../engine/PLANETS.md) the row "Star" becomes a place.
Not touched: physics, gravity, sound, interface, `ViewportFrame`.

## What it costs

ms at 2560x1440. Column one: `demo.planet.forest` today, or a target of shadow pages. `[M]` from `.cache/bench/history.jsonl`, run of 2026-12-31 13:40, and pass files beside it. All that a star adds is `[G]`.

| part | 1 star | 2nd adds | 3rd adds | 4th adds | how it is settled |
|---|---|---|---|---|---|
| drawing maps | 0.83 `[M]`, target 1.0 | 0.40 | 0.20 | 0.20 | ST4 |
| reading maps, softness | target 0.4 | 0.25 | 0.10 | 0.10 | ST4 |
| surface light | 0.20 `[M]`, with today's maps | 0.05 | 0.05 | 0.05 | ST2 |
| sky and air | 0.60 `[M]`; 0.26 to 0.98 elsewhere | 0.35 | 0.35 | 0.35 | U3 |
| clouds, march | 0.06 to 1.2 `[M]` | 0.10 | 0.05 | 0.05 | ST3 |
| clouds, shadow map | 0.25 to 0.40 when drawn, 0.03 a frame at most `[M]` | the same | 0 | 0 | ST4 |
| water | 0.55 `[M]` | 0.10 | 0.10 | 0.10 | ST3 |
| plants, far woods | 2.98 `[M]` with all else in it | 0.05 | 0.05 | 0.05 | ST4 |
| eclipse, where one is | 0 | 0.02 | 0.02 | 0.02 | ST2 |
| **together** | **6.8 a frame** `[M]` | **1.35** | **0.92** | **0.92** | ST8 |

So 8.2, 9.1 and 10.0 ms with two, three and four stars. One that is down costs its surface term alone.
Traced frames: the first star keeps its own ray, the others share the ray of the lamps and cost noise. `reference-trace` sends every star a ray.
**Levers** for [frame budget](frame-budget.md), handed over in ST8: stars with maps 4, 2, 1; stars marched in the air 4, 2, 1, the others from the table alone. Browser: starts at 2.

## Placement

The processor owns `StarSet` (new), in doubles, and only it decides (`Star:GetLightAt` (new)). A property write marks it changed. Rows are made for each eye in view preparation, under 1 us for 16 stars `[G]`, and travel in the block of `PlaceRows`: 0 bytes more a frame.
Maps live on the card and are only shown; their table grows by 176 bytes a star when it changes `[G]`. Nothing waits for the card.

## Instruments

Counters where rows are made: `render.stars.rows` (new), `render.stars.mapped` (new), `render.stars.folded` (new), `render.stars.eclipsed` (new). Spans of shadow pages, one a rank. Shown by `just bench demo.planet.forest`.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `scene::Sun` (K2) | delete | tests place a `Star`; a search finds no name | ST1 |
| `WorldLighting::Direction`, `Direct`, `Renderer::SetSun`, `State->Sun`, `State->Direct` | replace by `StarSet` (new) and rows | count B falls to the makers | ST2 |
| the same fields in our own shaders | replace by `StarAt` (new) | rule `star-asked-once` (new) in `just source-check` | ST2, clouds, water and sky ST3, rays ST6 |
| the same fields in blocks authors can name (K12) | keep, filled by the first star | 7 demos draw as before | - |
| five widths (K9) | replace by the row; the two properties stay for the clock's sun | search | ST3, ST6 |
| clock and latitude solved for a direction (K5) | delete in `PlanetFlight` | P22 | ST7 |

The four `Lighting` properties stay as the maker of one row for worlds without a star. One path for light is left: clock or instance fills the rows, never both (D1).

## Slices

Each slice from ST1 to ST5 is shown by `just render-check "[stars]"` (new) and by what its row adds. "Equal" is by picture, to the byte.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| ST1, may begin now | the class, save, wire, script, Studio's drag. The first star's way at the eye drives all that the sun drives today | P1: 12 pictures of worlds without a star equal. P2: a star where the clock's sun stands at 14:00, same strength, within 1 of 255. P3: saved, loaded, joined late: the same numbers. P4: 10,000 origin moves leave the picture within 1 of 255 | `just test` | 0 ms | P1 fails for a reason not in K1 to K4: count again |
| ST2, after SP2 | rows, `StarAt` (new) in surfaces, ground, plants; night for each body; eclipse; width | P5: ways within 0.001 degrees of doubles for stars at 100 m, 1e7 and 1.5e11 m. P6: Aurelia and Khepri in one picture, each night edge right within 0.1 degrees. P7: 3 % of light left (2 to 5) under Khepri, 0 under Aurelia. P8: `star-asked-once` fails on a planted reader | `just source-check`, `just bench demo.planet.forest demo.lighting.courtyard` | 0.1 ms | U4 fails twice: two builds of a shader |
| ST3, beside SP3 to SP5 | up to 4 rows in air, sky, clouds, water, authors' surfaces, portal message; discs by depth; folding | P9: sky of two stars is the sum of two pictures with one each, within 1 of 255. P10: two equal stars at one place are one of twice the strength. P11: 5 stars light a grey ball within 5 % of all five added up. P12: a star of 0 costs 0 | `just bench demo.planet.twosuns` (new) | 0.65 for the second | U3 over 0.8: march the second at half the steps |
| ST4, after SP6 | a set of maps for each rank, cloud map for the second. Only now more than one star shines outside tests | P13: a post under two stars throws two shades that cross: each within 0.05 of rays. P14: a closed room gets nothing from 4 stars, and from 5 more only what `OutdoorAmbient` lets in today. P15: 0 pages at rest; ranks that swap: no pixel steps by over 8 of 255 but at an edge. P16: memory over one star is 44 MiB, and back | `just light-check TwoSuns` (new) | 1.35 for the second | U5 |
| ST5, after SP7 | near stars: plane maps, six faces, wide balls | P17: `LowStar` (new) in `Lighting`, a star 100 m over a map of 200 m: shades of posts are right within 0.5 degrees and 2 % of length. P18: the star sinks among houses: no frame with light through a wall | `just light-check LowStar` (new) | 0.2 ms over a far one | P17 fails twice: six faces for all near stars |
| ST6, after path light R2 and live light L2 | traced frames, probe bakes, cubes, reference | P19: each traced profile with 2 stars at most 1.3 times as far from the reference as with 1. P20: one star equal to before | `just light-check TwoSuns` (new) | 0.3 ms | noise over that: second star its own ray |
| ST7 | the acceptance scenes, D2, D5; the demo's eye for shade turns the star's `Brightness`; guide, skill, what is new | P21: walk below by hand. P22: `PlanetFlight` solves for no clock | `just test-pr`, `just skills-check`, `just docs-pages-check` | - | a view looks worse than today side by side |
| ST8 | three rounds of optimisation, lever rows to frame budget, prune this page | P23: the table of the goal, measured, or number and reason | `just bench demo.planet.forest demo.planet.flight demo.planet.twosuns` (new) | the goal | a round gains under 3 % |

**Place in v0.29.** ST1 stands alone and comes first: you can place your sun at once. ST2 follows SP2, which touches the same files. ST3 and ST4 run between SP3 and the rest of card scene, before many lights M4. ST5 waits for lamps as pages. ST6 closes the lighting row. If shadow pages slips, ST4 to ST6 slip too, and one star with a place still ships.

### Acceptance scenes

1. **One star, `demo.planet`.** `Star` at 1.496e11 m, `Radius` 6.96e8 m, where the clock's sun stood. The flight on `F` looks as today, within 2 of 255. View `Two Bodies` (new): Aurelia and Khepri from 90,000 km, both lit on the side of the star. View `Eclipse` (new): a dark spot some 1,100 km wide moves over Aurelia; in its middle the star is a thin ring.
2. **Two suns, `demo.planet.twosuns` (new).** A shore of Aurelia. A warm star of 1.5 degrees sinks into the sea, a small white one a third as strong stands 50 degrees up. Each palm has a long soft shade and a short sharp one. Two paths of glitter, red haze on one side alone, dark only where both shades cross.
3. **Low star, `LowStar`.** A ball 100 m over a small map. Shades fan out from it, also while it sinks between houses.

**The walk** (ST7). New place in Studio: a star is there. Drag it over the sky, then to 100 m, `Radius` 4. Add a blue one. Save, load, play, delete both: the clock's sun is back.

## Not doing

Moonlight and light off planets. Orbits, seasons, star catalogues (own line in `ROADMAP.md`). Gravity, heat, and a surface seen from near.
