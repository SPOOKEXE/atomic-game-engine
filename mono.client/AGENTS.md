# mono.client - module invariants

The client program: `Mono::client`, a `client`-tier library, and a thin main over it. `mono.studio` and
`mono.unified_tests` link the library and draw worlds through it.

## What belongs here

- The window, swapchain, event loop, content pump, and the presentation half of a world. Engine code that needs no
  device goes under `mono.engine/`.
- A program decision (default content origin, command line, frame budget, exit code) lives in `app/main.cpp` or on
  `Client`. Turning a world into a draw list, voices or pictures is presentation and lives in the library.
- One collector draws a world. Both the local and the replicated path build rows with `scene::MakeDrawInstance`, and
  Studio links this code. A second collector drifts.
- No `server/` header and no `Mono::server` edge. If single-player ever hosts a server in process, that edge is an
  explicit `ALLOW_TIER_ESCAPE Mono::server` in `CMakeLists.txt` with a reason.
- No component here that means what a `scene` component already means. Both programs register the same `scene` types
  under the same names, so snapshots cross with no translation.
- Anything a second world in this process would want its own of goes in the store (draw list, camera, bounds). What it
  would not (window, swapchain, parsed options) goes on `Client`.

## A replicated world is presented, not simulated

- No system advances a replica. A simulation system there disagrees with the authority more on every tick. The one
  exception is what `scene::NetworkOwner` gives this player: `Client::SubmitOwned` steps those bodies with
  `physics::StepOwned` and sends their rows.
- Interpolated and dead-reckoned poses go into a `DrawInstance` and never into a component. Otherwise the world would
  depend on the frame rate. `replication::SnapshotBuffer` picks the two received ticks, not `PreviousTransform`.
- A picture makes again only the draw rows that may have changed (`RetainedRows` in `src/Replicated.cpp`). A new input of
  a row goes into `RowWrites`, or its change is not drawn. A test compares against `RebuildReplicatedRows`.
- Only a row with `scene::Motion` and no `scene::NetworkOwner` is dead-reckoned, bounded in time by
  `InterpolationSettings::ExtrapolateSeconds` and in distance by `RECKON_HALF_EXTENTS`, because no broad phase runs.
- The replica's camera comes from `AimReplicaViewer`, in the predicted-entity range, so it never takes an index the
  authority mints.
- The store is adopt-only before the VM opens (`SetAdoptOnly`). Opening a VM and installing `GuiService` both ask
  whether minting is legal, and an index taken in that gap is one the server also hands out.

`BuildReplicatedWorld` is the only builder of a replica: `--connect`, Studio Play and the portal copies add nothing
after it. When you add a system to `InstallPresentation` or `InstallClientWorldSystems`, decide whether a replica
needs it too. These stay out of a replica:

- `capture-previous`, `snap-portal-transit`, `sync-rendered`, `move-camera`: the replica draws from received ticks.
- `character-control`, `controller-taps`, `character.link`: the host submits and predicts the move and clears the
  latched taps with it, and the character arrives linked.
  Reclaiming an orphan would destroy an authority row.
- Physics simulation and contacts, gravity, world membership, ownership, terrain, wormhole riding and frames, and
  transfers: their results are authority rows that arrive.

## Local character through a wormhole throat

- The prediction carries its own `Throat` and steps it with `physics::CapturePredictedThroat` and
  `physics::StepPredictedThroat`, with no store write. Through a stand-in it is held at the throat's edge. It never
  crosses worlds.
- A replay starts from the authority's `scene::WormholeRiding`. One that lands close in the same throat keeps the
  prediction (`KeepAgreeingThroat`), or the body flashes to the other mouth for a tick.
- The body is drawn once. `replica-camera` mirrors the riding prediction as a client-local `scene::WormholeRider`, and
  the authority's riding of a `RenderPose` root is not drawn.
- Read `scene::DrawnTransitOf` for the turn, so the camera and a held key turn when the body is drawn through.

`tests/WormholeReplica.cpp` covers this over a delayed loopback link.

## Scripts on a replica

- `script::ClientScriptsIn` picks them: a `LocalScript` under this viewer's own `Player` or under `ReplicatedFirst`.
  A single-player host is not filtered that way, because it owns its world.
- Scripts arrive after the VM opens, so the heartbeat's `Runtime::UpdateScripts` starts each one once.
- `ecs::Store` refuses a property write or a mint from a client script, as a raised error. Add no refusal here.

## Interface and input belong to the world the player stands in

- Layout, compile, routing, typing and event delivery all use `Client::InterfaceWorld()`. Compiling another world
  delivers a press to a VM that does not own the button.
- `MouseBehavior` and `MouseIconEnabled` are per world. Read them from that store when the window call is made. Keep no
  copy: `AppliedPointerMode` and `AppliedPointerIcon` record only what SDL was last told.
- `EnsureLocalPlayer` runs before world scripts, so a top-level `Players.LocalPlayer` is valid. Never reset an empty
  `StarterGui` over a live `PlayerGui`: it deletes the interface.
- Apply typed text before `Router::Update`. Routing first posts the characters into the box just clicked.
- Call `SDL_StartTextInput` only while `gui::FocusedTextBox` answers, and only on a change. It raises a keyboard on a
  phone. `--type TEXT` with `--click NAME` checks the rest of the path headless.
- A program binding is a row in `BINDINGS` (`src/Actions.cpp`) with an `Action`. Script keys come from
  `input::KeyOf`. Do not branch on `event.key.key` elsewhere. Escape releasing a focused text box is the exception.
  `tests/Actions.cpp` checks that every action has a name and a binding.

- `PlayerSettings` is the one table of what a person may change, and `Options` is what the client runs on. A new
  setting is a row of `TABLE` in `src/PlayerSettings.cpp` with its command line options and its flag: the menu, the
  file, the pins and Studio Play follow. Never change an id, since it is in people's files. Write a winner into
  `Options` through `Apply` only.
- What can hang or crash the renderer is `OnTrial`. The mark is in the file before the change is ten seconds old, so
  call `PlayerSettings::Tick` after the present and `Leave` only where a person chose to go.
- The controls page (`ControlsMenu`) edits the interface world's `InputActions` and nothing else, and
  `ProfileKeeper` saves what changed. `Input.ReleaseAll()` runs while the menu is open, but not while the page
  listens for a control: the capture has to hear the press.
- A run with `--headless`, `--frames` or `--profile-seconds` reads no profile, so a capture or a benchmark does not
  depend on whose machine it runs on.

## The engine menu (`EngineMenu`)

- It owns a `Universe` of its own, and that is the wall: no game script or plugin has a handle that leads there. Put
  nothing of it in a game's world, and give its script no name for anything of a game but the rows its host copies.
- Its program is `src/EngineMenuSource.cpp`, in the binary. Never load it from a file, a game or a content source.
- Its script asks and the host decides. `Set` checks a value again, and wishes run after the menu's world is left,
  because a host enters worlds of its own.
- The host gives a frame's input to the menu or to the game, never to both, and does not call `Input.ReleaseAll()`
  for it: that ends a held slider. A press begun before it opened stays the game's.
- While open its `Signature` is part of the interface signature, or an unchanged frame hides what it changed.
- The script writes a property only when it differs (`set`). An open menu nobody touches rebuilds nothing and uploads
  0 bytes, and `tests/EngineMenuPicture.cpp` holds it to that.
- When its script fails, `Fallback` has the rows that need no script: resume, reset graphics, leave.

## Order in the frame

1. The swapchain wait comes before input is read, or every frame is drawn from input one frame old.
   `Actions::BeginFrame` clears edges before the event pump, not after. Clearing later drops actions nobody read.
2. `PumpContent` runs before the simulation and outside every pass. Content that appears mid-tick is a desync.
3. The simulation phases run zero or more fixed steps, then `PreRender` runs once.
4. The replica's apply, then `PumpSounds`, then presentation, so a sound started this frame is heard this frame.

- Simulation reads `Time().Delta` and `Elapsed`. `FrameDelta` is for presentation only. A camera placed by a
  simulation system uses simulated time, or it moves at another speed than the world.
- `PreviousTransform` is captured in `PreSimulation`, before anything moves.
- `ClearTimings` is once per frame, not per tick.
- Debug panels show the last published frame. Do not call `EndFrame` early to "fix" it: the render pass would be
  missing from every graph.

## Unchanged frames and content

- When every layer's signature hits, the frame acquires no command buffer and no swapchain image. A swapchain image is
  not a cache. If a frame could not be acquired, do not commit the candidate signatures.
- Keep the cache decisions and the upload counters apart in diagnostics: an unchanged frame that submits and a cache
  hit that still uploads are different bugs.
- `OfferPublishedContent` hands worlds names, never content. Asking by kind would fetch the whole catalogue.
- `CollectWantedContent` runs only when a component that names content changed. The gate also counts rows, because
  removing the last reference leaves no changed row.
- Delivery resolves and decompresses synchronously. `delivery::IntakeBudget` holds a late arrival, it never drops one.
- A mesh, a texture or a sound is decoded by `ContentDecoder` on the background lane, and the frame only registers what
  is ready, by a budget of decoded bytes. Count what it holds as waiting, or a capture is taken too early.
- Ask for a mesh's own textures and a material's colour map when they become readable. The walk does not find them.
- One request and one GPU texture per content name, whatever the number of users. Rebuilding the delivery client
  clears the request memo and the revision baselines together.
- A session with no content source still gets a delivery client, for `demoassets/` names only
  (`ContentSession::PackagedOnly`). Code that asks "is there a source" must ask for that flag too.
- `ContentResidency` releases names only in a world that streams.

## Sound and video

- `Sounds.hpp` is the only place that knows both an entity and a mixer node, and `Videos.hpp` the only one that knows a
  `VideoFrame` and a decoder. One stage per world: node ids and entities are unique only inside their own owner.
- Post only what changed. The command queue is bounded, and a full one drops.
- Write a last-posted value only after `Post` returned true. Build a voice all at once after `CommandQueue::Free`, or
  not at all. Keep a teardown in `PendingCloses()` until it lands. A dropped command taken as sent is a fault for the
  life of the world.
- A headless run opens no sound device unless `--sound` names a file. SDL waits without a limit for a sound server that
  does not answer.
- Schedule a start against the sample clock. Decode and resample once, at delivery. `DecodeAudio` picks the decoder
  from the bytes, not the name.
- Videos decode on `VideoWorker`, and a late picture is dropped. The audio clock corrects the picture, never the
  reverse, and a device clock that stands still is ignored. Only elements the layout drew are played. A data factory
  decodes inline so its runs repeat.
- A game names videos and sounds without a limit, so each has one byte budget for the client: `MAXIMUM_VIDEO_HELD_BYTES`
  and `MAXIMUM_SOUND_HELD_BYTES`. What no world uses goes first, and what still does not fit is refused. Only so many
  pixels decode at once. A new way to load either must count against the same budget.

## Update counts

`Client::FollowUpdates` is the only place that switches `core::DeltaProfile`. A new reader of it adds its wish there. A
frame of it closes only when a picture was drawn, because most turns of the loop only wait for the next one.

## A split world

`ClientShards.cpp` changes the host that serves this client and keeps the replica, its scripts and its content.
Anything new that holds on to `Connection` or `Socket` has to be handed over in `Client::AdoptShard` too.

## Rooms seen through a portal

`ResolveDestinationWorld` prefers a local replica of the far world (approach copy, successor, or the room just left)
over a remote endpoint's image. Keep the retained copy while the eye's world still has a mouth back into it. Only the
first contact, before any state or all six cube faces have landed, may be empty.

A flat doorway to a world held here takes no cube faces: `ClientDoorways.cpp` draws its picture, and those of the
doors inside it, before the displayed view. Present each copy once a frame (`PortalPresented`), or its particles step
twice.

The eye and the body cross on their own. While `scene::EyeWorld` says the eye is away, `PrepareAwayEye` shows the far
copy as the display and the ear stays at the near mouth. A body part way through a flat doorway has rows in far
coordinates that no other world draws: `Guest` puts them in the far picture and maps them back into the near view.

`PortalCopies` holds up to `game::MAX_PORTAL_APPROACHES` worlds, one a destination. The first thing a copy's connection
says is its `Approach`, which makes it a viewer there; the answer says how far around its doors that server sends it.
