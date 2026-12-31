# dashboard - module invariants

L12, `shared` tier. The profilers of a running program as a page in a browser. It links `core`, `parallel`, `ecs`,
`world` and `net`. The programs above start one when they are given `--dashboard`.

## Measuring

- This module measures nothing by itself. It reads what the profilers in `core` collect, so the page and the panels of
  Studio and F9 show the same figures. A new figure belongs in a profiler first.
- It does not link `render`, `client` or `script`: a server has the page too, and links no graphics. What a renderer or
  a VM holds comes in a `HostSample`, as plain numbers and `core::MemoryRow`.
- The program switches the profilers on. Each has other readers, so a program ORs `Dashboard::IsRunning` into its own
  decision. A `SetEnabled(false)` in here would take a panel's data away.
- `core/FrameReaders.hpp` gives the frames. `FrameGraph::SetSink` belongs to Studio's panel, and
  `GpuFrameGraph::Drain` to whoever draws.

## Threads

- The recorder is called on the frame's analysis thread and has its own lock. The program's thread calls `Due`,
  `Wanted`, `Give` and `KeepCounters`. All else, HTTP included, runs on the page's thread.
- A slow page must not hold up a frame. `Give` and `KeepCounters` copy under a lock and build nothing. JSON is made on
  the page's thread, from copies taken under the recorder's lock and not while holding it.
- What costs something to read is read only while a page asks for it: `Wants` runs out five seconds after the last
  question.
- Everything kept has a bound: spans, frames, names, paths, points and snapshots. A name over the table is counted under
  one row and is not lost.

## The port

- It binds `127.0.0.1` and there is no setting for more. Another machine is reached by an SSH forward.
- A request whose `Host` is not this machine is refused, or a page of another site could read the answers through a name
  that points at 127.0.0.1. No answer carries a CORS header, and what changes anything is a `PUT`, which a browser asks
  about before it sends it from another site.
- The page shows names of worlds, scripts and assets. It must not show addresses of players, keys or file contents.

## The page

- `web/` is built into the program. It loads nothing from elsewhere and has no vendored script, so it works without a
  network.
- Names come from games. They reach the page as text nodes and canvas text, never as HTML.
- Rows of `api/` are arrays in the order written in `Answers.hpp`. Change both sides together; the page has no version.
- Files stay ASCII, because the embedding cuts them into pieces at fixed byte counts.
