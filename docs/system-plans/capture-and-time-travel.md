# Frame capture, freezing and time travel plan

**Status: being built for v0.29 since 2027-01-02.** Checked against `6af6bc6b6` on 2027-01-02. Tags as in the
[terrain plan](terrain-system.md).

## Goal

A picture is wrong on somebody's machine. They press one key, send a file, and another machine draws the same wrong picture from it, pass
by pass, without the game. And in Studio a running world can be stopped in parts, wound back, looked into at any tick, and stepped.

| budget | limit | scene | today |
|---|---|---|---|
| capture off | 0 calls more than one branch a frame | any | - |
| capture of 1 frame | under 2 s, size in the report | `WildForest` | none |
| replay twice | equal bytes in every stage that is not listed with a reason | each built-in demo | not known, U1 |
| history off | 0 | Studio Play | - |
| history on | 2 ms a tick on the world's thread, 512 MB, at least 60 s | `SurvivalIsles` in Play | none |
| a seek | 250 ms to see the world at a tick | the same | none |

## Known

| # | part | where | what it means here |
|---|---|---|---|
| K1 | the renderer's door | `Renderer::Render`, `render/src/RendererViews.cpp:804`; `View`, `render/include/engine/render/View.hpp:329` | nearly plain data, borrowed. Several calls make one frame |
| K2 | what goes round it | `mono.client/src/Client.cpp` near `:5078`, `:5092`, `:5562` to `:5632`; `ClientContent.cpp:709`, `:756` | meshes, pictures, shaders, pipeline, water, wetness, clocks, interface |
| K3 | every stage as a file | `render.probe`, `render/src/diagnostics/RenderStageProbe.hpp` | the comparison exists |
| K4 | counters and times a pass | `RenderCounterReader`, `RenderPassTimes`, `pipeline/PipelineReaders.hpp:84` | the same |
| K5 | a renderer without a window | `render/tests/RenderFixture.hpp`, `RenderImageComparison.hpp` | most of a replay program |
| K6 | a whole store as bytes | `Store::Save`, `ecs/include/engine/ecs/Store.hpp:2599`; `Universe::SaveWorld`, `world/include/engine/world/Universe.hpp:834` | refuses a store that has one component without a writer, `ecs/src/Snapshot.cpp:421`. 20 have none |
| K7 | one tick of a stopped world | `Universe::StepPaused`, `Universe.hpp:603` | not in Studio's own buttons |
| K8 | a recording | `world/include/engine/world/Recording.hpp:61` | forward only, same build, scripts from the top |
| K9 | the run loop of systems | `ecs/src/Scheduler.cpp:706` | no switch. Physics has its own, `SetPhysicsPaused` |
| K10 | panels show a world by its id | `ViewportWorld`, `mono.studio/include/studio/Editor.hpp:6813` | a past moment has to be a world |

Paths without `mono.` are under `mono.engine`.

## Unknown

| # | question | matters because | probe | settles |
|---|---|---|---|---|
| U1 | do two headless runs of one list of views give equal bytes a stage? | the whole comparison | the same static view twice through the probe, then one with history | noise: name its source and seed or list it |
| U2 | does a busy Play world save at all, and how long does it take? | history | `SaveWorld` on 6 demos after 10 s, count refusals, bytes, ms | over 2 ms: copy columns on the thread, pack on a worker |

## Decisions, settled

| question | taken |
|---|---|
| command capture of the card? | no. RenderDoc does it, and a fix in C++ could not be tried on it |
| may one change the past? | no. One may go on from it, with scripts started anew |
| is a frozen group part of the saved world? | never |

## Joins

| from | to | what crosses | owner | if missing or stale |
|---|---|---|---|---|
| client, Studio, render cameras, doorways | capture | each call of the renderer with copies | `render` | the call is named in the head as not recorded |
| capture | asset store | bytes by hash | the file holds them | refused, named |
| groups | physics, cloth, weather | "frozen now" | the scheduler; physics keeps `SetPhysicsPaused` | - |
| snapshot | wormholes, particles, deformers | each says saved, made again or left out | the module of the component | the check of the build fails |
| history | change marks of the store | changed columns, read before marks are cleared | `world` | a whole snapshot is taken |
| past world | panels, viewport, control port | a world id and "may not be written" | Studio | - |
| history | [time volumes](../engine/LOCAL_TIME.md), breakpoints, prints | tick numbers | Studio | - |

Not touched: what goes over the network, sound devices, the data factory (it gains the contract and keeps its own session).

## Placement and instruments

Columns are copied on the world's thread, packed and hashed on a worker. Spans `history.copy`, `history.pack`, `history.seek`, `framecap.write` (new, all). Studio shows
MB, ticks held and ms a tick beside the time line.

## Model

**Rule: a capture holds what the renderer was told, never what it decided. A snapshot holds what a world is, never what a program does with it.**

**Frame capture.** `.framecap` (new): a head (version, build, card, driver, flags, sizes), a pack of resources by name and hash, then for 1 to 64 frames each
call in its order with its inputs copied, then optional stages and counters as they came out. Names go as text. Everything in it is checked on reading. A
program `framereplay` (new) in `mono.tools` draws it: `--probe DIR`, `--compare DIR`, `--stage NAME`, `--cold`. It uses today's C++, so a fix can be
tried on the file. Commands of the card are not recorded: RenderDoc does that, and a replay of old decisions cannot try a fix.
What it cannot show is written into its head: history older than its frames, pools that the card owns, script compute, the window.

**Freezing.** A system gets a `SystemGroup` (new) when it is registered: physics, scripts, animation, effects, cloth, water, weather, streaming, sound,
other. A mask on the scheduler leaves groups out of the run. A frozen group owes nothing when it goes on. The mask is never saved, and a recording notes each change.

**Snapshot contract.** Each component says one of three things: saved, made again from what is saved, or left out with a reason in words. No component says
nothing: a check of the build finds it. `Save` then never refuses, and the list of what was left out is in the file. Warm starts of physics are saved.

**Time travel.** Play keeps a ring of snapshots, whole ones now and then and changed columns between. A moment opens as a world of its own that never ticks, cannot be
written and is in no save, undo or plugin: Explorer, Properties and the viewport show it as any other. Marks on the time line say where errors, prints and
breakpoints were. Going on from a past moment starts scripts from the top, and the button says so.

## Slices

| id | what | done when | stop when |
|---|---|---|---|
| R1 | U1, then static scenes: views, meshes, pictures, shaders, pipeline | P1: replay equal to the run that made it, a stage at a time, for 5 static scenes | U1 has noise nobody can name after two tries |
| R2 | K frames, inner views, water, wetness, ground, plants, interface, particles | P2: 20 demos replay; each stage that differs is listed with its reason. P3: a planted fault in one shader is found by its stage's name | - |
| R3 | key and menu in client and Studio, control port, flag, guide, hostile files | P4: 2,000 broken files refused. P5: capture off costs nothing | - |
| F1 | groups, mask, switches in Studio, script and control port | P6: each group frozen for 5 s and let go: no jump, others go on. P7: no frozen group: same bits as before | - |
| F2 | the contract: three answers, the check, warm starts | P8: every demo saves and loads in Play. P9: a stack of 20 boxes goes on after a load as without one | - |
| F3 | ring, time line, past world, step, compare two moments | P10: the budgets above. P11: a value seen in the past equals the one printed then, for 1,000 values | over 2 ms after columns are copied alone: fewer ticks a second are kept |

Commands: suites `engine.render` `[framecap]` (new), `engine.ecs`, `engine.world`, `studio` through `just test`; `framereplay --compare` on each file; `just determinism`; `just replay-check`.
A slice without a stop rule stops after two failed approaches and says so. R and F run side by side.

## Goes away

Nothing. The probe, the recording and the data factory stay, and use what is made here.

## Not doing

Capture of script compute, of the window itself and of other machines' doorways as live pictures. Going back in a world that plays over a network.
