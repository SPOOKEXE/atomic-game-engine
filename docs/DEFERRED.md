# DEFERRED

Retired documents live in git, not in the tree. A comment that cites
`docs/retired/`, `docs/QUIC.md` or `docs/FUTURE_COMPONENTS.md` names one of
these. Read it from the last revision that has it:

| Document | Command |
|---|---|
| Retired deferred items | `git show v0.23.1:docs/retired/DEFERRED.md` |
| `ARCH_REVIEW.md`, `NON-EUCLIDEAN.md`, `ROADMAP.md` | `git show v0.26.1:docs/retired/<name>` |
| `QUIC.md`, `FUTURE_COMPONENTS.md` | `git show v0.19.0:docs/<name>` |
| `SCRIPT_CONCURRENCY.md`, `v07v08.md` | `git show ee40afbf4^:docs/retired/<name>` |

## Format

Each section has the header `[_] D00000`.

The numerical is a counter that increments every item. Insert the newest items
at the front of `## Deferred Items`; the highest number in this file and the
retired register determines the next number. Do not reuse a retired number.

An item that is closed or no longer exists is removed, not marked. Its decision
belongs in the closing commit and, when it affects scope, in `ROADMAP.md`.

```
### [_] D00101

- item 1
- item 2
- item 3
```

## Deferred Items

### [_] D00129

The remaining 2D interface gaps need capabilities the engine does not have.
Do not expose a property that can only answer a default.
Completed interface work is archived as D00130.

- **`VideoFrame`.** Needs a video decoder and `assets::VideoData` beside
  `TextureData`. `Playing`, `TimePosition`, `Looped`, and `Volume` are facts
  about a stream that does not exist.
- **`ImageLabel.IsLoaded` and `ImageButton.IsLoaded`.** Need a shared,
  per-content state table filled by the client texture cache. `gui` is shared
  and cannot depend on the client cache.
- **`TextLabel.OpenTypeFeatures` and `.TextDirection`.** Text is shaped and a
  `TextShapeRequest` takes a direction, but the compiler always passes
  `Automatic`. The direction needs a `Label` field with its saved and wire
  form. Features also need a list on `TextShapeRequest`.
- **`GuiObject.GuiState`.** Router hover and press state is local to one client
  and deliberately is not replicated. Exposing it as a component would make
  several clients write the same instance.
- **`UIStroke.ZIndex`.** Needs a keyed draw-list ordering, rather than the
  compiler's current paint sequence, so a stroke can sort independently of its
  element.
- **`SurfaceGui.ToolPunchThroughDistance`.** Needs a tool interaction ray that
  can cross the world and click a surface GUI.
- **Depth-tested `SelectionBox` adornments.** `AlwaysOnTop` is supported by
  the Studio overlay. The depth-tested case needs a world-space adornment pass.

`InputSink` duplicates `Active`. `BillboardGui` distance limits are deprecated
by the implemented `DistanceStep`. They are not deferred work.

### [_] D00119

`Player.CharacterAppearanceId` needs an avatar format, catalogue, and loader.
The current `CharacterDesc` is only colours and boxes, so an id would name
nothing. Reopen this when `MakeCharacter` can consume an authored avatar
description.
Completed team and spawn work is archived as D00131.

Team-creation permissions also wait for a collaborative-editing permission
model. There is no engine consumer to attach such a rule to today.

### [_] D00116

Clients cannot request a teleport. `TeleportService` remains server-only,
because moving a player is an authority decision and not a property write.

The transport shape exists, but the missing part is game policy: a host must
decide which player may request which destination. Reopen this for a game that
needs client-initiated travel and supplies that policy. The shared client
follow behaviour belongs beside `game::ApplyMoveInput`, not in a second host
implementation.
Completed replica script and GUI arrival work is archived as D00132.

### [_] D00106

JavaScript and TypeScript breakpoints require a QuickJS debugger API. The
vendored QuickJS exposes an interrupt handler, but no file, line, frame, or
debugger interface. Source instrumentation would alter the program being
debugged and needs a complete JavaScript lexer, so it is not a small fallback.

Breakpoint requests for JavaScript-family chunks are refused with this reason.
TypeScript source maps already make stack traces name source lines correctly.
Reopen this for a vendored QuickJS debugger API, or a TypeScript plugin large
enough to make maintaining an alternative worthwhile.
Completed TypeScript source-map support is archived as D00134.

### [_] D00046

SDL has no portable GPU timestamp-query API. Vulkan timings use its native
bridge; Metal and Direct3D 12 remain unmeasured rather than displaying CPU
submission time as GPU cost.

Reopen this with Metal and Direct3D 12 test machines, or an SDL GPU timestamp
API that removes the backend bridges.

### [_] D00019

The engine's Luau revision must stay aligned with the revision consumed by
`luau-lsp`, so runtime behaviour and editor diagnostics agree. `just luau-lsp`
checks both pins and refuses drift.

Reopen this when upstream `luau-lsp` moves its Luau revision. Bump both
submodules together, run `just luau-lsp`, then run the normal validation suite.
The completed v0.15 synchronisation is archived as D00137.

### [PARTIAL] D00017

World lifetime is implemented in `world::DecideLifecycle` and shared by Studio
and the server. Placement remains open: deciding which host runs a world, and
what happens when that host dies, needs a deployment with more than one real
host. The `--worlds` harness and Studio's single-process host do not provide
that caller.
Completed lifetime work is archived as D00135.

### [_] D00001

The remaining macOS work requires a Mac. The renderer opens SDL's Vulkan backend
through MoltenVK there, so a client consumes SPIR-V and SDL's Metal backend is
not used. `just weather-metal` and the weather metal workflow compile the
generated MSL with Apple's compiler and run the GPU weather cases on the Metal
device. Nobody has yet read a result from either, run a client, checked depth
behaviour, or run a runtime `ShaderScript` end to end.

Reopen this when somebody configures a client preset on Darwin.
Completed runtime, ECS, and shader-translation work is archived as D00136.
