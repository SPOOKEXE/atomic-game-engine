# delivery - module invariants

L11, `shared` tier. Gets content from wherever it is to whoever asked: the source list, the local cache, the group codec,
the fetch path, the relay and the uploader.

`assets` (L8) says what content is and has no network. This module is above it because fetching needs `net`, a lateral
edge named in `expected_graph.json`. `mono.cdn` links this module and never the reverse. Nothing here looks inside an
asset.

## A result becomes visible in `Pump` and at no other moment

A fetch lives inside a tick, and the caller pumps at the barrier. Content that arrived at a moment the network chose
would make two machines simulate different things. So there is no callback, future, blocking wait or background thread,
and none may be added.

## The client trusts the manifest, not the origin

The checks run in this order:

1. The manifest's signature, against `DeliverySettings::Publisher`. Everything below is checked against the manifest.
2. A group's decompressed length, sized from the manifest and never from the frame. A frame can claim any size, and
   believing it is a decompression bomb.
3. Every asset cut from the group, against its root.

A source that fails any of them is passed over for the next one, so a bad origin can withhold content and cannot replace
it. A relay moves bytes and not the trust boundary. An unset publisher key is refused, never read as "trust anything".

Verify with `assets::VerifyAsset` only. An asset root is a tree over chunk hashes, so `Hasher::Of(bytes)` is right for
some small assets and wrong for the rest.

## Names the program ships

`demoassets/` names are answered from `DeliverySettings::Packaged` before the cache and every source, and from nowhere
else. They are unsigned because they came with the program, so nothing that travels may reach them:

- `Resolve`, `RequestRoot` and `RequestKind` skip a manifest entry with such a name. A new way to deliver one must too.
- They need no manifest and no source. `MakeAssetClient` takes settings with neither when `Packaged` is set.
- They are still read in `Pump`, a bounded number of bytes each time. A missing one is logged once.

## Sources

- The order of the list is the whole policy: stop at the first source that answers. Do not add a strategy or a mode
  beside it, because two places would then decide the order.
- The cache is asked first and is not a source.
- A list that came over a wire must fill `AllowedHosts`. A client that can be told to fetch from any host is a
  request-forgery tool. The check lives with the list, so a new call site cannot forget it. Empty means no restriction,
  which is right only for a list a person typed.
- `Endpoint::Parse` refuses host names, because resolving one blocks. Do not work around it.
- `Uploader` is the opposite of a fetch: every write origin gets every file. It does not sign or publish.
- A relay carries a closed list of routes (`Relay.hpp`). A prefix test would let a peer name the origin's other routes.

## Copies for one kind of machine

- `assets/DeliveryProfile.hpp` has the naming rule. A copy is an ordinary manifest asset called `@mobile/NAME`.
- `Request(name)` picks the copy for `DeliverySettings::Profile` and answers under the plain name. No caller asks for a
  copy by its own name, so a scene is the same text on every machine.
- A missing copy is the plain asset, never a failure. `RequestKind` lists authored names only.

## The cache's byte total only triggers a walk

`ContentCache` keeps a running total that decides whether `MakeRoom` walks the directory. What to evict always comes from
the walk. Another process can change the directory, so a remembered listing would leave files that nothing ever evicts.
Eviction goes an eighth below the ceiling, or a full cache walks on every store.

## A large bundle never sits in memory

- A bundle of videos and any bundle over 32 MiB is fetched in ranges, expanded as it arrives and written to the cache
  one verified chunk at a time. The caller gets `Asset::Stream`, a `CachedAsset`, and `Asset::Bytes` is empty.
- `CachedAsset` checks every chunk it reads against the manifest, because the file can change after it was stored. Do
  not hand out a path or a file handle instead.
- What is in flight and what is held for a caller each have a ceiling in `Client.cpp`. A server can sign its own
  manifest, so a size in one is a claim and not a promise. Check a new allocation against a constant here.
- Videos stream only where the caller set `StreamVideos` and there is a cache. A relay carries whole routes and
  refuses a bundle over 64 MiB.

## Groups

- The codec and the dictionary live here because the origin compresses and the game expands. Two copies would drift.
- Compression is per group. Chunks stay uncompressed at rest, because deduplication works on them.
- Keep the Zstd content checksum on. Zstd leaves it off, and then a flipped byte expands cleanly to wrong content.
- A request names an asset and a whole group travels. The other members go into the cache.
- A group is its members joined in `BundleEntry::Assets` order with no index. `Manifest::SliceOf` is the only definition
  of where a member sits. Do not compute offsets here.

## `IntakeBudget` limits what one frame absorbs

The cost is decoding and uploading what arrived, so the budget is in bytes. What does not fit goes back to the caller's
pending list and is never dropped. The first arrival of a frame is always admitted, or an asset larger than the budget
would wait for ever. Client and Studio both use this class: their frame loops cannot be tested, so the rule stays here.

## Checking a change

Suites are `engine.delivery.*`, and `cdn.service` runs both ends together.
