# mono.studio - program invariants

The editor. `client` tier, with a named escape to `Mono::server`.

## Editor state is not world state

- Selection, expansion, scroll, open panels and the editor camera never enter a store, cross a bus or reach a
  snapshot. Stop throws a world away and restores it, and the editor must still look at the same thing.
- A panel never caches what the store owns. Read it every frame. A cached name is wrong for a frame after a rename, and
  the Bus panel's `Inbox` is replaced whole at every barrier.
- One exception is `studio.Selected`, so plugins can read the selection. `PublishSelection` writes only on
  a change: a tag written every frame moves `Store::ChangeVersion` and rebuilds the static broadphase every tick.
- A server in Play is told where its panels look from (`VegetationOnlookers`), or its plants would stand round the
  players alone. It is local, and nothing the simulation decides may read it.
- A panel on a Play client draws the authority's ground through the client's eye, so both worlds need one origin.
  `PlayLink::TellEyes` runs before each tick of the universe and `PlayLink::AlignOrigins` after it.
- The panels are drawn in turn, one a frame. A world's picture is moved on by `State->PresentedTime.Take(world)`, never by
  the length of the frame: a client beside the server's panel would run at half speed and jump.

## Panels draw inside `Universe::Enter` and act outside it

`Enter` aborts on re-entry. An action records a `Pending*` field, and `ApplyPendingActions` applies it outside. Never
call `Enter` from a tree node.

## Worlds and instances

- `scene::InstallServices` runs on every world this program makes or loads. It finds before it creates, so running it
  twice is safe. Do not branch on the file's version.
- Within a world a move is `SetParent`. Across worlds an entity means nothing, so `MoveInstanceToWorld` writes the
  subtree out, rebuilds it, and destroys the original last. The handle changes: repoint the selection and close script
  tabs inside the moved subtree. A Material the subtree wears from outside is matched or copied by `AdmitMaterial`.
- The class picker walks `ecs::Classes`, and the Demos menu lists what `examples::DemosLoader` found. Neither names
  entries by hand. `DrawExampleSceneItems` is the only drawer of demo rows. Its last section, Games, holds the scripts
  that `GAME_SCRIPT_DEMOS` in `DemosLoader.cpp` names. The worlds a new place opens with are a separate list. Keep
  stress scenes out of it.
- Every change to what is selected goes through `ClearRootSelection`, because the universe, a world row and an
  instance are three exclusive selections. `SelectedWorldRow` is not `SelectionWorld`, which says where an instance
  selection lives.
- Editor code that sets a part's maps writes them on the Material from `scene::MaterialOf`. One it has to make goes in
  ReplicatedStorage's `PartMaterials` folder (`src/PartMaterials.hpp`), shared by the parts with the same maps.
- The Strand Editor's sliders come from `scene::StrandFields()`. A new number of a strand is a row there, and nothing
  in Studio changes. The head it inserts has the shapes and styles of `builtin_demos/Fur`: change both.
- `MaterialGraphCanvas` turns a graph's text into canvas nodes and back, keeping comments and order. Nothing else in
  Studio parses or writes that text.
- An undo document holds no reference out of its subtree. `Command::DocumentReferences` and `IncomingReferences` carry
  those, and `EditRecord` sends them by path.
- A locked part is left out of the proxy list before the raycast in `PickInViewport`. Filtering the hit afterwards
  makes everything behind a locked wall unclickable.

## Play, Run and Stop

- `BeginRun` saves script tabs into the world before it takes the snapshot. In the other order Stop deletes what the
  author just typed. It refuses to run when the world cannot be written.
- The authority has the server role only, in Play and in Run. Play's clients are replicas with their own runtimes.
- Each Play client is its own `PlayLink` and its own world, with its own name. Two views of one store cannot show a
  replication bug. Only the first is pinned to a viewport. The count is fixed at `BeginRun`.
- A Play client hands messages straight to the authority until a network profile is chosen. Then they cross two real
  sessions in `PlayWire`, on the play's own clock, until Stop. Every new message kind must take both ways: `PlayLink`
  is the only place that knows which one is in use.
- A profiler panel reads what runs and what is on screen, never the edited world: scripts from every runtime of a run
  (`Editor::ProfiledRuntimes`), the pipeline from the viewport that `ChooseProfiledViewport` picks.
- Undo commands hold entity handles, and Stop replaces the world's store. `BeginRun` calls `CommandLog::Forget(world)`,
  destroying a world does too, and opening another game calls `Clear`. Walk history with `Undo` and `Redo` only.
- `HostRole::Studio` is true only for editor-hosted runtimes (runs, the command bar, plugins, control automation). It
  defaults to false so editor behaviour cannot reach a shipped game.
- A world's scripts share one language. `client::AdoptReplicaScriptLanguage` switches an empty replica to the language of the scripts that
  arrive. Worlds with mixed languages are refused.

## Viewports

- The world is drawn to a `render::SceneTarget` and shown with `ImGui::Image`. Do not bring back
  `ImGuiDockNodeFlags_PassthruCentralNode`: a docked panel paints over the hole. The image is one frame old, which
  breaks the cycle between panel size and texture.
- `Extras` has no maximum. Everything indexed by panel grows in `ResizeViewports` and nowhere else.
- A panel's title derives from its index, because the saved layout keys on it. Closing a panel clears `Open` and keeps
  the entry: removing one renumbers the rest. The preview slot is `PreviewSlot()`, one past the last panel, never a
  constant.
- `PresentWorld` draws one panel per frame, in turn. Each viewport owns its `PresentationDamageTracker`. A shared one
  makes one panel's camera another's baseline.
- A view button or menu row acts on every kind of view, or is greyed there with the reason as its hint
  (`Editor::TurnRefusal`). A flat view stands `ViewDistance` back, so what counts metres from the camera has to be told,
  as `ViewportFlatness::ClearFog` does.
- An edit viewport compiles `StarterGui`. A running one compiles `PlayerGui` for its `LocalPlayer`, and draws no screen
  interface without one. The source is part of the signature.
- When every layer hits, `PresentWorld` submits nothing. Headless, frame-budget and capture runs force a write so a hit
  cannot starve them.
- Feed no raw per-frame counter into always-visible text. It turns an idle window into a write every frame. Report an
  inactive source as `n/a`, not as a hit.
- Content demand uses the client's revision gate and name deduplication. Never walk every open world per frame.
- `demoassets/` names resolve with no source open. Code that lists, exports or previews a store asks
  `SourcedContentClient()`, which is null then.

## ImGui traps

- ImGui writes what it samples, and the device decodes an sRGB texture. `ui::Interface` encodes those again, so a
  picture shows its own colours as `RGBA8` and as `RGBA8_LINEAR`. A texture made past the renderer's table is not
  known there and must hold ready colours. The CPU pictures of the tests do not show this.
- Ask about an item straight after submitting it. `BeginDragDropSource` and `IsItemClicked` read the last item, and a
  `Text()` in between changes it.
- An id comes from the label. Pin it with `###` when the visible title can change, or the tab closes and loses focus.
- A selectable tree row needs `ImGuiTreeNodeFlags_OpenOnArrow`. Without it a click toggles the node, and the
  `!IsItemToggledOpen()` guard means it can never be selected.
- `SetCursorPos` with no item after it aborts in `EndChild`. `studio/AssetRow.hpp` shows the safe shape: one item per
  row, the rest painted.
- A table that grows with the place goes through `ImGuiListClipper`. A row whose popup is open is submitted even out of
  view (`IncludeItemByIndex`), or its popup closes when somebody scrolls.

## Layout and settings

- Every panel can be closed, so every panel has a row in `Editor::TopbarItems`, added in the same change. Panels that
  answer an occasional question are closed by default and return at once when closed.
- Which panels are open is one set for all scenes (`OpenPanels`). Showing, playing or stopping a scene changes none of
  it, but Stop reopens the main viewport when the client's was the only view left.
- Bump the version in `DOCKSPACE` (`src/Interface.cpp`) when you add a panel or change the default arrangement, and not
  otherwise. Each bump costs everybody their layout.
- `studio/Config.hpp` decides where settings live, in the person's folder and not beside the binary. Every JSON
  document goes through `ReadConfigDocument` and `WriteConfigDocument`.
- A flag beats a preference and is never written back. One `--headless` run must not make the editor headless forever.
- A missing file is not an error. Every `Load` then leaves the defaults alone.

- A document kept as an instance's `Value` (a localization table, an input action map) is written with
  `WriteTextValue`, which records it whole. Do not write the property beside it.
- An input action map is edited as a decoded copy (`EditInputActionMap`), so what is saved is always a map the engine
  accepts. The live tabs of the Input Actions panel only read, but for the trace switch, a profile reset and test input.

## Scripts, Rojo and models

- `X.server.luau` is a `Script`, `X.client.luau` a `LocalScript`, and `X.luau` or `init.luau` a `ModuleScript`. A
  module is a sibling of `Script`, not a kind of it, or every library would run by itself. It is keyed by instance, so
  two copies hold two states.
- An existing Rojo project is read and never written. One script opened in an external editor syncs both ways through
  its staged file.
- `SetupRobloxRojoProject` writes a new project from a place. Check a change to it with the real `rojo build`: Rojo
  stops on one bad node. It refuses `$className` beside a `$path` to a script, finds live instances by name and class,
  and deletes unknown children of anything with a file unless told `ignoreUnknownInstances`.
- Model files are parsed in `bake` and only mapped here. Keep foreign-format parsers out of the editor
  (`mono.engine/bake/AGENTS.md`). `.rbxm` and `.rbxmx` give one `RobloxModel` and share one mapping.
- A Roblox place is read, analysed and built by `RobloxImportJob`, one background task at a time, in a `World` of its
  own that `Universe::Install` takes over whole. Nothing in that path may touch the editor or an open world. Work that
  grows with the place calls the `RobloxProgress` it is given, or the bar stands still and Cancel does nothing.
  What the first frame of a world does once is done there too, by `client::SettlePresentation`.
- A Rojo model file must hold one top-level instance, and takes the file's name. An unknown class becomes a `Folder`
  and says so. A script's `Source` is staged into the world's `SourceCache`, or the script never runs. Properties this
  engine does not have are counted, not listed.

## Asset imports

- `AssetImports` runs `assetc::Bake` as one task on the background lane. The panel, the picker and the `asset_import`
  tools share that one queue. Do not call `Bake` from the UI thread.
- The worker reads, decodes and builds collision shapes. `PumpAssetImports` only registers, a bounded number of bytes a
  frame, so it is the only half that touches the renderer or a world.
- What a project's store delivers goes through the client's `ContentDecoder` the same way. An import makes it forget the
  names it brings, or an older decode would land on top.

## Planet bakes

- `PlanetWork` bakes on the background lane and knows no editor and no world. `Editor::LandPlanet` is the only place
  where a bake reaches a planet. It waits for Stop and for an open recording, and a bake it does not use takes its file
  with it.
- The panel's numbers are its own until then. Do not write them to the planet as they move: each would make new ground.
- `LocalPlanetMaps` reads maps from `baked/` that no origin delivers. The name comes from the world, so it goes through
  `PathOf`, which refuses one that leads out of the folder.

## Content Processing

- `WorkTimeline.hpp` holds the arithmetic of the graph, the moment and the pin, without ImGui or a clock. Its times are
  the source's own, and an origin's clock is another clock.
- A pinned moment is a copy. Do not work it out again from the history, which goes on changing.
- The panel reads the work log and asks an origin only while it is drawn.

## Memory graphs

- The panel is `engine::ui::MemoryGraphPanel`, which the client's F9 window draws too. Change it there.
- `MemoryGraphs.cpp` and `Client::SampleMemoryGraphs` take the readings. A new owner of much memory gets a function in
  `client/MemorySources.hpp` and a call in both. It is called only without the allocator hooks, unless the memory comes
  from an allocator of its own, as that of a script VM does.

## Updates

- `core::DeltaProfile` has one switch for the whole process. In Studio only `CountUpdates` and `KeepCountingUpdates`
  (`UpdatesPanel.hpp`) turn it. A tool that wants the counts calls the second one, or closing the panel ends its reading.
- `UpdatesModel.hpp` holds everything the panel works out, without ImGui. It is rebuilt when a frame closed or a choice
  changed. Pausing copies every kept frame, because the profiler overwrites its own within seconds.

## Debugger

- A breakpoint captures the stack and locals and carries on. It never pauses: the VM runs on the editor's frame loop,
  and a held tick does not replay.
- Breakpoints live on the `Editor`, and are handed to a runtime before its scripts run, because a top level has run by
  the time `StartWorldScripts` returns. A Play client's runtime gets them too, so a breakpoint in a `LocalScript` fires.
- Edit breakpoints through `Editor::BreakpointsHost()` only. It writes the list and every live run in one call.
- A chunk that a capture or a stop names compiles at level 0, because higher levels drop the instructions it needs. A
  chunk that is only measured keeps its level. Every other chunk is untouched.
- `EndedRuns` keeps what a run saw after Stop, marked as ended, until the next run of that world that records something
  has ended. Call `KeepHistory` before you destroy a runtime.
- Put what the breakpoint panels compute in `studio/BreakpointView.hpp` or `script/BreakHistory.hpp`, where a test
  reaches it without a window.

## Plugins

- Each plugin has its own `script::Runtime`, so no shared globals, step budget or memory ceiling.
- A plugin that does not start, or raises on `PLUGIN_FAULT_LIMIT` beats in a row, is switched off with its reason kept.
  The others keep running.
- Plugins hold a `Store &`. Stop them before the universe's worlds are replaced, and restart them after.
- `studio/Plugins.hpp` is the reference for the plugin calls.

## Node graphs

- `ang` is the model, `angview` the headless view, and `ui::NodeGraphCanvas` paints it. Studio owns the documents, node
  types and inspectors. Do not build a second model or canvas. `just check-one-node-graph` enforces the namespace half.
- Each editor builds its own `ang::Registry`, so a palette offers only its own nodes.
- The Render Pipeline canvas shows the document as written, and an untouched canvas saves it back byte for byte. A save
  takes the document and every frame that uses it, or nothing.
- An edit inside a built-in subgraph puts a copy of that name in the profile set. Revert removes the copy.
- A saved rename of a port or parameter also rewrites the composites in the set, and from version 2 on writes the
  `migrate` line for those that are not in it (`SaveRenderPipelineGraph`). Edit a boundary through the workspace.
- The renderer knows flat nodes. Map a canvas node with `RenderPipelineTrace`, never by position.
- Inner views are arcs painted over a node (`RenderPipelineRecursion`), never links: the document has no such edge.
- Layers are not nodes. The canvas shows them as captions (`RenderPipelineLayers`), and an effect's place is the
  node's `place` parameter, which a save writes back as its `at` line. Change layers through
  `RenderPipelineWorkspace::EditLayers`, which refuses an order the frame cannot run in.
- Undo stores the `ang::EditRecord`s the graph returns (`src/GraphHistory.hpp`): one gesture or one field edit is one
  step.
- `RenderPipelineWorkspace` needs no window. Test there.

## Testing

- Put logic that can be silently wrong in a free function, as `MatchesQuery`, `DiffText` and `ParseRojoProject` are. A
  filter that matches nothing looks like an empty scene.
- A suite has no window and no device, but it can have an ImGui context: submit frames and clicks as
  `tests/AssetRow.cpp` does.
- `--headless` starts no ImGui backends, so it draws no panels. `just studio-smoke` loads, plays and captures headless.
