# mono.cdn - module invariants

The content origin: a `shared`-tier library and a thin main. It moves bytes it does not interpret. Manifests, chunking,
hashing and signatures are `Engine::assets`, the group codec is `Engine::delivery`, HTTP is `Engine::net`.
[`docs/index.md`](docs/index.md) describes the deployments and the dashboard.

## The short link row is the product

The library links `core`, `assets`, `delivery`, `net`, `parallel`, `network` and `discord`, and no `ecs`, `scene`,
`script` or `world`. If it seems to need one of those, the design has drifted. The program adds `Engine::control` for its
MCP surface, and that brings those modules into the executable. Nothing in the library may depend on them.

Everything is `shared`, so the `cdn` preset configures with no graphics stack. `just check-cdn-is-bare` proves it: run it
after any change to a link line. Declare a dependency in the same commit as its first caller, and in
`expected_graph.json`.

Never write a manifest reader here. Two implementations of one format become two formats.

## The origin decides nothing about who

- `cdn::Gate` opens a grant and answers whether one bundle may be served. No accounts, sessions or player data: a second
  authority ends up disagreeing with the server.
- `Gate::Admits` and the HTTP routes take a content hash and never a path. A request that took a path would have to
  repeat the traversal check in `ContentRoot`.
- A refusal does not tell the client which check failed, because a reason is an oracle. The counters tell the operator.
- The MAC and expiry checks are in `Engine::assets`. Do not repeat them.
- `--grant-key` is required to serve. The signing key is used only by `--publish`, which is a separate run so that no
  serving machine holds one.
- The ingest and catalogue routes are off unless configured. The catalogue gives every name the origin holds to whoever
  asks, and that cannot be taken back. An ingested file's name is built from the parsed hash, never from client text.

## `CDNSettings` is the whole setup

Local store, cache and pure proxy are combinations of `LocalFirst` and `AllowUpstream`. Do not add a second settings type
or a proxy class: moving between deployments must stay a configuration change.

`AllowUpstream` is off by default, and on with no upstreams is refused, because that deployment looks healthy and refuses
every miss. Attempts are bounded.

## Upstreams

- `VerifyUpstream` compares the length with the signed manifest. That is not chunk verification, and the client is still
  the trust boundary. Do not describe the proxy as authoritative.
- A bundle the local manifest does not list is refused, or an upstream decides what this origin serves.
- An upstream returns uncompressed bytes. Its frame may use another dictionary.
- Count failed and rejected apart: down and wrong are different incidents.

## Publications

`Origin::Publish` swaps a `shared_ptr<const Publication>` and clears the prepared cache. A request is served against the
publication it was admitted against. Changing a live one gives a client a manifest that names chunks not there yet. A
null publish is refused.

## Preparing groups

- `Pump` gathers the work, looks in the cache, resolves payloads, compresses, then publishes results. Only compression
  runs on `Jobs::For`, and it is the only use of it here. Resolving is I/O and would hold a worker while it waits.
- A worker writes only its own index. `PreparePerPump` bounds one pump. A cancelled result is not cached.
- The cache key is the bundle and the dictionary. Keyed on the bundle alone, a second dictionary serves bytes the client
  cannot decode.
- A prepared frame has shared ownership, so eviction cannot free it under a reader. Inserting a key already present keeps
  the first frame.
- A payload source that returns nothing is a refusal, never an empty group.
- `Dictionary::Load` refuses bytes without a trained dictionary's magic. Zstd would accept them and lose ratio silently.
  Train at publish time only.

## Grouping

`Grouper` applies self-sufficiency, then the size mix, then priority. The order is the design.

- An affinity is never split, even over `GroupPolicy::MaximumBytes`: neither half would make anything appear. Oversized
  groups are counted.
- Affinity zero means "belongs with nothing", so each such asset is its own cluster.
- `GroupCandidate::Partition` keeps the copies for one kind of machine out of every other group. A whole group travels,
  so a phone would otherwise download desktop textures with its own.
- `GroupCandidate::Alone` keeps streaming cells out of the packing, or the first cell somebody nears brings the world.
  A video is alone too, because a client asks for one only when something plays it.
- The result must be deterministic, with an ordered map and the asset root as the last tiebreak. Origins that group
  differently stop sharing and nothing reports it.

## Resolving a name

`ContentRoot::Resolve` is the only way from a name to a path, and nothing may open a file around it. Both of its checks
are needed. The component check refuses `..`, `.` and absolute names and cannot see a symlink. The containment check
catches the symlink and alone would accept two spellings of one file. The root is canonicalised once, in `Mount`, which
fails on a missing root so that a bad deployment does not look like many missing files.

## The dashboard

- `Dashboard.hpp` produces text and emits no escape sequence. `Terminal.hpp` owns the device. Everything but
  `Terminal::Open` is tested without a terminal, and a mock of it would prove nothing.
- The live section has a fixed line count, or the content list moves under the reader.
- Sample on every pump and compose only when drawing. A skipped sample puts traffic in the wrong minute.
- `ServedBytes` is the group payload and `SentBytes` is everything that left the socket. Keep both.
- It holds no clock. `app/main.cpp` gives it `steady_clock`, and gives grants wall time.
- Raw mode swallows Ctrl-C on purpose and decodes it as `Key::Quit`. With the signal on, the shell is left in raw mode.

## Work

- `/work` names assets, so it is off unless configured, needs the ingest key and answers 404 while off. Keep all three.
- A request for `/work` records nothing, or a reader measures itself.
- A group's cost stays under one name. Dividing it between its assets would be a number nobody measured.

## Not here

Deployment infrastructure and large sample content live in other repositories.

Suites are `cdn.*`.
