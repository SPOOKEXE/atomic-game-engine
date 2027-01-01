# Engine tooling: what is left

**Status: small gaps in finished systems, no version set.** Benchmarks, hooks, tasks and the render graph are built. Open: six
points of `just bench`, four of the hooks, two of the render graph. Checked against `8ef3b6cb4` on 2027-01-02.

How they work: [benchmarks](../PROFILING.md#what-a-demo-a-server-or-a-function-costs),
[hooks](../engine/ENGINE_HOOKS.md), [render graph](../engine/RENDER_GRAPH.md), [tasks](../engine/TASKS.md).

## Benchmarks

| id | what | why it is open, and what settles it |
|---|---|---|
| T1 | **Two cards that are not NVIDIA's count as one machine** | `describe` in `scripts/bench/machine.py:66` asks `nvidia-smi` alone and else writes "not measured" for card and driver. Both go into `key`, which says whose results may be compared. So another card in the same computer, or another driver, is judged against the old one. Read the name from Vulkan or `/sys/class/drm`. This is a fault, not a wish |
| T2 | An AMD card gives no clock, load or bus numbers | it says "not measured" until somebody has one to test with |
| T3 | Is `bench` as fast as `release`? | needs a release build on a machine nobody else uses |
| T4 | Does the card's lower clock spoil GPU times under the cap of 240 frames? | the clock is stored with each run. Settled when the history has quiet runs at two clocks |
| T5 | Is a planted millisecond found by three pairs? Which way do `rxpci` and `txpci` count? | the verdict is tested with made numbers alone, and the two columns are named after the manual. One planted run and one large upload tell |
| T6 | The report costs a frame near 4 %, the aim was 1 % | 18.4 G instructions in 14 s with the whole report, 17.8 G with frame timings alone. Equal runs lay up to 6 % apart, so it is not known better |

The performance-budget item of the [roadmap](../../ROADMAP.md) is the next user: `--strict` ends with an error when a count
changed or an entry failed. Change points in the history, [as MongoDB finds them](https://www.mongodb.com/blog/post/using-change-point-detection-find-performance-regressions),
pay once an entry has some 30 results. Until then the spread of its equal runs does that work.

Not doing: runs in CI, whose machines have no card and share their processors. Studio as a program. Old releases, which lack the counters.

## Hooks

| id | what | why |
|---|---|---|
| T7 | **`optical_flow` is a name without a hook** | the channel is in `DataCaptureChannel` and answers `unavailable/optical_flow_not_implemented/v1` (`DataCaptureRenderer.cpp:33`), and `DataFactoryHookBind.cpp:735` skips it. `motion_vectors` exists, so the picture to start from is there. Write it, or take the name out |
| T8 | **Room for three more families** | `HookMask` and `HookSwitch` hold one byte (`core/Hooks.hpp`), five bits are used. [Procedural generation](procedural-generation.md) alone wants two, `generation` and `placement`. Whoever adds the fourth widens the byte |
| T9 | Numbers no family covers | tests and benchmarks still read `core::Metrics` by name for `spatial.grid.*`, `weather.ground.*`, `character.step.*`, the phases of `replication.publish.*`, presentation queues in `world`, the chunk pool in `ecs` and the job counters in `parallel`. A name that changes breaks them without a compiler error. Only physics has one table of its names, `PhysicsFields()`. Worth a family when somebody outside the module needs one of them |
| T10 | The head of `docs/hooks.toml` explains a `[[planned]]` entry | there is none in the file any more. Delete the line |

## Render graph

| id | what | why |
|---|---|---|
| T11 | **Shared subgraphs for material and image graphs** | render graphs have ports, parameters, versions, migrations and published copies. Material, image and audio graphs have none of it. Give them the same words once two of their users need one shared subgraph. Each keeps its own document type and its own rules of time. See C03 of [missing features](../future-work/MISSING_ENGINE_FTRES.md) |
| T12 | File capture and preview read 8-bit images | a frame in `float16` cannot be looked at or saved as it is. Stills and film of [path light](path-light.md) and `.exr` of [look and light](look-and-light.md) need the reading, so they own it |

Tasks have nothing open. The one dead part near them, `Scheduler::AddParallel` with no caller, goes in E4 of
[ECS improvements](ecs-improvements.md).
