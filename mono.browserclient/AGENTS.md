# mono.browserclient - module invariants

The client in a web page. The game is `Mono::client`, compiled to WebAssembly by the `browser` preset. Here are the page,
the small amount of JavaScript around it, the shader translator, and what packs the files. The decisions are in
[`browser-client.md`](../docs/system-plans/browser-client.md).

## What belongs here

- The page, its start, and what a browser refuses to let C++ do. No rule of the game and no picture. A feature that a page
  lacks is C++ in the module that owns it, under `src/platform/web/`, which stands in for the file of the same name.
- `wgsl/` turns SPIR-V into WGSL and nothing else. What WebGPU wants done to the words first is in
  `render/src/platform/web/resources/WgslTranslate.cpp`.
- A fault of SDL's WebGPU driver is mended in `mono.vendor/patches/sdl-browser/`, with a line in the patch's head.

## What bites

- The client's `main` is a worker thread and owns the canvas, the device and the sockets. JavaScript state made by one
  thread does not exist on another.
- That thread hears events (a frame, a message of a socket) only while it waits in JSPI. A C++ call that blocks without
  JSPI stops them all.
- A JavaScript exception unwinds through C++ and runs its destructors, so a fault in a WebGPU call looks as if the main
  loop ended at once. `check.mjs --all` shows it.
- Pointers are 32 bits. A key that packs an entity or an enum into a pointer loses its upper half: use
  `GetWideKey`/`SetWideKey` in `scriptluau`.
- WebGPU drops a whole frame for one refused call. A new shader is proven by the page drawing with 0 faults.
- What the queue writes comes before all that a command buffer has recorded. The patched driver records an upload to a buffer
  or texture the command buffer already has. A render target is not among what it looks for: do not upload to one after
  drawing on it in the same command buffer.
- Writes to a buffer start and end on 4 bytes. A shader that writes depth needs a depth target.
- `size_t` has 32 bits: a limit of 4 GB or more is 0 or wrong in it. Use `uint64_t`.
- `barrier()` in a compute shader needs control flow that WebGPU can see is the same in every lane: no early `return`
  that depends on a buffer before it.
- A loop that draws nothing still has to give the browser a turn: `Renderer::EndTurn`. Without it no socket is heard.
- Chrome needs half a minute to build each program of `ray-lighting.glsl`, so the page starts the client with
  `render.traced-light=false`. `&arg=--flag&arg=render.traced-light=true` turns it on again.
- The browser acts on F5, F3, F12 and Ctrl shortcuts itself, and the client on its worker hears of them too late to refuse.
  So a page has its own key table, `mono.client/src/platform/web/ActionBindings.cpp`: J statistics, N network, O frame
  graph, K debug panel, M wireframe (WebGPU has none, so nothing changes), P screenshot, L script input. With the frame
  graph open also `[` and `]` for tabs, I for the report and U for the snapshot. None acts while a text box has the
  keyboard. A game that reads one of these letters gets it too.
- A picture of `check.mjs` can be seconds old on a busy machine. End `--keys` with a harmless key held long, as `y:12000`.
- A page has no UDP. `net/src/platform/web/UdpTransport.cpp` sends each datagram as one of a WebTransport session when the
  address has `&cert=`, and as a WebSocket message to the TCP port with the same number when it has not or that session
  does not open. A server opens both with `--page-origin` and `--page-webtransport`.

- The demos' baked assets are a link in the page to the native build's, listed in `demoassets.txt`. Publish the page with
  links followed. `assets/src/platform/web/LinkedBundle.cpp` fetches each one the client asks for.

## Build and check

- `just browser-setup` once, then `just browser`. `just browser-check` plays demos in a headless Chrome and fails on any
  fault; its pictures land beside the page, and somebody has to look at them.
- `-DMONO_BROWSER_LINK_LEVEL=1` links in seconds instead of minutes and names functions in stack traces.
- `check.mjs` draws in software unless it is given `--card`, so without it the frame rate says nothing and programs that
  need much storage are refused. The page's `?server=` needs a server started with `--page-origin http://localhost:PORT`.
