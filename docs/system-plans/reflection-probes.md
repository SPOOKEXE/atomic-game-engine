# Reflection probes, and probes you can see

**Status: being built.** Branch: v0.28.0. Written on 2027-01-01.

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

Real uses: a polished floor and a chrome ball in a house, a wet corridor, a car in a garage.

## Rule

**A probe says what stands round it, and never what the sky is.** Where a ray of the bake met nothing, the picture is
empty, and the frame puts in the sky of that moment. So a window keeps the day or night of the clock without a new bake.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | baked light probes | `LightProbeVolume`, `raytrace/ProbeBake.cpp`, `nodes/BounceNodes.cpp` | matte light, 8 by 8 ways a probe `[C]` | nothing. They cannot mirror a room: 64 ways are 25 degrees apart |
| K2 | screen reflections | `ssr-trace.comp`, `nodes/ReflectionNodes.cpp` | a ray that leaves the picture takes the sky, indoors too `[C]` | takes the probe first |
| K3 | when they are off | `OverpaintIdle` in `ScenePasses.cpp` | the node rests, nothing reflects `[C]` | it runs for a probe alone, with no march |
| K4 | rays from probes | `FromProbe` in `path-trace.comp`, `TraceProbes` | tiles of 8 by 8 ways `[C]` | a tile of any side, and ways that meet nothing left empty |
| K5 | the bake in Studio | `LightProbeBaking.cpp`, `LightProbePanel.cpp`, tool `bake_light_probes` | a queue, one undo step each `[C]` | takes both classes |
| K6 | pictures on a client | `ContentDemand.cpp` | asks for `Baked` `[C]` | the new row too |
| K7 | what Studio shows of probes | `LightProbePanel.cpp` | their count as text, nothing in the view `[C]` | orbs and boxes |

## Unknown

| # | question | matters because | probe | answer |
|---|---|---|---|---|
| U1 | how near does a box come to the traced room? | the reason to have it | a mirror room, picture against `TracedTruth` | open |
| U2 | is the flat light a metal keeps too much beside its reflection? | screen reflections already add to it | the same room, a metal floor | open |
| U3 | how long does a bake at 256 take? | an author waits for it | the test's room | open |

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
`View > Viewport Diagnostics > Probes`.

## Slices

| # | what | done when |
|---|---|---|
| P1 | tracer tiles of any side, bake, blurred copies, reading in `ssr-trace.comp` | `just test` of `engine.render.reflectionprobegpu`: error against the traced room at most half of that without. U1 to U3 answered |
| P2 | class, properties, save, wire, limits, client demand | scene and client suites pass, junk is refused |
| P3 | Studio: bake, undo, tool, orbs and boxes | `studio.lightprobebaking` bakes both, and `engine.render.probeorbs` sees a red cheek beside a red wall |
| P4 | demo, guide, skill, API text, bindings | the house has a probe, `just bindings-check`, `components-check`, `docs-pages-check`, `skills-check` pass |
| P5 | cost against the budgets | the table above, on the card |

Not in it: glass, water and particles keep the sky, as they keep the flat light beside light probes. Traced frames do not
read probes, since their rays see the room.
