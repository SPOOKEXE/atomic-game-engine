# scene - module invariants

L7, `shared` tier. What a thing in a world is: the components, the class tree,
the resources they index and the draw payload a world publishes. Put a new file
in the folder of the seam it serves (`cameras/`, `characters/`, `streaming/` and
so on); `src/`, `include/engine/scene/` and `tests/` mirror each other.

## What may go in

The test for any type or field here: **could a server with no graphics stack
installed produce this value, and mean it?** If it needs a device, a swapchain,
an image format or a shader's struct layout, it belongs in `render`. The tier
check catches a link to `render` and cannot catch a GPU layout written here.

- `shaders/` is the exception: the `engine.*` surfaces, kept as text because a
  server reads their parameters. A file dropped there is embedded, listed in
  Studio and named by its file name. `Vertex` in one calls `PassObjectSpace`,
  and reaches none of the script's own functions.
- `MaterialOf` says which Material a part wears: its `MaterialInstance`, else
  its last Material child. A frame calls `SyncMaterials`, which returns at once
  when nothing moved. Code that reads a look outside a frame, on a server or
  for an export, calls `ResolvedAppearance`, which writes nothing.
- A `MaterialGraph` is text and the text is the document: the canvas, a script and a save all write it. A
  parameter is data and a keyword is a shader, so only a new keyword set in use compiles anything.
- What resolution writes into `SurfaceAppearance` is never saved or sent. A new
  derived field stays out of `WriteSurfaceAppearances`.
- `Visual::Mesh`, `Surface::Material` and a collider's geometry are
  `core::Name`, because they cross a save file and a wire.
- Nothing that reaches `world::ViewChannel` holds a pointer.
- Simulation belongs to the module that owns the solver. A system registered
  here computes from this module's own rows only.

## Dependencies

The build cannot refuse most of these, so they are conventions.

- No edge to `physics` (above this) or `assets` (also above). A caller that read
  a mesh or texture hands over the numbers.
- `spatial`: `LayerMask` and the collision group table. No proxy, grid or cached
  cell index in a component.
- `collision`: the shapes `CollisionShapes` holds. No file reading, and no hull
  building in a property setter. A `Collider` names its shape and never holds it.
  `game` fills the table for every host. A compound is the exception:
  `RefreshCompoundShapes` splits a mesh at the start of a physics step.
- `world`: the cell and origin value types `streaming/` uses. A function here
  takes an `ecs::Store &`, never a `Universe` or a bus, so physics tests need no
  universe.
- `wormhole`: the sanitizer, so every reader of a mouth sees the same clamped
  values.
- `gui` may not link this module, nor this module `gui`. `gui` finds `StarterGui`
  and `PlayerGui` by name; `examples/tests/Scene.cpp` pins those names.

## Registration and bytes

- **Append to `RegisterSceneComponents`, never insert or sort.** Component ids
  decide archetype order and so the order floats are summed in.
- Register every type there. `ecs::Components::Seal()` runs at start-up, and a
  type first seen after it aborts the process.
- A component that holds a `core::Name` needs a hand-written writer that writes
  text. The plain `Register<T>(name)` would save a process-local id.
- Padding reaches the file. Name it (`Reserved`) and keep it zero, or two runs of
  one scene differ and `just determinism` fails far from here.
- A new `InputState` field comes out of `Reserved`. `SIZE_IS_PINNED` in
  `Input.cpp` refuses one added to the end.
- A mesh lies in its part one way, `FitMesh`: middle on the part, stretched to its
  size. The renderer, the paint and `FittedShapes` all use it. A shape in
  `CollisionShapes` is as authored; nothing but `FittedShapes` moves one.
- The arrays of an `EditableMesh` are `core::SharedArray`: worlds that commit one
  prepared mesh hold its bytes once. Write through `Edit()`, once for a loop, and
  never keep the pointer of a read past a write.
- The first collision shape of an editable mesh is shared by the worlds of a process
  (`ShareCollision`), and one that replaces it is the world's own.
- `CollisionShapes` and `MeshCatalogue` are registered with an empty writer:
  `Store::Save` refuses a resource with none, and a receiver derives them from
  its own content. Never send a derived shape or count.
- `TagTable` is the opposite. Its names are saved with the masks, because a mask
  without its names means nothing.

## Parts

- `Part` is a class, not a component. `MakePart` is the only constructor for
  anything under `BasePart`; extend `PartDesc` when it cannot say something.
- `Transform` is world space. Parenting moves nothing. Refuse a local transform,
  a dirty flag or a propagation pass.
- `Simulated` present means the world may move the part. It is not in a class
  set, so a still part costs no row visit and a new part is safe by default.
  `AnchoredProperty` is the only place that inverts it.
- A sleeping body keeps `Simulated` and loses `Motion`. Test `Simulated` when you
  ask whether a thing can move, or a settled crate becomes a wall. There is no
  sleeping flag; `physics/AGENTS.md` says why.
- `RigidBody` stays on an anchored part. It holds what the author typed.
- Keep these apart: `Motion` from `RigidBody` (a platform has no mass), `Surface`
  as a name into `SurfaceTable`, `PreviousTransform` from any render history,
  `Camera` (many) from `ActiveCamera` (one).
- `Bounds` is a local half extent. Store no world box, triangle count, LOD level
  or terrain chunk on a row: a stored derived fact goes stale in silence.
- `Visual`, `SurfaceAppearance` and `Tags` are on `BasePart`, because the draw
  collection is a batched walk over fixed columns.
- `Suspended` rows belong to a resting streaming cell, or wait for a planet's map
  or for the edits of its ground that lie packed (`AwaitsGround`). A walk that moves,
  animates, runs or pushes rows leaves them out. Queries, contacts with running
  bodies and drawing keep them.

## Properties and classes

- Keep the class tree and names Roblox's. A tree that differs from the one
  scripts expect is a migration nobody asked for. A second spelling of one thing
  is the duplicate to refuse.
- A property converts; the storage does not change shape to suit it.
- Do not declare a property for scripts alone. The manifest, the generated
  declarations, both VMs and the save file read it too.
- A class says its own kind. No `Kind` property beside `Light` or `Constraint`
  classes.
- A property over a `core::Name` is `PropertyType::Name`, not `String`. The wrong
  one passes raw byte tests and fails at the first script assignment, so assert
  the declared type in a test.
- A getter creates no resource: `TrianglesOf` reads, `MeshesOf` may create.
- `PivotTo` is `target * Offset⁻¹`.
- `Sound` has no position. Where it is heard from is its parent. Nothing here
  plays audio; the client does. Where it is in its clip is worked out from
  `SoundPlayback`, so write that only when playback changes, never per tick.

## Services, players and characters

- Find a service by class (`ServiceOf`, `ServiceUnder`, `WorkspaceOf`), never by
  name. A script may rename one, and `InstallServices` would then add a second.
  A spawn pad is content: `IsSpawn` also accepts a part named `SpawnLocation`.
- `InstallServices` is the only caller of `Store::Protect`. A delete or reparent
  an author asks for goes through `DestroyAuthored` or `SetParentAuthored`; the
  engine's own go through the plain ones.
- `AddPlayer` copies `StarterPlayerScripts` and `StarterPack` once.
  `LoadCharacter` copies `StarterCharacterScripts` and `StarterGear` on every
  spawn. Do neither in `SetActiveCharacter`: swapping bodies is not a spawn.
  Whoever spawns also calls `gui::ResetPlayerGui`.
- Everything under a `Player` is private to that player on the wire. A new
  container needs the scoping test in `server.replication`, both ways.
- `PlayerCharacters` is the only record of who keeps a model, and only
  `SetActiveCharacter` hands out a player lease. No back-reference on the model.
- `Vector3::YAxis` is not up. Ask `WorldGravityOf` once a pass and `WeightOf` a
  row; `Gravity` read by hand misses planets and controllers. A flat world must
  take the old path to the bit.
- `OwnGravity` is worked out by `SyncGravityControllers` on each machine and never
  sent. Only bodies that move carry it.
- Input is `CharacterIntent`, written under the current lease.
  `Humanoid::MoveDirection` is the step's output.
- `TakeDamage` is the only way to lose health from C++, and `IsDead` the only
  test: it treats NaN as dead. The body stays until `LoadCharacter` replaces it.
- The respawn deadline is a tick number from the fixed delta, and `FindSpawn`
  takes the first usable pad in tree order. A float timer or a random pad breaks
  replay. Compare team colours with `SameTeamColour`, never `==`.
- `RemoveCharacter` stops, destroys, then releases. Released first,
  `CharacterRemoving` fires for nobody.
- A tool is equipped when its parent is a character. No flag repeats that.
  `UpdateToolGrips` runs on replicas, so it only places handles and never
  reparents. Every client use goes through `AcceptToolActivation`, with the
  player taken from the connection.
- Input policy is Luau (`PlayerModule`). It writes `LocalMoveIntent`, which is
  local to the client.
- Frames outnumber ticks. A writer calls `LatchPresses` once a frame and a reader
  `ConsumeTaps` once a tick. A new device latches in the same call.
- `Bone::ParentJoint` is lower than `Bone::Joint`, so `ResolveBones` is one
  forward pass. Nothing checks an importer for it. A `Bone` takes no `Transform`
  and no `Attachment`.
- `scene.ik` runs before `character.pose`, so it places each rig a character wears
  itself, then feet, controllers and springs in that order. Solved a frame late,
  a held foot skids whenever the body changes speed.
- An inertial transition carries `AnimatorCurve::Value`. Read `Now` for a fact,
  such as a planted foot.

## Tags, drawing and mirrors

- A tag's bit is its index in `TagTable::Names`. Never sort the table or free a
  bit. The thirty-third tag is refused, not aliased.
- A tag filter is typed as names and stored as a mask. Build the mask in a local
  and assign it once.
- `Rendered` is derived by a sweep and not kept up at each write, because
  ancestry is not local. `SyncRendered` skips on component revisions, and
  otherwise reads only the rows a `MembershipJournal` lists.
  It must not hash every row on a steady frame.
- `KeepLoaded` drops a part whose named mesh has not arrived and keeps one that
  names none, which is the cube. Rules on what reaches a draw call live here,
  where a test can run them.
- `ResolveCamera` is the one place camera matrices are made, and `ReflectCamera`
  the one place a mirror is. `ReflectCamera` takes no store, so a mirror inside a
  mirror composes. Pass it four frustum corners or none.
- A camera may have parallel rays (`HasVanishingPoint`). Measure an angle or a depth
  to a surface from `ViewerOf`, and start a ray with `CameraRay`. Compare an authored
  distance with the one from `Viewer::Afar`, times its `DistanceScale`: position and
  scale from the same viewer. None of them asks which projection it is.
- Zero `SurfaceBounces` means the world has no opinion.
- `FogEffect` is the one distance fog, a line or haze ([FOG.md](../../docs/engine/FOG.md)); `Atmosphere` is
  scattering.

## Surface masks

The guide is [SURFACE_MASKS.md](../../docs/engine/SURFACE_MASKS.md).

- Paint is `max`, erase is `min`. An edit whose result depends on the order or
  the spacing of its stamps breaks replay and two people painting at once.
- A tile's key means a place only with the `CellSize` and `PaintedSize` beside
  it. Hand the masks along with a key, never the key alone.
- `Keys` ascend, `Tiles` match them and no tile is bare. `SurfaceMaskCodec` refuses
  bytes that break this, so nothing past it checks again. It reads saves, replicas
  and clipboards: run `just surface-mask-fuzz` after a change to it.
- A generated terrain chunk holds nothing. `MaskHolderOf` gives `Workspace.Terrain`.
- `ScatterMask` may read only the seed, whole grid cells and the painted shapes.
  An entity id, a visiting order or the asked box in a point's place breaks the
  seam between two regions. The box only decides which points are given.
- Replication reads a layer's `Revision` in place of its tiles. A write that takes no new
  one from the world's table never reaches a client.
- `HoldScatterGround` is what a worker scatters over in place of the store. What decides
  a point must be in it and in its `Look`, or a held ground goes stale unseen.
- `REACH` in `SurfaceMaskScatter.cpp` covers every round. More rounds need more
  reach, or a point depends on which box asked.
- A replica adopts rows and writes none, so changes are found by revision
  (`TakeMaskChanges`), never by a log beside the writes.

## Wire

- State a bound of `Wire.hpp`'s error only with a case in `engine.scene.wire` that comes
  close to it.
- The position grid's step is a power of two, or a floor on whole metres is off on every
  client. What was placed between its steps crosses exact even while it moves (`WantsExact`), so
  what may move every tick must not look placed. What stands still crosses with no loss
  wherever it is (`WriteExact`).
- Clamp outside the extent on encode and on decode. Wrapping looks like a real
  teleport. `WireCoversWorld` checks an authored extent.
- Give no wire form to a component that does not replicate.

## Wormholes

This module holds the state. `physics` steps riders and `script` hands them to
another world.

- `PortalTransform` is the one crossing map. `Carry` scales a length or a
  velocity; `Rotate` only turns. An angular rate uses `Rotate`.
- A cross-world capture holds owned bytes and packet-local names, never source
  handles. `BodyIdentity` is the key that survives.
- `WormholeCrossingLog` is `Offer`, `Commit` or `Cancel`; the consumer clears it.
- `PortalTransitSeen` must never replicate (`replication::Defaults`). The serial
  would arrive with the crossing it describes, and the body would slide between
  the two places. `physics` also writes it when a rider leaves, which is right
  only while it stays local. The camera script's last seen serial is the same.
- `EyeWorld` is there only while the active camera's eye is past a stand-in; its `Transform` is then a point in the far
  world. A following camera's `Transform` may be its arm folded through a mouth: read the pose its owner wrote with
  `OwnerPoseOf`.
- A camera handed to another world hangs from its body by `CarriedCamera` until something else writes its pose. The arm
  is measured from the body as it stood when the camera was placed (`WormholeTraveller::Chart`), not as it stands now.
- A rollback to before a crossing can snap a second time. No test covers it.

## Streaming

- `StreamingSpaceOf(store).OwnerOf(position)` says which cell owns a position,
  and `CellSpace::BoundsOf` gives its box. The grid does not know group regions;
  never hand it a `GroupCell`.
- Everything that moves a player's body goes through `HoldAtRegions`: the
  authority, client prediction and a wormhole throat.
- A stored cell's handles are alive and have no class. Ask `IsRegionLoaded`
  before you rely on ground being there.
- In a shard, `CellSimulation` says what is past the border and `ShardCrossing` hands
  it over: a body with everything joined to it, sealed by `Store::Shelve`. Something
  anchored that a script moves over the border stays with its shard.
- What a shard gave away leaves a dead handle behind if that shard minted it, so the
  handle is not used again. Each costs a slot until the shard starts again.
- `ShardPassenger` on a `Player` is what the next shard has to know of its client. Its token is a secret, so it is saved
  and never replicated.
- A row with `ShardGhost` is a copy of what another shard owns. Ask `IsHere` before you count, save, simulate or reward
  anything, and `GhostOwnerOf` for the message to an author. Anything that writes rows from a script has to refuse a ghost.
- The home shard has a ghost of every player's character, near or far. A state change that is written on a ghost
  goes through `NoteStates` or `NoteCharacterState`, or no script hears `Died`.
- What is outside cells belongs to the home shard and is a ghost in the others (`ShardCommons`). A service is not marked:
  ask `IsHomeService` before you write a property of one. `WasPlaying` and `IsHandingOver` tell a crossing from a join or
  a leave.
- A tag mask and a collision group are numbers of one store. What leaves a store goes through `ShelveNamed` and
  `UnshelveNamed` (`ShardTables.hpp`), which carry the names.
- Only the home shard makes a character for a player who spawns. Give one with `LoadCharacter(store, player)`, which sends
  the player there from any other shard, and expect null.
- A body with `ShardGuest` stands in another shard's cell and is simulated here. The cell under a body no longer says who
  simulates it.

## Virtual devices and automation

- `VirtualDeviceRegistry` is world state and a resource. It is never saved, sent or
  replicated. Its handles are local entities, so an old handle finds nothing.
- `Commit` checks a whole sample before it writes a field. A refused sample changes
  a counter and an event, and no value.
- The registry never calls out. Readers take `VirtualDeviceEvent`s by number, and a
  slow reader is told how many it missed.
- A sample is immutable and shared. Replace `Current`, never write through it.
- A cancel puts every field back to neutral once. A second cancel is nothing.
- A `VirtualDevicePlayback` puts recorded samples in place and runs no callback of a
  producer, no focus rule and no silence rule. Its `Step` is the only writer then.
- `AutomationState` holds what a script asked for, by tick. The host feeds it through
  `input::AutomationDriver` into its one input path. Nothing else may press for a
  script.

## Lookups that a frame repeats

- `ReceiverIndex` takes a limit with a question. Give it one where only the nearest few of
  thousands are wanted: a lamp's range is a whole house of boxes, its middle is one step away.
- `ResolveAttachments` keeps which part an attachment hangs from while `LayoutRevision` stands.
  What moves an attachment under another part has to go through the store, which moves it. A pass
  looks only at points whose rows were written since the last one, so a new kind of part that moves
  by a write through a query has to put its points in `Kept::Loose`. Points on bodies are in
  `Kept::Bodies` and are looked at once the world has ticked.

## Islands, roads and pads

The guide is [SMOOTH_TERRAIN.md](../../docs/engine/SMOOTH_TERRAIN.md).

- Every machine grows the ground from its numbers, so `src/terrain` uses only
  `+ - * / floor sqrt`, and `CMakeLists.txt` turns off fused products for it. One
  `sin` or `pow` makes a player fall through a client's hill.
- Ground that is not a `TerrainRegion` may still be edited: on a planet most of it lies in
  `TerrainPack`s. Whoever reads or changes edits where nobody may be calls `BringTerrainEdits` first,
  and one that goes over all of them uses `EditedTerrainRegions`, never `Each<TerrainRegion>`.
- Packed edits close to somebody come over some ticks, those of everybody in turns. Until then what moves
  there is held and no chunk is made there, so nothing may read ground beside a player without asking
  `BringTerrainEdits`. `EditsAround` on the character tells its client what it must have before it
  predicts.
- What the pager's workers do is taken in a fixed number of calls later, not when it is done, or a
  replay moves patches in other ticks.
- Every corner of round ground costs a height, half a microsecond in a lowland and three times that in
  mountains. `GrownCorners.hpp` keeps those near the surface for the whole process, by
  `RoundGround::Signature`, so whatever a height hangs on belongs into that. It may change what an
  answer costs and never the answer.
- An edit of round ground reads a corner's height only where the stored byte or material hangs on it.
  `GroundBounds` says between which heights the ground lies, and `EditCorner` is worked out at both
  ends. So a new kind of edit must never give less where there was more before, and it adds up in
  `summed` what its result was rounded from. `tests/terrain/TerrainEdits.cpp` compares with a walk
  over every corner. Ground with features narrower than a metre needs a finer lattice than `Apart`.
- `EditTerrainSoon` lands a large edit of round ground some ticks later, by its size and never by
  whether workers are done. `TerrainLateEdits` is saved, so a loaded world goes on with it. Whoever
  asks `BringTerrainEdits` has it land at once, as for packs, so ask before you read or change ground.
- `GroundSquares::PutOff` hangs on what the last call left over, never on whether a worker is done, or
  a hole opens in other ticks on a slower machine.
- A changed shape changes the hashes in `tests/terrain/TerrainIsles.cpp`. Compare
  g++ at `-O0` with an optimised clang build before writing the new ones.
- Islands and works are sorted by their numbers, never by entity: a replica may
  create them in another order.
- `TerrainField.Ground` is land, then rivers, then works. A road reads the river
  under it, so nothing may be carved after `TerrainWorks::Shape`.

## Planets

- `PlanetGround` decides what players stand on, so it and `PlanetMap` use only
  `+ - * / floor sqrt` (`same_bits` in `CMakeLists.txt`). `PlanetBake` may call `sin`
  and `pow`: a map is made once and shipped, never baked on each machine.
- A changed ground changes the hashes in `tests/planets/PlanetGround.cpp`. Write new
  ones only when the change of shape is meant.
- Round ground a body needs is baked in the tick that needs it (`StreamGround`). Only ground round a
  lone camera may come late. Do not let a budget of time decide where something loose ends up.
- `PlanetWeather` has the same bits everywhere too (`same_bits`), and golden ones in `tests/planets/PlanetWeather.cpp`.
  Its sines and noise are its own, and shaders follow it: see `render/AGENTS.md`.
- What grows at a place is one call, `PlanetSiteAt`: the climate, the water and the numbers for
  `PlanetBiomesOf`. Asked for one by one they look at the map again each time.
- Ask `PlanetLandOf` for the map of a body, never `PlanetMapOf`: a map that is not there yet is no
  ball of noise. `TerrainSnapshot::Awaited` has the bodies `Round` leaves out.
- `StepPlanetWait` writes `TerrainPlanet::LandState` in an authority alone. A host that knows a map
  will never come says so with `RefusePlanetMap`, or `CompletePlanetMaps` when it holds all it will
  ever hold. Never decide it by a clock.
- `PlanetMap::Read` takes bytes from strangers. After a change to it run
  `just scene-fuzz`.

## Check a change

`just test` runs the affected `engine.scene.*` suites. After a change to
registration, layout or iteration order also run `just determinism` and
`just replay-check`.
