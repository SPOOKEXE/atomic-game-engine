---
name: atomic-compute-procedural
description: GPU buffer compute, procedural generation, node graphs, image graphs, node editor UI and dataset capture in the Atomic engine. Use when a script runs kernels, generates content, builds a graph or a graph editor, or exports labelled scenes.
---

# Compute, procedural, graphs and data

Scripts describe work. The engine checks it against hard limits and either runs it whole or
refuses it. None of this is a Roblox API.

## GPU and CPU compute

`ComputeService` (module `computegraph`). A plan is buffers, kernels and passes. Each call
that starts work answers a ticket string. Nothing blocks.

| You want | Use | Facts |
|---|---|---|
| CPU noise | `NoiseGridAsync(width, depth, originX, originZ, step, context?, originY?)` | Context `Serial`, `Threaded` or `Processed`. Returns a number array. |
| Ready-made compaction | `StockGraph("StableCompactU32", capacity)` | Keeps non-zero `u32`, in order. Input `input`, output `packed`, count `count`. The only stock graph. |
| Own plan | buffers `u32`, `f32`, `f32x4`; kernel `Source` (GLSL) or `BuiltIn` | Built-ins: `compute-classify.comp`, `compute-scan.comp`, `compute-add-offsets.comp`, `compute-scatter.comp`. |
| Run it | `DefineGraph`, `SubmitGraph`, `PollGraph`, `ReadGraphResult`, `ReleaseGraph`, `CancelGraph` | Status is `pending`, `complete`, `failed` or `cancelled`. A read copies at most 65536 bytes. |

## Procedural generation

`ProceduralService` (module `procedural`). One generator exists: the forest village. It
writes into an `EditableMesh` shown by a `MeshPart`.

| You want | Use | Facts |
|---|---|---|
| Set up | `ConfigureForestVillage{Name, Seed, Regions, Sources, Parameters?}` | `Seed` is a decimal string. A region is `{X, Z, Cells}`. Sources are `Village` or `Entrance`. |
| Edit inputs | `SetSource`, `RemoveSource`, `SetSpline`, `RemoveSpline` | A spline bends an entrance's road. Only affected regions change. |
| Edit results | `SetOverride`, `RemoveOverride` | `Delete` or `Replace` one generated target by id. |
| Generate | `Generate(scope, mesh, part)`, `Progress(ticket)`, `Cancel`, `Release` | Status `Pending`, `Ready`, `Canceled`, `Failed`, `Published`. |
| Show it | `Publish({ticket})` | All or nothing. Nothing appears before it. |
| Reuse a bake | `UseBaked(scope, mesh, part, descriptionName)` | Signed baked region. |

Limits: 512 sources, 64 regions, 8 tickets held at once. Release tickets.

## Node graphs

`NodeGraph` is the global; `NodeGraphService` is the handle API under it. Modules `ang`
(model, compiler, runner) and `angview` (pan, zoom, selection, drawing). Luau and JavaScript.

| You want | Use | Facts |
|---|---|---|
| Node types | `NodeGraph.Registry.new()`, `DefineType`, `DefineNode`, `AddGeometryNodes` | `Evaluate(context, inputs)` returns outputs by port name. |
| Edit | `NodeGraph.Graph.new`, `AddNode`, `Link`, `SetParam`, `SetBypass`, `SetDisabled` | A bad link raises. |
| Save and send | `Save`, `Graph.load`, `PublishTo`, `Commit`, `Graph.subscribe` | Define the same nodes on both sides: only the document travels. |
| Run | `NodeGraph.Runner.new(graph, domain)`, `Run`, `RunAsync`, `Output` | Domains `Tick`, `Frame`, `Tool`. `Tick` refuses async nodes. Unchanged nodes are cached. |
| Watch a run | `PreRun`, `PostRun`, `PreNode`, `PostNode`, `PreCompute`, `PostCompute` | Handlers run after the run. |
| Draw any graph | `NodeGraph.View.new(graph, {Parent = ...})`, `SetTheme` | Themes `Dark`, `HighContrast`, `Blueprint`, `Minimal`. `Paint` gives draw commands for your own painter. |
| Read engine graphs | `Graph.hostNames`, `Graph.fromHost`, `Graph.fromProcedural` | Render pipelines and the generator graph, read-only. |

Limits per script VM: 256 objects, 4096 nodes and 16384 links a graph, 4 MiB of outputs a
run, 250 ms a run.

## Image graphs

`ImageGraph` instance and `image.*` nodes (module `imagegraph`). `NodeGraph.ImageKinds()` lists
the 30 kinds with ports, properties and choices.

| Family | Kinds (`image.` prefix) |
|---|---|
| Make | `source`, `solid`, `noise`, `voronoi`, `gradient`, `wave`, `scatter`, `phasor` (ridges that wind and fork), `polar` (turn and distance for a Vector input) |
| Shape | `resize`, `crop`, `transform`, `flip`, `warp`, `lookup`, `blur`, `reduce` |
| Colour and data | `blend`, `math`, `channels`, `invert`, `levels`, `curves`, `ramp`, `normal`, `normal_blend` |
| From a mesh | `mesh_attribute`, `mesh_capsules`, `mesh_map`, `project` |

| You want | Use | Facts |
|---|---|---|
| A graph that moves | `ImageGraph:SetInput` on numbers and colours | After three frames its nodes share a few shaders. A changed option, size or number of stops needs new ones, so do not animate those. |
| Build | `Graph.newImage`, `Graph.fromImageGraph`, `Graph.fromImageDocument` | Input and output ports are capitalised: `Image`, `A`, `Background`. |
| Rays, rings, fans, petals | `polar` into the Vector input of a generator with `seamless` on | The pattern runs along the turn (red) and the distance (green), and closes where the turn ends. Warp the `polar` image to bend the rays. |
| Name a result | `SetOutput(name, node, {Space, Format})` | `srgb` or `linear`; `rgba8`, `r16f`, `rgba16f`. |
| Give it to the engine | `CommitTo(imageGraph)`, `ToImageDocument` | Other graphs read it as `imagegraph-instance://key#output`, key being `InstanceKey`. |
| Bake on the CPU | `ReadImage`, `ReadNode`, `BeginImage` then `Step` | Returns a buffer, width and height. Stepped runs spread the cost. |
| Drive from outside | `SetParameter`, `Bind(node, property, input)`, `SetPrecision` | Precision `byte` or `wide`. |

Decoding and encoding files is the `imagecodec` module (the `Png` global in scripts). Its
default decode limits are 1920 by 1080 and 8294400 encoded bytes.

## Node editor interfaces

| You want | Use | Facts |
|---|---|---|
| A canvas | `NodeCanvas` (a `Frame`) | `Zoom`, `CanvasPosition`, `SnapToGrid`, `GridStyle`, `Connect`, `Disconnect`, `InsertRequested`. |
| Boxes and sockets | `NodeCanvasNode`, `NodeCanvasPort`, `NodeCanvasLink` | `State`, `Progress`, `Badge`; port `Shape`, `MaxConnections`; link `Route` `Bezier`, `Straight`, `Orthogonal`. |
| Extras | `NodeCanvasGroup`, `NodeCanvasWaypoint`, `NodeCanvasWidget` | Widget `Kind`: `Slider`, `Number`, `Toggle`, `Dropdown`, `Text`, `Color`, `Step`, `Image`. |
| All of it at once | `NodeGraph.Manager.new(canvas, {Palette})` | Templates, palette, groups, `Compress`, `Serialize`, `ValueChanged`. It does not run nodes. |

## Scenes and datasets

`DataSceneService` reads copies of the world for a data factory.

| You want | Use | Facts |
|---|---|---|
| Stable ids | attributes `DataFactoryId`, `DataFactorySemanticId`, `DataFactoryPartId` | Without a unique `DataFactoryId` a thing is left out. |
| Scene records | `GetSceneSnapshot(limit)`, `GetCameraRenderingData(camera, limit)` | The camera needs a `DataFactoryId` too, else status `identity_required`. |
| Spatial questions | `Raycast`, `OverlapAABB`, `OverlapOBB`, `GetColliderBev`, `GetFilledOccupancy`, `GetSignedDistanceField` | |
| Image planes | `CreateOptions`, `CaptureBundle`, `PollCapture`, `GetCaptureBuffer`, `ReleaseCapture` | Ask `GetCaptureChannels` first. Such as `rgb_linear_hdr`, `linear_depth`, `object_ids`. |
| Drive from outside | `client --data-factory --mcp-port 8736` | Headless host for MCP. Steps in [data-factory.md](../../.claude/commands/data-factory.md). |

## Rules that catch mistakes

- A compute graph needs a GPU. On the `server` program `DefineGraph` raises `compute device unavailable`.
- `DefineGraph` answers a ticket. Wait for it to leave `pending`, release it, then submit.
- Buffers follow the request's `Inputs` order and hold exactly count times element size.
- A plan is at most 64 MiB a buffer and 256 MiB in all.
- `Generate` raises `scene.binding` for a part that collides or answers queries. Set `CanCollide` and `CanQuery` off.

## Examples

- [Compact.luau](examples/Compact.luau): CPU noise and a stock GPU graph.
- [ForestVillage.luau](examples/ForestVillage.luau): generate, publish, cancel.
- [Graphs.luau](examples/Graphs.luau): a script graph with caching and an image graph.
- [Canvas.luau](examples/Canvas.luau): a node editor through the manager.
- [SceneFacts.luau](examples/SceneFacts.luau) with [SceneFacts.client.luau](examples/SceneFacts.client.luau): identified entities and a camera view.

## Read next

- Demos: `BufferCompute` (own kernel), `ForestVillage`, `SurvivalIsles` and `IsleKitTests` (houses from modelled pieces by rules), `NodeGraph`, `ImageComposer`, `Reef` (graphs baked as pictures of coral, rock and sand), `DataFactoryDemo`, `DataFactoryAdvancedDemo`, `DataFactoryPackageDemo`.
- [HOOKS.md](../../docs/engine/HOOKS.md) for data-factory capture hooks and limits.
- Source: `mono.engine/computegraph`, `procedural`, `imagegraph`, `ang`, `angview`.
