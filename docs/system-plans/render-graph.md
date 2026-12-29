# Render graph plan

Goal: the frame is a small main graph of subsystems. Each subsystem is its own
graph that a user can open, change or replace. Every image says how precise it
is, and no pass hides inside another pass.

Built in v0.27. This page is the design and its limits.

## 1. Recording split

A view being recorded is three types, split by lifetime:

| Type | Holds | Written by |
|---|---|---|
| `ViewInput` | what the caller asked for | the caller, then read-only |
| `PreparedView` | camera, matrices, draw list, scene plan, targets, capture decisions, uniforms | `ViewPreparation`, then read-only for nodes |
| `RecordingState` | command buffers, open pass and timing, target load state, history, per-node outcomes | the nodes and `Finish` |

Each value has one owner. A value a node writes is
`RecordingState` by definition, and the compiler shows it: nodes see
`const PreparedView &`.

## 2. One surface frontier

`SurfaceCapturePlan` is the only expansion of mirrors and portals. It walks a
bounded explicit stack (enter, child, record, leave) with a fixed depth and a
fixed entry count. Children are recorded before their parent. `surface-capture`
records the plan. A saved document that names `mirror-capture` loads as
`surface-capture`.

A capture is a picture of the world like any other, so the sky stands behind it.
`surface-capture` reads the world's sky image on its `environment` port and draws the
same sky as the view, stars included, after the capture's opaque things and before what
blends. Before this a capture was cleared to the fog colour and nothing drew over it. A
frame saved without that wire works the sky out from the lighting instead, without the
stars. A saved frame that uses `engine.reflections` gets the wire by reading
`environment-clouds` there.

### Recursion is stated in the document

A frame looks into itself in four ways. Each belongs to the node that takes the
pictures, and that node's settings say what the planner may spend
(`graph/Recursion.hpp`):

| Source | Node | Depth | Scale | Budget | Frame |
|---|---|---|---|---|---|
| `mirror` | `surface-capture` | 1 to 3 | yes | yes | no, mirrors draw forward inside the node |
| `portal` | `surface-capture` in a view drawn for a portal | 1 to 4 | yes | yes | no |
| `doorway` | `wormholes` | 1 to 12 | yes | yes | yes |
| `camera` | `gbuffer`, `forward` | none | yes | yes | yes |

```
node "surface-capture" view
set "recursion.mirror.depth" "2"
set "recursion.mirror.scale" "0.5"
set "recursion.mirror.budget" "1.5"
node "wormholes" view
set "recursion.doorway.graph" "Inner"
```

- **Depth** is how many levels are drawn. Zero, the default, leaves it to the world.
  A stated mirror depth wins over `workspace.SurfaceBounces` and
  `--surface-bounces`. A camera has no depth: one that sees another shows that one's
  last picture, so it goes a level deeper with every picture.
- **Scale** is the size of a level on the one that shows it, so 0.5 costs a quarter of
  the pixels at the first level and a sixteenth at the second.
- **Budget** is megapixels a frame for all the inner views of that source in one view,
  zero for no limit. Mirrors over it first lose their deepest level, then half their
  size up to three times, then the smallest mirrors on screen. Doorways are paid from the screen
  inward and halved up to three times before one is left out, which then keeps its last
  picture until its place is needed. Cameras wait their turn, longest first, and one is
  always drawn.
- **Frame** names another frame of the same set for the inner views, for example one
  without shadows and post effects. It is compiled once, beside the frame that names
  it (`InnerPipelineKey`). `PlanReplacement` refuses a set in which it is missing, and
  `MergePipelines` keeps the name right when it has to rename it.

The built-in subgraphs expose all of these as parameters, so a main graph states
them on its composites: `set "mirror-depth" "2"` on `engine.reflections`,
`doorway-...` on `engine.translucency`, `camera-...` on `engine.geometry`.

The graph itself stays acyclic. Nothing recurses while it records: the settings are
read when the frame is compiled, the planner reads them, and every inner view is an
entry of a plan. A frame that states nothing draws what it drew before.

Studio draws each source as an arc from a node back to itself with its limits on it,
has the settings under Inner Views, and shows views, pixels and device time for each
depth there and in the profile. The same numbers are the counters
`render.surface_capture.depthN.views` and `.pixels`, the metrics
`render.doorway.depthN.pixels`, `render.camera.pictures` and `render.camera.pixels`,
and the timed passes `surface-capture.depth-N`. Curved wormholes draw cubes that hold
no other cube, so they are not a source.

## 3. Composites

A **subgraph** is an ordinary pipeline document with a boundary:

```
input "colour"
input "depth"
output "result"
```

Each boundary line names a resource the document declares, so a subgraph can be
read and previewed alone. A document with a boundary is not a frame and is never
installed as one.

A **composite** is a node of kind `composite` whose `graph` setting names a
subgraph. Its ports are that subgraph's boundary names:

```
node "post" "composite" view
set "graph" "engine.image"
reads "wormholed" "colour"
writes "tonemapped" "result"
```

- **Composites exist only in documents.** Replay expands them in place, so
  `RenderGraph`, the compiler, the schedule and the renderer see one flat graph
  and pay nothing for the structure.
- **Lookup**: the document's own pipeline set first, then the built-in library.
  A set that holds a pipeline named `engine.image` therefore replaces that
  subsystem everywhere it is used.
- **Names**: a bound boundary resource takes the caller's resource and
  descriptor. An inner name keeps its own spelling while it is free and becomes
  `<composite>/<name>` when it is taken, so the default frame keeps the names
  captures, profiles and saved edits use.
- **Refused, with the offending name**: an unknown subgraph, a subgraph that
  contains itself, nesting past 16, a required input left unbound, a port the
  boundary does not have.
- **One scope per subgraph.** World, view and frame work are separate blocks of a
  frame, so a subsystem with world and view work is two subgraphs.

The default frame is a main graph over these built-in subgraphs, and expands to
the frame that was authored flat before:

| Subgraph | Scope | Nodes |
|---|---|---|
| `engine.scene` | world | world, mesh-residency |
| `engine.shadows` | world | shadow |
| `engine.wetness` | world | rain-exposure, surface-wetness |
| `engine.environment` | world | skybox-compute, clouds-compute |
| `engine.weather` | world | weather-residency, weather-field, weather-summary, weather-shadow-map |
| `engine.visibility` | view | camera, last-frame, entities, cull-frustum, order-draw, delta-upload, select-lod |
| `engine.reflections` | view | surface-capture |
| `engine.geometry` | view | gbuffer, foliage, particle-meshes, depth-peel, depth-linearise, decals (capture: depth-validity, camera-motion) |
| `engine.lighting` | view | ssao, ssao-upsample, deferred-lighting, bounced-light, screen-space-reflections, lighting-passes |
| `engine.atmosphere` | view | sky, weather-integrate, weather-history, weather-reconstruct, fog |
| `engine.translucency` | view | mirror-overlay, transparent, highlights, transparent-passes, wormholes |
| `engine.image` | view | shader-lenses, dof, god-rays, bloom, tonemap |
| `engine.output` | frame | present, interface, overlay, output-image |

`local-shadows` stands in the main graph between visibility and reflections,
because the reflections, atmosphere and translucency subgraphs all read it.
`adornments` stands there too, as a layer of its own. `engine.post` is
`engine.image` with the adornments over it, kept for frames that name it.

### Built-in frames

The library also holds whole frames, made of the same subgraphs. A world names one like
a frame of its own set, and a frame of that name in the set comes first.

| Frame | What differs from `Default PBR` |
|---|---|
| `Default Orthographic` | no cloud volumes, dof or god-rays |
| `Default Pseudo 3D` | that, with `snap` on the camera |
| `Default 2D` | that, without shadow, occlusion, reflection, portal and weather nodes |

`engine.visibility` exposes `snap` and `sort`, which are settings of its `camera` and
`order-draw` nodes. `docs/engine/VIEW_MODES.md` says what they do for a game.

### Subgraphs as assets

`graph/SubgraphAssets.hpp`. The document text is the asset, so a subgraph is saved,
replicated and merged with the profiles it belongs to and needs no second store.

```
version 2
parameter "spread" "soften" "radius"
migrate 1 input "colour" "source"
migrate 1 parameter "amount" "spread"
migrate 1 output "mask"
```

- **Parameters.** `parameter "name" "node" "setting"` lets a composite set that
  setting with `set "name" "value"`. The control, the range and the default are the
  node kind's own, so a wrong value is refused with the composite, the parameter
  and the node named. One name may drive several settings. A setting has one owner.
  A parameter may drive a parameter of a composite inside the subgraph.
- **Version.** A number the author raises when a port or a parameter changes. A
  composite states the one it was wired for with `set "version" "1"`. Without the
  line it is taken as wired for the version it finds.
- **Migration.** `migrate N side "old" "new"` says what a name of version N is called
  in the next one. Without a new name the thing is gone. Expansion walks the steps in
  passing, so an old frame runs without being edited. `MigrateComposite` writes the
  answer down. A composite wired for a version newer than the subgraph is refused.
- **Revision.** A hash of the computed content and of every subgraph inside it.
  Canvas lines (places, groups, comments, previews) do not count. Two machines
  with the same text name the same revision.
- **Published copy.** `PublishSubgraph` adds a flat copy named `name@version` that a
  replacement may add and never change. A composite pins a revision by naming it.
- **Errors** name the node in the document that holds its line: `node "tint" ...
  (in subgraph "my.glow")`. `PipelineExpansion::NodeSources` maps every flat node to
  its composite path, its subgraph and its name there.

### Replacing a live frame

`PlanReplacement(before, after, admit)` works out what an edited set does before
anything changes: which documents differ, which composites come out different, which
frames draw something else, and whether each of those can run. The host answers the
last part, so Studio, a test and a headless host share one rule. Refused means the
caller keeps `before`.

The renderer holds the same promise by itself. `SetPipelineDocument` compiles,
schedules and builds device pipelines first and swaps in one step after that, and
`InstallWorldPipeline` removes a world's old frame only once another took its place.

**History across a swap.** A resource keeps what it holds when its descriptor and
every enabled node that feeds it, however far up, are the same in both frames
(`UnchangedResources`). So the baked sky, the weather volume and the clouds' temporal
history live through an edit of a post effect. Anything the edit feeds starts again
from nothing, as after a camera cut: a new effect never blends with what the old one
left. Generic history is unreadable for the frame of the swap in either case,
because scene damage cuts it.

Material and image graphs can use the same words later. They have another document
type, and their timing rules stay their own.

### Layers

`graph/FrameLayers.hpp`. A frame is also a list of named layers in the order they
draw. A `layer` line opens one, and the nodes under it are in it until the next line:

```
layer "background" "lit" "volume-lit"
node "atmosphere" "composite" view
...
layer "world-transparent" "volume-lit" "wormholed"
```

The two names are the picture the layer takes and the one it makes, so the layers of a
frame are a chain. The default frame has seven:

| Layer | Takes | Makes | Holds |
|---|---|---|---|
| `prepare` | | | world work, shadows, visibility, reflections |
| `world-opaque` | | `lit` | geometry, lighting |
| `background` | `lit` | `volume-lit` | sky, weather, fog |
| `world-transparent` | `volume-lit` | `wormholed` | mirrors over glass, transparent things, highlights, wormholes |
| `post` | `wormholed` | `tonemapped` | `engine.image` |
| `world-overlay` | `tonemapped` | `tonemapped` | adornments |
| `interface` | `tonemapped` | `composed-image` | present, interface, overlay, output |

An **effect** is a node or a composite with an `at` line. It says where it goes and
needs no wire for the picture:

```
node "glow" "composite" view
set "graph" "my.glow"
at "post" before "tonemap"
```

The point is `start`, `end`, `before "node"` or `after "node"`. A node inside a
composite is named as the frame runs it. Several effects at one point run in the order
of their lines.

- **What is wired.** The picture goes into the effect's first free image input called
  `colour`, `source`, `image` or `scene`, and its first image output takes its place
  for everything that read the picture after that point. An input whose name is an
  image of the frame, `linear-depth` for example, is wired by name as for any
  composite.
- **Hidden** (`layer "post" "a" "b" hidden`): its nodes are off and the next layer gets
  the picture this one would have taken. A layer whose shared work others read cannot
  be hidden, and the refusal names who reads it.
- **Order.** Moving a layer moves its nodes and wires both neighbours again. An order
  that reads something before it is made is refused with both layers named.
- **`closed`** folds the layer's nodes to their headers on Studio's canvas. It is not
  part of a revision.
- **A frame without layer lines** runs as before. **Add Layers** in Studio's Layers tab
  gives one made of the built-in subgraphs in the default order its seven layers.
- **Frames only.** A subgraph has no layers. Expansion turns layers and effects into
  plain nodes in plain order, so the renderer pays nothing for them.

Studio shows the layer under every node and edits all of this in the **Layers** tab.
Plugins have `GetLayers`, `AddLayer`, `MoveLayer`, `RemoveLayer`, `SetLayerHidden`,
`AddEffect` and `MoveEffect` on `RenderPipelineService`.

**What Godot does, and what is taken from it.** A Godot `CompositorEffect` names one
of five fixed callback points: before the opaque pass, after it, after the sky, before
the transparent pass and after it, which is before the built-in post effects
([class_compositoreffect](https://docs.godotengine.org/en/4.3/classes/class_compositoreffect.html)).
Here those points are the ends of the layers, and because layers are lines in the
document the list can grow and an effect can also stand between two passes of a layer.

### Which instances a camera draws

Godot gives a `VisualInstance3D` a mask of twenty layers and a camera a cull mask that
has to share a bit with it
([class_visualinstance3d](https://docs.godotengine.org/en/stable/classes/class_visualinstance3d.html)).
The engine already has named tags on every part, so they do this job and there is no
second mask:

- `Camera.ShowTags` and `Camera.HideTags` take tag names separated by commas. An empty
  `ShowTags` draws everything, and a hidden tag wins. The `cull-frustum` node applies
  them, so they reach everything that draws the visible list. Foliage and particles
  are not in that list and are always drawn.
- An instance a camera leaves out still casts its shadow and still shows in a mirror. A
  mirror and a monitor have their own `TagFilter`.
- A tag is a bit of the world that named it. A picture through a doorway into another
  world does not use the camera's tags there.
- For one layer rather than a whole camera, put a `filter-tag` node between
  `order-draw` and the pass, with its `mask` set.

## 4. Easy to write

Document version 4. Versions 1 to 3 still load.

- `resource "albedo" colour RGBA8_SRGB` and only what differs from the default
  after it, as `key=value`: `divisor=2`, `size=1024x512`, `lifetime=history`.
- `node "ssao" view`: the kind is written only when it differs from the name.
- A node may write a resource nobody declared. The output port declares it with
  the port's kind and format.

## 5. Precision

Precision is a property of a node's outputs, set on the node:

```
node "deferred-lighting" view
set "precision" "float11"
node "gbuffer" view
set "precision.normal" "unorm16"
```

`precision` applies to every output it can apply to, `precision.<port>` to one
output and wins. The channel count and the numeric class come from the port, the
width from the setting. The resolved format lands on the resource, so every
reader, the aliasing pass and the byte counts see one answer.

| Word | Format by channels (1, 2, 4) |
|---|---|
| `unorm8` `unorm16` | R8, RG8, RGBA8 and the 16-bit set |
| `unorm10` | RGB10A2 |
| `snorm8` `snorm16` | signed normalised |
| `uint8` `uint16` `uint32` | unsigned integer |
| `int8` `int16` `int32` | signed integer |
| `float8` `float11` | RG11B10F, the smallest float a device can draw into. It has no alpha. `float8` is accepted and means the same format |
| `float16` `float32` | half and full float |
| `depth16` `depth24` `depth32` | depth |

A setting that changes what a shader reads is refused when the document is
checked, never at draw time: integer words on a float output (the message
names the `unorm` and `snorm` word to use), `float11` on an output whose alpha is
used, a colour word on a depth output. The renderer builds
the pipelines a document needs when it is installed, and asks the device before
it accepts the document.

## 6. Granularity

A pass that other passes can share is a node with its own ports. Documents of
version 3 and older ran these inside another node:

| Node | Was inside | Shared by |
|---|---|---|
| `local-shadows` | the first of fog, transparent or transparent-layer to ask | fog, transparent, transparent-layer |
| `screen-space-reflections` | deferred-lighting | any HDR image with depth, normal and material |
| `highlights` | transparent | any colour and depth pair |
| `ssao-upsample` | ssao | any half-size occlusion image |
| `authored-passes` | deferred-lighting, transparent | one node per stage, with a `stage` setting of `lighting` or `transparent` |

A document written before the split keeps its frame: loading version 3 or older
inserts the nodes they leave out.

## Limits

- These outputs have a fixed format and refuse another word: storage outputs of
  built-in passes other than dispatch, weather history, pack-channels, blit and
  last-frame.
- Object id outputs take `uint8` and `uint16`.
- The sun's middle and far maps, the rain map and captures use the device's depth format.
- File capture and preview read 8-bit images.
- Whether a format can blend is asked of Vulkan. Other backends refuse it when
  the document's pipelines are built at install.
