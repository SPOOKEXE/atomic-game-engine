# mono.cdn - the content origin

A `shared`-tier library and a thin main over it, serving a game's content out of
a directory. [`AGENTS.md`](../AGENTS.md) is what a reviewer refuses.

Two deployments, one program:

| Runs | For |
|---|---|
| Locally, beside the game | single-player, LAN, split-screen, development |
| Remotely, on its own | a large content collection, at scale |

Nothing in the program distinguishes them. The difference is which directory it
mounts and who reaches it - which is what keeps the choice a deployment decision
rather than a build-time one.

## Three sources, one client path

A running game must not know which origin it is talking to. `Engine::assets` has
one fetch path and a source descriptor behind it, and the server chooses per
session:

| Source | Who serves it | When |
|---|---|---|
| Local store | the server, from its own disk | self-hosted, small games, development |
| Server-proxied | the server, forwarding from a delivery service | the origin is hidden or controlled |
| Direct | a delivery service the client connects to | the common case at scale |

A server serving its own assets is **not** a fourth implementation. It is
`Engine::assets` over a local store plus `Engine::net`'s HTTP layer, linked into
`mono.server`. `mono.cdn` is the same content store deployed on its own. One
store, one manifest format, three deployments.

## How a server gives a client content *(v0.16)*

The first two rows above became a setting rather than a shape at v0.16, and it
is one field: `server.content-mode`, `relay` or `redirect`. **There is no
`RelayServer` and no second settings type**, for the reason `CDNSettings` has
none - the moment a deployment is a *type*, moving between them is a rebuild.

| Mode | What crosses | The client's origin connection |
|---|---|---|
| `relay` (default) | the routes an origin serves, over the game link | none at all |
| `redirect` | a list of origins, a grant and the publisher key, at admission | its own, to what it was told about |

**Relay is the default because it asks least of a player's network.** One port,
already reached, already admitted. The server holds the origin connection and
answers `/manifest`, `/dictionary` and `/bundle/<hex>` for its clients out of
`delivery::RouteFetcher` - the same module a client fetches with, so a relayed
group and a fetched one are one artefact rather than two that agree until they
do not. **The client has no authority in it**: it may ask and it may ask again,
and how often is decided by `server::ContentRelay`, because a limiter that lived
in the client would be a limiter the interesting clients do not run.

**Redirect is the mode that scales**, and it is the mode that needs a grant. The
server names its origins, issues the token that admits *that session*, and names
the publisher whose signature to trust. `cdn::Gate` then admits the client's
requests without the origin learning anything about sessions or players - the
origin decides nothing about who, which is this module's standing rule.

**Neither mode moves the trust boundary.** Whatever arrives is checked against a
manifest root the publisher signed, in `delivery/AGENTS.md`'s order, so a server
that relayed the wrong bytes and a server that named a hostile origin are
refused by the same code in the same place. A server-named origin is untrusted
twice over: it passes the client's own `AllowedHosts` before it is fetched from,
and a host *name* rather than an address is skipped with one warning, because
`net::Endpoint::Parse` refuses one on purpose.

`RUNNING.md`'s settings section carries the flags and a worked configuration.

## The link row

`core` today; `core`, `parallel` and `assets` at the destination §8 records.
No `ecs`, no `scene`, no `script`, no `render`.

That row is the product, not a side effect of it: it is why the `cdn` preset
configures on a container with no Vulkan SDK, no SDL and no shader compiler. The
`shared` tier enforces it - a `shared` target may link only `shared`, so a
presentation module on this link line fails the configure with the edge named.

## Running it

```sh
just cdn                          # build the program and only its dependencies
just serve                        # build and run it against the staged directory
just serve --store ./store --grant-key HEX --gui
./.cache/build/dev/cdn/cdn --help
```

`RUNNING.md` carries the whole flag list. The two modes are one program because
the signing key is separate: `--publish` builds a store and needs a signing key,
serving needs a grant key and holds no signing key at all.

## Watching it serve

`--gui` draws a scrolling terminal view of the origin - what is published, what
it weighs per kind and per asset, the five largest, and traffic in and out as a
live rate, an hour of one-minute buckets and a running total.

Two headers and the split between them is the point:

| Header | Owns |
|---|---|
| `cdn/Dashboard.hpp` | the arithmetic and the text. No terminal, no escape sequence |
| `cdn/Terminal.hpp` | raw mode, the alternate screen, a key, a frame |

Key decoding, scroll arithmetic and frame composition are free functions over
values, so everything an operator sees and presses is covered by a suite that
opens no tty. `Terminal::Open` is the one piece with no unit suite, for the same
reason `Renderer.hpp` has none: it needs the device, and a mock would close the
gap on paper only.

Bytes in and out are counted by `Engine::net` **at the socket**, which is why
`http::ServeReport` carries them: a count taken from parsed requests reports
zero for a peer loading a connection buffer and never finishing a message, which
is the traffic worth seeing.

Under the traffic it lists the assets that cost this origin the most processor
time in the last minute, with the stage each spent it in.

## What the work cost

An origin records each piece of its own work: loading a store, compressing a
group, serving a request, hashing an upload, training a dictionary. A piece has a
name, a stage, a start, an end, the processor time of its thread and the bytes in
and out. The last 16,384 are kept, in memory only.

`--share-work`, or `cdn.share-work`, lets another program read them at
`GET /work`. It is off by default, because the pages name assets. An origin told to
share without an ingest key does not start.

| Request | Answer |
|---|---|
| `GET /work` with the key in `x-atomic-ingest` | the oldest pieces that are kept, at most 1,024 on a page |
| `GET /work/<cursor>` | what came after the page that gave this cursor as `next` |
| a wrong key | 403 |
| any request while it is off | 404, as for a route that does not exist |

A request for work is not itself recorded, so a reader does not see its own cost.
`cdn/WorkPage.hpp` writes and reads the page. It is lines of text, so `curl` shows
it as well.

In Studio, give the origin's source the same ingest key in Preferences, open
Profilers > Content Processing and pick the source.
[ASSET_PIPELINE.md](../../docs/engine/ASSET_PIPELINE.md#what-it-cost-over-time)
says what each line of that graph measures.

- A group's cost is under one name, its first asset and how many more it holds
  (`meshes/a.mesh +11`). It is never divided between them, because nothing measured
  that.
- A very busy origin fills the record in less time than the graph is long. The
  graph shades the part it no longer has.
- The key and the names travel as plain HTTP. Across a network you do not trust,
  put the origin behind something that encrypts.

`cmake --preset cdn` is the bare configure: no client, no server, no graphics
stack. It is the one worth running in CI on a container with nothing installed.

## What is here

| Header | Is |
|---|---|
| `cdn/ContentRoot.hpp` | the boundary between a content name and the filesystem |

`ContentRoot::Resolve` is the only thing that turns a name into a path, and it
refuses by default - every name it sees arrives from outside the process. Two
checks, both load-bearing: components before touching the disk, and containment
of the resolved path against the canonical root. The first cannot see a symlink;
the second alone would accept a name that lands inside by accident.

## What is not here

The manifest, content addressing, chunking and hash verification belong in
`mono.engine/assets/` at `shared` tier, so the running game and the origin share
one implementation. Writing the format twice is how a format acquires a dialect.

HTTP range serving is `Engine::net`. A web dashboard for a fleet would be a
different program with a different trust boundary. **`--gui` is not that and does
not grow into it**: it reads this process's own counters over a terminal it
already has.
