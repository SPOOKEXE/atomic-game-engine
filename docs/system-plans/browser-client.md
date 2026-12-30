# Browser client plan

**Status: a page plays with fewer features, since 2026-12-30.** It draws local demos and joins servers in desktop Chrome.
[`mono.browserclient/AGENTS.md`](../../mono.browserclient/AGENTS.md) is what holds today, and "Built so far" below lists
what differs from the plan. The numbers under Known are of `be52ad011`, 2026-12-29.

Sources: `[M]` measured here, `[C]` read in the code, `[W]` read on the web, `[U]` asked for, `[G]` a guess with a probe
under Unknown.

## Built so far

| slice | state | differs from the plan |
|---|---|---|
| S1 | not started on the desktop | the page came first and answered the same questions. All 292 built-in shaders become WGSL that Chrome accepts `[M]`. No picture was compared with Vulkan's by number |
| S2 | the built-in demos, keys, mouse and typed chat, headless Chrome, 0 faults on an RTX 4090 in all but the few named below | SDL is pinned to a commit of `main` for the page only, with a patch to its WebGPU driver. The desktop keeps 3.4.22 |
| S3 | a page joins a server, walks there, turns its camera and sees a desktop player, over WebTransport or a WebSocket | WebTransport is a tunnel for the session we already have, not a second `SessionPort`. P7 was measured against the WebSocket, not against desktop QUIC. P6 was not run |

**Two ways in.** `--page-origin` opens a WebSocket on the TCP port of the same number. It carries each datagram of the session
we already have as one message. A lost packet holds up everything behind it, and an HTTPS page needs a proxy with a
certificate in front of the server. `--page-webtransport` adds WebTransport on the UDP port, off by default, which has
neither fault. A page uses it when its address has the hash of the server's certificate, and else the WebSocket.

**WebTransport is a tunnel.** One datagram of our own QUIC session travels as one datagram of the page's session, so keys,
channels, admission and client identity are those of the desktop, and `net/src/webtransport/` is the only new code on the
server. Mapping channels to WebTransport streams was rejected: a page has no TLS exporter, which client identity needs. The
price is a second encryption and 50 bytes or so a packet. The certificate follows from the server's identity and the week,
so the hash in a link outlives a restart.

What was measured of it `[M]`, headless Chrome 159 on the same machine, 2026-12-30: a session opens in 43 ms and takes 1,211
bytes a datagram, over the engine's 1,200. With 2 % loss and 50 ms each way, 60 datagrams a second of 1,100 bytes came
back after 106, 109 and 111 ms in the middle over WebTransport, and after 134, 159 and 151 ms over the WebSocket beside it.
The slowest hundredth was alike, 435 to 535 ms against 566 to 587, while other work kept the machine busy. The game's own
numbers under loss are open, as the page drew 6 frames a second then.

First numbers `[M]`, at 1280 by 657 on an RTX 4090, served from the same machine: Playground, Slide, Particles and Lighting
hold the 60 frames a second the browser allows, and show their first picture after 2.1 to 3.5 s. The film of Tuft shows after
about 8 s and ran at 35 while other work used the card. The program is 44 MB and its packed files 20 MB, which gzip makes 14.3
and 7.3 MB; `serve.py` sends them uncompressed. A demo's baked assets lie beside the page as single files and are fetched as
the client asks for them. The largest folder of one demo, IceThrone's, holds 193 MB `[M]`.

Missing in the page:

- Traced light. Chrome's driver path needs 32 s to build each of the bounce and reflect programs and 5 s for the shadow one
  `[M]`, and holds up the page while it does, so `render.traced-light` is off there. Reopen in S6.
- Weather and bodies on the GPU, where a device allows a stage under 13 storage buffers. An RTX 4090 allows 16 `[M]`.
- Sound opens on the old audio node, which Chrome warns about. The Assets demo's reaches the speakers' node, also when the page
  had to wait for a click first `[M]`. Nobody has listened to it.
- Compiled shaders of a game are made again on every visit.
- A 16 bit image without a sign is never filtered between its pixels, which WebGPU does not allow.
- A page has 4 GB for everything: PbrTextureUniqueStress runs out of it.
- Firefox, Safari and a phone were never tried. A browser whose connection ids have 8 bytes is taken for a desktop client and
  falls back to the WebSocket, and Chrome's have none. A page over HTTPS joined a server through a proxy with TLS on the same machine
  `[M]`, and none on another.

## Goal

A person opens a link in a browser and plays on a game server beside desktop players, with the same game, scripts,
controls and interface `[U]`.

| budget (proposed) | limit | scene, size, machine, build | today |
|---|---|---|---|
| first download, compressed | 25 MB | page, program, fonts, built-in shaders | the native release client has 64 MB of code `[M]` |
| start on a second visit | 5 s to the first picture | a small world, desktop Chrome | none |
| GPU time of a frame | 1.5 times the same frame on Vulkan | Island demo, `Default PBR`, 1920 by 1080, RTX 4090 | not measured |
| CPU time of a frame | 3 times the release client | the same | not measured |
| memory of the program | 2 GB | the same | not measured |

Real uses: a "play now" link for a game, a player on a locked-down or borrowed computer, a quick look at a Studio
project by somebody with nothing installed.

## Decisions for you

Taken as recommended on 2026-12-29.

| # | question | decided | the other way |
|---|---|---|---|
| D1 | what is in `mono.browserclient` (new)? | a thin page and JavaScript shell. The game is `Mono::client`, compiled to WebAssembly | a client written again in JavaScript: about 850,000 lines of C++ to match, and to keep matching |
| D2 | who hosts the page? | one HTTPS site of the project, with a folder for each release | each operator needs a domain and a certificate, because WebGPU and threads need HTTPS |
| D3 | which browsers first? | desktop Chrome and Edge, then Safari 26.4 and Firefox, phones after `MOBILE.md` | all at once: each finding has four causes |
| D4 | servers behind a home router with no open port? | not reachable from a browser in the first release, and the page says so. U6 may widen it | a relay, which costs bandwidth for as long as it runs |
| D5 | do servers take browser players by default? | opt-in until the new parsers have had a security audit (S7), then on | on from the first day: a new parser on every open port |

Assumed, say if wrong: servers older than this feature cannot take browser players. The desktop client keeps Vulkan and
Metal. Studio, server and CDN get no browser version. No accounts are added.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | WebGPU in SDL | SDL `main`, merged 2026-11-28, and in `preview-3.5.2`; SDL's change list has it under 3.6.0 `[W]` | the renderer keeps its one GPU interface | our pin is 3.4.22 with 8 patches `[C]`. The backend is marked experimental, needs Asyncify, and is not thread-safe |
| K2 | built-in shaders | `mono.engine/resources/shaders/` | 210 of 281 translate to WGSL untouched, all of `opaque`, `shadow`, `sky`, `tonemap`, `interface`, `fxaa` among them `[M]` | the other 71: mostly `writeonly` storage buffers, `isnan`, and 64-bit products |
| K3 | GPU limits | SDL's backend asks for no limits, so it gets WebGPU's defaults: 8 storage buffers, 4 storage textures and 16 sampled textures a stage `[W]` | 260 of 281 shaders fit the defaults, `opaque` among them (6 buffers, 16 textures) `[M]` | 19 use 9 to 13 buffers. SDL has to ask for 10, which 99.6 % of surveyed devices offer `[W]`. 7 need more than 10: six for bodies on the GPU, and `weather-evolve.comp` `[M]` |
| K4 | traced light | compute shaders, no hardware rays `[C]` | could run in a browser | six `ray-lighting` shaders use 8 storage textures `[M]`. 90 % of devices offer that `[W]` |
| K5 | the session seam | `SessionPort` in `mono.engine/replication/include/engine/replication/SessionPort.hpp` | send, flush, receive, with no word about keys or sockets | a third implementation at each end |
| K6 | QUIC on the server | `mono.engine/net/include/engine/net/quic/Connection.hpp` | one-way streams for channels and datagrams for state. `ConnectionSettings::RawStreams` is the QUIC a browser speaks | HTTP/3 and the WebTransport handshake are in `net/src/webtransport/` |
| K7 | our TLS | `mono.engine/net/include/engine/net/quic/Tls.hpp` | X25519, Ed25519, raw public keys. `quic::PageCertificate` is the X.509 one with P-256 and 13 days of life that browsers take by its hash | an operator's own certificate cannot be used yet |
| K8 | content | `server.content-mode` is `relay` by default `[C]`, `ContentLink` in the client | all game content comes over the game connection, so no CDN needs HTTPS | `redirect` servers name plain HTTP origins, which an HTTPS page may not fetch |
| K9 | the frame loop | `Client::Step` in `mono.client/include/client/Client.hpp` | one frame a call, which is what a browser wants | `Run` loops, and startup lives in `mono.client/app/main.cpp` |
| K10 | platform code | `mono.build/MonoLibrary.cmake` picks `src/platform/` folders | the place for browser code in each module | no browser platform. `parallel`, `net` and `core` need one |
| K11 | scripts | Luau and QuickJS | both have interpreters. Client scripts may not use HTTP or WebSockets `[C]` | no native code for Luau in WebAssembly, so `--!native` scripts run slower |
| K12 | game shaders | `ShaderCompiler` compiles GLSL in the client | stand-ins are drawn until a shader is ready `[C]` | shaderc and a WGSL writer have to reach the browser |
| K13 | versions | `PROTOCOL_VERSION` is 33, and an unknown one is refused `[C]` | a clear refusal | the page has to load the build the server speaks |
| K14 | finding a server | LAN broadcast and UDP rendezvous in `mono.network` | works on desktop | a page can do neither. It needs the listing over HTTPS |

The WGSL count came from the 281 staged `.spv` files: `spirv-opt --split-combined-image-sampler
--resolve-binding-conflicts`, then `naga` 31.0.1. Translating does not prove that a browser accepts the pipeline.
The resource counts are read from the same `.spv` files with `spirv-dis`.

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does our frame draw the same on SDL's WebGPU? | everything stands on it | S1, on the desktop, with no browser | a picture unlike Vulkan's: fix SDL, or write our own backend | open |
| U2 | what do Asyncify or JSPI cost? | Asyncify grows all code. Chrome has JSPI since 137, Firefox planned it for 153, Safari's release is not confirmed `[W]` | S2, build both, compare size and frame time | over 30 % slower without JSPI: support JSPI browsers only | JSPI only. The page says so in a browser without it. Asyncify was not measured |
| U3 | can the client run in a worker? | the page's own thread may not block, and `Jobs::For` blocks | S2, count the time the main thread spins in 1,000 frames | over 2 ms a frame: move the client to a worker | it runs in a worker and owns the canvas there, so the page never waits |
| U4 | how many frames wait for GPU readbacks? | mapping is slow on this backend by its own header `[W]` | S1, count waits in 300 frames | any wait in a steady frame has to become a late read | open |
| U5 | does pinning a certificate by its hash work in Safari? | servers without a domain need it. WebKit marks it fixed, the release is not known `[W]` | S3, one connection from each browser | no: Safari joins only servers with a domain | Chrome 159 yes `[M]`. Safari and Firefox open |
| U6 | can a page get through a home router? | D4 | S4, 3 router types, host pokes the address the page is seen at `[G]` | some do: use it. None: a relay is the only way | open |
| U7 | which HTTP/3 code? | nghttp3 1.20 has HTTP/3 datagrams, and its header names no WebTransport `[W]` | S3, count the lines a session needs with it and without it | under 1,500 lines without: write it, as the vendor rules allow | written, 866 lines with the gate `[M]` |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | built-in GLSL | WGSL | shader words, made in the build beside SPIR-V and MSL | `shadercross` | build | the build fails |
| map | game GLSL | WGSL | shader words, made by a second module loaded on demand | `ShaderCompiler` | late | the stand-in of today |
| join | page | server | datagrams of the engine's own QUIC session, each as one of WebTransport's or one WebSocket message | `net` | tick | the page says why: full, version, unreachable |
| link | join link | server | address, build and certificate hashes | the server prints it | until the last hash runs out | the page asks for a new link |
| map | server advert | HTTPS listing | the public adverts of a rendezvous point | `mono.network` | on refresh | typing an address with a domain still works |
| join | JavaScript | client | pointer lock, focus, clipboard, full screen, storage | `mono.browserclient` | event | SDL's own handling |
| join | content cache | browser storage | verified content by hash | `delivery` | late | fetched again |

Not touched: `ecs`, `physics`, `graph`, `scene`, the wire messages, the world format, the authority, Studio, CDN.

## Model

**Rule:** the browser is one more platform of the same client, never a second client.

```
page (JavaScript, thin)      mono.browserclient
  Mono::client (WebAssembly)   same C++ as the desktop
    SDL GPU -> WebGPU            same render graph, WGSL words
    QUIC -> WebTransport         same session, each datagram inside one of the browser's
server
  Listener, same UDP port      QUIC, datagram stack, and now WebTransport
```

A new case is answered by the rule: a feature goes into the engine module behind its platform folder. JavaScript is
written only for what the browser gives to JavaScript alone.

| rival | why it loses |
|---|---|
| client in JavaScript | 848,075 lines of engine, client and network code `[M]`, two script machines and prediction that must agree with the server |
| JavaScript renderer over a C++ core | a second renderer. `render` is the largest module, 164,121 lines `[M]` |
| the server sends video | exactly the desktop picture on any device, and a GPU and an encoder for each player. Worth it later for a paid service |
| WebSocket for the game | one lost packet holds up all state, and `wss` needs a certificate and a proxy at each server. Built as the first step all the same, see "Built so far" |

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| SDL 3.6 WebGPU | our 8 patches move over | our own WebGPU backend | SDL's file is 6,350 lines `[M]` |
| `naga` in the build | shaders are SPIR-V already, and a client build has Cargo | hand-written WGSL | two texts of one shader drift |
| JSPI | the browser has it | blocking in a frame | the page freezes |
| WebTransport | always | WebRTC | a second transport stack on the server. Reopen if U6 fails and D4 changes |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| world replica | WebAssembly memory | the authority's messages | as on the desktop | server decides, prediction as today |
| draw data | GPU buffers | the renderer | as on the desktop, one more copy through JavaScript | only shown |
| verified content | browser storage | `delivery` | 0 in a steady frame | only shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| frame, input, GPU calls | page thread, or one worker if U3 says so | nothing in a steady frame | frame |
| jobs, decoding | workers | jobs | as today |
| receiving | browser, then a queue | nothing | message |

Threads need two headers from the site (cross-origin isolation), which D2 makes ours to set.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| frame graph and `GpuFrameGraph` | as today | ms | the frame budgets |
| GPU waits | the places that wait for a fence | count a frame | U4 |
| main thread spin | `Jobs::For` on the page thread | ms a frame | U3 |
| download, compile, first picture | the page | ms and bytes | the load budgets |

The page's report goes to the browser console, and the smoke test reads it there.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| SDL 3.4.22 | replace with 3.6 once it is released | render suites pass on Vulkan | S1 |
| `writeonly`, `isnan` and 64-bit products in shaders | modernise | the shader check translates every one | S1 |
| startup in `mono.client/app/main.cpp` | modernise: one start, one step, one stop | desktop runs as before. `MOBILE.md` needs the same split | S2 |
| the raw-key handshake | keep | desktop players use it | none |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | the **desktop** client draws through SDL's WebGPU driver. Build makes WGSL, SDL asks for the device's limits | P1: 281 of 281 shaders translate. P2: `Default PBR` differs from Vulkan by under 1 of 255 on average in 5 demos. P3: 0 GPU waits in a steady frame | `just webgpu-picture` (new) | GPU 1.5 times Vulkan | P2 fails for a reason inside SDL that a patch of 500 lines does not fix |
| S2 | the same frame in a page, one local world, mouse and keys | P4: Island plays in Chrome for 10 minutes with 0 errors in the console. P5: U2 and U3 have numbers | `just browser` (new) | 40 MB compressed, before trimming | CPU time over 5 times the desktop after threads |
| S3 | the server takes WebTransport on its one port, a page joins | P6: 2 desktop and 2 page players see each other move for 10 minutes. P7: no worse than desktop QUIC at 2 % loss, by snapshot age. P8: 1 hour of fuzzing with 0 crashes | `just webtransport-check` (new) | server tick 5 % more for the same players | a browser refuses the certificate and no setting fixes it |
| S4 | joining: links, public list over HTTPS, one build for each release, clear refusals | P9: a link opens the right build on 2 server versions. P10: every refusal has its own sentence. P11: U6 has a table | `just browser-join` (new) | 0 new ports on a server | none |
| S5 | parity: game shaders, sound, gamepad, text input, clipboard, saved settings, content cache | P12: each built-in demo runs as on the desktop, or the page's guide names the difference | `just browser-demos` (new) | shader module under 10 MB, loaded only when used | none |
| S6 | Safari and Firefox, then three rounds against the budgets, traced light where the limits allow | every budget in Goal is met, or its row has the number and why | `just browser-bench` (new) | the budgets | a round gains under 5 % |
| S7 | release: packages, a smoke test in CI, security audit, guide | P13: CI opens the page in headless Chrome, joins, and compares one picture | `just browser-smoke` (new) | 5 minutes of CI | none |

S1 comes first because it needs no browser, no Emscripten and no network, and it answers the largest question. S3 does
not depend on S2 and can be built beside it.

The walk for S3 and later: open a link, see the server's name and a Play button (browsers want a click before sound and
pointer lock), play, lose the connection, get the reason and a way back.

## Not doing

- A relay, WebRTC or video streaming, unless D4 changes.
- A browser Studio, server or CDN.
- Phones: touch and memory limits belong to `MOBILE.md`.
- LAN discovery from a page. Chrome also asks the player before a page may reach a local address `[W]`.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| none yet | | | |

## Web sources

- [SDL's WebGPU backend](https://github.com/libsdl-org/SDL/pull/16020)
- [Pinning a certificate by its hash](https://developer.mozilla.org/en-US/docs/Web/API/WebTransport/WebTransport)
- [Storage buffer limits](https://web3dsurvey.com/webgpu/limits/maxStorageBuffersPerShaderStage) and [storage texture limits](https://web3dsurvey.com/webgpu/limits/maxStorageTexturesPerShaderStage)
- [JSPI in Firefox](https://groups.google.com/a/mozilla.org/g/dev-platform/c/8cOxM-dWaNs)
- [Local network access in Chrome](https://developer.chrome.com/docs/modern-web-guidance/guides/security/local-network-access)
- [Threads in Emscripten](https://emscripten.org/docs/porting/pthreads.html)
