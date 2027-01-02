# mono.engine - module invariants

Libraries only. No `main.cpp` lives here and nothing ships from here on its own:
each program links the modules it needs, and
[`CODE_ARCH.md`](../docs/CODE_ARCH.md) §7 is the table of which.

This file holds what is true of every module. The root
[`AGENTS.md`](../AGENTS.md) has the policy, and each module's own `AGENTS.md` has
the invariants that catch mistakes in it. Read the module's file before you
change the module.

## Where a thing goes

- `CODE_ARCH.md` §4 is the layer stack with one line per module, and §8.4 says
  where a new thing belongs. `CMakeLists.txt` beside this file lists the modules
  in reading order, and `mono.tools/architecture/expected_graph.json` is the copy
  that `just test-architecture` checks.
- Nothing here may depend on a program (`client`, `server`, `studio`,
  `launcher`, `cdn`). The layer check refuses the edge.

Names that are easy to confuse:

- `gui` is the game's interface: shared, no vendor, runs on a headless server.
  `ui` is the editor's toolkit: client only, and the one module that makes Dear
  ImGui public. `mono.client` links `ui` for its debug panel and nothing else.
- `graphcore` compiles pure graph topology and links only `core`. `graph` is
  render and engine orchestration. `ang` is the general node graph and `angview`
  is its headless view.
- `bakegraph` describes a bake pipeline and has no decoders, so a game file can
  carry a pipeline without carrying a glTF reader. `bake` has the decoders.

## True of every module

- `include/engine/<module>/` is public and `src/` is private. A header goes in
  `include/` only when another module includes it. A test may link `src/`.
- Register a component with an explicit string. `Components::Of<T>()` makes a
  name from the compiler's spelling of the type, and a saved game outlives a
  compiler.
- Every component needs an entry in its module's `ecs::ComponentDoc` table, or
  `just components-check` fails.
- A vendor type in a public header widens what the whole engine can see. Use
  `VENDOR_PUBLIC` only when the type has to propagate, and say why beside it.
- Give whoever draws a module's data a revision or a content number to compare. Without one it
  has to send all of it to the card in every frame, or compare every row.
- Below a crossover, parallel work is slower. Measure in `release` or `bench`
  and put the number in a comment: `dev` is `-O0`, so its timings mean nothing.

## Wrong, and still compiles

No check catches these two. Look for them in review.

1. A second copy of data the ECS owns.
2. A pointer in something that crosses a world boundary.

When a lower layer needs to report a number upwards, it writes to
`core::Metrics`. It does not include the reader.
