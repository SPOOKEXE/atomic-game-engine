# graph - module invariants

L9, `shared` tier. What is drawn, in what order, through what passes. `render` owns
the device.

## No device types

No `SDL_GPU*`, pipeline, buffer or texture handle. Decisions live here because they
can be tested here, on any machine. A headless host also culls the view it
publishes, so this module cannot be `client`.

## Culling

- A wrong "visible" costs a draw call and a wrong "hidden" is a hole in the world.
  Lean to visible. A degenerate matrix gives a frustum that accepts everything.
- A change that culls tighter has to show that it rejects nothing real.
- Build the frustum from the matrix `scene::ResolveCamera` made, never from field of
  view and aspect ratio kept apart.
- The near plane is `z >= 0`, because `core` pins `GLM_FORCE_DEPTH_ZERO_TO_ONE`. The
  OpenGL form clips the whole scene, so check this first when nothing draws.
- `cull-frustum` leaves out what looks smaller than its `smallest` pixels, where the
  `Viewpoint` knows the picture's height. `SmallestSeen` measures the diagonal of the
  whole box, so nothing that could cover a pixel goes, and `ShowsWhenSmall` names the
  rows that stay at any size. The bound still counts every row, for shadows are fitted
  to it.
- `order-draw` orders what is see-through by `scene::OrderAlong` when rays are
  parallel, and by distance from the eye when they are not.
- A nonzero revision passed to `CullAndBound` or `RunEntityNode` promises that the same
  span holds the same rows as when it last had that revision. `RowBounds` then keeps its
  boxes without reading a row, so a row edited under a promise stays where it was.
- `RowBounds::Look` reads the kept boxes and never a row, but for one with bones: a row is hundreds
  of bytes, and one field of it costs a trip to memory. Keep what a new test needs beside the box,
  as `Traits` does.

## Order is authored

`RenderGraph` runs nodes in declaration order. Reads and writes check that order and
never derive it: passes that draw over one image both read and write it, so a
derived order is a cycle. `Validate` refuses a node that reads what nothing earlier
wrote, which on a GPU shows as a lighting bug, not a crash.

`Node::Scope` says what several views share. A wrong scope repeats work per view or
shares an image that is per view.

## Data-flow nodes run on ang

`BuiltinNodes.hpp` registers `ang::NodeDef`s into a host's registry. Add no
evaluator, cache or port check here. Cycles are refused, and feedback values are
modelled outside the same-run dependencies.

Quoting, numbers and section framing of documents are `graphcore/Document.hpp`'s.
`PipelineDocument` owns its words and fields only.

## Composites exist only in documents

A document with an `input` or `output` line is a subgraph. `Build` refuses one as a
frame, and `FrameNames` lists what a world may select. `RenderGraph`, the scheduler
and the renderer never see a `composite` node. Code that walks or patches a frame
starts from `FlatDocument`. The order is fixed:

1. Expand, against the owning `PipelineSet`, then `src/PipelineLibrary.cpp`.
2. Apply `enable` and `set` lines that name an inner node. The last one wins.
3. Declare resources: `resource` lines, then the output port that first writes an
   undeclared name.
4. Resolve precision onto those resources.

Parameters are applied by step 1, versions before it: a composite's lines are renamed
first and never looked up under an old name after that. Settings that name an inner
node are the more exact line and win over a parameter.

`SubgraphAssets.hpp` is the one place that decides whether an edited set may replace
another. A host brings the check of one document (`PipelineAdmission`) and adds no rule
of its own. `UnchangedResources` decides which history survives; a node property that
changes what a pass draws has to be in its fingerprint.

## Layers are lines, and expansion takes them away

`FrameLayers.hpp` has the rules and the edits, `src/LayerExpansion.cpp` the work.
`PlanLayers` runs before the steps above and settles what every layer takes, so the
composites are wired once. `PlaceEffects` runs after them, on flat nodes, because an
effect may stand beside a node inside a composite. A new `EditKind` that can stand in a
node's block has to be moved with it in `MoveLayer`. Only frames have layers.

The picture is found by port name (`colour`, `source`, `image`, `scene`) and kind. A
node that calls its picture something else cannot be an effect.

## Recursion is settings, not edges

`Recursion.hpp` is the one place that says which node takes inner views, what its
settings are called and what range they have. The graph has no edge back to itself. A
new source is a row there, a planner that reads it, and the depth limit asserted
against the renderer's in `PipelineCompiler.cpp`. A setting that names a document has
to be visited by `MergePipelines` and checked by `PlanReplacement`.

## Golden frames

- `tests/golden/DefaultFrames.pipelines` is the expanded default frame. Add a new
  pass to both.
- `tests/golden/DefaultFramesVersion3.pipelines` never changes, and has to read as
  the current default frame.
- A pass split out of another node is stated in `src/PipelineUpgrade.cpp` for the
  document versions that hid it, so old documents draw the same.

## Precision lands on the resource

- `precision` settings change the format of the resource an output writes. Readers
  see the format and never the word. A disabled node asks for nothing, and two nodes
  that write one resource must agree.
- `PortSpec` states what the shader writes: channels, `Range`, `Alpha`,
  `FixedFormat`. Change the row when the shader changes. Never widen it to make a
  document load.
