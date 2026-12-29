# game - module invariants

L12, `shared` tier. The game file format, what every host does with a loaded
game, and the play messages a client and a server share.

## The file is authored content

- It is not `world::Universe::Save`, which writes a running universe for the same
  build only. A game file must survive an engine version, a diff, a merge and a
  hand edit. Do not join the two formats.
- No entity id is written. `id` is local to the document and only resolves
  references inside it.
- The format follows `ecs::Classes`. A property added to a class is saved with no
  change here. Only `Name` and `Parent` are structural. Any other rule by name is
  a reader for an old file or viewer-only state; put new behaviour on the
  `PropertyDescriptor`.
- A value equal to a fresh instance's is not written, so a later build gives its
  own default.
- An unknown property is warned about and ignored, because it loses one value. An
  unknown class refuses the file, because it would lose a subtree in silence.
- Another module's data goes in as that module's own text in one CDATA block
  (`<Sources>`, `<AssetPipelines>`). Restating it would be a second grammar.
- A block that can be made again is refused alone, with a warning, and the world
  loads (pipelines, rows of `<Physics>`). A bad instance refuses the file. Nothing
  checks that a new block does this.
- `<Physics>` holds names only. A group's index is local to one world.

## XML

`Xml.cpp` holds this format's tree, limits and writer over `core::xml`. It has no
DTD, external entities, namespaces or processing instructions, because each is a
known attack. `XmlStatus::Refused` must survive the mapping: it is the one status
that means somebody tried something. An undeclared entity is refused where it is
read and not by a sweep, because a `&` in a CDATA script is an operator.

## Collision shapes

- `CollisionContent.hpp` is the only conversion from a mesh to the shapes a
  `scene::Collider` names. A second one would disagree, and a client and a server
  would put one player in two places.
- Built-in meshes never arrive as content, so every host calls
  `RecordBuiltinCollisionShapes` on every world it simulates.
- Bake once into a table, then merge it into each world. The `Plane` has a hull
  with no faces, which is correct.
- A host that draws bakes what arrives with `ArrivingCollision`, on the pool. Until
  a shape is there its collider is the part's box, or the shape before it, so a body
  stands too high and never falls through.
- Shapes are shared by every world of the process, by the mesh's bytes. Never write
  into one a table holds, and call `Forget` when something newer takes the name.

## Packaged content

`PackagedContentReader` gives a world the collision shapes, root motion and sound
lengths of the `demoassets/` names it holds, from the program's own files. A host
that simulates registers `RegisterPackagedContentSystem`. It runs before the
systems that use the tables, reads a name once, and reads no name a world does not
hold. The store readers skip such names, so a store cannot give them.

## Dependencies

- `assets` yes, `bake` never: it carries the image and model decoders, and a
  dedicated server links this module. `bakegraph` holds the pipeline text.
- This module opens the path it is given and does not fetch. It resolves no
  content id; those bytes arrive from `delivery` or a store. Its only sockets are
  the ones below.

## What scripts reach

`ScriptNetwork` is everything a host allows its scripts: the lists, the trusted
certificates and the options. `HttpRequests.cpp` stands behind `HttpService` and
`WebSockets.cpp` behind `WebSocketService`.

- The list comes from the command line or the settings file, and from nothing a
  game, a script or a server wrote. It is checked where the connection is opened. The
  checks in `script` are for messages, not for safety.
- `net` calls back on its own threads. `Mailbox` is the only thing both sides
  touch, and a script hears of nothing before its runtime's next heartbeat.
- Peers are untrusted. Whatever they can make grow is charged to a limit in
  `WebSocketLimits` or `net::fetch::ClientSettings`.
- A program calls `ScriptNetwork::Allow` for a game's server scripts only. The
  client, Studio's Play clients, plugins and command bar, data-factory hosts and
  replays reach nothing.
- Log a place and a status, never a path, a header or a body. They hold keys.

## Player motion

`CapturePlayerMotion` gives a sleeping body zero velocity instead of no sample. A
client confirms input through these samples, so a player at rest would otherwise
collect unconfirmed input for as long as they stood still.

## Spray

- `StepWaterSpray` runs only in a world with an `effects::ParticleSystem`, which only a
  machine that draws installs. A test holds a server to no emitter and no look at a fall.
- Its emitters are entities without a `Hierarchy`, out of the predicted range. So no
  script finds them, no game file holds them and no authority sends them. Do not make
  them instances.
- `Store::Save` does take them along. What a user saves is a document and never that; a
  copy in memory, for a rollback or a frozen view, may hold them. The first step after a
  load removes them.
- Three emitters for each body of water, and none before it first sprays. Bursts say where,
  with `effects::EmitParticlesAt`; an emitter for each fall would be a batch for each.

## Motion matching

`MatchMotion` runs before the body steps and asks from the library's own frame,
never from sampled bones, so a server without a renderer picks the same clip. It
writes only the `AnimationTrack` it is part of.

Suites are `engine.game.*`.
