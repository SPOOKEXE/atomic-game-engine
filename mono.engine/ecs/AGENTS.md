# ecs - module invariants

L3, shared. Storage, and the Roblox object model read from the same storage. It
links `core` and `parallel` and no vendor.

## One module, two readings

A class is a `ComponentSet`, an instance is an entity, a property is a column and
an offset, and `:IsA` is a subset test. So the object model (`Classes`,
`Instance`, `Attributes`, `Property`, `EnumTable`) is not a layer above the
storage. Do not split it into a module: it would need everything in `StoreState`,
and that would have to become public.

The headers are layered, and nothing checks it:

- **`Store.hpp` does not include `Classes.hpp`.** It forward-declares
  `PropertyDescriptor`, so a consumer that walks a column does not compile the
  class tree. Include `Classes.hpp` to read a property and `Property.hpp` to
  declare one.
- **A property setter writes with `WriteField` or `EditComponent`**, never with
  `GetMutable`, whose pointer makes replication compare every row of the component
  from then on. The value it holds marks nothing. `AuditProperties` fails otherwise.
- **What a property wakes is a table per module**: `PropertyWakes.cpp` (physics),
  `PropertyDamage.cpp` (render) and `Changes.cpp` (script). A new property that
  reaches further than its table says fails there.
- **A header that names a `core/types` value declares it. One that stores it
  includes it.** `Classes.hpp` only names them. `Attributes.hpp` stores them.
- `Store.hpp` is in hundreds of translation units. Weigh any include you add to
  it, and keep `<thread>` and `<memory>` out.

**Everything in `include/` is a migration cost**, because game code is written
against it through the script bindings. Something only this module needs goes in
`src/`. If a caller needs an operation, add it to `Store`; never hand out a way
around it.

## Where state goes

- **The ECS owns the storage.** A module keeps no private vector or dirty flag
  for data another module reads. Which transforms moved is a change channel here,
  not a `std::vector<bool>` in `render`.
- **Componentise what you iterate. One-of-a-kind state is a resource.** A value
  equal on every row, or a component on one entity, costs a column, a query and a
  loop for a single fact. Resources live on a disabled entity, so a type used both
  ways gains no row in `Each<T>`.
- **A system takes `Store &` and nothing else.** It captures no scene object:
  captured state escapes the affinity check, the profiler, snapshots and any
  second world. It takes no delta and reads no wall clock; it reads
  `store.Time()`, where `Delta` and `FrameDelta` are separate names. Only `AdvanceTick` and `SetFrame` write the
  clock.
- **Order is declared.** Phases run in declared order. Inside a phase, two systems
  have no promised order unless a `SystemOrder` edge names one. An edge across
  phases is refused. Do not rely on registration order.

## Affinity

A store belongs to the thread that bound it, and every mutation checks, in every
build. It aborts and does not throw, because the race has already happened by
then and only the stack is worth having.

## Serialisation

- **`Write` and `Read` are the file format. `Wire` is a lossy form for
  replication, and `Store::Save` and `Store::Load` must never use it.** A
  recording made through a lossy codec replays into an identical recording, so
  `just replay-check` would stay green and mean nothing. Do not install a codec
  over `Write`. `engine.replication.quantisation` covers it.
- A form may leave out a field that each machine works out. `Wire::Read` then leaves the
  field as it found it, because the receiver hands it the value it holds.
- **Register the wire form with the type**, so that a server and a client agree
  without a second table.
- **A component holding a process-local index needs a written pair.** The generated
  serialiser copies bytes, so a `core::Name` or a `ClassId` would save a number
  that depends on first-seen order. `InstanceName` and `InstanceClass` write text.
  `Hierarchy` may copy its handles because `Store::Load` restores the directory
  exactly.

## Handles

- **The index space is split.** Authoritative indices are below 2^31 and predicted
  ones (`CreatePredicted`) are above. Without the split, a replica's own entity
  would collide exactly with one of the authority's. A full range refuses and
  never wraps into the other.
- Code that walks the directory must cover `Capacity()`, `PredictedCapacity()` and
  `SparseSet::BlockMarks`, or it misses entities silently. `Store::EachEntity`
  covers them all. `SplitHandles` makes the blocks, for one world that several
  stores run.
- **`Apply` never destroys a predicted entity.** The sender not mentioning it is
  what makes it a prediction.
- **`SetAdoptOnly` stops a replica minting authoritative entities**, and still
  lets it mint predicted ones.
- **`Store::Promote` is a primitive with no policy.** When to promote belongs to
  `replication`. It fixes the directory, the row, the name maps and the hierarchy,
  but not an `Entity` stored inside another component: that handle reads as dead,
  and its owner rewrites it.
- **A released directory page keeps its epoch.** A recreated page starts its
  generations there. Remove the epoch and the oldest stale handles come alive.

## Columns are chunks

- **There is no base pointer for a whole column.** Walk `Column::ChunkData`, or use
  `Column::At` for one row. Anything that reads a column as one buffer overruns the
  heap, and the compiler will not say so. `Archetype::Ids` is one contiguous array.
- **`VisitTables` yields one slice per table, never one per chunk.**
  `VisitBatchParallel` weighs the slice's rows against the dispatch floor, so
  chunk-sized slices would make every parallel loop run serially with nothing
  failing. `engine.ecs.parallel` covers it.
- **A run never crosses a chunk boundary.** An unclipped run in `VisitChangedRuns`
  pairs one entity's id with another's bytes, and objects teleport on a client.
- **A chunk boundary depends on the row index only**, never the stride, so that
  `EachBatch` can hand out two columns over the same rows.
- `ChunkPool` is process-wide and capped. A pool that never trims holds the same
  memory under another name. [`docs/TODO.md`](docs/TODO.md) has the measurements.

Counting every entity has no useful answer, because the space also holds resources
and registrations. Use `CountMatching<Ts...>()`, which caches its query.

## Described components (`Schema`)

- **The layout is derived**: alignment descending, then name. A script's table
  iterates in hash order, so a declaration-order layout would differ between runs
  and a snapshot would not load. Do not add a "keep my order" option.
- **Serialise field by field, never raw**, because a `Name` field holds a
  process-local id.
- **Keep the hook bodies out of line** (`SCHEMA_OUT_OF_LINE`). Inlined, each of the
  thousands of slots gets a copy of every `PropertyType` switch. No test fails; the
  binary and the build grow enormously. `Schema.cpp` explains the slot cap.

## Tests

Components and classes are process-wide and never unregister. A suite that needs a
class tree uses `tests/ClassTree.hpp`: two C++ types that ask for one component
name abort. Suites are `engine.ecs.*`. After a component change run
`just components-check`.
