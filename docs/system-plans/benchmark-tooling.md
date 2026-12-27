# Benchmark tooling plan

**Status: proposed.** Branch: modernise, then new. Checked against `ed58fbfa1` on 2026-12-27.

Tags: `[M]` measured here, `[C]` read in the code, `[U]` the user asked for it, `[W]` a web source, `[G]` a guess with a
probe under Unknown.

## Goal

One command, `just bench`, says what a change did to frame time, memory, allocations and CPU to GPU traffic, over many
kinds of demo, and keeps every result so that versions can be compared months later. `[U]`

It replaces the tools that each do a part of this today. It adds no second profiler: every number comes from
instruments the engine already has. `[U]`

| budget | limit | where | today |
|---|---|---|---|
| length of a run | 60 s measured, for every entry, no option to change it `[U]` | all demo, server and link entries | 10 or 15 s, by tool |
| the `core` set, one build | 25 minutes | 18 entries, load times included | no such set |
| identical build run twice, counts | differ by 1 % at most | `core` set | 0 to 2.2 %, see Measured |
| identical build run twice, times | the spread is printed beside each time | `core` set | 3 to 66 % |
| cost of being measured | 1 % of CPU time a frame | `demo.empty` and `demo.island` | heap hooks 0.6 % `[C]`, the rest not measured |
| to add a demo | 0 lines | a new file in the demo folder | a row in one list, or an edit to a second one |

Real uses:

1. "Did my change to the water step cost anything?" Two builds, one entry, an answer in minutes.
2. "Which of these two implementations is better?" One build, two ids that differ in a setting, side by side.
3. "What happened to memory since v0.28?" The history page, one line for each entry.

From the discussion the request came with, we take: whole workflows and single functions both, because only the whole
one says which function matters; the same machine and settings each time, recorded with the result; every release
measured. We leave: a hosted service, and percentiles from real users.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | The `bench` groups of `Justfile` hold 159 recipes. Do they all become ids of `just bench`? | Yes, in the last slice. Each becomes `suite.<id>`, and `just --list` shows one bench recipe | Only the demo tools merge, slice B6 is dropped |
| D2 | Measure old releases as well? | No. History starts with the first build that has the new report, and each release build is kept from then on. Old releases need a second build tree, which you ruled out, and lack the new counters | One tree is built for one old tag at a time and deleted after. Only times and heap can be compared |
| D3 | May a worse number stop a push? | No, `just bench` only reports. `--strict` (new) returns an error for counts, for the performance-budget item of v0.29 to use | A gate in `check-pr`. It needs the graphics card for 25 minutes a push |
| D4 | `AGENTS.md` says "A new benchmark gets a `just` job". May it say "gets an id in `just bench`"? | Yes. Only you can approve an edit there | The rule and the tool disagree |

Assumed, say if wrong:

- 60 seconds is what is measured. Loading comes before it, is limited to 60 s of its own and is a result in its own right.
- Demos run with no window, at 2560x1440 and a cap of 240 frames a second, as `just demo-frame-rates` does now. Uncapped
  runs froze this desktop before.
- Results stay on the machine under `.cache/bench/` (new) and are never committed. `just clean` keeps them,
  `just clean-all` deletes them.
- A demo longer than a minute, such as `Tuft.luau`, is measured over its first minute.

## Measured

`bench` preset build of 2026-12-24, RTX 4090, 1280x720, cap 120, 10 s, no window, loading included, two identical runs
each. Another session and the desktop shared the card. `[M]`

| | Particles, run 1 and 2 | Terrain, run 1 and 2 |
|---|---|---|
| turns of the client loop | 10,330 and 10,400 | 7,792 and 8,063 |
| frames drawn | 1,196 and 1,196 | 1,125 and 1,129 |
| heap allocated a turn, KB | 52.9 and 52.8 | 96.9 and 94.8 |
| `uploaded_bytes`, MB | 1.58 and 1.58 | 0.04 and 0.04 |
| GPU memory allocated, MB | 179 and 179 | 251 and 251 |
| CPU ms a frame, second half | 0.705 and 0.602 | 2.657 and 2.377 |
| GPU ms a frame, second half | 0.279 and 0.168 | 0.222 and 0.228 |
| card's bus counter, MB/s, lowest and highest | 1 to 357 | 2 to 1,031 |

What this decides:

- **Counts repeat, times do not.** Counts moved by 0 to 2.2 % and times by up to 66 %. So a count can be judged from one
  pair of runs, and a time needs several. The 2.2 % is Terrain's heap a turn; divided by frames drawn it is 0.9 %.
- **The bus counter cannot judge a scene.** With none of these runs going it already read up to 757 MB/s in 15 samples
  (the desktop and another session's client), while Particles uploaded 0.16 MB/s by the engine's count.

The command was the `bench` client with `--headless --uncapped --max-fps 120 --profile-seconds 10 --benchmark-report`
and `--frame-timings`, beside `nvidia-smi dmon -s t`.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | version comparison | `scripts/demos/version-impact.sh`, `scripts/demos/compare-version-impact.sh` | 12 workloads, three runs of 15 s, manifest with revision, machine and scene hash | joins the one tool |
| K2 | frame rate report | `scripts/demos/demo-frame-rates.py` | the last 10 s of a run, passes, watches the card and processors and voids a disturbed run, resumes | joins the one tool |
| K3 | span ranking | `scripts/demos/profile-demos.py` | snapshots each second, spans that most demos share | joins the one tool |
| K4 | comparison and its document | `mono.tools/benchrunner/app/DemoReport.hpp`, 889 lines | averages, limits, Markdown | requires exactly three runs of `profile`; moves into the one tool |
| K5 | paired runs | `scripts/ab-bench.py` | A and B in turns, instructions, cycles, spans | becomes the way two builds are compared |
| K6 | function benchmarks | `mono.tools/benchrunner/app/main.cpp`, `mono.build/benchmain/BenchMain.cpp` | picks suites a change affects, each with an id already | stays, is called by the one tool |
| K7 | report of a run | `mono.engine/core/src/BenchmarkReport.cpp` | JSON: heap, time by category, GPU memory | divides by turns of the loop, not frames drawn. Means only |
| K8 | start of measuring | `mono.client/src/Client.cpp:6095` | waits for a join when asked | a run with no server measures its own loading |
| K9 | GPU traffic | `mono.engine/core/include/engine/core/GpuTraffic.hpp` | uploads, downloads and waits by label, one relaxed load when off | only Studio turns it on (`mono.studio/src/Editor.cpp:2565`) |
| K10 | copy wrappers | `mono.engine/render/src/diagnostics/GpuTransfers.hpp` | 78 calls in 40 files feed K9 | six copies go round it: two in `mono.engine/render/src/compute/ClothStage.cpp`, three in `mono.engine/render/src/compute/MeshDeformStage.cpp`, one in `mono.engine/render/src/nodes/SunCasters.cpp`. ImGui's own backend does too |
| K11 | `uploaded_bytes` of the report | `FrameResult::UploadedBytes`, added by hand in `ScenePasses.cpp`, `ViewRecording.cpp` and the adornment, decal and surface nodes | a part of the uploads | replaced by K9 |
| K12 | heap | `mono.engine/core/include/engine/core/HeapProfile.hpp` | live, peak, total, blocks, tree by tag, growth with a fit | nothing. Compiled out of `release`, in `profile` and `bench` |
| K13 | frame and pass times | `Client::RecordFrameTiming` | one CSV row a frame, one a pass | nothing |
| K14 | engine counters | `mono.engine/core/include/engine/core/Metrics.hpp` | named counts from net, render, content | the client clears them each frame when F5 is closed (`mono.client/src/Client.cpp:4656`), so a report has to add them up first |
| K15 | GPU memory | `GpuMemoryStatistics` | live, peak, allocated, by kind | nothing. Payload, not what the driver took |
| K16 | demo list | `mono.engine/examples/include/engine/examples/DemosLoader.hpp`, cameras in `client/DemoCameras` | every demo and its camera | nothing |
| K17 | stress table | `scripts/engine-stress-report.py` | runs every suite, writes `docs/engine/ENGINE_STRESS_TEST.md` | results do not belong in the repository |

Also found: the `profile` tree on this machine has `MONO_HEAP_PROFILE=OFF` in its cache although the preset says `ON`,
and its client refuses `--benchmark-report` with exit code 4. The tool therefore configures the preset itself and
believes what the program reports, never the name of the folder. `[M]`

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | How much does `uploaded_bytes` miss? | old results cannot be compared with new ones | run `demo.terrain` with K9 on and print both | over 1 % apart: the old name ends and history starts afresh | open, part of B1 |
| U2 | What tells that a scene has loaded? | loading must stay out of the 60 s | log pending meshes, textures and content each frame over the `core` set, compare with the frame where uploads fall | a rule, or a fixed 10 s wait as K2 has | open, part of B1 |
| U3 | Is `profile` as fast as `release`? | one build for time and heap is half the work | `release` and `profile` in five pairs on `demo.island` and `demo.stressscripts` | over 2 % apart: times come from `release`, a second run gives the heap | open, part of B2 |
| U4 | Does the capped card's lower clock spoil GPU times? | GPU ms moved by 66 % between equal runs | the clock of each second beside GPU ms over 60 s | GPU ms is compared only at equal clocks, or never | open, part of B2 |
| U5 | Which way do `rxpci` and `txpci` count, and does an AMD card give anything? | a wrong label is worse than none | upload 1 GB in a loop and watch both columns | the names in the report. AMD stays "not measured" until someone has a card | open, part of B4 |
| U6 | How many of the 159 recipes only build and run suites? | the size of B6 | a census script that sorts each into one class | suites with no line, entries with a line, or real tools that stay | open, first step of B6 |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | demo folder | list of ids | file name to `demo.` and the name in lower case | `scripts/bench/bench.py` (new) | at start | two files with one id: `--check` fails |
| link | history row | entry | the id as text | `scripts/bench/entries.toml` (new) | for ever | a renamed entry lists its old ids in `was` |
| join | client and server | tool | one JSON report a run, schema 2 | `BenchmarkReport` | at the end of a run | no file or wrong schema: the run failed, nothing is stored |
| join | instruments | report | totals and levels | each instrument keeps its own | each frame | "not measured" and the reason, never 0 |
| join | content folder | run | hash and origin of the content used, files that were missing | the tool | before a run | a demo without its materials is "unavailable" |
| join | machine | run | clocks, watts, bus, other users of the card | the tool's watcher thread, from K2 | each second | another card: fields say "not measured" |
| map | reports of schema 1 | history | not read | nobody | never | they stay where they are |

Content matters more than it looks: the client reads processed content from the user's `Documents` folder `[M]`, so two
machines, or two days, can draw different scenes under one name.

Not touched: Studio's panels, Tracy, the F5 overlay, the fuzz recipes, the tests, `just heap-soak`.

## Model

**Rule:** a number is compared only with one of the same id, the same scene hash, the same settings and the same
machine; everything else is shown and not judged.

### Ids

An id is lower case text with dots, is never used again for something else, and is what history stores.

| prefix | is | how it is registered |
|---|---|---|
| `demo.` | the client alone with one demo | by itself, for each demo K16 lists |
| `suite.` | a function benchmark | by itself, from the `TEST_SUITE_ID` in the benchmark binary |
| `server.` | a server alone | one entry |
| `link.` | a server and a client over the local network | one entry |

Only what differs from the defaults is written down. An entry with `base` takes everything from another one and changes
a setting, which is how a second implementation is put beside the first:

```toml
[[entry]]
id = "demo.terrain"
tags = ["core", "streaming"]
covers = "Ground that arrives while the camera moves"

[[entry]]
id = "demo.terrain.one-queue"
base = "demo.terrain"
flags = { "render.gpu-queues" = "serial" }
covers = "The same with its GPU queues in series"

[[entry]]
id = "server.stressphysics"
kind = "server"
scene = "StressPhysics.luau"
tags = ["core", "physics"]
covers = "A physics tick with no renderer"

[[skip]]
id = "demo.virtualhands"
why = "Needs a hand tracker"
```

The other keys are `pipeline`, `args`, `env`, `was` and `needs`, the last for content that has to be there. An unknown
key, a `base` that does not exist or a circle of them fails `--check`, which needs no graphics card and takes the place
of `demo-frame-rates-check` in `check-pr`.

### The command

```
just bench                                list ids, tags and the last result. Runs nothing
just bench demo.terrain                   one id, or a pattern: 'demo.wormhole*'
just bench @core                          every entry with a tag
just bench @affected                      suites the change touches, what `just bench` does today
just bench @core --against v0.29.0        in turns with a build that was kept
just bench demo.cloth --against self      the same build twice: how much is noise
just bench --page                         the history as one HTML file
just bench --check                        reads the files only
```

### The `core` set

18 entries, chosen so that each leans on another part of the engine:

| entry | leans on |
|---|---|
| `demo.empty` | what the engine costs with nothing in it |
| `demo.terrain`, `demo.island`, `demo.mixedforest` (new) | streaming ground, far worlds, plants |
| `demo.water`, `demo.particles`, `demo.lightingstress` (new) | simulation shown on the device, transparency, lamps |
| `demo.wormholehub` (new), `demo.mirrors-4-worlds` | several worlds and many views |
| `demo.raytracedcourtyard`, `demo.imagecomposer` | ray and image graph compute |
| `demo.clothbench`, `demo.crowdstress` (new), `demo.stressscripts` | deformation, characters, script machine |
| `demo.interface` | text and layout |
| `server.stressphysics` | physics alone |
| `link.rings`, `link.streamedtown` (new) | replication, cells sent to a client |

### How results are judged

| class | examples | needs | verdict |
|---|---|---|---|
| count | bytes by label, allocations, draws, dispatches, live heap | one pair | changed when it moves more than the entry's own spread, and at least 1 % |
| time | CPU and GPU ms at p50, p95 and p99, longest frame, load time | three pairs, in turns | changed when every pair agrees on the direction. Otherwise "no answer" |
| machine | bus MB/s, watts, clocks, temperature | nothing | shown, never judged |

A fixed limit alone gives false alarms on noisy tests and misses small changes in quiet ones; MongoDB moved from a 10 %
limit to finding change points in the history for that reason `[W]`. Here the spread of the same entry does that work
until there is enough history to look for change points.

Rivals and why they lose:

- **Grow `benchrunner` in C++.** The watcher, the paired runs and the reading of timings exist in Python and need no
  build. `benchrunner` keeps the one thing it needs C++ for: which suites a change affects.
- **A service such as Bencher.** It stores results, and collecting them is the work here. The JSON lines can be sent to
  one later.
- **A list with a line for each demo.** K1 and K2 have one each, and they differ.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `tomllib` | always, `scripts/hooks-doc.py` reads TOML with it | a package from outside | no install step today |
| the peak memory that Python's `wait4` returns for a process | Linux and macOS | `/usr/bin/time` | K1 stops when it is not installed |
| `nvidia-smi dmon -s t` | one line a second for a whole run | asking NVML for a rate now and then | that call covers only 20 ms `[W]` |
| K9 labels | to say who sent the bytes | the bus counter as a measure | it counts every program on the card `[M]` |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| frame and pass times | client, file written as it runs | `Client::RecordFrameTiming` | under 1 KB to disk | decides |
| traffic by label | `GpuTraffic`, 256 labels at most | the copy wrappers | 0 | decides |
| heap totals and tags | `HeapProfile` | the allocator | 0 | decides |
| engine counters | `Metrics`, added up before they are cleared | each system | 0 | decides |
| clocks, watts, bus | the tool | the driver | 0 | only shown |
| kept builds | `.cache/bench/builds/` (new), about 0.7 GB each: client, server, assets | the tool | 0 | the last three and every release |
| history | `.cache/bench/history.jsonl` (new), one line a run | the tool, adds only | 0 | decides |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| counting | the thread that did the work | nothing new | one copy, one allocation |
| closing a frame | the client's main thread | nothing | once a drawn frame |
| the heap tree | the heap sampler | nothing | once a second |
| the machine | a thread of the tool, in another process | `nvidia-smi` | once a second |
| runs | one after another, at low priority, under one lock file | the card to be free | one at a time |

Runs never overlap. Two at once would measure each other.

## Instruments

Everything below exists. The work is to read it into one report.

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| upload and download bytes, calls, ten largest labels | copy wrappers, K10 | bytes a drawn frame and a second | who feeds the card |
| time blocked on the card | `RecordWait`, K10 | ms a drawn frame | stalls |
| heap live, peak, allocated, blocks, ten largest tags | allocator, K12 | bytes, and a drawn frame, a tick, a second | residency apart from churn |
| heap growth and its fit | heap sampler, K12 | bytes a second | a leak, over 60 s |
| peak memory of the process | end of the process | bytes | what the system sees |
| GPU memory live, peak, created | resource wrappers, K15 | bytes, resources | rebuilt targets |
| draws, triangles, dispatches | `FrameResult` | a drawn frame | work, whatever the clock |
| CPU ms by category | `FrameGraph`, K7 | ms a drawn frame, p50, p95, p99 | which system |
| GPU ms by pass | timestamps, K13 | ms, p50, p95, p99 | which pass |
| packets and bytes sent | `Metrics`, K14 | a second and a client | `link.` entries |
| bus in and out, clocks, watts, other programs | the watcher | MB/s, MHz, W, % | whether the run counts |

A run is void when another program used the card or the processors beyond K2's limits. It is tried once more and then
stored as void, with the reason.

Self checks, printed in each report:

- Dropped spans, dropped heap scopes and labels over the table are 0, or are shown beside the figure.
- Upload bytes of all labels together equal the total of the frame records.
- Frames in the timings file equal frames submitted, within 1.
- `--against self` finds no change in any count.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `just demo-bench`, `just version-impact`, `scripts/demos/version-impact.just` | replace | `--against` does both. Named in `RUNNING.md`, `docs/RELEASING.md` and `.gitignore` | B3 |
| K1 scripts, `scripts/demos/version-impact-workloads.tsv` | replace | the 12 workloads become ids | B3 |
| K4 with its tests in `mono.tools/benchrunner/tests/DemoReport.cpp` | replace | its limits and refusals move to the tool's own test | B3 |
| `just demo-frame-rates`, `just demo-frame-rates-check`, K2 | replace | the finding for each demo below 238 stays as a column. Named in `docs/PROFILING.md` | B2 |
| `just demo-profile`, K3 | replace | spans that most demos share become a table of the report | B2 |
| `just ab-bench`, K5 | modernise | two free commands stay possible as `--a` and `--b` | B3 |
| `just engine-stress-bench`, K17 and its page | replace | `just bench 'suite.*' --page` | B6 |
| `just bench-all`, `just bench-accept`, the baseline of K6 | replace | `suite.*`, and the history is the baseline | B6 |
| the other recipes of the bench groups | sorted by the census, U6 | 172 mentions of these recipes in 72 files `[M]` move in the same commit as their recipe | B6 |
| hand-kept `UploadedBytes` sums, K11 | replace | one source, K9 | B1 |
| `just heap-soak` | keep | a gate with a longer run and its own question | |

## Slices

Each slice removes what it replaces, so there is never a second way to do the same thing.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| B1 | Report schema 2: starts when the scene has loaded, 60 s, a drawn frame and a tick as divisors, K9 and K14 read in, the six copies of K10 through the wrappers | P1: a planted upload of 1 MB a frame is the first label, within 1 %. P2: loading adds 0 frames to the measured part. P3: a source check refuses a seventh copy that goes round the wrappers | `just bench demo.terrain` (new form) | 1 % CPU ms on `demo.empty` | reading the counters costs over 1 % |
| B2 | The tool: ids found by themselves, `scripts/bench/entries.toml`, tags, `base`, watcher, void runs, history, `--check`. K2 and K3 deleted | P4: a new demo file has an id with 0 lines written. P5: the `core` set ends within 25 minutes. P6: a stopped set goes on where it was. P7: two files with one id fail `--check` | `just bench @core` (new form) | 25 minutes | U3 or U4 say one run cannot give both time and heap |
| B3 | Kept builds and `--against`, in turns. K1, K4 and K5 merged and deleted | P8: `--against self` finds 0 changed counts over `core`. P9: a planted 1 ms sleep in a frame is found in three pairs of `demo.interface`. P10: a changed scene file is "not comparable" and never a result | `just bench @core --against self` (new form) | 45 minutes for one pair | counts of equal builds differ by over 1 % |
| B4 | `server.` and `link.` entries, and the bus, clocks and watts beside them | P11: bytes sent in `link.rings` match the socket's own count within 1 %. P12: with no `nvidia-smi` the report says "not measured" and the run passes | `just bench link.rings` (new form) | 75 s an entry | the bus reading costs the client over 1 % |
| B5 | The history page: one file, one row an entry, a line for each figure, a mark where scene, machine or settings changed | P13: opens with no network. P14: every point leads to its build and revision | `just bench --page` (new form) | 2 s for 10,000 runs | the page needs a library or a server |
| B6 | Census of the bench recipes, then ten recipes a commit | P15: the bench groups hold 1 recipe. P16: no file names a recipe that is gone | `just bench --check` (new form) | | a recipe is a tool and not a benchmark: it moves to another group |
| B7 | Three rounds to make the tool cheaper: time of the set, cost on the frame, disk. Then `RUNNING.md`, `docs/PROFILING.md` and `docs/RELEASING.md`, and this plan pruned | P17: before and after of each round are in this file | `just bench @core` (new form) | 25 minutes a round | a round gains under 2 % |

What a person sees, B2: with no argument the command prints the list and starts nothing, because a set holds the card for
minutes. Before a set starts it prints how many entries there are and how long they take. Ctrl+C ends the client it
started and keeps the finished runs. `--pairs` takes 1 to 9; 0, a negative number and text are refused with the range.

## Not doing

- Runs in CI. Its machines have no card and share their processors. `[G]`
- A gate on time, on any machine.
- Studio. It needs a window and its own way to be driven.
- Change points in the history, before an entry has some 30 results.
- Reading the results of the old tools.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| the card's bus counter as the measure of traffic | up to 757 MB/s with no run of ours measured, against 0.16 MB/s uploaded by Particles | it counts the desktop and every other program | a machine with nothing else on the card |
| per frame figures as the report has them | 10,330 turns for 1,196 frames drawn | a loop that turns faster looks cheaper | |
| judging a time from one pair | equal builds 3 to 66 % apart | the answer would be the noise | |

## Sources

- [Finding performance regressions with change points, MongoDB](https://www.mongodb.com/blog/post/using-change-point-detection-find-performance-regressions)
- [Change Point Detection in Software Performance Testing](https://arxiv.org/pdf/2003.00584)
- [NVML PCIe throughput: a byte counter over 20 ms](https://nvidia.github.io/cuda-python/cuda-bindings/13.5.1/module/generated/cuda.bindings.nvml.device_get_pcie_throughput.html)
- [amdgpu PCIe bandwidth file: messages in the last second and the largest payload, an estimate](https://docs.kernel.org/gpu/amdgpu/driver-misc.html)
