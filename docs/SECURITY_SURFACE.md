# Security surface

What untrusted content can reach in this engine, what stops it, and what does
not stop it yet. [`SECURITY.md`](../SECURITY.md) has the threat model and the
way to report a problem. This page is the inventory behind it.

Read it before you add a script service, a wire message, a file format or a
host path. If your change adds an entry point, a limit or a gap, change this
page in the same commit.

Paths without a leading `mono.` are under `mono.engine/`. Limits are named by
their constant, so that you can search for them. The value in the source wins if
this page disagrees.

## 1. Who is not trusted

| Actor | Controls | Can reach |
|---|---|---|
| Game author | Scripts, world files, assets, shaders | Every client that joins, the host that runs it, and Studio if somebody opens the game |
| Game server | Everything a client receives | The mirrored world and the content list of each connected client |
| Client | Every byte it sends | The server's replication, remote, chat, teleport and content intake |
| Content origin | Every byte it serves | The client's download and decode path |
| Stranger | Any packet to an open port | The listener, the discovery port, a rendezvous point, a content origin |

Trusted: the person who runs the program, Studio plugins that person installed,
the host processes of one operator, and any process on the machine that can open
the control port (see [section 7](#7-local-surfaces)).

## 2. Scripts

### 2.1 Where the wall is

A game script runs in a Luau or a QuickJS virtual machine. Both get the same
surface from one description in `script`, and each world has its own machines.
The wall has three parts:

1. **What is installed.** A script can only call what the host installed. There
   is no file or process function to forbid, because none is there. Sockets and
   requests belong to server scripts, and reach only what the person who runs the
   program lists.
2. **Capabilities.** `CapabilitiesFor` in `script/include/engine/script/Runtime.hpp`
   gives a machine its services from the host's role and from where the script
   came. Content cannot raise its own capabilities. The `Engine` origin is for
   the engine's own interface: its source is compiled into the program, no
   manifest can ask for it, and a game or plugin machine that is given the bit
   drops it.
3. **Budgets.** Memory, steps, queue lengths and value sizes are counted. The
   counts do not use a clock, so a replay stops a script at the same place.

### 2.2 What a game script can reach

| Resource | Game script on a client | Game script on a server | Studio plugin |
|---|---|---|---|
| Files | No | No | Its own folder to read, and files the person picks in a dialog |
| Sockets and HTTP requests | No | Only to the places the person running it lists. None by default | No |
| Start a process, open a URL | No | No | No |
| Clipboard | No | No | Yes |
| Screenshot, window control, OS input | No | No | No |
| Control port, Discord, analytics | No | No | No |
| Another script's source text | No | No | Yes |
| Keyboard, mouse and gamepad state of the engine window | Yes | Does nothing | Yes |
| Play its own game's input (`AutomationService`) | Yes, until the player presses F11 | No | No |
| Values from a program on the same machine (virtual devices) | Yes, when the person opens the bridge | No | No |
| GPU, through checked shaders | Yes | No | Yes |
| Shared stores (`DataStoreService`, `MemoryStoreService`) | No | Yes, its own universe | No |
| Other worlds (`MessagingService`, `CrossWorldService`) | No | Yes, its own universe | No |
| Move a player (`TeleportService`) | Its own player | Its players | No |
| Wall clock and UTC offset | Yes | Yes | Yes |

A client that hosts its own world has the client and the server columns.

`HttpService` encodes and decodes in every role. `GenerateGUID` is deterministic,
so do not use it as a secret.

Its request methods, and `WebSocketService`, work in the server scripts of the
`server` program and of a Studio session. The person allows each place with an
option: `--http-request`, `--websocket-connect`, `--websocket-listen` and
`--websocket-origin`. A script, a game file and a joined server cannot read or
widen the list, which is `game/ScriptNetwork.hpp`.

- Certificates are always checked. `--tls-ca` adds an authority. No redirect is
  followed.
- A name that resolves to this machine (loopback, or its own address on a
  network), a link-local or multicast address, or a cloud's metadata service is
  refused. A private address of another machine, such as `10.0.0.5`, is allowed.
- `localhost` on the list allows every port of the machine, which includes a
  control port. Write `localhost:3000` to allow one.
- What an allowed service answers is untrusted input to the game's own script.
  See [`SCRIPT_HTTP.md`](engine/SCRIPT_HTTP.md) and
  [`SCRIPT_WEBSOCKETS.md`](engine/SCRIPT_WEBSOCKETS.md).

Automated input goes where the player's own goes in the game. It does not reach
the operating system, the client's menus or the editor. See
[`AUTOMATION.md`](engine/AUTOMATION.md).

`ComputeService` can run work in a second process. That process is the engine's
own worker program and the host sets its path. A script cannot name it.

### 2.3 Language features

| Feature | Luau | JavaScript |
|---|---|---|
| Run text as code | `loadstring` always raises | `eval` is absent. `new Function(text)` works, in the same sandbox and budgets |
| Load bytecode | Never. Only text compiled in this process runs | Never. `JS_ReadObject` is not called |
| Replace a function's environment | `getfenv` and `setfenv` always raise | Not in the language |
| `os` | `clock`, `date`, `difftime`, `time` | The same |
| `debug` | `addlabel`, `info`, `profilebegin`, `profileend`, `traceback` | The same idea, no engine internals |
| `io`, `package`, `load`, `dofile`, `collectgarbage` | Absent | Not in the language |
| `Worker`, `WebAssembly`, `fetch`, `setTimeout`, `std`, `process` | Not in the language | Absent |
| Modules | `require` takes an instance, or a string that walks the instance tree. It never opens a file | The same. `import()` has no loader |
| Shared globals | Frozen. The string metatable is out of reach | One open realm for each world |
| Machine code generation | For a script that asks with `--!native` or `@native`. Never on a client that joined a server, nor for a data package | None |

Scripts of one world share a machine, so they are one trust domain. A module you
buy can change or read the other scripts of that game in JavaScript, and can
always act as the game. It cannot reach another world, another game or a plugin.

### 2.4 Source files

An instance names its program with a path. `ProgramFile` in
`script/src/SourceCache.cpp` opens a path only when all of these are true:

- the extension is `.luau`, `.lua`, `.js`, `.mjs` or `.ts`, and the name holds no
  NUL
- the path, absolute or relative, resolves to the world's source folder or the engine's assets
- the world is not a replica

A client's replica opens no program file. Its programs arrive from the server as
`script.Program` rows. A server script (`Script`) is never sent to a client.

### 2.5 Script limits

| Limit | Value | Constant or file |
|---|---|---|
| Memory of one machine | 256 MiB | `RuntimeLimits::MemoryBytes` |
| Machine code of one machine | 64 MiB, beside its memory | `NATIVE_TOTAL_BYTES` in `scriptluau/src/LuauRuntime.cpp` |
| Steps of one host call | 200,000,000 | `RuntimeLimits::StepBudget` |
| JavaScript jobs in one drain | 100,000 | `RuntimeLimits::JobBudget` |
| Cost of a large allocation or a bulk library call | In proportion to its size, from the step budget | `scriptluau/src/LuauBulk.cpp`, `mono.vendor/patches/quickjs/` |
| JavaScript native stack | 1 MiB | `scriptjs/src/JavaScriptRuntime.cpp` |
| Handler re-entry, nested events, nested calls | 64 each | `Runtime.hpp`, `LuauInvokes.cpp`, `JsInvokes.cpp` |
| Depth of a value that crosses out of the machine | 16 | `CODEC_MAX_DEPTH` in `script/Codec.hpp` |
| Size of a value sent off the machine | 64 KiB | `CODEC_MAX_BYTES` |
| Size of a value kept in the process | 256 MiB | `script/Codec.hpp` |
| Values in one JSON document | 4,194,304 | `script/src/HttpService.cpp` |
| Values one glTF decodes into | 16,777,216 | `script/src/GltfCodec.cpp` |
| Tweens, debris, tags on an instance | 8192, 1000, 64 | `Tweens.hpp`, `Debris.hpp`, `Tagging.hpp` |
| Store key, topic, channel or world name | 1 to 256 bytes | `script/Bus.hpp` |
| One shared store | 256 MiB | `world/SharedStoreFile.hpp` |
| Topics one world listens to | 4096 | `world/src/BusRouter.cpp` |
| Bus requests of one world in one tick | 64 by default, 4096 at most from a game file | `world/Universe.hpp`, `game/src/Game.cpp` |
| Teleport requests waiting, data of one | 16, 64 KiB | `script/src/TeleportRequest.cpp`, `script/Teleport.hpp` |
| Rays or volumes in one batch cast | 4096 | `script/WorldQueries.hpp` |
| Editable image | 4096 pixels a side | `core::MAXIMUM_GAME_IMAGE_SIDE` |
| Editable mesh | 4 Mi vertices, 16 Mi indices | `scene/editable/EditableMesh.hpp` |
| Image graph a game runs | 4096 pixels a side, 1 GiB live | `imagegraph::FitsRuntime` |
| HTTP requests of one world | 32 at once, 256 waiting, 60 s each, 32 MiB of bodies held | `game/HttpRequests.hpp` |
| One HTTP request, one answer | 32 KiB of headers and 4 MiB, 64 KiB of headers and 8 MiB | `game/HttpRequests.hpp` |
| WebSockets of one world | 256 connections, 4 listeners, 16 MiB waiting | `game/WebSockets.hpp` |
| One WebSocket | 1 MiB a message, 4 MiB waiting each way | `game/WebSockets.hpp` |
| Virtual device samples | 64 KiB each, 32 waiting for a device, 256 and 1 MiB for a machine | `script/VirtualDeviceService.hpp` |
| Compute graph | 256 MiB of device memory | `render/src/compute/ComputeGraph.cpp` |

Not every library call is charged. One that is not, such as `<` on two very long
strings, costs one step.

A script that passes a memory or step limit gets an error. An exception that
escapes a world's tick stops that world and leaves the others running.

## 3. Network and replication

### 3.1 Listening ports

| Port | Opened by | Takes |
|---|---|---|
| Game port (UDP) | A server, or a client that hosts | QUIC and the older sealed datagram protocol. With `--page-webtransport` also HTTP/3 with WebTransport |
| Game port (TCP) | A server started with `--page-origin` | WebSocket, no TLS. Each message is one datagram of the row above |
| Discovery, 47600 (UDP) | A client that looks for local games | Adverts from the local subnet |
| Rendezvous, 47601 (UDP) | `cdn --rendezvous-listen` | Session listings and introductions |
| Content (TCP) | The `cdn` program, and a server that hosts its content | HTTP/1.1, no TLS |
| Script listener (TCP, `127.0.0.1` unless an address is named) | A server script, on a port `--websocket-listen` allows | WebSocket, no TLS |
| Device bridge (TCP, `127.0.0.1`) | `client` or `studio` started with `--device-bridge` | See [section 7](#7-local-surfaces) |
| Dashboard (TCP, `127.0.0.1`) | `client`, `server` or `studio` started with `--dashboard`, or the button in Studio's Web Dashboard panel | See [section 7](#7-local-surfaces) |
| Control (TCP, `127.0.0.1`) | Any program started with `--mcp-port` | See [section 7](#7-local-surfaces) |

A script listener accepts any program that can reach its port, so the game must
check who connects. A page in a browser is accepted only from an origin that
`--websocket-origin` names. Put a public listener behind a proxy that has TLS.

A game port over TCP is off until an origin is named, and answers pages of those
origins only. A program that is no browser names no origin and is let through, as
it could use UDP. The WebSocket carries the same encrypted session, so what reads
its messages is the code UDP already reaches; what is new to a stranger is the
WebSocket handshake and framing. A page has its own form of address, and cannot
take the place of a UDP player behind the same router. `net::PageSettings` bounds
the pages, the bytes that wait to be read and the bytes that wait for one page.

`--page-webtransport` is off by default and does nothing without an origin. It
makes the UDP port answer a browser's QUIC as well. What a stranger then reaches
before anything is checked is a second TLS 1.3 handshake with a P-256
certificate, and a small HTTP/3 reader with the static table of QPACK
(`mono.engine/net/src/webtransport/`). One request is taken, and it has to name
an allowed origin. Each datagram of the session is then one datagram of the
game's own encrypted session, which alone decides who the player is. The outer
certificate proves nothing to the game: it follows from the identity seed and
the week, and a page accepts it by the hash in its address. `peer-fuzz` feeds
the reader. Nobody outside has audited it, and ROADMAP.md lists that audit.

### 3.2 Identity and secrecy

- Game traffic is encrypted. QUIC uses TLS 1.3 with one cipher suite.
- A server is one raw Ed25519 key. There are no certificates and no authorities.
  The one that `--page-webtransport` shows to browsers is for the outer connection
  only.
- `--server-key` pins that key. Without it, the client accepts any key and logs
  a warning. Somebody on the path can then read and change the session.
- `--session-key` makes a host sign its advert, and makes a client skip adverts
  the key does not vouch for. The server does not ask a connecting client for it.
  The signature does not cover the sender's address, so somebody on the local
  network can repeat a good advert from another machine. `--server-key` tells
  the two apart.
- Content is protected by a signature and not by the connection. A client checks
  the manifest against the publisher's key, and checks each chunk against the
  manifest.
- A client with no pinned publisher key trusts the key the server sends. Every
  size in a manifest is then a claim by a stranger, and the limits below apply.

### 3.3 Client to server

A message never names its own sender. The connection does.

| Message | What it can do | What stops it |
|---|---|---|
| Input row | Move the player's character by intent | The server walks the body. 1024 rows wait for each client, those sent again included. Input forwarded through a portal moves a body only for the time that passed |
| Component submission | Write a body the client owns | Only components the server marked submittable, only on owned rows. Speed, spin, acceleration, divergence and joint stretch are judged in `physics/OwnedState.hpp`. 128 wait for each client, then the oldest goes |
| Remote event or function | Run a server handler with chosen arguments | 4 KiB a message, 256 waiting for each sender, 4096 in all. It cannot name what is server-only or another player's. Such a handle arrives as nil |
| Chat line | Show text to players | 200 characters, UTF-8 checked, rate limited |
| Teleport or portal claim | Join another world | A random token or lease, tied to the client's key |
| Content request | Make the server send an asset | A closed set of routes, 8 a second with a burst of 16, 2 at once |
| Acknowledgement | Advance its own baseline | Kinds that only an authority says are refused unread |

**A server handler must still check what its arguments mean.** The engine checks
type, size and visibility. It does not know if a player may buy that item, is
near enough, or is calling too often.

### 3.4 Server to client

A server controls all of the mirrored world. It cannot open a file, start a
program or write to another world on the client.

| Message | Limit | Constant |
|---|---|---|
| Snapshot | 1 GiB unpacked | `MAXIMUM_SNAPSHOT_BYTES` |
| List in one message | 1,048,576 entries, and never more than the bytes left | `MAXIMUM_ENTRIES` |
| Directory of entities | 50,331,648 slots, up to 960 MiB. One handle can take 320 MiB | `Store::MAXIMUM_ADOPTED_SLOTS` |
| Component schemas | 2048 in one process | `MAX_SCHEMAS` |
| Rows that wait for a parent | 4096 | `MAXIMUM_DEFERRED` |
| Remote push | 64 KiB, depth 16 | `REMOTE_EVENT_MAXIMUM_PUSH_BYTES` |
| Content directories | 8 for one session, 16 origins in each | `mono.client/include/client/Client.hpp`, `game/Content.hpp` |

A snapshot is refused if it repeats a row, names a row that is not there, or has
a cycle in its tree.

A server names where the client goes next, as a numeric address, for portals,
teleports and content. A server on a public address cannot name a private,
loopback or link-local address (`net::Endpoint::IsPublic`). For content, the
person who runs the client can permit hosts. A server cannot name a local folder.
The client's HTTP code resolves no host names and follows no redirects.

### 3.5 Connection limits

| Limit | Value |
|---|---|
| Connected clients | 64 |
| Unfinished handshakes before each new address must prove itself | 16, or a quarter of the slots |
| Handshake time, idle time | 10 s, 20 s |
| Datagrams handled in one poll | 4096 |
| Reliable message, unread data in flight | 1 MiB, 4 MiB |
| Data held for a peer that reads nothing | 8 MiB |
| Replay window on the datagram protocol | 1024 |
| HTTP request line, headers, header count | 8 KiB, 32 KiB, 64 |
| HTTP connections | 64 |
| Discovery listings, rendezvous sessions | 256 each |

The values are in `net/Transport.hpp`, `net/quic/Connection.hpp`,
`net/http/Message.hpp`, `replication/Listener.hpp` and `mono.network`. A stranger
first gets a normal QUIC reply, which the protocol holds to three times the size of
its question until the address is proved. When 16 handshakes are open, a new
address gets only a request to prove itself, no larger than its question.

## 4. Files and assets

### 4.1 Names that become paths

| Name in content | Resolved by | Confined to |
|---|---|---|
| Asset name | The signed manifest, `FindInStore` | The content store |
| Script program | `ProgramFile` | The source folder and engine assets, never on a replica |
| World in a universe file | `ResolveContainedReference` | The project folder |
| Shader name | `resources::Shader` | The staged shader folder |
| `#include` in a game shader | Nothing is installed to resolve it | Refused |
| Buffer URI in a glTF from a script | Nothing opens it | Refused |
| Cache entry | The content hash | The cache folder |

Each refuses `..` out of its folder, drives and network shares. Only `ProgramFile`
takes an absolute path, and only to a file inside its folders. Symbolic links
inside a permitted folder are followed: a person who can place one there can
already write there.

### 4.2 Decoders

A decoder gets bytes and returns data or a reason. It opens no file or socket.
Each one checks a size against the bytes that are present before it allocates.

| Format | Limit | Past it |
|---|---|---|
| Any image a game supplies | 4096 pixels a side, `core::MAXIMUM_GAME_IMAGE_SIDE` | Made smaller with its aspect kept. A baked texture drops its top mips |
| PNG, JPEG, BMP source | 8192 x 8192 pixels, `core::MAXIMUM_DECODED_IMAGE_PIXELS` | Refused from the header |
| PNG a script encodes or decodes | 8192 a side, 256 MiB | Error in the script |
| Flipbook | 4096 frames, 256 MiB | Refused |
| Video | 2048 a side, 256 MiB, 1,048,576 packets, 4 MiB a coded picture | Refused |
| WAV | 512 MiB, 1000 to 768,000 Hz, 8 channels | Refused |
| MP3 | 128 MiB file, 128 Mi samples | Refused |
| Mesh | 4 Mi vertices, 16 Mi indices, 1024 submeshes, 256 joints, 256 morph targets with 8 Mi deltas, finite coordinates to 1e9 | Refused |
| Animation | 256 joints, 4 Mi keys | Refused |
| Shader container | 64 MiB, 16 MiB a payload, 256 variants | Refused |
| Manifest | 1,000,000 assets, 1 GiB an asset | Refused |
| World or game file (XML) | 512 MiB, 16,000,000 elements, 4096 worlds | Refused |
| SVG | 4 MiB, 4096 elements, depth 32 | Refused |
| Localisation CSV | 4 MiB, 16,384 rows, 64 locales | Refused |

Model and picture files of other programs, such as FBX, Blender and Photoshop, are
read in Studio and in `assetc` when a person imports them. A client reads only
baked assets and the formats above.

The XML reader refuses `DOCTYPE` and `ENTITY`, so a file cannot expand itself or
name another file.

Render targets, shadow maps, character skin bakes and offline image graph bakes
can be larger than 4096. The engine or its user picks those sizes.

### 4.3 Shaders

A game can bring GLSL source or a cooked shader. Before the driver sees it, the
engine compiles it, validates the SPIR-V, refuses device extensions and raw GPU
addresses, and refuses bindings its pipeline does not have. The device is created
with robust buffer access, so an index past a bound buffer does not read other
memory. Metal source in a cooked shader is ignored, and the engine translates
the SPIR-V itself.

### 4.4 Video and sound

A client reads a video from its disk cache and never holds the file in memory.
Large files come from the origin in 8 MiB ranges, and each chunk is checked
before it is kept. The decoder reads one coded picture at a time.

| Budget on one client | Value | Past it |
|---|---|---|
| Video | 512 MiB, 128 open | Unused videos close, then new ones open without sound, then new ones are refused |
| Pictures that decode at once | 16 of 1920 x 1080 | The rest wait |
| Decoded sound | 768 MiB | Unused sounds are dropped, then new ones are refused |
| Disk cache | 1 GiB by default | The oldest entries go first |
| Expanded bundle | 512 MiB | Refused before the download |
| One HTTP answer, such as the manifest | 64 MiB with a disk cache, 512 MiB without | Refused |
| Bundles in flight | 4, and 128 MiB together | The rest wait |

These are in `mono.client/include/client/Videos.hpp` and `Sounds.hpp`, and in
`delivery/src/Client.cpp`. A client with no cache folder holds a video in memory,
inside the same budget. So does one that plays a video the engine ships.

### 4.5 The disk cache

Entries are named by their content hash. The client checks the hash when it
stores an entry and each time it reads one, so one game cannot change what
another game gets.

## 5. The content origin

`cdn` serves `/health`, `/manifest`, `/dictionary`, `/bundle/<hash>`, and when
they are turned on `/catalogue` and `/ingest/<hash>`.

- A bundle needs a grant when the origin has a grant key. The manifest, the
  dictionary and the health page do not.
- Uploads are off by default, need a key, and stop at 16 MiB.
- The program listens on every IPv4 interface.
- There is no TLS. Put a public origin behind a proxy that has it.

## 6. A host that runs games for other people

One process is not a boundary between two games. Component schemas, interned
names, the thread pool and native memory are shared by all worlds of a process.
A step budget bounds work and not time.

If you run games you did not write:

1. Run one game in each process, as a user with no other access.
2. Set a memory limit and a CPU limit from the operating system.
3. End a process that does not answer.
4. Do not pass `--mcp-port`.
5. Rotate logs and cap their size. `print` has no rate limit.

## 7. Local surfaces

- **Control port.** `--mcp-port` gives full control of the program to anybody
  who can open a loopback connection on that machine. It is off by default and
  has no authentication. It speaks JSON-RPC lines and closes a connection that
  does not, so a web page cannot drive it. A server script allowed to reach its
  port could open it. Do not list that port, or a bare `localhost`, on a machine
  with a control port. See [`SECURITY.md`](../SECURITY.md).
- **Device bridge.** `--device-bridge` lets a program on the same machine send
  values to virtual devices that a game script made. It is off by default and
  asks for a token, which is in a file only the same user may read. It takes 4
  programs and lines of 64 KiB. It cannot run a script, read a world or press a
  key.
- **Dashboard.** `--dashboard` serves the profilers as a web page to any program on
  the same machine, and so does the button in Studio's Web Dashboard panel. It is
  off at every start and has no authentication. It shows the
  names of worlds, scripts, assets and threads, and no addresses of players. It
  can start and stop nothing: the one request that changes anything empties the
  kept profiles. A request whose `Host` is not this machine is refused, and no
  answer allows another site to read it.
- **Launcher.** Starts only the programs in its catalogue, with a list of
  arguments and no shell. It takes nothing from the network, and no program
  registers a URL handler.
- **Studio plugins.** A plugin can edit the open game and its scripts, use the
  clipboard, read files in its own folder, and read or write files the person
  picks in a dialog. Install only plugins you trust. Opening a game does not give
  that game's scripts these functions.
- **Escape menu.** It is a script with the `Engine` origin in a world and a
  universe of its own. A game script and a plugin share no world, tag, signal or
  message with it, so they cannot find, press, copy or destroy it, and its host
  functions have no name in their machines. It can ask for the player's settings,
  the rows a game added, resume and leave, and the program checks each request
  again. Three things this does not stop: a game can draw a picture that looks
  like the menu, a Studio plugin written in C++ is part of the process, and the
  person's own files belong to the person.
- **Screenshots and captures.** The player's key or a command-line flag starts
  one, and the clock names the file. A game controls neither.
- **Logs.** Terminal control characters in a line are masked. A game can still
  choose the text.
- **Discord.** Off by default. A server can influence one field, the world name.

## 8. Known gaps

These are open. Each says what would close it.

| Severity | Gap | What would close it |
|---|---|---|
| High on a shared host | A script can hold its world's thread for minutes. An engine call is one step, however much of the world it walks, and so is a comparison of two very long strings | A watchdog on real time outside the simulation, with one process for each game |
| Medium | A game's GLSL is compiled inside the client. A hostile source can crash or hang that client, or a Studio that opens the game | A separate compiler process with time and memory limits |
| Medium | A shader with a very long loop can hang the GPU until the driver resets it | Recovery from a lost device, and a block on the shader that caused it |
| Medium | Instances, attributes, names, images and meshes are outside the script memory limit | A memory budget for each world |
| Medium | Names and component schemas are kept for the life of the process, for scripts and for servers | A name table owned by the world |
| Medium | A client with no `--server-key` can be intercepted | A way to learn the key, such as in the invite |
| Medium | A server does not ask for the session key when a client connects | A proof of the key in the join messages, which is a wire change |
| Medium | One address can take all client slots | A limit for each address, which must allow for shared routers |
| Medium | A small snapshot can unpack to 1 GiB on a client | A decision on the largest world |
| Low | A server can fill 960 MiB of a client's entity directory with three handles, because a handle brings every page below it in its block | A directory that holds only the pages in use |
| Medium | Owned bodies are only checked for plausible motion. There is no anticheat for aim, reach or timing | Game rules on the server |
| Medium | An origin can serve an old manifest that the publisher signed | A signed version number, which is a format change |
| Medium | Content travels without TLS. Somebody on the path sees what is fetched | TLS in `net::http`, or a proxy |
| Medium | An origin that takes uploads buffers one before it checks the key | A check after the headers |
| Low | A video starts only when all of it is in the cache. Videos over 64 MiB need an HTTP origin, because the relay has no ranges | A published picture index, and a range field in the relay message |
| Low | Long sounds are decoded whole, on the client's main thread | A mixer source that pulls samples |
| Low | `print` and `warn` have no rate limit | A rule for which lines to drop |
| Low | No budget for the script time that one client's remotes cause | A budget for each client |
| Low | Sixteen clients together can fill the remote queue or hold every presentation channel | A share for each client |
| Low | A slow HTTP client can hold one of 64 connections | A limit on total request time |
| Low | A rendezvous point lists a host before the host proves its address | A challenge message |
| Low | An advert can be repeated from another address on the local network | A signature that covers the address, which is a wire change |
| Low | With streaming on, a client can name an instance in a remote that is outside its loaded area, if it guesses the handle. It learns nothing, and a handler can get an instance that player cannot see | A look at the client's loaded area when a remote arrives |
| Low | A passphrase session key can be guessed offline from one advert | Use the hexadecimal form |
| Low | No total limit on mesh memory on the GPU was found | A budget like the one for textures |

## 9. What this page rests on

Reviewed on 2026-12-23 against v0.28.0 in development, by reading each entry
point and running tests against it. What v0.28.0 gained up to 2026-12-25 was
read and not tested for this page: script requests and sockets, virtual devices
and their bridge, automated input, morph targets and the new importers.

- Wire messages, snapshots, component readers and asset decoders were cut short
  and had bytes changed at random with fixed seeds. Most of these runs had no
  memory sanitizer, so a small read out of bounds could have passed unseen. The
  video reader ran under one.
- Not measured: any limit under a real network flood.
- Not reviewed: the inside of the vendored libraries, including `ngtcp2`,
  `glslang`, `mbedtls`, `minimp3` and `roblox-files`. Windows and macOS paths
  were read and not run.
