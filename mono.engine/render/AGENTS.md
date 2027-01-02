# render - module invariants

L12, `client` tier. Absent from the server binary. It binds, uploads and draws
what `graph` decides.

`src/`, `include/engine/render/` and `tests/` share one set of seam folders
(`capture/`, `interface/`, `portal/` and so on). Put a new file in the folder of
the seam it serves. Only the frame core stays at the root. Private headers are
included by their path from `src/`, as in `#include "portal/PortalResidentImages.hpp"`.

## Public headers

- No public header includes an SDL or shaderc header. Every consumer would pay
  for it.
- `Renderer.hpp` forward-declares `SDL_Window` and names no other SDL type.
  `MeshTable.hpp` and `TextureTable.hpp` forward-declare GPU types on purpose: a
  resident table is a handle to a device object. Do not add a third.
- The device layout (`src/RenderTypes.hpp`, `presentation/InstancePacking.hpp`)
  stays private. Callers hand over `scene::DrawInstance` and `scene::Camera`, and
  the conversion happens here.
- A feature is a header of free functions taking `Renderer &`, not a member.
  `Renderer.hpp` reaches most of the tree, so each line added to it rebuilds most
  of the tree. The definition reads private state through
  `RendererAccess::State(renderer)`. A header that only passes a `Renderer &`
  along declares `class Renderer;`.
- Geometry and packing that can be checked without a GPU lives where a test can
  reach it: `AdornmentGeometry.hpp` is the public example, `src/resources/Primitives.hpp`
  the private one. A module's tests may include its `src/`.

## A way of drawing is a node

The renderer runs a world's compiled pipeline document through
`render::GraphRunner`. `graph` owns order, resources and validation.

- A new pass is a node with a backend in `src/nodes/`, one file per family. A
  render pass opened outside a node is invisible to the graph, its timings and
  its captures. `tests/Passes.cpp` fails for an enabled node with no backend.
- What `ViewRecording::Finish` draws outside the graph is deliberate: host chrome
  comes after `output-image`, so captures and previews hold only the game, and the
  final clear covers a window that no node reached.
- A value has one owner, picked by who may write it. `ViewInput` is the caller's.
  `PreparedView` is written by `ViewPreparation` only and is const to every node.
  What a node writes goes in `RecordingState`. Name the value through its owner.
- An installed graph never changes. What a frame asks of it (a resource's role,
  writer scope or allocation name) is read from the tables `BuildRoles` and
  `IndexResources` fill at install, never from a walk over its nodes or
  resources per lookup. `engine.render.bench.view-floor` counts what one empty
  view costs the owner thread.
- `InstalledPipeline::Formats` is the only answer to what an image is stored in.
  Never name a format for an image a node writes. `TargetPipelines` builds the
  variant for the resolved formats.
- A node whose recipe keeps other formats than its ports state needs a case in
  `TwinsOf` (`WarmPipelines.cpp`), or its first frame builds a pipeline while it
  draws.
- The shaders one frame brings are built in one batch, `ShaderBuild::RunAll`.
  Describe first, install after: a pipeline made on its own in between is one more
  driver compile the frame waits for. `AddTwins` is part of describing.
- `CreatePipelines` asks `StartupPipelines` for what every start needs, the slowest
  first, and it builds them in one batch. A program starts the job pool before
  `Renderer::Initialise`, or they are built one by one.
- A slow compute pipeline that a scene asks for later gets a row in
  `AheadPipelines::Slowest`, beside those asked for with it and with the shape its owner
  asks for. An interactive program makes those on the Background lane once no frame has
  waited for shaders for a while, and `LoadComputePipeline` takes the ready one. A place
  that waits for new shaders calls `HoldAhead`. The warning "made ahead for other bindings" means the row is out of date.
- A frame that has something to show without a slow pipeline asks `ComputeReady` first, as
  `RecordRayLighting` does. Before a window the pipeline is then made behind it. A windowless program waits,
  so that its first frame is whole.
- Water draws with seven pipelines that are one `WaterBuild`, made ahead the same way.
- Smooth ground draws with those of one `TerrainBuild`, made behind the frame that first has ground
  (`MakesBehind`) while its meshes come. A world that is smooth and has no ground makes none of it. The hook
  `test.pipelines-behind` lets a test without a window see the difference.
- A node that paints over an image another node finished asks `OverpaintIdle`.
  An idle one records nothing and does not count as drawing.

Pass code counts work with `Count(RenderCounter::X, amount)`, never
`core::Metrics::Count` with a new name. A worker returns its count and the owner
thread reports it. Tests read `RenderCounterReader`, `RenderPassTimes` or the
records. A fault or output override is an `ENGINE_TEST_HOOK` in
`RendererTestHooks.hpp`, listed in `docs/hooks.toml`. There is no setter or public
member for tests.

GPU time goes to `core::GpuFrameGraph`, never to the CPU `FrameGraph`. Nothing
waits for a query pool. Write per-pass marks only when `PassMarksWanted()`.

## Conventions that look wrong and are right

- SDL's clip space is Y-up on every backend, because its Vulkan backend flips the
  viewport. Do not negate `projection[1][1]`: it flips scene and lighting, and
  reads as a shading bug.
- Depth runs 0 to 1 through `GLM_FORCE_DEPTH_ZERO_TO_ONE`, set in `core`.
- Winding is counter-clockwise seen from outside, with back faces culled. Reversed,
  a cube renders as an open box showing its inside. `assets/tests/Builtin.cpp`
  checks the built-in shapes.
- Surface slots draw both faces (`SlotTwoSided`, `TwoSidedFor`), because a camera
  inside a pane sees only back faces. An authored shader variant has no twin and
  stays culled.
- View and projection come from `scene::ResolveCamera`. A second derivation
  disagrees about handedness or depth and shows up as z-fighting.
- Parallel rays have no eye. Shade, fade and pick detail from `ViewInput::Viewer`, a
  point far behind the picture. A ray or a march in a shader starts at `RayOrigin`
  (`projection.glsl`), and the sky is looked up through `Prepared.SkyViewProjection`.
- A place comes back from a depth through `projection.glsl` alone. Give
  `WorldAtLinearDepth` the `LensMiddle` of the view: without it the place is metres off a
  few kilometres out. Its matrix is `ClipToWorld`, inverted in doubles. Whether a pixel
  is sky is `NothingDrawn`, never a depth compared with a number close to one.
- Which end of the depth range is near is said in two files: `SceneDepth.hpp` for the
  pipelines and clears, `scene-depth.glsl` for the shaders. Never write a compare
  operation, a clear value or `<` between two raw depths of the scene by hand, nor 0.0 or
  1.0 for a plane: `DEPTH_NEAR`, `DEPTH_FAR` (`just source-check`, rule `depth-sense`). A target
  with a depth of its own (a sun shadow map, an impostor bake) uses `OwnDepth`.
- Instance scale may be uneven. Normals are rotated against the reciprocal scale.
  An axis-aligned normal hides a mistake, so check a scaled sphere.

## Draw order and culling

- `DrawSlots` splits runs and never sorts them. The blended order is back to front
  from the eye, and one rule holds for every pass. The one exception is opaque coats,
  fur and scattered pieces: a coat costs several draws, so `CoatDraws` gathers them
  from anywhere in the pass and draws them after the plain parts, nearest first.
- A solid part with levels of detail is gathered too, under the level it chose (`GatherLod`), and
  equal ones share a draw. Only a level of more than 16 clusters is drawn part by part through the
  device's arguments, which leave out its clusters behind other things. A pass that runs before the
  levels are chosen, such as a sun map, draws the finest mesh and joins neighbours as for other parts.
- Shadow and surface passes draw the whole scene. Screen passes draw the culled
  set. Cull a caster to the eye and its shadow vanishes at the screen edge. The
  near sun cascade skips casters outside its own side planes, never its near or
  far plane: shadow depth is clamped, so a caster sunward of the map still casts.
- `SunCasters` chooses casters from `SlotBox`, never from the rows: they are large and
  lie scattered, and reading them took 160 ns each.
- A pass that asks which things are near a place uses `SlotsTouching`, not a walk of all
  the slots. An imported place has 150,000 of them, and three lamps cost 4 ms that way.
- `SunCasters` keeps the picks of the wide maps for each 2,048 slots while their one number in
  `StretchStamps` repeats. Something that changes what a part casts, but not its row, has to
  clear `plain` in the pick, or its shadow stays as it was. Those few are picked again each time.
- For the near map it keeps what lies an eighth of its width or less outside, and looks through
  all slots again only when the eye has flown that far or a slot was written.
- `SlotPicks` lists the slots that were picked, in order, and `DrawSlots` jumps from one to the
  next. Do not give it a value for each slot of the scene: a hundred thousand of them were
  written and walked for four sun maps of a few hundred things.
- What stands in a flight is neither written nor compared again. Code that writes the scene range of
  `InstanceIndices` moves `SceneIndexStamp`, or the device keeps the old rows there. Code that puts
  a level in `SlotLod` or a skin in `SkinOffsets` clears the `Plain` flag beside it, or the next view
  splits its draws there and bends what has no bones.
- `SlotRunOf` gives runs of slots that look alike one number, however far apart they are, so
  `SlotsAlikeFrom` joins a draw without reading rows. What splits a draw goes into the look,
  the mesh too.
- The blended rows of the scene range are sorted only when a capture or a doorway draws them.
  A new pass that draws them has to be counted in `ViewRecording::KeepWorldOrder`.
- Code that writes a scene slot again, or only its `SlotMesh`, calls `ForgetSlotJoins`, which also
  moves its stamp. Write all of them with `StampSlots`, never `SlotStamps` alone.
- What is in a slot is a `SlotTable`: kept once for the scene slot, and a camera slot finds it
  there. Do not copy such facts for the camera's slots. Thirty of them were a third of all
  processor time of a flight over 150,000 parts.
- Images on faces come by the hundred thousand. `DrawRibbons` leaves out the ones whose picture
  is not there before its loop, and draws neighbours that look alike in one call. `FacePictures`
  asks for each picture once in a view, not once for each image.
- Whoever calls `CollectLights` hands it the `LightReceivers` it collected with. Rows that stand
  give an empty list of boxes and answer from a tree, and without that answer the lamps are
  ordered by the eye alone.
- `LampsOf` (`presentation/WorldLights.cpp`) keeps the lamps of a world with 256 or more, and resolves
  again those whose row, parent or part was written. What moves or lights one without such a write has to
  make `Follows` say so, or the lamp stays where it was.
- Screen passes hand `DrawSlots` a zero tag filter: `Camera.ShowTags` and `HideTags`
  already left their list in `cull-frustum`. Only a surface camera filters as it draws.

## What is sent and what is left out

[`PROFILING.md`](../../docs/PROFILING.md#what-the-card-is-sent-and-what-it-draws) has the rules and how to
find what breaks them. What is there to use:

- A picture inside a view (a mirror, a cube, a doorway, a sun map of a place) prepares its plants and
  ground under a `PictureOwner`. Two kinds of picture under one number send all their lists in every frame.
- `SentBytes` finds the changed ranges of a list that is made again as a whole, such as the mesh of an
  interface. Call `Forget` when the buffer is new or the command buffer never ran.
- `graph::SmallestSeen` with `SMALLEST_PIXELS` is the one rule for too small, and `graph::ShowsWhenSmall`
  says what is kept all the same. A shadow map asks with its own texels and a least of one.
- `CaptureSight` and `KeepSeen` do both for what a mirror, a cube or a doorway draws.
- `FindUnseenCommands` finds what of an interface nobody sees. The list itself stays whole, since a
  pointer still meets what is hidden.
- `InterfacePass::Runs` holds the neighbouring batches of one sign, which share a canvas, a transform, a light
  and one visibility test. Clear `RunsKnown` wherever the mesh, the transforms or the set of canvases changes,
  or signs are drawn at each other's places.
- `ResolveSpatialCanvases` writes a canvas in place and then marks the written rows in one go. Keep both
  halves: a row without its mark leaves a stale sign, and a mutable `Each` marks every sign in every frame.
- Where a sign stands is not in the stamp of the compiled list. A host that submits only a list that changed
  calls `InterfacePass::PlaceCanvases` in every other frame, or a name plate stays behind when its body walks.
- Fog and the maps of lamps for it are skipped by `FogDraws`, which asks for a volume in view. One out of
  view still shades the ones in it, so do not drop single volumes.
- A set of round ground takes over unseen only when `TerrainChunks::Slides` has already slid what the
  next set lacks. So `TerrainChunks::Plan` moves `Finest` by one level at a time, and a pass that draws
  chunks takes its uniforms from `TerrainDevice::PushDraw`.
- Far grass has a draw only for chunks where `TerrainMayHaveTurf` holds. A new thing that grows it, a layer
  or a painted stroke, has to be known there.
- A picture shows ground by `TerrainDevice::DrawPicture`, far grass with it, lit by `picture-lighting.glsl`. That
  file has to have every term of light the view has, with the world's own strengths: one that is missing is a
  jump of the whole ground in the frame in which an eye goes through a mouth.
- The far woods of a picture are `terrain-wooded-forward.frag` and `terrain-woods-forward.frag`, which share
  `terrain-wooded-ground.glsl` and `terrain-woods-shell.glsl` with the view. They have no block of their own, so what
  they read of the woods is `TerrainPictureWoods`, behind the rules. `TerrainGrowth` says which chunks have next to
  no plants and are drawn without looking for any: a new share of the ground in `scene::FarWoods` has to be known there.
- `terrain-wooded.frag` and its picture run out of registers, and then every pixel pays, also one where nothing grows.
  So they define `TERRAIN_ONLY_ROUND`, which leaves out all code for flat ground, and `GROUND_SMALL`, which reads the
  sides of the ground in a loop. Ask `TERRAIN_IS_FLAT` and not `TERRAIN_ROUND.w` in code they share with flat ground.
- Dug or heaped ground of a body is told by its chunks: `TellMovedGround` gives those vertices the material
  `TERRAIN_MOVED`, which the far woods read as painted and everything else as grown. What was cleared comes from the
  vegetation as `scene::ClearedPlace`, and `PickCleared` keeps the 16 widest for each eye.
- Where it grows, `TerrainDevice::Draw` finds the depth of ground and grass first and colours each pixel once,
  with depth `EQUAL`. So `terrain-turf-depth.frag` drops all that is dropped, and the shaders of the second
  turn must not discard, or a hole stays.
- The mirror rays of water end at once where `water-solids.comp` found only sky ahead. It counts tiles of the
  depth the rays read: give the rays another depth and it has to count that one.
- The parameter `culling = "occlusion"` of `cull-frustum` is off in our pipelines. In Oasis and StreamedTown it
  doubled the time of `gbuffer` and saved nothing.

## Textures and meshes

- Bind every sampler a pipeline declares. `FallbackTexture`, one white texel,
  stands in for an absent shadow map or surface. An unbound sampler is undefined
  behaviour on some backends.
- Never bind the fallback in the colour slot. `ChooseTexture` is the rule there:
  no name, or a name still expected, draws `Default`; a name nobody is sending
  draws `Missing`. The base colour does not tint `Missing`.
- `Default` and `Missing` are compiled in. They are needed when content is not.
- The content host calls `ExpectTexture`, then `StopExpectingTexture` when the
  request finishes, also when it fails. If it unmarks only on success, a misspelled
  name never shows the marker. Read the name with `AssetClient::NameOf` before
  `Take`, which destroys the record. Do not replace this with a timer.
- `TextureTable::Find` returns null for an unknown name and callers depend on that.
  `MeshTable::Resolve` never returns null and answers the fallback mesh.
- A content texture may store fewer channels than it samples as (`ChannelStorage`).
  A sampler rebuilds them; a blit, a copy and a download do not. Copy one with
  `DrawTexture`, and never assume four bytes a texel for it.
- All meshes share one buffer set, and a mesh is a range in it. Freed ranges are
  reused only after `DEFERRED_FRAMES`, since a frame in flight may still read them.
- A mesh in the table that is full moves by a copy on the device, so growth costs
  the new meshes only. The vertex attributes are the exception and are sent again.
- An editable mesh leaves the table once its entity is gone and no drawn thing names
  it (`EditableMeshUploader::ReleaseGone`). A mesh of the content store stays until
  its owner goes. The range is then free, and it joins the free ranges beside it.
- What a mesh is on the device is made off the frame thread: `ConvertEditableMesh`
  and `DeriveMesh` are pure, and the frame thread installs the result. An
  interactive host passes `EditableMeshPacing`, so an editable mesh may come some
  frames late, and one that nothing draws comes last. A picture somebody asked for
  passes none and has them all. A new way to draw an editable mesh by name goes into
  `EachDrawnMesh`.
- A mesh with paint (`assets::MeshData::PAINT`, a colour for each vertex) is one draw in a picture, whatever
  submeshes it has: ask `MeshEntry::DrawnWhole` before walking `Runs`. Its runs are its triangle colours, for what
  looks up one colour a triangle, such as the rays. `opaque.vert` and `foliage-paint.glsl` lay the paint on.
- Samplers keep `max_lod` above any mip count. Zero pins every fetch to level 0.

## Shaders

- A built-in shader ships as GLSL. Get its words from `BuiltInShaders.hpp` and never open a `.spv`: `glslc` makes those in
  the build only to fail it, and to be compared with. Authored shaders go through `ShaderCompiler` too. A failure is a
  diagnostic string, never fatal. Keep the test that invalid input gives a non-empty error.
- `ShaderLibrary` is the one path from a name to a module: a `ShaderScript` in the
  world, an installed cooked material, a built-in, then a diagnostic.
- No frame of a running client or Studio waits for a shader. `Refresh`, `RefreshLenses` and `PrepareShaders` take
  `ShaderEdits::Behind` there: background tasks compile a text and make its pipelines (`ShaderBuild::RunBehind`), the first
  one of a shader and every edit, what is drawn before what is idle. Until all of its pipelines are there a shader draws as
  it did, and one that had none has a stand-in: the engine's surface, tonemap or content program, or nothing for a pass
  and a lens. So never install part of a build. Where a picture is asked for (headless, captures, the data factory) it is
  `Finish`, which waits. Interface shaders and a hook's transparent layer are still built where they are asked for.
- One text of a shader is made at a time, and the newest is started when it is done. A text the script has moved on from
  is shown meanwhile, so a dragged value is seen to move.
- `ShaderPrograms` holds what this process compiled, for every library, and `KeepShaderPrograms` reads and writes it in
  `~/Documents/atomic-game-engine/shaders-compiled`. A key is the stage, the effort, the whole GLSL, the engine's and the
  SPIR-V tools' versions and `RECIPE`: raise that when `ShaderCompiler` makes other words of the same text.
- Owners that draw with the same words share the pipelines of a surface or a pass (`ShaderVariant::Users`). Release one
  through `ReleaseVariant` or `ReleasePass` only.
- What a build borrows from the engine, such as `OpaqueVertexShader`, may only be released after `ShaderTasks` has ended.
- `ShaderPlan` says which stages a surface needs, for `ShaderLibrary` and `BakeShaders` alike. A baked program is
  filed by the hash of its stage and whole GLSL, so a stale bake is never drawn: it is compiled again.
- A new selectable built-in `.frag` is two changes: the file in `resources/` and
  its name in `BuiltInShaderNames`.
- `src/resources/ShaderBinary.hpp` picks format, file and entry point together from
  the device. MSL reserves `main`, so its entry point is `main0`.
- SPIR-V to MSL is `Engine::msl`. Do not move it here: a build tool calls it too.
- Authored shaders are fragment stage only. A vertex stage would bind authors to
  the private instance layout.
- A module from a game or a content origin passes `src/resources/ShaderAdmission.hpp`
  before SDL sees it: `AdmitShaderModule` for words this process did not compile, and
  `ReachesOnlyItsSlots` with the counts the pipeline declares. A driver checks neither.

## Image graph shaders

- What a node kind does to a pixel is in `imagegraph-kinds.glsl` and nowhere else. Two hosts call it:
  `imagegraph-nodes.glsl`, one node a dispatch, and the shaders that `ImageGraphFusion.cpp` writes for a
  graph that keeps moving. A new kind needs its function there, a branch in the first, and in the second
  its call (`Call`), the numbers it reads (`MovingOf`) and whether it reads away from its pixel (`Samples`).
  `tests/compute/ImageGraphFusion.cpp` draws random graphs both ways: add the kind to them.
- What moves goes in the uniform block and what shapes the shader goes in its text. A number written into
  the text compiles a shader for every value.
- A fused node may have no image. Ask what the output lacks, never whether every node is resident.

## Mirrors and surfaces

- `PlanSurfaceCaptures` decides every mirror capture inside its budgets, children
  first. `surface-capture` records that list and decides nothing. A new route from
  mirror to mirror is a field of the plan, never a recorder that recurses.
- Depth, size per level and budget come from the frame's `graph::RecursionSettings`
  through the plan's request. Do not add a limit of its own to a node.
- A pane inside another pane's picture is drawn from a camera derived from that
  pane's camera with `scene::ReflectCamera`, never from the eye. The wrong camera
  falls back to a plain lit pane and looks like culling.
- A capture leaves out only the pane it is taken through, and never samples its own
  target.
- A mirror keeps its picture until what it shows changes. `SurfaceSignature` covers what all of
  them share, and `ChooseSurfaces` asks each about the particles, ribbons and signs it sees, and
  about the changed rows (`RowChangeSight`: where they were, where they are and where their
  shadows fall). Do not let the mere presence of something redraw them all. What moves by itself
  goes in there with its bounds, and a `FrameOverlayHook` that draws in the world tells its
  `WorldContent`. A new way for a row out of sight to change a capture goes into `RowChangeSight`.
- `SceneRowWatch` answers twice. `Known` with `Rows` goes by places in the list, for packing.
  `Told` with `Came` and `Gone` goes by what a row draws (`Source`, `Variant`, `SourceWorld`), for
  who asks what shows. A part that comes or goes ends the first and not the second, so do not ask
  `Known` there. Give each row its own `Source`, or the second cannot match them.
- **A `RenderCamera` keeps its picture while nothing it shows changes** (`PictureRest`, asked by
  `RenderCameras`). `PictureRows` compares the rows once a frame and tells every camera, also one
  that is not due; `PictureRest::Sight` holds what a row out of sight can reach a picture by: the
  sun, lamps, mirrors, traced light. A new way goes in there. What moves without a word to the host
  goes into `Streams`, a shader that reads the clock without naming `Time` into
  `ShaderAssembly::Timed`. A `FrameOverlayHook` answers for one eye when it is given an
  `InterfaceSight`. Pictures of cameras are left
  out of the resources it signs and asked about by their marks (`CameraPictureMark`), or else the
  cameras of a world would wake one another for ever. Look textures up to draw them with `Find` or
  `FindWorn`, which note the marks; `Peek` and `FindForHost` do not.
- `Flags.z` selects the surface branch per draw, never per pass. Set for a whole
  pass, it makes the floor sample the reflection.
- A surface camera parented to the world is not a pane. Another world seen through
  a mouth arrives as images its own renderer produced and is never recursed into.

## Wormholes and adornments

- A sign has no depth, so a lens would be drawn over one that stands before the mouth. `transparent` leaves
  those to the `wormholes` node (`ViewRecording::SignsBeforeMouths`), which draws them last. A new picture
  that shows the world records its signs itself. One that is a side of a cube sets
  `WorldInterfaceCapture::Around`, or a sign breaks at the cube's edges.
- The cubes of a ball hold no billboards. The lens moves a cube's colours by its depth and tears letters that
  hang in the air, so `SignThroughBall` finds where a sign is seen and it is drawn there from the eye. A new
  way to look through a ball needs that layer too, or has no name plates. One too small there to read fades out
  (`ShrunkSignOpacity`), for its letters would be other specks in each frame.
- The `wormholes` node owns its cubes. Cube captures are timed as
  `wormholes.cubes`, apart from the lens. A cube that is only a source of light is drawn a
  face a frame and timed as `wormholes.far`. The pair the eye is inside has larger cubes
  (`INSIDE_WORMHOLE_FACE`), its two mouths drawn on alternate frames.
- The cubes of a ball are seen from `CubeStands`, not from the middle of the mouth, and the lens is told where
  that was. Plants, their detail and `LightingAt` go by the same place.
- The lens shows the lit frame rather than a cube wherever the frame sees what a bent ray
  meets (`SceneSees` in `wormhole.frag`). Only for rays that leave on the eye's own side: the
  frame's trees would otherwise stand in the other side's sky. Leaves and grass never agree
  in depth with a cube, so do not test for that alone.
- `BorrowedSun` gives every picture of a far side that side's own map of the sun, by
  putting it where `ShadowBindings` and `Prepared.LightViewProjection` find it. Take
  the near map from those two, never from a copy made earlier in the frame. The map is
  timed as `wormholes.sun`.
- The lens pipeline binds every sampler `wormhole.frag` declares. The count is also
  given in `RenderPipelines.cpp`, so change both.
- A flat doorway (`IsFlatDoorway`) is drawn as a hole by `wormhole-doorway.frag`, from
  the eye and not from a cube. A change to the cube path does not reach it.
- Balls past such a doorway, and those beside the mouth of a ball, are drawn into its picture and its cubes by
  the same lens (`drawBalls`). Only pairs that are planned are: a ball seen in a cube alone is missing, and so
  is a doorway in any other picture.
- An eye inside the lens of a ball sees the frame with the other mouths and their light in it (`readDrawn`).
  Left out, a ball stands there only from the frame on in which the eye is out.
- A flat doorway to another world shows its `DoorwayPicture`, which the host draws
  first from its own copy of that world (`DoorwayPictures`). Doors on screen are drawn
  each frame, over their own pixels. Doors inside a picture show the last picture
  they have, so a loop of doors costs one picture a door. With no copy the door is
  closed in the fog's colour. A copy that is only part of a world has a
  `DoorwayWorld::Reach`, and its picture dissolves into its own sky before the edge.
- Its `environment` input is optional. Cubes of a cross-world stand-in come through
  `View::WormholeFaces` and stay black until all six faces landed.
- Riders are left out of every cube. The main pass draws each once, at its apparent
  place (`PlaceWormholeRiders`).
- `adornments` runs after tone map and antialiasing, in place, and samples scene
  depth, since the display image may differ in size. Put the node on the image `present` reads.

## Headless and threads

- `Initialise(nullptr)` is headless. `Impl::ColourFormat` is the only place that
  asks for the swapchain format. Headless with no scene target draws nothing.
- `Render` and `Shutdown` abort off the thread that called `Initialise`.
- Workers may record immutable copied plans into their own command buffers, each
  acquired, used and submitted on one thread. They never prepare, cycle or publish
  shared resources. The owner joins them before composition, and a serial path
  stays available.
- A pass that replaces a whole target cycles it by `Impl::CyclesTargets()`, not by
  `true`. SDL keeps each copy a cycle makes, so every frame in flight holds the
  target once more, and `MemoryStatistics` does not count those copies.
- `SceneInstances` and `VisibleInstances` borrow the view's rows and are valid
  only inside `RenderView`. A plan that outlives it copies what it needs. To change
  a scene row, copy into `SceneInstanceRows` as `OrderWorldRows` does, never
  write through the borrowed rows.

## The colour of the sun

- `SunTint` draws what clear things take of the sun beside the near map, in nepers, so any order adds up.
  `beams.SunCascade.w` says it is there. Without a clear caster it draws nothing and nobody reads it. Rays keep
  the same rule in `SumCover` of `ray-scene.glsl`: a solid takes light by the metres in it, with the mean of its
  image. Change both, and `WaterThroughGlass.cpp` holds each against the sum on paper.
- `EyeTint` does the same along the look of the eye, before the `transparent` node draws its glass, and
  `surface-shading.glsl` colours the picture behind the nearest pane with the sum. Both draw with `ClearLook`,
  which alone knows the colour of a run. With no coloured glass in view there is no pass, and white glass has to
  stay the same to the byte: `GlassColourGpu.cpp` holds that and the colours against the rays.

## Up, height and the air of a planet

- Up is +Y only in a flat world. A shader asks `engine-place.glsl` for up and height and
  `engine-air.glsl` for what is left of the sun and the sky. Both give the flat answer to the bit
  where the world has no `TerrainPlanet`.
- `PlaceRowsOf` (`sky/AirModel.hpp`) makes the numbers for one eye. Whoever draws from another
  eye, as a mirror, a doorway and a capture do, holds a `PictureFrom` while it records.
- `WorldLighting::Direct` and `OutdoorAmbient` are the light above the air. Multiply by
  `SunThroughAir` and `SkyOverPlace` at the surface, or once by `LightingHere` where a whole
  picture has one place. Doing both darkens it twice.
- What a surface gets of the sky and of the ground about it is `LightAround` in `engine-air.glsl`, for every pass
  that lights something with a normal, far crowns and ground included. Round a body a wall sees half the sky and half
  the lit ground; in a flat world only what looks up gets `OutdoorAmbient`.
- The sky pass lays the air over all that has a depth. What is drawn after it, or into a picture that has
  no such pass, does so itself: `ThroughAir`, with rows from `PlaceRows::WithAirBefore`.
- The formulas are written twice, in `engine-air.glsl` and `AirModel.cpp`, and
  `engine.render.planetair` and `engine.render.planetsky` hold both against plain sums.
- The clouds of a planet (`sky/PlanetClouds.hpp`, `nodes/PlanetCloudNodes.cpp`) follow from seeds and
  `Environment::CloudTime` alone, so clients agree. Keep state and frame counts out of them.
- What they are and what they drop is written twice: `scene::PlanetWeather`, which a server and a script ask, and
  `planet-cloud-cover.comp` with `planet-cloud-field.glsl`. Change both; `engine.render.planetclouds` compares them.
- `PlanetFall` in `weather/WeatherEffects.hpp` is what falls about the eye. It hands flat weather's particle field a
  box turned to the local up, with `LocalPrecipitation::Even`, and `View::RainDirection` is the way down there. Drops of such a
  field go round in the box (`FallEvenly`) and the rain map, which then holds the terrain too, hides them.
- They share the temporal, upsampling and shadow passes of flat weather. `PreviousEye.w > 0` and
  `Controls.w < 0` say that the rows are a planet's.
- `State->Sun` is the way light goes, `AIR_SUN` the way to the sun.
- From space half a pixel aside is a kilometre of height. Send a ray through the middle of the texel its
  depth is from, by `WayThrough`.

## The sun's wide maps

- The far, the middle and the outer map stay in `BeamTexture` from frame to frame, and
  `RecordWideSunMaps` draws one only when `WideSunContent` differs from `BeamContent`. What
  changes a picture in them has to change that number: `SunCasters::Content` for parts,
  `FoliageDevice::Content` for plants, `TerrainDevice::Content` for the ground. A new kind of
  caster adds its own, or answers zero, which draws the map every time.
- Points of an `InstanceGroup` that moves (`InstanceGroupField::Moves`) are not in a wide map where
  they are under `SunCasters::MOVER_TEXELS`. `SunCasters` then owes the view a frame, so that they
  come in when they rest though nothing else in the scene changes.
- The outer map is there only for woods that cast past the middle one in a land whose far map
  has no texel for a tree (`SUN_OUTER_GAIN`). Then the far map holds no plants. Its eye is
  `SunPlantStand`, and whatever follows the eye in it has to step by that.
- `ForgetSunMaps` after anything that leaves the texture or the plants' tables unlike what
  was recorded, such as a command buffer that never ran.

## Foliage

- Plants of a `FoliageField` are not draw instances. `CollectFoliage` hands the
  view shared batches, `FoliageDevice` keeps them on the device by batch key, and
  the `foliage` node and the sun's maps draw them.
- The CPU sizes every bucket from the levels a batch's box can reach, so the cull
  shader never overflows and nothing is read back. A new way for a plant to change
  level has to widen that range too.
- Rows, buckets and their tables stay on the device, one `Scene` for each world shown in a
  target, and are sent only when what is in them changes. Nothing in them may follow the
  clock, the wind or the camera: those are uniforms, or the shaders' own work. The camera is
  allowed to change them once in several metres, for the fields whose `Found` no longer covers
  where it is. `FoliageSends.cpp` holds that by counting bytes.
- Trodden ways are `TrampleWindow`'s cells, kept with the `Scene`. A cell holds times, never how
  far a plant has risen, so a trail that stands or rises sends nothing. Cells are numbered from
  the world's own zero: do not make them relative to the origin or the eye. The wide sun
  maps and the impostors know no trail.
- A species, a field and its batches keep their places in every table while they are used, so
  what one field does sends and walks nothing of the others. A new table keeps to that.
- A walk therefore makes room for every place its eye may move to before the next one.
  Something new that sizes a bucket or picks a level has to allow for that way too.
- `FoliageDevice` draws one view at a time: it is prepared and drawn before the next view is
  prepared.
- A pass that draws the world for another eye (`DrawWorldInto`) also has to show its
  plants: `PrepareFoliagePictures` before the pass opens, `DrawFoliagePicture` after
  `DrawWorldInto`. One set of pictures is held at a time.
- Its water likewise: `PrepareWaterPictures`, then `DrawWaterPicture` after everything opaque
  and before what blends. Both surfaces take their light and foam from `water-lighting.glsl`.
  Where a planet's sea is in the picture it wants a copy of the picture from before it: `KeepBeforeWater`
  closes the pass, makes the copy and opens the pass again.

- A place in the map of crowns comes from `CrownPlace` (`crown-frame.glsl`) alone, for the shader that draws
  the map and for all that read it, or they part on a planet. `CrownStandOf` says where the map lies: it keeps
  the last one until the eye has gone a step, and what it holds must not follow the eye's height.

## Impostors

- `ImpostorLibrary` holds every atlas, for plants and parts alike. Whoever wants one
  calls `Want` with a way to draw the mesh each time its view is prepared, and
  `Find` says when it may be shown. Only the `impostors` node calls `Step`.
- A pointer from `Find` is good until the next `Begin`. An atlas something asked for is
  let go there and nowhere else, because a pass of the same frame may still read it.
- `ImpostorLedger` says what is baked and which atlas gives way, without a device, so a
  change to either is tested in `ImpostorLedger.cpp`. A key only names who asks. The atlas
  belongs to the mesh's content and `ImpostorSubject::Look`, so all that is baked in and is
  not in the mesh has to be in `Look`, or two things that differ share a picture.
- Two atlases are in hand at once: `Making` is drawn, and `Judging` is compared on a worker.
  What ends either takes it off the view's wishes, or the same `Step` would start it anew.
- `ImpostorPace` says how many rows a frame draws, from how long frames last. A test that
  counts frames of a bake has to hold for one row a frame and for four.
- `ImpostorSubject::Recipe` takes `TextureTable::ContentRevisionOf`. `RevisionOf` changes
  with every level that streams, and each change was a bake.
- What cannot be in a picture taken once keeps its mesh. A new way for a part to
  look different over time has to be added to `PartImpostorPlain`, and one that
  looks different from its neighbours to `PartImpostorKey` and to the look that
  `PartImpostors::Want` hashes.
- Atlases are BC7 where the device reads it (`impostor-pack.comp`), so a pass cannot draw into one:
  it draws into the row images, and they are packed. Without that shader beside the program the
  library keeps plain pixels, which is how to compare the two. A test that fills all places makes
  them few with `ImpostorLibrary::Limit`.
- No shader of a plant's impostor or a scattered piece writes `gl_FragDepth`: a driver stored other
  numbers of the shader as its depth, and far trees stood before near ones. `ProjectImpostorPlane`
  gives the depth by the corners. Read "The depth of a plant" in `docs/engine/IMPOSTORS.md` before a
  new pass writes one.
- The limits of `AcceptsImpostor` are measured. Change them with the shapes of
  `ImpostorPicture.cpp` in view.
- A part shown as an impostor leaves the camera's draw list and nothing else. A pass
  that walks the camera's list and needs every surface, as `velocity` does, also
  has to visit `PartImpostors::Alone`.
- `InstanceSlot()` is a resident slot only for a draw from the resident rows. A part
  with levels is drawn from rows of the level plan, so a shader that looks something
  up by slot needs a table for each, as `MotionTable` has.

## Presentation cache

- `PresentationDamageTracker` is the one invalidation boundary for the client and
  Studio. Signatures name causes of change. They are not a second scene registry.
- A source change dirties the scene image and what is composed above it, never an
  interface sideways.
- The baseline advances only after pixels were rendered. A failed swapchain
  acquisition keeps the old one, so the damage is retried.
- `FrameResult::SurfaceCapturePlanWrite` is the evidence that a capture plan was
  rebuilt. Do not infer it from a descriptor.
- A hit owes no upload, command buffer or allocation. Count it in
  `PresentationCacheProfile`, never as a timing span. An absent source is `n/a`, not
  a hit.
- A new retained layer adds a row to Studio's `Cascaded Cache Hits` view and a test
  of its upward cascade.
- What steps in every frame and draws nothing, such as the revision of an empty particle
  pool, may not enter a scene signature. One such value has a still world drawn for ever.
  A headless or captured run always draws, so it does not show that.

- `View::InstanceRevision` promises that a span holds the rows it held, and
  `PreparedView::InstanceRevision` carries the promise on to the rows left to draw. A place
  can have 370,000 rows, so under a promise the row filter, the boxes, the row flags, the
  receiver tree and the row watch read none of them.
- A new input to `SelectRows` goes into `RowFilterKey`, and a step that makes a list of its
  own for one eye sets `PreparedView::InstanceRevision` to zero. `[promised]` compares the
  pictures with and without a promise after each kind of change.

## Particles of the interface

- `InterfacePass` turns `SubmitParticles` into quads in buffers of their own at each
  `Prepare`. They have no part in the list's signature, so a new frame of them leaves the
  mesh, its buffers and the retained pictures of other collectors alone. A collector with
  an emitter in it is drawn directly and not retained.
- Their batch has no indices. `ParticlesOf` finds its quads, and a batch without any is
  skipped.

## Debug panels

`Overlay.hpp` and `DebugPanels.hpp` draw pixels into a CPU buffer, so they work
when the renderer is what is broken. Do not port them to ImGui or to a pipeline.

## Coats in layers

- `#pragma shells` draws a part once for each layer from one vertex shader; `engineShell` says which. The number of
  layers comes from the height on the screen (`ShellLayersOf`), so never a fixed count in a test.
- A strand style is text in a material texture slot (`scene/materials/StrandStyle.hpp`), never content to fetch:
  `StrandsOf` turns it into an 11 by 1 texture and keeps the newest 256.
- `StrandWidth` and `StrandEdge` in C++ draw the Strand Editor's strand, `ShellWidth` and `ShellCut` in the shader the
  real one. Change both.
- Lying hair has no fins: an edge along a strand would stand up as a solid plate.
- `#pragma points` surfaces have their pieces found once by `scatter/ScatterPoints`, over a few frames. A test that
  counts or compares draws until they stand, or arms `ScatterPointsOff`.
- Their fin pipelines are a program of their own with `surfacePoint` true, which knows single pieces and no search.
  One program for both cost twice as much, as every pixel paid for the registers of the search.
- What those pieces look like is baked once by `scatter/ScatterShapes`, one piece a frame. Until all of a stack are
  baked its slices look them up. `ReadScatterPoint` reads the sheets `scatter-shapes.comp` writes: change both.
- The depth of a piece is a plane for each quad, never `gl_FragDepth`. `SurfaceOf` in `ScatterPoints.cpp` says where a
  shape has it, so a new shape gets a case there. "pieces found ahead are the pieces the slices show" compares both ways.

## Device bodies

- A fixed tick never reads what a `GpuBodyField` reports.
- `BodyWorld` adds its colliders to the shared `GeometryScene` marked
  `ray_mask::COLLIDES`. That bit is outside `ray_mask::EVERYTHING`, so no picture
  ray may ask for it. `RayScene` never removes an instance it did not add.
- A replaced scene gets a new `Serial`, which tells `BodyWorld` to add its
  colliders again.
- A new body shape goes into `tests/bodies/BodyTwin.hpp`, `body-cast.comp` and the
  solver together.

## Instance groups

- A group joins the draw list as one carrier row a mesh, whose box holds all its points. A pass that reads rows
  for anything but that box asks `StandsForMany` first: the row says nothing of where the points are.
- Only `DrawSlots` knows how points are drawn. A new pass that calls it has them, from the list `GroupEye::All`.
  One that draws an eye of its own lists for it first, outside any render pass.
- `group-rows.comp`, `InstancePointRow` and `scene::PickInstanceMesh` say the same of one point, for the device
  and for rays. `tests/groups/InstanceGroupPicture.cpp` holds the first two against each other.
- Listing for an eye is four compute passes over all groups, whose rows, tables, lists and counts lie in shared
  buffers (`GroupRoom`, `GroupDevice::Lists`). Bind no buffer of one group in those passes: SDL makes the device
  wait wherever a compute pass binds another buffer, which cost 0.7 ms with 23 groups.
- `InstanceGroupField::Sync` sends nothing. It notes in `GroupDevice::Next` what changed, and `SendChanges` takes that of
  all groups to the device in one command buffer, one copy pass and one compute pass. A submission costs the thread
  up to 0.3 ms on a busy machine, more than all the points of small groups.
- The last word of a point's row is nought where the point is not drawn. `motion-rows.glsl` relies on it.

## Checking a change

`just test` for the device-free suites, `just render-check` for the GPU suites,
`just shader-check` after a shader edit, `just hooks-check` after a hook edit.
