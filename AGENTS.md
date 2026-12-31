# AGENTS.md - how AI contributes to this engine

Policy for the whole repository. Each folder you touch has its own `AGENTS.md`
with the invariants that catch real mistakes. **Read it before you change
anything there.** Skipping it is the most common way to write a change that
compiles, passes and is wrong.

NEVER ADD AGENT AS CO-AUTHOR CREDITS OR GENERATED FOOTERS.

NEVER INCLUDE "grug" OR MODEL NAMES IN COMMIT MESSAGES.

NEVER USE EM-DASHES.

**Do not edit** `AGENTS.md`, `CLAUDE.md`, `CONTRIBUTING.md`, `README.md` or
`docs/CODE_*.md`, except for an important change the user has verified. Module
`AGENTS.md` files are yours to keep true.

## Where to look

| When | Read |
|---|---|
| Before you use, extend or look for a feature of the engine | [`skills/atomic-engine`](skills/atomic-engine/SKILL.md): the map of everything the engine can do, and which of the skills in `skills/` explains it with examples |
| Adding or changing a feature | The skill in `skills/` that covers it: add or correct its row, then run `just skills-check` |
| New to the engine, or unsure which module owns a job | [`docs/learn/architecture.md`](docs/learn/architecture.md): programs, layers, vendor code, where to start reading |
| Adding or changing a class, member, enum or guide | [The documentation site](#the-documentation-site) below: it fails its check until the new name has a text |
| Before any change | [`CODE_FORMAT.md`](docs/CODE_FORMAT.md), [`CODE_BAD_PRACTICES.md`](docs/CODE_BAD_PRACTICES.md), and `ROADMAP.md` for what is in scope |
| Writing a public comment or a doc | [`CODE_DOCUMENTING.md`](docs/CODE_DOCUMENTING.md) |
| Adding a module, a file or a dependency | [`CODE_ARCH.md`](docs/CODE_ARCH.md) |
| Writing or running a test | [`TESTING.md`](docs/TESTING.md) |
| Measuring, adding instrumentation or a cache | [`PROFILING.md`](docs/PROFILING.md) |
| Adding a pipeline stage, or reading pipeline state from a test or benchmark | [`engine-hooks.md`](docs/system-plans/engine-hooks.md): add a hook, list it in `docs/hooks.toml`, run `just hooks-check` |
| Running anything | [`RUNNING.md`](RUNNING.md), before you invent a command line |
| Before you call a change finished | [`CODE_QUALITY.md`](docs/CODE_QUALITY.md), the checklist it is reviewed against |
| Versions and releases | [`RELEASING.md`](docs/RELEASING.md). The number lives only in `VERSION` |

[`skills/`](skills/atomic-engine/SKILL.md) says what the engine can do, and
[`.claude/`](.claude/README.md) holds the skills for ways of working here. Both sit
under these rules.

## The six rules

### 1. The layer stack is not negotiable

**A layer sees every layer below it and none above it.** `MonoLibrary.cmake`
checks the tier (client, server, shared) at configure time, and
`just test-architecture` checks the layer. An edge to the same layer has to be
named in that module's `lateral` array in
`mono.tools/architecture/expected_graph.json`, where a reviewer sees it.

If a check refuses your edge, the design is telling you something. The fix is
almost never `ALLOW_TIER_ESCAPE`.

### 2. The ECS owns the storage

A module keeps no private copy or dirty flag for data another module also reads.
Two copies drift apart the first time one is updated inside a branch.

### 3. Nothing crossing a world boundary is a pointer

Everything that crosses is a message with a copy in it. That keeps
thread-per-world and process-per-world interchangeable, and one shared pointer
ends it without anybody noticing.

### 4. A name crosses boundaries. A number does not

Whatever outlives the process or crosses a wire is identified by its **string**:
save files, wire formats, manifests. Inside a process compare `core::Name`.
Never serialise `Name::Id()`, which depends on declaration order.

### 5. Work inside a tick may be parallel. Work across ticks may not

`Store::EachParallel` and `Jobs::For` block until done, so a recorded run
replays. A result that lands a tick later on a slower machine is a desync.
Below a crossover parallel is slower: measure in `release` and put the number in
a comment.

### 6. A rule the build does not check is documentation

When you introduce a constraint, make the build enforce it, or write in the
module's `AGENTS.md` that it is a convention.

## Changes

- **Finish the thing.** If part is blocked, finish the rest, leave a tree that
  builds and passes, and say what is missing and why.
- **Write the test with the code.**
- **Delete what you replaced.** Two ways to do one job both collect callers.
- **Prefer the boring option.** Put complexity at the adapter boundary, and keep
  orchestration and interface code plain.
- **Engine code goes in `mono.engine`.** It is libraries only. The client, server,
  CDN and Studio link what they need from it.
- **A new module is an architectural change:** add it to `expected_graph.json`.
- **Keep public headers narrow.** A test that needs more can link the module's
  `src/`. A vendor type stays out unless it has to propagate, and then through
  `VENDOR_PUBLIC`.
- **Reproduce a bug before you fix it.** A plausible wrong explanation stops the
  search.
- **Send the graphics card only what changed, and draw only what is seen.** Data stays
  resident there, changes go as deltas in one batch a frame, nothing waits for the card,
  and a still camera sends nothing. Leave out what is off screen, under a pixel or hidden.
  How to find the waste: [`PROFILING.md`](docs/PROFILING.md#what-the-card-is-sent-and-what-it-draws).
- **Comment the decision, not the mechanics,** and keep it short. The line that
  looks wrong but is right is the one that needs a comment.
- **A new benchmark gets an id in `just bench`** and writes its output beside the build.
  Results do not go into files in the repository.
- **Something that needs a security audit** goes in `ROADMAP.md` under the current
  version.

## What a new script name needs

A class, property, method, event, enum, service or type is finished when all of
these agree. Each row has a check, and `just check-pr` runs them.

| What | Where you write it | Command | Check |
|---|---|---|---|
| Type declarations and the API dump | the class table and the handlers in C++ | `just bindings` | `just bindings-check` |
| What a property or component does | `ecs::PropertyDoc` and `ecs::ComponentDoc` beside the declaration | `just components` | `just components-check` |
| What a class, method, event, enum or type does, with an example | the file of its area in `docs/api/*.toml` | `just docs-site` | `just docs-pages-check` |
| What a person can do with it | the row in its `skills/` file | | `just skills-check` |

Never edit the output: `mono.engine/script/bindings/`, `docs/api/properties.json`,
`docs/engine/ECS_COMPONENTS.md` and `docs/engine/HOOKS.md` are generated.

## The documentation site

`just docs-serve` builds and serves it in seconds. `just docs` adds the C++ API.

| Part | Source |
|---|---|
| Sidebar, tabs and groups | `docs/site.toml` |
| Learn: introduction, architecture, what is new | `docs/learn/` |
| Guides for a game developer | `docs/engine/` |
| Script reference | the API dump, `docs/api/properties.json`, `docs/api/*.toml` |
| "New in" marks and the changes of each release | the API dumps in the release tags. Nobody writes them |
| Module pages | `expected_graph.json` and each module's `AGENTS.md` |
| C++ API | the comments in public headers, through `mono.tools/docgen` |
| The generator | `scripts/docs-site/` |

- A new Markdown file under `docs/` or `skills/` needs a place in `docs/site.toml`.
- One fact has one home. Link to it from other pages.
- When a feature lands, add it to `docs/learn/whats-new.md`. When a module, layer or
  program changes, correct `docs/learn/architecture.md`.

## One checkout, many hands

Other agents and people work in this tree at the same time.

- Commit only files and hunks that you wrote. Never stage everything.
- Never revert, stash, clean or reset changes that are not yours.
- Build through `just`. It locks the build folder; a bare `ninja` beside another
  build damages the dependency log, and then unchanged files compile on every build.
- Uncommitted work of another agent can break your build or a check. Say so in the
  report and do not repair it for them.

## Which graphics card

Unless the user says otherwise:

- **Use the strongest card in the machine** for GPU runs, tests, captures and
  benchmarks. The engine picks it by itself when no driver variable is set.
- **Use a weaker card, when there is one, for constraint testing**: low frame budgets,
  little memory, missing features, another vendor's driver. On Linux, choose it for that
  one command with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/<driver>.json`, and keep the
  variable out of scripts and briefs for other agents.
- Name the card beside every GPU time you report. Times from two cards do not compare.

## Reporting

Report what happened: failed tests with their output, skipped steps by name, and
what you could not verify. A confident wrong report is the most expensive thing
an agent can produce here, because it is believed.

If a rule here fights the task, say so and get a human's answer before you break
it.

Test headless while you work. Ask the user before you open a window or run a live
client or Studio, at the end, and report the check as skipped if they decline.

## Tools

- **codegraph** indexes the code: `codegraph init` once, `codegraph sync` after
  changes, then its MCP tools to search.
- **ccache growing by gigabytes is a cache miss bug.** Find it with
  `just cachemiss` before you raise the limit. `just build-overlap` lists sources
  compiled twice.

## CHATGPT MODEL RULES

Plan with `frontier models` at high reasoning. Review read-only with it first, then
implement with it at low or medium. Use cheaper subagents for quick edits, or use medium frontier models for implementation work.
Keep tasks and context focused.

At current time:
- Claude Opus 5.5 is fantastic all purpose but slightly expensive.
- Claude Fable 5.2 is frontier but basically should not be used, and is very expensive.
- ChatGPT Astra 6.3 is frontier intelligence for price.
