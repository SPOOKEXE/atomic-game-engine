# Testing

How to write a test here, where it goes and which tier to run. The commands are
in [`RUNNING.md`](../RUNNING.md).

## Where a test goes

Every `mono.X` folder and every engine module carries its own `tests/`. A test
lives with the thing it tests and moves when that moves. The one exception is
`physics` and `deform`: their tests and benchmarks are in
`mono.complexsims/suites`, so that `just sims-test` can build and run them
without the rest of the engine. `TEST_SUITE_ID` is
declared by hand; the file set the runner uses is derived from it.

- **Unit** suites check one part. The default is one file for each public
  header, named after it. The runner re-runs whole suites, so a narrow suite is
  a narrow re-run.
- **End-to-end** suites live in `<module>/tests/e2e/<Goal>.cpp`, declare
  `TEST_SUITE_ID("<prefix>.e2e.<goal>")` and `TEST_TIER("e2e")`, and each drive
  a whole system through one goal, checking many features on the way. Overlap is
  fine when goals differ. An e2e suite is never also `"fast"`.

Three kinds of header have no suite of their own. Any other header without one is
a gap.

- A type with no behaviour is covered where it is used. `Entity.hpp` is a handle,
  and `Store.cpp` exercises it.
- A program's own headers are covered by the suite that drives its loop, such as
  `Client.hpp` by `SceneTick.cpp`.
- What a GPU does is covered by `[gpu]` cases on a real device. Do not add a mock
  renderer.

## How to write one

- **One case, many checks.** Build the setup once and assert the behaviours in
  sequence. Use a `SECTION` only when a check needs fresh setup.
- **Test behaviour a caller sees.** Getter returns setter, constant equals itself,
  default fields, and "does not crash" beside a case that drives the same path
  are not worth a case.
- **Check that no other case asserts the same thing** on the same path.
- **Keep the cases that matter:** error paths, bounds on untrusted input, and the
  behaviour a fixed bug pinned. A test that a deleted feature stays deleted goes
  with the feature.
- **Be deterministic.** Compare simulated floats with `WithinAbs` or `WithinRel`
  and one line on why the epsilon is right. Use fixed timesteps or step counts,
  never wall clock or `sleep`. Seed every random source, lossy transports
  included. A test passes alone, in any order, and three times over.
- **Prefer a demo scene for anything visual:** travelling through portals,
  lighting, shadows, and how parts and meshes look.
- **When you delete a suite,** grep its id in every `TEST_DEPENDS`.

## Which tier to run

| When | Command | What runs |
|---|---|---|
| While writing a feature | `just test-fast` | `TEST_TIER("fast")` smoke suites, no GPU. Seconds |
| After touching a system | `just test-e2e` | `TEST_TIER("e2e")` suites, GPU and `[slow]` cases included |
| Before each commit | `just test-pre-commit` | Every suite, no GPU or `[slow]` cases. Minutes |
| On a pull request | `just preset=ci check-pr` | Everything but `[slow]`, plus the format, architecture, source, shader, binding, determinism, replay and smoke checks. `.githooks/pre-push` runs it too |
| Before a release | `just check` | `check-pr`, then `just test-slow` |

`just test` runs only what the change touched.

- **Tag a case `[slow]`** when it takes ten seconds or more on `dev`.
- **Add `TEST_TIER("fast")`** only to a suite that takes about a second, needs no
  GPU and covers a core path. Keep it to a few suites for each module.
