# Render additions: what a detailed picture still lacks

**Status: decided, for v0.29, not started.** Branch: harden. Checked against `3c2ed6896` on 2027-01-02. Nothing here is built.

Tags: `[U]` the user said it, `[C]` read in code, `[M]` counted here, `[W]` from the web, `[E]` worked out from the others,
`[G]` guess with a probe in Unknown. **Every limit in ms or MB is a target** until slice R1 measures it.

## Goal

A plain crate, wall or machine looks made and used: its edges catch light, its paint is worn where hands touch it, dirt sits in
its corners and plates meet in seams, with no model made for it `[U]`.

**The blunt answer.** Of the 21 things asked for, 9 are here, 9 are here in part, and 3 are missing: edge wear, micro-bevels and
panel seams. All three fail for one reason: **no material can ask how far a point is from an edge** (two built-in looks can, K1). That is the heart of this
plan. Much of what is here is also switched off until a world asks, and few ask: of 119 demo folders, 6 name contact shadows, 5 depth of
field, 2 bounced light and 1 a `MaterialLayer` `[M]`.

### The list against the engine

| asked for `[U]` | today `[C]` | verdict | who does the rest |
|---|---|---|---|
| PBR materials | `scene/materials/SurfaceAppearance.hpp:36`. No clear coat or brushed metal | have | - |
| surface imperfections | by hand: a map, a graph, or a `MaterialLayer`. The stock layers are only `Wet` and `RainDrops` (K4) | **part** | R3 |
| normal maps | on parts, decals and ground. A second, finer map is only blended in a bake | have | [packed PBR](extreme_packed_pbr.md), P4 `DetailMap` (new) |
| weathering | `SurfaceWetness`, painted masks, tiled decals. Nothing finds foot, corner or top by itself | **part** | R3 |
| edge wear | one demo's own kit | **missing** | R2, R3 |
| decals | `ProjectedDecal`: colour, normal, roughness, metal, glow, tiling | have | - |
| HDRI lighting | six 8 bit faces, no reader for `.hdr` | **part** | [look and light](look-and-light.md), L5 and L6 |
| contact shadows | of the sun only | **part** | R8 |
| ambient occlusion | 12 samples in 0.65 m, one fixed reach (K7) | **part** | R7 |
| bounce light | `Lighting.BouncedLight`, baked probes, rays | have | [live light](live-light.md) takes it past the screen |
| rim lighting | by hand in a graph | **part** | look and light, L9 |
| subsurface scattering | `Scattering`, `ScatterMap`, light through thin parts | have | faces: see Not doing |
| volumetric light | `FogVolume` with lamps and their shadows. The sun ignores walls (K9) | **part** | [shadow pages](shadow-pages.md), SP9 |
| micro-bevels | none on a `Part`; two demos build them in Luau | **missing** | R1, R2 |
| panel seams | the same | **missing** | R4 |
| silhouette detail | models, fur shells | **part** | [parallax and relief](parallax_occlusion.md), its fine mesh; R5 for machines |
| procedural clutter | `MaskService:Scatter`, scatter, plants. No parts for a machine or a desk | **part** | [placement graph](procedural-generation.md#part-b-placement-graph) for rules; R5 for the things |
| ACES tone mapping | fixed curve, `shaders/tonemap.frag:15` | have | other curves and grades: look and light, L2 |
| depth fog | `FogEffect`, line or haze. No height | have | R6 adds height |
| subtle bloom | `BloomEffect`, one width | have | - |
| depth of field | 24 samples, one layer (K8) | have | R9 makes it good |

Nothing sets all of it at once. That is a `LookProfile` (new) of look and light, used in R10.

Real uses: the Space Demo (`DerelictKit`, 33 scripts name it `[M]`), Rally (`RallyBody`), and any game built of plain parts.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| B1 world that uses none of it | 0 ms, 0 bytes, equal pictures | all demos | - |
| B2 bevels on every block in view | 0.05 ms card | `DetailRoom` (new), 1920x1080, RTX 4090, `release` | none |
| B3 five layers of wear | 0.25 ms card, 2 MB | the same | the kit's shader, not measured |
| B4 edge map of one mesh | 50 ms in the background at 512, 1.4 MB kept with mips `[E]` | 5,000 triangles | none |
| B5 ambient occlusion | no dearer than today plus 0.1 ms | the same | R1 measures |
| B6 depth of field at 12 pixels | 0.3 ms card | the same | R1 measures |

## Decisions for you

Settled on 2027-01-02: the user took the recommended answer to all four, and put all slices in v0.29 `[U]`.

| # | question | decided | otherwise |
|---|---|---|---|
| D1 | May old worlds get bevels and wear by themselves? | no. Both start at 0. One sample material in the template for new places has a radius of 4 mm | every wall built of several blocks shows its joints at once |
| D2 | Are micro-bevels light only, or real triangles? | light only. A bevel of 5 mm is under a pixel past 4 m (1080 lines, 70 degrees) `[E]`, and the outline cannot show it | 44 triangles a box where 12 stand, and a new mesh for each size |
| D3 | Where do the clutter and machine shapes come from? | the Space Demo's kit, moved to `builtin_demos/shared` and made general | new models: licences and download size |
| D4 | Better ambient occlusion changes every world that has it on. Take it? | yes, as a third level beside `Full` and `Half`, and only the template asks for it | old demos must all be judged again |

Assumed, say if wrong: widths are metres, not shares of a part; wear is the same on every machine but decides nothing in a game.

## Known

Shaders are in `mono.engine/resources/shaders/`, the rest in `mono.engine/`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | flat edge distance | `engine-look.glsl:156`, `LookFlatEdge` | distance to a face's rim from its 0 to 1 UVs, in two looks only `[C]` | becomes the shared edge function |
| K2 | UVs of a block | `assets/src/Builtin.cpp:227`, `:270` | each face has its own four corners and 0 to 1 UVs `[C]`, so K1 works on any block with no new data | wedge, corner wedge and cylinder to be checked (U1) |
| K3 | curvature map | `imagegraph/src/MeshMap.cpp:107` | one number **a vertex**, spread over the triangle `[C]`. All 8 corners of a crate bend alike, so its whole face reads as edge `[E]` | kept for round things. A new map measures distance |
| K4 | stock layers | `scene/src/content/Shaders.cpp:266` | `Wet` and `RainDrops`, by name, no instance needed `[C]` | five more |
| K5 | layer stack | `scene/include/engine/scene/materials/MaterialLayers.hpp:66` | order, mask, blend by height, 8 live and the rest baked `[C]` | nothing |
| K6 | material read in three places | `gbuffer.frag`, `surface-shading.glsl`, `engine-surface-main.glsl` | G-buffer, forward and authored surfaces `[C]` | one include for the bevel in all three |
| K7 | ambient occlusion | `ssao.frag:53`, `render/src/SsaoSettings.hpp:6` | 12 samples on a spiral with a white noise turn, reach 0.65 m `[C]` | R7 |
| K8 | depth of field | `dof.frag:16` | 24 samples at full size. A sharp thing keeps its edge when what stands before it is blurred, since a focused pixel leaves early `[C]` | R9 |
| K9 | sun in fog | `volume.frag:155` | dimmed by the volume itself, never by a wall `[C]` | shadow pages |
| K10 | shine far off | `highlight.glsl:38` | widened by the sun's disc only. Nothing widens it where normals turn within a pixel `[C]` | R1. Packed PBR does it for map mips only |
| K11 | numbers of a material | `render/src/RenderTypes.hpp:259` | added at the end of `LightingUniforms`, the offset held by a check `[C]` | one `vec4` more |
| K12 | the kit that does it all | `builtin_demos/Space Demo/libraries/DerelictKit/` | bevels with a wear value on each corner, grime, vents, pipes, panels: 3,889 lines of Luau `[M]` | R5 |
| K13 | lessons of the kit | its `Surfaces.luau:136` | paint leaves about a fifth of an edge, in stretches, and bare metal is told by its gloss. Much brighter than the paint, a box "looks outlined in chalk" `[C]` | the start values of R3 |
| K14 | contact shade | `contact-shadow.glsl:32`, `ContactLit` | takes any way to a light, called for the sun alone `[C]` | R8 |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | which built-in shapes have UVs fit for K1 | R1 without a bake | paint the distance in red on all five shapes at sizes 0.1, 1 and 20 m | a shape off by over 1 mm gets a baked edge map | open |
| U2 | do UV derivatives make speckles at the rim of a face | bevels live right there | 100 blocks at slants of 5 to 85 degrees, drawn against real 44 triangle boxes | over 2 % of pixels off by 10 of 255: pass the part's size and place instead | open |
| U3 | how many demo meshes have UVs that overlap | such a mesh cannot hold an edge map | count over the meshes of all demos | over a third: distance goes into a vertex channel, with cuts beside edges | open |
| U4 | cost of five layers | B3 | R3's stack as one shader, full screen | over 0.25 ms: one shared noise picture of 512, as the kit has | open |
| U5 | does the path traced profile read surfaces through K6 | a still must match the live view | render `DetailRoom` under `PathTraced` and drawn | hard edges there: said in the guide, and handed to [path light](path-light.md) | open |
| U6 | does today's occlusion dim reflections as well | dull metal glows in corners | a metal ball in a corner, occlusion on and off | no: R7 does | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | mesh, its content hash | edge map | distance to the nearest sharp edge in mesh units, signed: out is above 0, hollow below, and the way to it | `imagegraph`, as a new kind of `image.mesh_map` | first use, in the background | no bevel and no wear until it stands |
| join | edge distance | bevel, wear, grime, seams | metres, after the part's scale | one include (K6) | each pixel | 1 m: far from any edge |
| join | bevel | specular width | how much the normal turns in a pixel | surface pass | same pass | plain roughness |
| join | layers | wetness | wear first, water over it | `Order` of K5 | compose | as today |
| takes | [packed PBR](extreme_packed_pbr.md) | R3 | `DetailMap` for the fine grain of a material | that plan | load | layers use arithmetic noise |
| takes | [placement graph](procedural-generation.md#part-b-placement-graph) | R5 | rows that say where a thing stands | that plan | its tiles | the kit's own `Cover` |
| gives | R6, R9 | [look and light](look-and-light.md), [cameras](camera-and-feel.md) | fog height as a channel; blur that lens numbers drive | this plan makes the passes, they name the numbers | after R6, R9 | the effects' own properties |
| yields | R7 | [live light](live-light.md) | where its rays answer, screen occlusion is left out | live light | per view | both would darken twice |

Not touched: physics, sound, replication beyond properties, terrain layers, plants, water.

## Model

**Rule:** a look asks how far the nearest edge is, in metres, and whether it sticks out or goes in. Nothing under 2 cm becomes triangles.

So a new case answers itself. Chipped paint: near an outer edge. Dust in a corner: near an inner one. A gap of 8 mm between plates is a
pattern in the surface; a vent that stands out 5 cm is a shape of R5.

```
blocks: UVs (K1) ----\
                      +--> metres to the edge, out or in --> bevel normal --> wider shine where it turns fast
meshes: edge map ----/                                   \-> layers: EdgeWear, Grime, Dust, Streaks, Smudges, Panels
```

- **Bevel.** `EdgeRadius` (new), a property of `Material`, in metres, 0 to 0.1. Within it the normal turns toward the neighbour face, 45 degrees at the rim, as Blender's
  [bevel node](https://docs.blender.org/manual/en/4.2/render/shader_nodes/input/bevel.html) does `[W]`. Where the radius is under a pixel it fades into roughness.
- **Shine.** Roughness rises by how far the normal turns in a pixel, after
  [Kaplanyan and others](https://research.nvidia.com/publication/2016-06_filtering-distributions-normals-shading-antialiasing) `[W]`, in drawn frames, only where a bevel is set.
- **Layers** are stock modules (K4), so a maker copies one and changes it. All measure in metres and vary by the part's place, so two crates differ.

| layer | where it lies | first numbers |
|---|---|---|
| `EdgeWear` (new) | outer edges, in stretches, never all round (K13) | `width` 0.012, `amount` 0.2, `bare` colour and metalness |
| `Grime` (new) | inner edges and the foot | `reach` 0.15, `amount` 0.5 |
| `Dust` (new) | faces that look up, less at their rims | `amount` 0.4 |
| `Streaks` (new) | down walls from upper edges | `length` 0.8 |
| `Smudges` (new) | roughness alone, everywhere, faint | `amount` 0.15 |
| `Panels` (new) | a grid of plates with a seam | `size` 1.2 by 0.6, `gap` 0.006, `screws` 4 |

Rivals: real bevels (a mesh a size, and batches of blocks break up); edges found in the finished picture (thick far off, and swims when
the eye moves); only painted maps (each thing by hand, which is today).

```luau
local steel = Instance.new("Material")
steel.EdgeRadius = 0.004
steel.Parent = crate
for order, name in { "Panels", "Grime", "EdgeWear", "Dust" } do
	local layer = Instance.new("MaterialLayer")
	layer.Shader, layer.Order = name, order
	layer.Parent = crate
end
```

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| bevels on single things | crates, doors, machines | on walls and floors of many blocks | each joint shows a groove |
| [horizon search](https://research.activision.com/publications/archives/practical-real-time-strategies-for-accurate-indirect-occlusion) for occlusion | 0.5 ms on a PS4 at 1080p `[W]` | more samples of today's | noise falls with the root of their number |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| `EdgeRadius`, layer numbers | material uniform (K11) | the property's writer | 0 still | shown |
| edge maps | card, two channels, 16 bit, 512 | content hash of the mesh | 0 after load | shown |
| near blur, half size | card, only while the effect is on | the frame | 0 | shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| edge map bake | background lane, as other mesh maps | nothing in the frame | a mesh |
| bevel, layers | surface pass | nothing | a pixel |
| occlusion, blur, lamp contact | graphics queue | depth of this frame | a view |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `render.edge_maps_made` (new), `render.edge_maps_refused` (new) | bake lane | count | bakes once; overlapping UVs are named in the log |
| spans of the surface pass, `ssao`, `dof` | GPU frame graph, which has them | ms | B2, B3, B5, B6 |

Cost off: none, a material without a radius takes today's shader path. Report: `just bench demo.detailroom` (new), all off and all on in turns.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| body of `LookFlatEdge` (K1) | replace by the shared function, name kept | same pictures of `engine.Outline`, `engine.Charge`, `engine.NeonOutline` | R1 |
| `WORN` shader of `DerelictKit` | keep: it shades its own corner values | - | - |
| shapes of `DerelictKit` | move to the shared library, the demo calls that | 6 shots of the film, equal | R5 |
| `dof.frag` of one layer | replace | pictures at radius 6 | R9 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| R1 | `DetailRoom` with each part on a key; edge function for built-in shapes; `EdgeRadius`; wider shine | P1: unset, equal to the byte. P2: against real bevelled boxes, under 2 % of pixels off by over 10 of 255. P3: a turning crate at 20 m has no pixel that jumps by over 40 of 255 between frames | `just test-pr` | B2 | U2 fails both ways |
| R2 | `edge` kind of `image.mesh_map`, baked by itself when a mesh has a radius or an edge layer | P4: an L-shaped block: out and in right at all 18 edges, within 1 texel. P5: a second start bakes 0 | `just test` | B4 | U3 over a third and the vertex channel over 20 % more corners |
| R3 | `EdgeWear`, `Grime`, `Dust`, `Streaks`, `Smudges` | P6: a fresh judge, told nothing, calls the crate used in 8 of 10 pairs. P7: 20 equal crates, no two alike. P8: no wear on a ball | `just bench demo.detailroom` (new) | B3 | B3 missed by 3 times |
| R4 | `Panels` with seam, shade in the seam, screws | P9: seams run on round a box's corner within 2 mm. P10: no shimmer: as P3 | `just test-pr` | 0.05 ms | seams break on cylinders: blocks and edge maps only, said so |
| R5 | `DetailKit` (new) in `builtin_demos/shared/libraries`: vents, pipes, plates, cables, and 12 small things for desks and floors. In Studio, `Settle` (new): chosen things fall by physics and stay as placed | P11: 200 things settle in under 5 s, none deeper than 1 cm in another. One undo brings all back. P12: the film's 6 shots equal | `just test`, `just demo-check` | 0 ms in play | a thing in 20 never rests: cut off at 5 s, counted |
| R6 | `FogEffect.Height` (new), `FogEffect.HeightFalloff` (new) in `fog.glsl` | P13: unset, equal. P14: 1,000 rays against a march of 1,000 steps: within 1 %. No seam between ground, water and plants | `just test-pr` | 0.02 ms | planets: off there, height is not one way |
| R7 | occlusion by horizon search as a third level of `Lighting.AmbientOcclusionQuality`, old levels unchanged (D4), reach `Lighting.AmbientOcclusionRadius` (new), and its share for reflections (U6) | P15: mean error against path traced occlusion in 5 rooms at most half of today's | `just test-pr` | B5 | gain under 20 % |
| R8 | contact shade for the 2 strongest lamps in a pixel | P16: a cup 1 cm over a table under a lamp has shade that meets its foot. Lamps past 2 cost 0 | `just test-pr` | 0.15 ms | over it: one lamp |
| R9 | depth of field: near blur over sharp edges, half size, round or 5 to 9 sided | P17: a post 1 m off before a sharp wall: its blur reaches past its outline by the full radius. P18: a small lamp behind keeps its light within 3 % | `just test-pr` | B6 | flicker on thin things as P3 |
| R10 | demo tour, skill rows, guide, one profile that turns all of it on, three rounds of speed | each round takes 3 % off a budget row | `just bench demo.detailroom` (new) | all: 0.9 ms | a round under 3 % |

R2 to R4 need R1. R5 to R9 stand alone. R10 needs L2 of look and light for the profile, or sets the properties by script.

**R1 to R4.** Actors: a part, its material, its layers. `EdgeRadius` 0 to 0.1 m, held at 45 % of the thinnest side; not a number counts as 0. The walk: new
place, one block, set a radius, add three layers in Properties, stretch the block: bevel and seams keep their size in metres.

## Not doing

- **Skin for faces**, with light spread over the picture. `Scattering` serves wax, leaves and snow. Reopen with a close human face in a demo.
- **Clear coat and brushed metal.** The G-buffer has no free channel `[C]`. An authored `Light` function can do both today. Reopen with a car as hero.
- Lens flares, other tone curves, panoramas, rim light, shafts of sun, relief: owned by the plans named in the first table.
- Cutting holes and real chips into meshes.

## Changed from the note

| the list said | here | why |
|---|---|---|
| 21 things, side by side | 9 slices of work and one of speed | 9 exist, and 5 of the rest have a plan that does all or most of it |
| edge wear, bevels, seams apart | one edge distance | they ask the same question |

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| wear from the curvature map as it is | a crate has 8 places, all alike (K3) `[E]` | no edge to be found on flat things | meshes come finely cut |
