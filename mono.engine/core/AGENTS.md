# core - module invariants

L0 (platform) and L1 (values). Everything links this module, so a mistake here is
a mistake everywhere.

## What may go in

- Platform abstraction: files, log, assertions, clock, metrics, profiling.
- Value types with no runtime behind them, and the mathematics on them.
- A format several modules share, when it needs only the standard library
  (`Bytes`, `Config`, `Xml`). The test is the dependency and not the usefulness:
  something that needs another module's types belongs in that module.

## What may not

- **No other engine module.**
- **No windowing, graphics, audio or VM.** The content origin links `core` on a
  machine with no SDL and no Vulkan SDK. `just check-cdn-is-bare` checks it.
- **No new vendor, and no cryptography library.** A vendor here is a vendor in
  every program. spdlog, glm and Tracy are the only ones.
- **No operating-system name in a public header.** Platform code is in
  `src/platform/<os>/`.
- **`math/` gives the same bytes on every platform.** A new file there that does
  floating point joins `math_sources` in `CMakeLists.txt`, which turns FMA
  contraction off.
- **`types/ColorSpace.cpp` and `types/ColorGradient.cpp` keep the same promise**, and call nothing of `<cmath>` but
  `sqrt`, `fabs`, `floor` and `ceil`: `cbrt`, `pow` and `cos` differ between C libraries.
- Colours are light. What a screen or a picture stores is an sRGB number: `EncodeSrgb` and `DecodeSrgb` are the one
  place that turns one into the other, and `ColorGradient::ToDisplay` the one for a gradient.
- A value type may not allocate, log or reach a global. Tools use them with no
  engine around them.

## Log

- **`Log.hpp` is in hundreds of translation units, so watch its preprocessed
  size.** Keep `<atomic>`, `Name.hpp` and full `fmt` out of it. That is why a level
  is a plain byte read with a compiler builtin and `LogCategory` holds a bare id.
- **A disabled statement evaluates nothing.** An argument with a side effect is a
  bug that shows at one log level only.
- A log macro is a statement and not an expression.
- **The build sets the category** (`ENGINE_LOG_CATEGORY`, the module's name). To
  log for another area, pass a category to `ENGINE_LOG`. Do not add uncategorised
  macros.
- `ENGINE_LOG_COMPILED_LEVEL` removes `trace` from `release` and `bench` but still
  type-checks the arguments. It cannot filter `ENGINE_LOG`, whose level is an
  expression.

## Assertions

`ENGINE_ASSERT` is compiled out of `release` and `bench`, so its condition may not
have a side effect. `ENGINE_UNREACHABLE` always aborts. `ENGINE_ENSURE` always
checks and yields `false`: use it for a fact that can legitimately be false.
`Assert::SetHandler` is for tests; nothing shipped installs one.

## Metrics

**Read to report. Never read to decide.** The sink lets a low module report a
number to a high one with no edge between them. A caller that branches on
`Metrics::Get` has made it a global variable. `Drain` has exactly one caller per
frame, because that is what makes a counter a rate.

## Profiling

`ENGINE_PROFILE` feeds Tracy, the `FrameGraph` and the heap tags from one
placement. Do not add a second family of macros beside it. `ENGINE_HEAP_SCOPE` is
for what allocates and is not worth timing. The script profiler is elsewhere and
shares no code with this.

- **A heap tag names a subsystem, never an instance.** The tag tree is bounded and
  never removes a node, so a tag per entity, asset or script fills it.
- **`ENGINE_PROFILE_DYNAMIC` copies its name. `ENGINE_PROFILE_DYNAMIC_STABLE`
  borrows it**, so the caller must own the string for the whole run and name a
  bounded set. The overlay reads the view after the frame has ended.
- **`MONO_HEAP_PROFILE` is fixed for a whole program.** A block allocated without a
  header and freed through the tracking delete reads somebody else's memory.
- **Nothing in `HeapProfile.cpp` may have a dynamic initialiser.** `operator new`
  reaches it before they run, and a late one wipes the counts already taken. Every
  global there is `constinit`.
- **A category names the system that pays.** `CurrentSystem` follows it in every
  build, and the memory graphs charge what a scope makes to it. `Engine` means the
  system that asked, so do not use it for a system of its own.
- **`FrameGraph` records one thread.** A worker's scopes are dropped and counted in
  `FrameGraph::DROPPED_COUNTER` unless it holds a `TraceRecording`, whose trace the
  owner splices in after the join. Do not add locking to the per-scope path.
- **Recording and analysis are separate.** The frame thread only appends. Anything
  worked out from the spans belongs in the analysis, which may run on its own thread
  and must not read what the frame thread is still writing.
- **`FrameWindow` is the one place that turns ten frames into raw, q50, q90 and max**,
  for the client, Studio and the server, and `FrameReport` writes the Markdown of
  all four. It picks figures by rank, so each is one a frame really had. The graph
  fills its own only between `SetRecentKept` calls, because it copies every frame.
- **`DeltaProfile` counts and does not time.** A mark stands after every test that could have
  skipped the work, and `changed` is what was really new. A mark that passes one count twice
  hides the waste it was put there to show.
- **Its names are literals that name a place in the code**, for the same reason as a heap tag:
  the table is bounded and keeps its rows. `Record` is for the scheduler and the store, whose
  names are known only at run time.
- **Off, a mark is one relaxed load.** Work out a count outside its arguments only after
  asking `IsEnabled`. Read the counts to report, never to decide, as with `Metrics`.
- **A program switches `DeltaProfile` in one place**, from everything there that reads it:
  overlay, panel, report, benchmark and control tool. A reader that switches it by itself
  takes it from the others. That same place closes the frame, once for each one drawn or
  each tick.
- Depth still moves past `MAXIMUM_DEPTH`. Skip that and every later sibling is
  recorded too deep.
- Every tracked span gets a slot every frame, with zero when it did not run, or one
  slow frame stays on the panel for ever. The window is cleared whenever collection
  is switched on or off.

## `Name`

- **Never serialise `Name::Id()`.** It is a first-seen counter. The string is the
  contract. A compact format sends a string table once and its own indices after.
- `Reserve` is for a number already fixed by a format. Prefer not to need it.
- **The registry never removes an entry and its storage never moves** (a deque, not
  a vector). Every `Text()` view already handed out depends on it.

## `Random`

- **Never use it where a value must be unpredictable.** A stream is a pure function
  of two guessable arguments. Entropy comes from `net::Handshake` or
  `assets::GrantKey`.
- **The sequence is frozen.** `Random.new(seed)` in both script VMs draws from it,
  so a change breaks every game. `tests/Random.cpp` pins real values, because
  `just determinism` and `just replay-check` only compare a run with another run.

## `Xml`

- It is a scanner. A caller drives `NextTag` and keeps its own stack, which bounds
  depth. Do not grow it into a document model.
- A `<!DOCTYPE` or `<!ENTITY` is refused, and no option can turn one on.
- **Keep both entity policies.** `CheckEntityReferences` sweeps a document whose
  caller never unescapes. `ReadContent` checks each reference as it is read and
  exempts CDATA, because a script inside CDATA may contain `&`. Merging them
  refuses valid files.

## Flags

- **`Flags::Freeze` runs before the loop starts.** A value that can move between
  ticks is one two machines can disagree about. A later `Set` is refused and
  logged. A read after the freeze takes no lock; before it, read only on the
  startup thread.
- **Precedence belongs to the source and not to the call order**:
  `Default < ConfigFile < Environment < CommandLine`. `Outranked` is not a failure.
- **A module hands over a table of flags.** A self-registering static can be dropped
  by the linker, and the flag then silently does not exist.
- **An unknown key is an error, so declare every table before you apply any
  source.** The build does not check that order.
- **No `getenv` for a setting.** Declare a `FlagDescription` and ask `Config::Read`,
  which also answers in a test binary that declares no tables. `just source-check`
  fails on a `getenv` without a waiver.
- A default that is derived goes through `FlagTableBuilder`, so it is not written
  down twice.

Suites: `engine.core.*`.
