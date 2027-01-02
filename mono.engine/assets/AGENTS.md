# assets - module invariants

L8, `shared`. Content addressing, chunking, the hash tree, the signed manifest, and the runtime asset formats.

## Dependencies

- No edge to `scene`, `ecs`, `world` or `script`. That is what lets `mono.cdn` serve content with no simulation. The
  tier check cannot see it, so a new link in `expected_graph.json` is the place to refuse it.
- No network here. Fetching is `Engine::delivery`.
- No vendor type in a public header. `Hasher` sizes its own storage and asserts it in the source. A pimpl would allocate
  once per chunk hashed.

## Frozen format

Changing any of these rehashes or re-cuts content that already exists everywhere:

- BLAKE3-256, with no algorithm tag in `ContentHash`.
- `GEAR_SEED` and the gear table in `Chunker.cpp`.
- The domain tags: `0x01` interior, `0x02` root, `0x03` manifest signing, `0x04` descriptor, `0x05` session signing. A
  new use takes a new tag, listed here.
- `AssetKind` numbers. Append only. A reader takes an unknown kind as `Unknown`, so an older client survives a newer
  manifest.

Chunk sizes are not frozen. A manifest records what it was cut with.

## Hash tree and verification

- Keep both checks. The interior tag stops a subtree root passing as a chunk hash. The leaf count in the root stops a
  subtree passing as a whole tree.
- Leaves carry no tag: a chunk's address is the hash of its content alone, or dedup stops working.
- An asset root is a tree over chunk hashes, not a digest of the bytes. Verify with `VerifyAsset`, never with
  `Hasher::Of(bytes)`, which passes only for some small assets.
- `VerifyAssetShape` says nothing about bytes. Call it alone only where every chunk was already checked, as
  `ChunkStore` does.
- The manifest root covers the descriptors (name, kind, root) and the bundles, so swapped names fail. The asset root
  covers chunks only, because a name in it would break dedup. Descriptors are length-prefixed so `ab`+`c` and `a`+`bc`
  differ.

## Signing

- One signature, over the manifest root, in a domain-separated message. Add no signature per asset or request: it puts
  an asymmetric operation on the hot path and proves nothing new.
- Only a publisher (Studio, the content tools and the `cdn` CLI's publish step) signs a manifest. A serving origin, a
  server or a client holds no publishing key. Session identities use `SigningKey` with their own tag. The build does not
  check this.
- `SigningKey::FromSeed` takes real entropy. `core::Random` is not a cryptographic generator.

## Grants

- `Grant::Open` decodes into a local, checks the MAC, then judges scope and expiry. Judging an unverified field leaks
  what a forged token held. Compare the MAC with `VerifyBufsEqual`, never `==` or `memcmp`.
- A grant names content hashes, never a path. An empty bundle list is refused, not read as "everything".
- `nowSeconds` is passed in. This module reads no clock.
- Keep the forged, expired and malformed counters apart. An expired grant is ordinary, and a forged one is an alarm.

## Reading hostile content

- Anyone can run an origin, so every field of a manifest is hostile. `Manifest::Read` refuses and recomputes roots
  rather than believe them. Never return a partly built one.
- `Submesh::Material` and `Texture` are strings, not `core::Name`. Interning names from content grows a process-wide
  table without bound. The consumer interns when it registers the mesh.
- A mesh file stores no bounds, and a texture stores no size per mip. Both are derived, because a stored copy is the
  one an attacker picks.

## Canonical bytes

Two builds of one content set give identical manifest bytes: assets by name, bundle members by hash, bundles by root,
chunks in stream order. Insert in sorted position. `RootOrder` holds positions into `AssetsByName` and no facts of its
own, so update it in the same call that changes the list.

## Chunk store

- The disk layout lives here because a publisher writes it and a client reads it.
- Chunks are stored uncompressed, so dedup works. Compression is per delivery group, in `Engine::delivery`.
- Every read verifies. `ReadBundle` produces a group's payload and `SliceOf` says where each asset sits. Use both, so
  the two ends cannot disagree.
- Which assets share a bundle is the origin's policy, not format.

## Textures and mips

- `TextureData::Mips` is beside `Pixels`, never joined to it. Many callers check `Pixels` against the base size.
- `BuildMipChain` is the only box filter. A second gives two answers for the same half-size image.
- A flipbook's chain stops at the last level whose cells halve exactly. One more bleeds the next frame in. A grid that
  does not divide gets no chain, and a 1x1 grid gets a full one.
- A generated built-in builds its own chain. Nothing after it will.
- A container may be `Texture::MAXIMUM_DIMENSION` a side, but an image a game gets is at most
  `core::MAXIMUM_GAME_IMAGE_SIDE`. `Renderer::AddTexture` applies that with `FitGameImage`. A loader on the frame thread
  calls `DropOversizedMips` first, which never filters.
- `LevelBytes` sizes every level. `BytesPerPixel` is zero for a block format, so code that reads pixels calls
  `DecodeBlocks` first or refuses.

## Meshes

- `Write` is exact and `WritePacked` is for a store: 16-bit positions in the mesh's box. Never write a mesh packed twice
  in one pipeline, or the rounding adds up. `Read` takes both.
- Collision reads the same mesh on every machine. A `DeliveryProfile` copy may hold a texture or a generated level,
  never a changed base mesh.
- `OptimizeMesh` keeps the triangles of each submesh and changes only their order. It moves morph deltas with their
  vertices.

## Built-in meshes

Each is a unit shape about its origin, from -0.5 to +0.5, since the renderer folds `HalfExtent` into the model matrix.
`tests/Builtin.cpp` checks winding and that closed shapes are manifold.

## Clips and poses

- A clip holds each joint's change from rest and not the rest itself. Code that places a joint takes the rig beside it.
- `Animation::Read` accepts a compressed clip and returns ordinary keys. Only a reader that must stay small uses
  `PlayableClip`.
- The compression bound is on placed joints, measured. Do not replace the measurement with a per-channel estimate.
- `PoseDatabase` sums a distance and its bound through the same eight lanes in the same order. Change both or neither:
  the search is exact only because rounding cannot reorder them.
- `LocomotionSet` is authored in code. A change to it changes baked databases, so bump nothing, but expect new bytes.

## Packaged names

- `Packaged.hpp` is the only rule for `demoassets/` names and the only place that turns one into a path. The name can come
  from a server, so it is checked before it touches the disk.
- `IsPackagedName` also answers for `@profile/demoassets/`. Code that refuses the prefix must use it, never a compare.

## A program that ships as one file

- `Bundle.hpp` is its reading half and `mono.build/Bundle.cmake` the packing half. `OpenBundle` unpacks the small files
  once a version and moves `core::Paths::Assets` there, so no other code knows whether a program was one file.
- Demo assets stay inside the program, so `FindPackaged` finds no file there. Ask `HasPackaged` and read with
  `ReadPackaged`.
- The unpacked folder may be deleted at any time. Write nothing there that cannot be written again.

## Forms, kinds and policy

- `ContentForm.cpp` has the only extension table: form, kind and whether it is a source. Add no second one. Derive
  lists from `AllForms`.
- The publisher sets the kind in the manifest. Code that handles delivered content reads it there. `KindOfName` is for
  authoring tools that have only a file name.
- Every place that decodes, copies or publishes content by name asks `ContentPolicy` first, before any decoder runs.
  Report a refusal by name and count it apart from failures.
- Everything is allowed by default, `Unknown` too. An undeclared flag reads `false`, so a program that forgot to
  register the table must not refuse its whole bake.

## Work log

- `WorkLog` is always on. A `WorkScope` is one file or one stage of it, never a row, a pixel or a chunk: each takes the
  log's lock twice and reads the thread's clock twice.
- Every number in it was measured. A GPU time comes from timestamps, and work that has none says zero. Processor time
  is the thread's own, so work given to other threads opens a scope there.
- Only the outermost scope of an asset counts bytes, or its stages add up to more than went in.
- `Describe(WorkStage)` crosses a wire. Append stages, and never rename one.

The parsers for shaders, procedural descriptions, cell bundles and the clip, pose, mesh and texture formats have libFuzzer
targets in `fuzz/` (`MONO_FUZZ_*`).
