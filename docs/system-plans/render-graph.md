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
set "graph" "engine.post"
reads "wormholed" "colour"
writes "tonemapped" "result"
```

- **Composites exist only in documents.** Replay expands them in place, so
  `RenderGraph`, the compiler, the schedule and the renderer see one flat graph
  and pay nothing for the structure.
- **Lookup**: the document's own pipeline set first, then the built-in library.
  A set that holds a pipeline named `engine.post` therefore replaces that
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
| `engine.geometry` | view | gbuffer, foliage, depth-peel, depth-linearise (capture: depth-validity, camera-motion) |
| `engine.lighting` | view | ssao, ssao-upsample, deferred-lighting, screen-space-reflections, lighting-passes |
| `engine.atmosphere` | view | sky, weather-integrate, weather-history, weather-reconstruct, fog |
| `engine.translucency` | view | mirror-overlay, transparent, highlights, transparent-passes, wormholes |
| `engine.post` | view | shader-lenses, dof, god-rays, bloom, tonemap, adornments |
| `engine.output` | frame | present, interface, overlay, output-image |

`local-shadows` stands in the main graph between visibility and reflections,
because the reflections, atmosphere and translucency subgraphs all read it.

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
- The far sun cascade, the rain map and captures use the device's depth format.
- File capture and preview read 8-bit images.
- Whether a format can blend is asked of Vulkan. Other backends refuse it when
  the document's pipelines are built at install.
