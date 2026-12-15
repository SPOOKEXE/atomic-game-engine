# mono.tools - module invariants

Developer tools. Nothing here ships in a game binary. Each tool's `CMakeLists.txt` and main say what it does.
[`docgen`](docgen/AGENTS.md) has its own invariants.

## Language

- A tool is C++ when it is a program, and CMake when its input is CMake's own output. No tool here uses a scripting
  runtime, so none is added to what a build needs. Python helpers for repository checks live in `scripts/`.
- `docgen/RunDoxygen.cmake` is the one judgement call: file operations around two process launches.

## A tool's tests

Put the logic in a library with a thin main and a Catch2 suite with `TEST_SUITE_ID`. The test runner then discovers,
hashes and re-runs it like everything else. A runner that cannot see its own tests hides its bugs as success, so
`testrunner` follows the same rule.

## `testrunner`

- `smart-tests.txt` is tab-separated text with a version header, so a person can diff it or delete a line to force a
  run. A cache from another version is discarded: its signatures were computed differently and would skip suites.
- Suite ids and their dependencies are written by hand. The files a suite depends on are derived from the compiler's
  dependency data. Never add a way to declare files by hand: a stale list skips a test that should run.
- Where the derivation fails, the runner warns and hashes the source alone. It must not narrow in silence.

## Architecture checks

- `mono_check_all_tiers` in `MonoLibrary.cmake` enforces tiers at configure time. `architecture/CheckTargetGraph.cmake`
  compares the graph to `expected_graph.json`. It is a CMake script because it runs on a tree that is configured and
  not built.
- `expected_graph.json` is a document a reviewer reads, not a lock file. Do not add an `--update` flag.
- `sourcecheck` covers what is only visible in source text. It is a scanner, not a front end, so it runs with no
  configure. Every rule is a heuristic. `docs/CODE_ARCH.md` tables what each catches and misses, and `Rules.hpp`
  repeats it: change both together.
- Switch a rule off with `// arch-waiver <rule>: <reason>` above the declaration. An empty reason is reported, not
  honoured. Add no suppression list, because a list drifts from the code it names.
- Keep the fixtures under `sourcecheck/tests/fixtures/`. Where the repository has no violation, they are the only proof
  that the scanner still reads.

Run `just test-architecture` and `just source-check`.
