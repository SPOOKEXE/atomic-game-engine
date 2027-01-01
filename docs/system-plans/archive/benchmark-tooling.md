# Benchmark tooling

**Status: built on 2026-12-27.** `just bench` replaced `version-impact`, `demo-bench`, `demo-profile`,
`demo-frame-rates`, `ab-bench`, `engine-stress-bench`, `bench-all` and the other bench recipes, with the scripts behind them.
How to use it: [RUNNING.md](../../../RUNNING.md#benchmarks-and-profiling). How to read it:
[PROFILING.md](../../PROFILING.md#what-a-demo-a-server-or-a-function-costs). This page keeps why it is as it is, what was
measured and what is open.

Tags: `[M]` measured here, `[W]` a web source, `[G]` a guess.

## Parts

| part | where |
|---|---|
| report of a client or a server, schema 2 | `mono.engine/core/src/BenchmarkReport.cpp` |
| the command | `scripts/bench/bench.py`, tests in `scripts/tests/bench_test.py` |
| ids, tags and variants | `scripts/bench/entries.toml`, and a file or a suite has an id by being there |
| who else used the machine | `scripts/bench/machine.py` |
| kept builds, without debug sections | `scripts/bench/builds.py`, in `.cache/bench/builds/` |
| history and verdicts | `scripts/bench/results.py`, in `.cache/bench/history.jsonl` |
| history as a page | `scripts/bench/page.py` |

No second profiler was added. The numbers come from `HeapProfile`, `GpuTraffic`, `GpuMemoryStatistics`, `Metrics`,
`FrameGraph` and the timings of frames and passes. `sourcecheck` refuses a copy to or from the card that goes round
`GpuTransfers.hpp`, so the traffic is whole.

## Rules, and why

- **A number is compared only with one of the same id, scene, settings, content, preset and machine.** The rest is
  shown and not judged. The client reads processed content from the user's folder, so one name can draw two scenes.
- **A run is a measured minute after ten seconds that are left out.** An entry may say `seconds`, 10 to 60. The big
  worlds have 30, because there are twelve of them and they are what is run most.
- **How fast the engine is, the big worlds say:** `just bench @big`. The small demos each test one feature.
- **Divided by drawn frames, never by turns of the loop.** A run had 10,330 turns for 1,196 frames, so a loop that
  only turned faster looked cheaper. `[M]`
- **A count is judged from one pair, a time from three.** Between equal runs counts moved by 0 to 2.2 % and times by
  3 to 66 %. `[M]` A count has changed when it moved more than its own known spread and 1 %, a time when all three
  pairs agree, do not overlap and lie 3 % apart.
- **A disturbed run keeps its counts and loses its times.** It is disturbed when another program used 5 % of the card
  (the desktop 25 %) or others used 3 cores, both over the whole run, or when the main thread stood ready without a core for 2 %.
  It is measured again only when the disturbance was gone in the last ten seconds.
- **The bus counter of the card is shown and never judged.** It counts every program: up to 757 MB/s with no run of
  ours, against 0.16 MB/s that Particles uploaded. `[M]` NVML's own rate covers 20 ms `[W]`, so `nvidia-smi dmon` runs
  beside the whole run.
- **It reports.** Only `--strict` ends with an error, for the performance-budget item of the roadmap to use.
- Runs never overlap, and one lock file sees to it. Two at once would measure each other.
- Suites whose rows take minutes have fewer samples. Four that take far longer are left out of every set and run by
  their exact id.

## Measured

- Bytes sent in `link.rings`: the server said 189,461 a second and the client received 189,466. `[M]`
- `demo.interface --against self`: none of 17 counts changed. `[M]`
- All 187 suites give rows. Five had been broken without anybody seeing it: `characterqueries`, `cellstreaming`,
  `weatherground`, `procedural-pipeline` and Studio's `viewportqueries`. `[M]`
- **A long span is not always work.** Oasis showed 54.8 ms in `physics.sync-broadphase` while the largest span inside
  it took 0.23 ms and no index was built. In the next run of the same program the largest was 1.2 ms. The thread had
  lost its core to other programs, which is what the third limit above now catches. `[M]`

Rounds to make the tool cheaper:

| round | before | after |
|---|---|---|
| time of the `core` set | 18 entries of 70 s, two runs each when disturbed | 12 entries of 40 s and 3 of 70 s, a second run only when it can help: about 13 minutes |
| disk of a kept build | client and server 475 MB | 134 MB, the assets shared with the build tree by reflink |
| cost on a frame of `demo.interface` | | not reduced. With the whole report 18.4 G instructions in 14 s, with frame timings alone 17.8 G. Equal runs lay up to 6 % apart, so the cost is near 4 % and not known better. The aim was 1 % |

## Open

| question | why it is open |
|---|---|
| Is `bench` as fast as `release`? | needs a release build on a machine nobody else uses |
| Does the card's lower clock spoil GPU times under the cap? | the clock is stored with each run. Settled when the history has quiet runs at two clocks |
| Is a planted millisecond found by three pairs? | the verdict is tested with made numbers. The real run needs three pairs that nothing disturbed |
| Which way do `rxpci` and `txpci` count? | they are shown as to and from the card after the names in the manual, not from a test |
| An AMD card | says "not measured" until somebody has one |

## Not doing

- Runs in CI: its machines have no card and share their processors.
- Studio as a program. Its suites are measured.
- Old releases. They lack the new counters, and history starts with the first report of schema 2.
- Change points in the history, as MongoDB finds them `[W]`, before an entry has some 30 results. Until then the
  spread of its equal runs does that work.

## Sources

- [Finding performance regressions with change points, MongoDB](https://www.mongodb.com/blog/post/using-change-point-detection-find-performance-regressions)
- [Change Point Detection in Software Performance Testing](https://arxiv.org/pdf/2003.00584)
- [NVML PCIe throughput: a byte counter over 20 ms](https://nvidia.github.io/cuda-python/cuda-bindings/13.5.1/module/generated/cuda.bindings.nvml.device_get_pcie_throughput.html)
