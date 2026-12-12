# image graph scripting plan

status: implemented on 2026-12-04. The gaps below were found with a probe script in the client; each one now has the binding listed after it, plus stepping, per-node images and `ClearCache`.

## what scripts can do now

- `ImageGraph:SetGraphDocument(json)` takes a whole graph as JSON. `GetGraphDocument`, `SetInput`, `GetInput`, `GetImage` and `ReadImage` work. The Materials demo's galaxy triangle and rune tablet use this path.
- `NodeGraph.Graph.fromImageGraph(instance)` opens the instance's document as a node graph. `AddNode`, `Link`, `SetParam`, `RemoveNode`, `GetNodes` and `Commit` work.

## gaps

| Gap | Probe result |
| --- | --- |
| No empty image graph | `fromImageGraph` raises "the image graph has no runtime document". A script must write seed JSON first. |
| Outputs are fixed | `Commit` keeps the seed document's outputs. A script cannot add, rename or remove an output, or set its space or format. |
| Named inputs are fixed | Parameters and bindings come from the seed document. A script cannot add a parameter or bind one to a property. |
| Precision is fixed | `Storage` (byte or wide) comes from the seed document. |
| No node catalogue | A script cannot list node kinds, their ports or their properties with ranges and choices. It must know the spellings. |
| No document without an instance | `WriteImageGraph` needs a graph opened from an instance. A script cannot get JSON from a graph it built. |
| No graph chaining at runtime | A source cannot read `imagegraph-instance://key#output` (refused as a path) or call `x.imagegraph#output` (refused: runtime sources are `.atex` or editable images). Graph calls work only in Studio preview and cooking. |
| Typings | `ImageGraph` in `engine.d.luau` has no `GraphDocument`. The new calls below need types in Luau and the JS prelude. |

## bindings to make

All new calls go on the `NodeGraph` prelude, in both Luau and JS, over new `NodeGraphService` functions. They reuse the engine and Studio rules that already exist (`imagegraph::Compile`, `BindImageComposerInput`, `SetImageComposerOutput`), so a script and the Composer refuse the same things.

1. **Empty graph and documents**
   - `NodeGraph.Graph.newImage()`: an empty graph over the image registry, with no outputs.
   - `NodeGraph.Graph.fromImageDocument(json)`: open JSON with no instance.
   - `graph:ToImageDocument(): string`: the JSON for the current graph. Raises with the node id on a refusal.
   - `graph:CommitTo(instance: ImageGraph)`: write to any instance. `Commit` keeps working for a graph opened from an instance.
2. **Outputs**
   - `graph:SetOutput(name, node, { Space = "srgb" | "linear", Format = "rgba8" | "r16f" | "rgba16f" }?)`: add or move an output.
   - `graph:RemoveOutput(name)`, `graph:GetOutputs()`.
3. **Named inputs**
   - `graph:SetParameter(name, default)`: number, boolean, Color3 or string.
   - `graph:RemoveParameter(name)`: also drops its bindings.
   - `graph:Bind(node, property, parameter)`, `graph:Unbind(node, property)`.
   - `graph:GetParameters()`, `graph:GetBindings()`.
   - A refused bind (unknown property, not bindable, wrong type) raises and leaves the graph as it was.
4. **Precision**: `graph:SetPrecision("byte" | "wide")`.
5. **Catalogue**: `NodeGraph.ImageKinds()` returns one row per kind: `Id`, `Label`, `Inputs` (`Name`, `Optional`) and `Properties` (`Key`, `Kind`, `Minimum`, `Maximum`, `Choices`, `Bindable`). It is built from `GraphTypes()` and `DescribeKind`, so it cannot drift from the evaluator.
6. **Graph chaining at runtime**: allow a source path `imagegraph-instance://key#output` that names another instance in the same world.
   - Admission accepts it like an editable image reference.
   - The render side already binds sources by texture name, so the source binds to the other graph's published output texture. It is evaluated after that graph.
   - A chain that reaches its own instance is refused, like the Studio graph-call cycle check. This is the largest item: it touches admission, render evaluation order and the client demand scan.
7. **Typings**: `GraphDocument` and the calls above in `engine.d.luau`, and the matching JS typings.

## order

1. Items 1 to 5. They are service and prelude work over code that exists, and each one is small.
2. Item 7 with them, since the typings check runs against the bindings.
3. Item 6 last, as its own change.

## tests

- Scripthost: build the Materials demo's rune tablet graph with `newImage`, `AddNode`, `Link`, `SetOutput`, `SetParameter` and `Bind`. Then check its `ToImageDocument` evaluates to the same bytes as the demo's JSON.
- Scripthost: each refusal (unknown output node, bad bind, wrong parameter type, unknown precision) raises and leaves the graph unchanged.
- Scripthost: `ImageKinds()` lists every kind the composer registry offers.
- Client GPU (item 6): a graph that reads another instance's output draws it. A two-instance cycle is refused with a warning, and the last good image stays.

## what landed beyond the plan

- **Stepping and progress.** `graph:BeginImage(output?)` and `graph:BeginImageNode(node)` start a CPU run (`imagegraph::Stepper`). `run:Step(count?)`, `run:Finish()` and `run:Progress()` return `{ Done, Total, Finished, Next, Nodes }`, where each node row has `Id`, `Kind`, `Done`, `Milliseconds`, `Width` and `Height`. A script can spread one evaluation over frames and draw a progress bar.
- **Images from any node.** `run:ReadNode(node)` returns a finished node's RGBA8 pixels with its width and height. `run:Result()` returns the target. `graph:ReadImage(output?)` and `graph:ReadNode(node)` do a whole run at once. In JS these return `{ Pixels, Width, Height }`.
- **ClearCache.** `graph:ClearCache()` drops the graph's runs and the images they hold. `ImageGraph:ClearCache()` makes the client and Studio drop that instance's GPU images and evaluate it again from scratch, through a local `CacheGeneration` counter that is never saved or sent.
- **Import and export.** `NodeGraph.Graph.fromImageDocument(json)` imports, `graph:ToImageDocument()` exports and `graph:CommitTo(instance)` writes into an ImageGraph. The JSON is the composer's project format. The Studio composer has Import and Export buttons that read from, and write to with undo, the one selected ImageGraph.
- **Chaining on the GPU.** The renderer no longer refuses every live graph output as a source. It walks the chain of graphs a source reads and refuses only a chain that leads back to the graph itself.
