# control - module invariants

L13, shared. The Model Context Protocol surface: asking a running program what it
is doing, and telling it what to do. It is shared because a headless server uses
it, so it builds an answer and never draws one. [`docs/MCP.md`](docs/MCP.md)
describes the tools.

## One table

- `tools/list` and `tools/call` read the same table, so a callable tool is
  described and a described tool is callable. Resources and prompts work the same
  way. Do not add a second list.
- **A program declares only the rows it can honour.** A content origin has no
  worlds and offers no world tools. A resource or prompt backed by the checkout is
  listed only when the program was staged into one.
- Each program installs its rows as hooks from its own `ControlHooks`. A new hook
  goes in `docs/hooks.toml`; run `just hooks-check`.

## Everything runs on the thread that calls `Answer`

`Server::Pump` does its socket work on the caller's thread. That is what lets a
tool touch a world: `Universe::Enter` aborts on a foreign thread.

- **A tool is quick**, because it runs inside a frame or a tick. Bound a walk over
  entities by depth and count, as `world_tree` does, and say so in the
  description.
- **Do not add a thread here.** Slow work starts and returns a handle, and another
  tool polls it, as `test_run` and `test_result` do. `script_check` blocks on
  purpose: it checks one file and caps the source it takes.

## What a tool may run

The surface has no authentication, so a tool that took a command line would turn
"can reach loopback" into "can run anything".

- `test_run` starts `<build>/tools/testrunner` with arguments this module builds.
  It does not compile.
- `script_check` starts `<build>/tools/scriptcheck` on one file and refuses a path
  outside the checkout.
- No shell, no `just`, and no program path from a client.
- **No general script evaluation.** A loop would hang the tick with no thread to
  interrupt it. `run_script_package` is the one exception: the host supplies the
  executor, and it runs a verified package in a limited sandbox against a paused
  factory world.

## Writing a tool

- `Tool::Description` is the only documentation a client gets. Write it for a
  model that has never seen this engine, and explain the words: a world is a
  scene, the universe is the game.
- **A refusal is a tool error.** Set `failure` and return null, so the model can
  read the reason and try again. A protocol error ends the conversation.
- Three tools answer three questions about components. `engine_components` is the
  engine's registered types, and takes no world because the table is per process.
  `component_list` is what one game declared in a world. `instance_get` is the
  properties of one instance.
- `src/Architecture.cpp` spells the tier and layer rules a second time, beside the
  CMake that owns them. Change both. The graph data itself is not copied.

## The port

- **No default bind address, no auto-start, no port open by default.** `Server`
  binds `127.0.0.1`, takes one client, and opens only when the program is given
  `--mcp-port`. The `DEFAULT_*_PORT` constants are the conventional numbers.
  `SECURITY.md` has the reasons.
- **A line that does not open with `{` or `[` ends the connection.** Loopback
  does not keep a web page out: a browser sends a cross-origin POST without
  asking, and its body may be a valid request. The HTTP request line comes first,
  so the body is never read. Do not answer such a line and carry on.
- `.mcp.json` and the `just mcp` recipe repeat port numbers.
  `mono.tools/mcpbridge/CMakeLists.txt` compares them with `Server.hpp` at
  configure time.
- asio stays behind the pimpl in `Server.hpp`, so that no program linking this
  module compiles a networking library. The JSON library is the only public vendor.

## The device bridge

- `DeviceBridge` is the second port and keeps the same rules: `127.0.0.1`, closed
  unless the program is asked, and a token in a file that only the user reads.
- It has no thread. `Poll` does the socket work without waiting, and `Deliver` is the
  only part that touches a store.
- Samples and ends share one queue, so an end cannot pass a sample sent before it.

Suites: `engine.control.*`, mainly `engine.control.surface`.
