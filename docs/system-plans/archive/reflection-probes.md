# Reflection probes, and probes you can see

**Status: built.** Branch: v0.28.0. Written and built on 2027-01-01. Guide: [BOUNCED_LIGHT.md](../../engine/BOUNCED_LIGHT.md).

Tags: `[C]` read in our code, `[M]` measured here, `[U]` asked for, `[G]` a guess with a probe.

## Goal

What shines indoors shows its room, also the part of it that is out of the picture, and an author sees in Studio where
every probe stands and what light it holds.

| budget | limit | scene, size, machine, build |
|---|---|---|
| probes alone, `ScreenSpaceReflections` off | 0.3 ms of the card | a glossy room over the whole picture, 1920x1080, RTX 4090, bench |
| probes with `Half` or `Full` | 0.1 ms more than without them | the same |
| a world without a baked reflection probe | nothing: no pass, no bytes | any |
| one picture | 0.8 MB at 256 | - |

Measured by `just bench suite.engine.render.bench.reflections` `[M]`: the probe alone 0.07 ms, four in one another
0.10 ms, and 0.02 to 0.03 ms beside `Half` or `Full`, which take 0.20 and 0.44 ms by themselves.

Real uses: a polished floor and a chrome ball in a house, a wet corridor, a car in a garage.

## Rule

**A probe says what stands round it, and never what the sky is.** Where a ray of the bake met nothing, the picture is
empty, and the frame puts in the sky of that moment. So a window keeps the day or night of the clock without a new bake.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | baked light probes | `LightProbeVolume`, `raytrace/ProbeBake.cpp`, `nodes/BounceNodes.cpp` | matte light, 8 by 8 ways a probe `[C]` | a turned box read them by the wrong sides, mended here. They cannot mirror a room: 64 ways are 25 degrees apart |
| K2 | screen reflections | `ssr-trace.comp`, `nodes/ReflectionNodes.cpp` | a ray that leaves the picture takes the sky, indoors too `[C]` | takes the probe first |
| K3 | when they are off | `OverpaintIdle` in `ScenePasses.cpp` | the node rests, nothing reflects `[C]` | it runs for a probe alone, with no march |
| K4 | rays from probes | `FromProbe` in `path-trace.comp`, `TraceProbes` | tiles of 8 by 8 ways `[C]` | a tile of any side, and ways that meet nothing left empty |
| K5 | the bake in Studio | `LightProbeBaking.cpp`, `LightProbePanel.cpp`, tool `bake_light_probes` | a queue, one undo step each `[C]` | takes both classes |
| K6 | pictures on a client | `ContentDemand.cpp` | asks for `Baked` `[C]` | the new row too |
| K7 | what Studio shows of probes | `LightProbePanel.cpp` | their count as text, nothing in the view `[C]` | orbs and boxes |

## Unknown

| # | question | matters because | probe | answer |
|---|---|---|---|---|
| U1 | how near does a box come to the traced room? | the reason to have it | a mirror room, picture against `TracedTruth` | error as displayed, without and with: mirror 0.253 and 0.083, brushed metal 0.253 and 0.087, lacquer 0.129 and 0.039, satin 0.101 and 0.029 `[M]` |
| U2 | is the flat light a metal keeps too much beside its reflection? | screen reflections already add to it | the same room, a metal mirror | yes: the mirror gave 1.49 where rays say 1.20. Now metal in a box gives up its flat and bounced light, in the last pass of `bounced-light`: 1.22 `[M]` |
| U3 | how long does a bake at 256 take? | an author waits for it | the test's room, and the demo's in Studio | 0.5 s at 128 in the test, 3 to 4 s at 256 in Studio, 0.06 s of it for the blurred copies `[M]` |

## Model

`ReflectionProbe` is an instance with a place, beside `LightProbeVolume`:

| property | default | range | |
|---|---|---|---|
| `Size` | 16, 8, 16 | 0.25 to 10000 | the room, from wall to wall. Reflections are drawn as if on its sides |
| `Offset` | 0, 0, 0 | inside the box | where it looks from, off the middle, when something stands there |
| `Resolution` | 256 | 64, 128, 256, 512 | texels along a side of the picture |
| `Intensity` | 1 | 0 to 16 | |
| `Fade` | 0 | 0 to 10000 | metres inside the sides over which it comes in |
| `Baked` | none | | the picture |
| `Enabled` | true | | |

The picture is one octahedron and its blurred copies side by side, each for a roughness, RGBA half floats: light in the
colour, and in the alpha how much of that way met something. A read mixes two copies.

Where boxes overlap the smallest counts first. 16 a world, 4 a view, as light probes. What is lit is asked for a hand's
width in front of the surface, so the outside of a wall does not take the room behind it.

Rivals: a cube drawn by the rasteriser knows no bounced light and needs six views and a second look; distances in the
picture in place of a box follow any room, but tear at the edges of furniture. Reopen the second if boxes look wrong in
rooms that are no boxes.

## Orbs

Drawn by the `adornments` node, so they cost a client nothing. One draw a volume, places worked out on the card, nothing
sent when the camera moves. Light probes show the light each way gives a surface; ones inside of something are red; ones
without a picture are grey. A reflection probe is a mirror ball. Studio shows those of what is selected, and all with
`View > Viewport Diagnostics > Baked Probes`.

## Joins

| joins | owner | how |
|---|---|---|
| the world and the frame | `ReflectionProbeStateOf`, called by `FoldReflectionProbes` for each view | the frame holds a copy: a probe that goes away in a tick takes nothing from a frame under way |
| the box and `Baked` | the instance | a link by content id. A picture that is not here yet, is missing or has another shape counts as no probe |
| probes and screen reflections | the `reflections` node | one pass: what the march met, then the smallest box round the place, then the sky |
| probes and flat light | the last pass of `bounced-light` | metal in a box loses its flat and bounced light by how much the box counts there. Metal rougher than 0.6 keeps it, since it reflects nothing |
| probes and the sky | the frame | the alpha of the picture says how much of a way met something, and the sky of the moment fills the rest |
| the bake and light probes | the queue in `LightProbeBaking.cpp` | one queue of both kinds. Every picture sees the light the others held before |
| Studio and the view | the lists `LightProbeOrbs` and `ReflectionProbeOrbs` of a view | filled anew for each frame, empty in a client |

## Placement

| data or work | where | when |
|---|---|---|
| the traced picture and its blurred copies | the card for rays, then the processor | once, at a bake |
| the picture | a texture of the card | from its arrival until no view has asked for it |
| which boxes a view uses | processor, `ReflectionBoxesFor` | each frame, at most 16 looked at and 4 kept |
| the reading | one draw over the picture in the `reflections` node | each frame that has a probe or a march |

All of it is only shown. No tick reads it.

## Instruments

`render.reflections.probes` counts the boxes read in a frame, and the `reflections` node has its own time on the card.
`suite.engine.render.bench.reflections` measures seven ways by turns, and prints the time of the blurred copies.

## Goes away

Nothing: `LightProbeVolume` keeps matte light, and screen reflections keep what the picture shows.

## Slices

| # | what | done when | stop when |
|---|---|---|---|
| P1 | tracer tiles of any side, bake, blurred copies, reading in `ssr-trace.comp` | `test_render '[reflection-probes]'`: error against the traced room at most half of that without. U1 to U3 answered | a box is no better than the sky in a square room |
| P2 | class, properties, save, wire, limits, client demand | `test_scene '[probes]'` and `test_client '[contentdemand]'` pass, junk is refused | - |
| P3 | Studio: bake, undo, tool, orbs and boxes | `test_studio '[bounced]'` bakes both kinds, `test_render '[probe-orbs]'` sees a red cheek beside a red wall | - |
| P4 | demo, guide, skill, API text, bindings | the house has two probes, and `just bindings-check`, `just components-check` and `just docs-pages-check` pass | - |
| P5 | cost against the budgets | `just bench suite.engine.render.bench.reflections` | over 1 ms alone: one box a view |

## Not doing

- Glass, water and particles read probes. They keep the sky, as they keep the flat light beside light probes.
- Traced frames read probes. Their rays see the room.
- Pictures with distances in them, made anew while a game runs, or blended from two times of day.

## Decisions for you

None open. What was asked is what "light probes" as a new item should be, since `LightProbeVolume` was there: reflection
probes, baked with the same button `[U]`, and orbs in Studio that show what each probe holds `[U]`.
