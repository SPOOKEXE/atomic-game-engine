# gui - module invariants

L7, `shared` tier. The 2D tree a game builds its interface from: classes, layout,
the compiled draw list and input routing. A server authors a `ScreenGui` and
replicates it.

## Edges the build does not catch

- `gui` is not `ui`. `ui` is Dear ImGui, the editor's toolkit. The edge runs
  `ui` to `gui` and never back. Refuse any `engine/ui/` include here.
- No `scene`, in either direction. Both are `shared`, so the tier check passes.
  `gui::Face` repeats `scene::NormalId` and the service names are spelled again;
  `tests/Enums.cpp` and the layout tests pin them. A stud extent belongs to
  whoever draws the `SurfaceGui`.
- No `world`. Layout and compile take an `ecs::Store &` and nothing larger.
- Test for a new field: could a server with no graphics stack produce this value,
  and mean it? A `Rect` yes, a texture id no. `DrawCommand::Image` is a
  `core::Name` that the backend resolves.
- Font and text libraries are private vendor links. They shape text without a
  device.

## One writer for derived state

- Layout writes `Resolved` and `ScrollState`. The draw list, the hit test and
  scripts read them. A rectangle or scroll thumb worked out elsewhere makes clicks
  land slightly off.
- `Rendered` is cleared by a sweep, never maintained at each write. Reparenting
  moves a whole subtree, and one missed hook leaves a detached element drawing.
- `ElementsAt` sorts by `Resolved::Order`, which the compile wrote. Do not write a
  second traversal that decides what is on top. It ignores `Active`, keeps every
  other filter, and always takes a root, or one player sees another's rectangles.

## The compile signature

- A field added to a component is added to the fold in `Compile.cpp`. If it is not,
  the interface stays one edit stale. `tests/Compile.cpp` walks every declared
  property and checks this. Never replace the walk with a list of names.
- When in doubt, change the signature. A spurious rebuild is cheap, a collision
  shows a stale interface.
- Honour `false` from `Compiled::Rebuild` and upload nothing.
- `Rebuild` keeps the commands and the layout of a collector whose own stamp
  repeats. If a collector starts to read a row that is in a different collector,
  fold that row into the stamp of the reader. Rows that are in no collector go
  into every stamp. `tests/CompileCollectors.cpp` compares the kept list with a
  full compile.
- The stamp of `SpatialCanvas` is apart from the rest, since a camera that moves
  changes it on each frame. Add a pass that reads something else to `SCAN_PASSES`,
  not to `AddCanvases`. Rows are added to a stamp as a sum, so that their order in a
  table does not count.
- The stamps of the whole world, of the collectors and of the layout keep the sum of
  each pass while the components in its `Written` have no new write. A pass that reads one more component names it
  there also, or its edits are not seen.
- `FoldLayout` leaves out the properties that move no rectangle, such as a name or an outline colour. A layout
  that starts to read one of them folds it there. `tests/Compile.cpp` compares both for every property.
- A production caller sets `CompileRequest::ScreenGuis`. The default admits
  templates and live copies together. `PlayerGui` also needs `Viewer`, and a null
  viewer admits nothing.
- `CompileSemantics` with `SemanticCanvases::Screen` leaves out what hangs in the world. Only a reader that
  has no use for signs asks for it: a test or a tool that looks for a control still wants `All`.
- Hover is an input to the compile, so it is one frame late on purpose. Never write
  the lit colour into `Background::Color`, where scripts would read it.

## Classes and enums

- Enums are saved as ordinals, so order is the file format. `tests/Enums.cpp` pins
  it. `TextXAlignment` and `TextYAlignment` differ in order, and
  `ScrollingDirection` starts at one. Both follow Roblox.
- `GuiBase` and `GuiBase2d` add no components. Keep them.
- A `LayerCollector` is not a `GuiObject` and has no `Element`. `Element` is the
  test for a `GuiObject`, `Entry` the test for a `TextBox`.
- `Text` is declared on three classes. Roblox has no shared base, and an invented
  one would show in `:IsA`.

## Layout and text

- `Measure` has no side effects and is called speculatively. `Place` writes.
- `Element::Rotation` does not affect layout.
- A modifier (`UIPadding`, `UIScale`, a size constraint) has one reader in
  `Layout.cpp`. Elements, collectors and grid cells share `Arrange` and
  `Constrain`; add a rule there, never in a caller.
- `ElementModifiers` holds the modifiers an element carries itself, each behind a
  mode, and wins over the matching child. `OwnModifiers` in `Layout.cpp` puts them
  in the same `Modifiers` the children fill, so a rule is written once. Declare a
  new one in `ElementModifiers.cpp` with `PropertyDescriptor::Applies`, which is
  what keeps Studio from showing a setting its mode ignores.
- A script reads placement through `ReadResolved`, which lays out on demand when
  `LayoutMemory` says the last pass is stale. A host that runs a full pass calls
  `detail::ConfirmLayout`, or the next read does the work again.
- `TextSize` is the height of one line, ascender to descender, as in Roblox. Size a
  face through `EmForLine`, or the drawn text and the measured text differ.
- Text is shaped once, here. A backend draws the compiled glyph positions at
  `Resolved::TextSize` and never measures or reshapes. `AVERAGE_ADVANCE` is only the
  fallback for a caller with no font package.
- `RichText` gives byte ranges over plain text. A malformed string is shown
  literally, tags and all.
- A gradient leaves the compile as a line in canvas pixels, so two backends cannot
  disagree about it.
- An `Outline` command's `Bounds` is the outside of its band, and `CornerRadius` is
  the radius there: the element's own plus what lies outside it. `ShapeOutline` in
  `Compile.cpp` is the only place that adds them.
- `ShapeGeometry.hpp` says where a rounded fill's or an outline's edge is. The GPU
  mesh, Studio's painter and the reference raster all ask it. Never work out a
  corner in a painter.

- A `ParticleLayer` child leaves one `Particles` command: the parent's rectangle, clip,
  tint and turn, and no particles. `effects` has those. The pointer goes through it.
- The dots of a `NodeCanvas` are a few `Marks` commands, each a whole raster of equal
  squares. A command for each dot made every later walk of the list slow: pick, route,
  mesh and upload. `MarksOf` and `MarkAt` in `ShapeGeometry.hpp` say where they are, and
  `TakesPointer` which kinds the pointer goes through.

## Input

- `Router::Update` returns `GuiEvent`s. It cannot fire signals, which are a layer
  above.
- `InputEnded` goes to where the press began. `MouseLeave` comes before
  `MouseEnter`.
- A scroll thumb or `UIDragDetector` is grabbed before the pick, and a held one
  skips the press path, or every drag would fire `Activated`. The drag writes
  `Element::Position`. Its own state stays in the router.
- Focus lives in `GuiServiceState::FocusedTextBox`, because the script layer cannot
  reach a router. Hover and press are copied into `PointerInteraction`, and each
  router clears only what it wrote.
- Every pointer has its own `PointerGesture`: the mouse, and each finger by
  `Pointer::Finger` until it lifts. Lifting one ends only what it held, and then it
  is over nothing. A field a press needs goes in the gesture, not on the router.
- A finger that travels from a press along an axis an ancestor `ScrollingFrame`
  scrolls takes that frame, and the press ends without `Activated`.
- Only a press moves focus, and a press on nothing releases it. A finger moves it on
  the lift of a tap instead, so a scroll never raises a keyboard. The handle is
  checked when read, so a destroyed box reads as null. Reparenting keeps focus.
- A host calls `InstallGuiServices`, since `scene::InstallServices` cannot. Without
  it focus and selection silently answer no. A replica calls it every tick: it
  completes a replicated service and mints one only where `AdoptOnly` allows.

## Typing

- `Label::Text` is the edit buffer. Keep no second copy.
- The caret counts characters and the string is bytes. Only `src/Utf8.hpp` converts.
- `Type` clamps the caret first, because a script can shorten the text at any time
  and there is no setter to hook.
- Return releases a single-line box. The caller builds `FocusReleased` from
  `TypeResult::Released`.

## Replication and saving

`replication::DefaultReplicatedComponents` takes every `gui.` component except what
one viewer decides: layout results, scroll state, spatial canvases, service state,
the pointer and video playback. When you add a component, decide which side it is on.

- `LocalizationCache` and `LoadedImages` are per-machine resources and never cross.
- A component that holds a `std::string` is observed, not signed, since a signature
  would hash a pointer.
- A `TextBox`'s text is not corrected on a client, or the server would overwrite a
  half-typed word. A script's later write to `TextBox.Text` therefore does not
  reach a client that has joined.
- `WriteEntries` writes the caret as `-1`, so a save or an audit never moves one.

## PlayerGui reset

Whoever spawns a player also resets the interface, because `scene` cannot call it.
Hosts call `script::ResetPlayerGui`, which remaps image graph keys around
`gui::ResetPlayerGui`. It keeps survivors of `ResetOnSpawn`, so it is not
`scene::CloneChildrenInto`. Keep the three-spawn, two-player test: two spawns
cannot see a reset that works only every other time.

`RefreshPlayerGuiProjection` skips a collector while its tree, names, classes, component
kinds and attributes all repeat from a refresh that copied nothing. A refresh that comes to
read anything else must add it to `Settle` and to the test in `RebindCollector`.

## Video, images and names

- A `VideoFrame` draws `VideoTextureName(element)`, which never changes. A new
  picture is a texture update and must not rebuild the list. The client and Studio
  play the video. This module decodes nothing.
- `VideoSource` and `VideoPlaying` are apart so that a server's volume change does
  not undo a viewer's pause.
- `Picture::Image` is a `core::Name`, so a new image name every frame grows the
  process-wide registry.

## NodeCanvas

Link legality comes from `ang` through a transient mirror
(`src/NodeCanvasGesture.hpp`), and gestures run through one `angview::View` per
press. Add no second compatibility or cycle check. The entities are the only saved
graph, and results are written back to them. A press becomes a gesture only after it
travels, so port clicks still reach scripts.

## `ViewportFrame.PhysicsEnabled`

It is the `gui.ViewportPhysicsEnabled` tag. `scene` finds it by name
(`scene::VIEWPORT_PHYSICS_COMPONENT`) to derive `PhysicsRoot`, so a rename breaks
silently. `game/tests/PhysicsRoots.cpp` catches it.

## Checking a change

`just test` for the suites, `just fuzz-ui` after a change to document, text or
binding parsing.
