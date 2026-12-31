#pragma once

// The storage behind one Store, the query cache over it, and the primitives
// that move rows around inside it.
//
// Private, because it is the layout. `Store`'s public header promises what a
// world can do; this is how, and it is expected to change - see `ecs/AGENTS.md`
// on everything public here being a migration cost.
//
// The primitives at the bottom are free functions rather than members of
// anything, because `Store` is not the only caller: the instance façade in
// `Instances.hpp` and the snapshot codec in `Snapshot.hpp` are built from the
// same handful of operations, and a second copy of "move this row" is the one
// kind of duplication this layout cannot survive.
//
// @tier L3 · shared

#include "Archetype.hpp"
#include "ArchetypeEdges.hpp"

#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/SparseSet.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::ecs {

	class Store;

	// How an entity handle packs an index and a generation.
	//
	// Kept here rather than on `Entity`, which says so itself: reading the
	// layout from outside the store is how code starts depending on it. The
	// generation is in the high bits and starts at one, so no live entity is
	// ever all-zero - which is the null handle.
	struct EntityId {
		// The index into the directory.
		uint32_t Index = 0;

		// The generation the handle was issued at.
		uint32_t Generation = 0;

		// Unpacks a handle.
		//
		// @param entity The handle to split.
		// @return Its index and generation.
		static EntityId Of(Entity entity) {
			return EntityId{
				static_cast<uint32_t>(entity.Id & 0xFFFF'FFFFull), static_cast<uint32_t>(entity.Id >> 32)
			};
		}

		// Packs an index and generation into a handle.
		//
		// @param index      The directory index.
		// @param generation The generation.
		// @return The handle.
		static Entity Pack(uint32_t index, uint32_t generation) {
			return Entity{(static_cast<uint64_t>(generation) << 32) | index};
		}
	};

	// One deferred structural change.
	//
	// `Each` runs with deferral on, so a system may create, destroy or
	// re-component entities inside a loop without moving the rows the loop is
	// walking. The change lands when the loop ends.
	struct Command {
		enum class Kind : uint8_t {
			Destroy,
			Set,
			Remove,
		};

		Kind What = Kind::Destroy;
		Entity Target;
		ComponentId Component;

		// A copy of the value for Set, owned by the command and destroyed with
		// it. Allocated at the component's alignment rather than the
		// allocator's default, because a component may be over-aligned and a
		// vector of bytes does not promise more than max_align_t.
		void *Payload = nullptr;
	};

	// A query's resolved plan: which tables match, and where each term sits in
	// them.
	//
	// Built once per term list and kept, so a system may iterate every tick
	// without rebuilding it. `D00003` is the deferred item this closes.
	// The most terms a query keys without touching the heap.
	//
	// A query is a handful of components; sixteen is far past anything real and
	// still only sixty-four bytes of stack. Past it the lookup falls back to a
	// heap buffer rather than refusing, because an absurd query should be slow
	// and not broken.
	inline constexpr size_t INLINE_QUERY_TERMS = 16;

	// Hashes a plan key without building a `std::string` to hash.
	//
	// **This is the whole reason the map is transparent.** `VisitTables` runs
	// once per query per system per tick, and keying it by an owning string
	// meant an allocation on every one of those calls just to find a cache
	// entry that was already there. The bytes are on the caller's stack; only
	// an insert needs to own them.
	struct PlanKeyHash {
		using is_transparent = void;

		size_t operator()(std::string_view key) const {
			return std::hash<std::string_view>{}(key);
		}
		size_t operator()(const std::string &key) const {
			return std::hash<std::string_view>{}(key);
		}
	};

	// A world's resources, keyed by component id.
	//
	// **A sorted vector rather than a hash map.** A world holds a handful of
	// resources and reads several of them on every tick and every barrier -
	// the clock, the outbox, the inbox, the budget - so this is one of the
	// hottest lookups in the engine. Hashing a four-byte key to find one of
	// five entries costs more than a binary search over five, and a node-based
	// map also charges a world one allocation per resource where this charges
	// one buffer for all of them. At hundreds of small worlds both halves of
	// that matter.
	//
	// Kept sorted by id so the search is a `lower_bound` and so iteration is in
	// a defined order - which a snapshot needs, though it sorts by name rather
	// than by id for a reason of its own.
	//
	// @since v0.2
	class ResourceTable {
	  public:
		// One resource: the component it is, and the single row holding it.
		struct Entry {
			uint32_t Index = 0;
			Column Storage;
		};

		// The column for `id`, or null when the resource is unset.
		//
		// @param id The resource type.
		// @return The column, or `nullptr`.
		Column *Find(uint32_t id) {
			const auto at = Lower(id);
			return (at != Entries_.end() && at->Index == id) ? &at->Storage : nullptr;
		}

		// The column for `id`, or null when the resource is unset.
		//
		// @param id The resource type.
		// @return The column, or `nullptr`.
		const Column *Find(uint32_t id) const {
			const auto at = Lower(id);
			return (at != Entries_.end() && at->Index == id) ? &at->Storage : nullptr;
		}

		// The column for `id`, creating an empty one when it is unset.
		//
		// @param id The resource type.
		// @return The column, never null.
		Column &Reach(ComponentId id) {
			const auto at = Lower(id.Index);
			if (at != Entries_.end() && at->Index == id.Index) {
				return at->Storage;
			}
			return Entries_.insert(at, Entry{id.Index, Column(id)})->Storage;
		}

		// Replaces the column for `id`, inserting it when unset.
		//
		// @param id     The resource type.
		// @param column The column to take.
		void Assign(ComponentId id, Column &&column) {
			const auto at = Lower(id.Index);
			if (at != Entries_.end() && at->Index == id.Index) {
				at->Storage = std::move(column);
				return;
			}
			Entries_.insert(at, Entry{id.Index, std::move(column)});
		}

		// Removes a resource.
		//
		// @param id The resource type.
		void Erase(uint32_t id) {
			const auto at = Lower(id);
			if (at != Entries_.end() && at->Index == id) {
				Entries_.erase(at);
			}
		}

		// Removes every resource, keeping the buffer.
		void Clear() {
			Entries_.clear();
		}

		// Every resource, in id order.
		//
		// @return The entries.
		const std::vector<Entry> &Entries() const {
			return Entries_;
		}

		// The number of resources set.
		//
		// @return The count.
		size_t Size() const {
			return Entries_.size();
		}

	  private:
		std::vector<Entry>::iterator Lower(uint32_t id) {
			return std::lower_bound(
				Entries_.begin(), Entries_.end(), id, [](const Entry &entry, uint32_t key) {
					return entry.Index < key;
				}
			);
		}
		std::vector<Entry>::const_iterator Lower(uint32_t id) const {
			return std::lower_bound(
				Entries_.begin(), Entries_.end(), id, [](const Entry &entry, uint32_t key) {
					return entry.Index < key;
				}
			);
		}

		std::vector<Entry> Entries_;
	};

	struct QueryPlan {
		// The terms, sorted, which is what the cache is keyed by.
		std::vector<ComponentId> Terms;

		// One entry per matching table.
		struct Match {
			// Held by address: `StoreState::Tables` only grows at its end, which
			// moves none of them, and clearing it clears the plans too. A plan
			// walks its empty tables on every visit, so finding one has to cost
			// nothing.
			Archetype *Table = nullptr;

			// Where each term's column sits in that table, in the *caller's*
			// term order rather than sorted order - so the iteration code can
			// index it directly by parameter position.
			std::vector<size_t> Positions;
		};

		std::vector<Match> Matches;

		// The archetype count this plan was built against. A table created
		// afterwards may also match, so the plan is topped up rather than
		// rebuilt when this falls behind.
		size_t SeenTables = 0;
	};

	// Everything one world owns.
	// One class's defaults as `Classes::ResolveDefaults` gave them, and the
	// registry revision they were resolved at.
	struct ResolvedClassDefaults {
		uint64_t Revision = 0;
		std::vector<std::pair<ComponentId, const void *>> Values;
	};

	// What `ReportWritten` remembers, in WrittenValues.cpp.
	struct WrittenValues;
	struct WrittenValuesDeleter {
		void operator()(WrittenValues *values) const;
	};

	// Which tables the rows of one list of changes are in, for `NoteCleared`.
	struct ClearedRows {
		ComponentId Written;
		std::vector<uint32_t> Tables;
	};

	struct StoreState {
		// Defaults per class index, so creating an instance does not take the
		// class registry's lock and walk the ancestry once per component.
		std::unordered_map<uint32_t, ResolvedClassDefaults> ClassDefaults;

		// Historical diagnostic names back views already returned by Store::Name.
		std::deque<std::string> DiagnosticNames;

		// The tables. A deque so that a reference to one survives another being
		// created: query plans keep their addresses, and the flush path holds
		// references across an append.
		std::deque<Archetype> Tables;

		// Interned set id to table index, which is what makes finding the table
		// for a set a hash of one number.
		std::unordered_map<uint32_t, uint32_t> TableBySet;

		// Where a row lands when one component is added or removed, so that a
		// repeated transition is a scan of a short list rather than an intern.
		ArchetypeEdges Edges;

		// Entity index to generation and location.
		SparseSet Directory;

		// Whether anything is listening for reparents, and what has happened
		// since it last looked.
		//
		// **Opt in, like `Observe`.** A world with no script watching the tree
		// pays one bool per `SetParent` and stores nothing; the alternative is a
		// list that grows for the whole life of every world nobody is draining.
		// The same argument `.Changed` makes for observing a component on the
		// first connection rather than on creation.
		//
		// `TreeChanges` fills only while `TreeReaders` is empty: the store's own
		// reader, and what a restored world recorded before its script runtime
		// connected, which the first reader then takes over.
		bool WatchTree = false;
		std::vector<TreeChange> TreeChanges;

		// One list per reader named to `Store::ObserveTree`, so one reader's
		// take leaves another's changes where they are.
		struct TreeReader {
			const void *Owner = nullptr;
			std::vector<TreeChange> Pending;
		};
		std::vector<TreeReader> TreeReaders;

		// Calls `body` with every list a reparent is recorded into.
		template <typename Function> void EachTreeList(Function &&body) {
			if (!WatchTree) return;
			if (TreeReaders.empty()) body(TreeChanges);
			for (TreeReader &reader : TreeReaders)
				body(reader.Pending);
		}

		// Called *before* a subtree leaves its ancestors. See
		// `Store::OnDescendantRemoving`.
		//
		// **The one signal in the engine that is not deferred, and the only one
		// that cannot be.** Its whole contract is that the handler is called
		// while the thing is still there - which a queue drained at the next
		// barrier cannot offer, because by then it has gone.
		//
		// One per owner, called in the order they were installed. A cleared
		// entry keeps its place with no body, because a listener may clear
		// itself while the list is being walked; the next owner reuses it.
		struct RemovalListener {
			const void *Owner = nullptr;
			std::shared_ptr<const std::function<void(Entity, Entity)>> Body;
		};
		std::vector<RemovalListener> BeforeRemoving;

		// Called before a public `DestroyInstance` takes a subtree. See
		// `Store::OnDestroyingInstance`.
		std::shared_ptr<const std::function<void(Entity)>> BeforeDestroying;

		// How many removal announcements are running, innermost last.
		//
		// A handler may destroy or reparent something, and that removal is
		// announced in turn. The depth is capped so a handler that keeps moving
		// what it was told about still stops.
		uint32_t Announcing = 0;

		// The parent the subtree being announced moves to. See
		// `Store::RemovalDestination`.
		Entity AnnouncingTo;

		// Set while an announced destroy unparents its own rows, which the
		// announcement already covered.
		bool SilentRemoval = false;

		// Counts parent link changes. An announcement re-checks ancestry only
		// when a handler changed the tree, so an undisturbed walk stays linear.
		uint64_t TreeRevision = 0;

		// Counts every change to which table, row, handle or parent an entity
		// has: relocation, vacating, promotion, reparenting, clears and loads.
		// Component value writes never move it. See `Store::LayoutRevision`.
		uint64_t LayoutRevision = 0;

		// Recent `Store::FindFirstRoot` answers. One stays valid while the
		// parent and instance-name epochs both repeat and neither column
		// escaped. A row that only moves to another table keeps it. A promotion
		// and a clear drop them all, since neither moves those epochs.
		struct RootLookup {
			core::Name Name;
			Entity Found;
			uint64_t Parents = 0;
			uint64_t Names = 0;
			bool Valid = false;
		};
		std::array<RootLookup, 4> RootLookups{};
		uint8_t NextRootLookup = 0;

		// What `Store::RootRevision` reads. `ByClass[c]` counts parentless
		// instances of `c` or a class derived from it made, destroyed or moved
		// to or from the root. Only `RootWriteScope` writes are attributed to a
		// class; any other `Hierarchy` or `InstanceClass` write (a snapshot
		// apply, a typed `Set`) leaves the columns' versions apart from
		// `Seen*`, and the next scope folds it into `Unattributed`, which every
		// class's revision includes.
		struct RootTracking {
			std::vector<uint64_t> ByClass;
			uint64_t Unattributed = 1;
			uint64_t SeenParents = 0;
			uint64_t SeenClasses = 0;
		};
		RootTracking Roots;

		// Active authored deletion, scoped to its synchronous removal callbacks.
		struct NestedDestroy {
			Entity Subject;
			bool (*Prepare)(void *, Entity, bool) = nullptr;
			void (*Finish)(void *, Entity, bool, bool) noexcept = nullptr;
			void *Context = nullptr;
			NestedDestroy *Previous = nullptr;
			bool Handling = false;
		};
		NestedDestroy *NestedDestroyScope = nullptr;

		// Named entities, both ways. Names are optional and most entities have
		// none, so this is a map rather than a column.
		std::unordered_map<uint32_t, std::string> NamesByIndex;
		std::unordered_map<std::string, Entity> EntitiesByName;

		// World-scoped values, one per type.
		//
		// A map of single-row columns rather than a row on a hidden entity.
		// That is what makes a resource structurally invisible to a query -
		// with a hidden entity it was invisible only because somebody
		// remembered to disable it.
		ResourceTable Resources;

		// Query plans, keyed by the sorted term list.
		std::unordered_map<std::string, QueryPlan, PlanKeyHash, std::equal_to<>> Plans;

		// Deferred structural changes, and whether we are collecting them.
		std::vector<Command> Commands;
		int DeferDepth = 0;

		// Whether this world may mint entities of its own, or only adopt ones
		// somebody else issued. See `Store::SetAdoptOnly` for why a replica is
		// the second kind.
		bool AdoptOnly = false;

		// So a refusal is reported once rather than once per attempt.
		bool WarnedAboutMinting = false;

		// Instances an author may not destroy or reparent. See
		// `Store::Protect`.
		//
		// **Keyed on the whole handle rather than the index**, so a protected
		// entity that is destroyed by the engine and whose slot is reused does
		// not leave the next occupant protected. A set rather than a column:
		// there are nine of these in a world and a column would put a byte on
		// every archetype that holds one.
		std::unordered_set<uint64_t> Protected;

		// Component types whose writes are recorded, and the coarse counter a
		// batch write still moves.
		//
		// **Only ever changed through `WatchComponent`**, which bumps the epoch
		// beside it. Observing a component changes which tables carry a
		// `DirtyBits` column and therefore where a transition should land, so a
		// cached archetype edge taken before it is not merely stale - it points
		// at a table that does not track changes, and a write through it would
		// go unreported. The epoch is what `ArchetypeEdges` checks.
		std::vector<ComponentId> Watched;

		// One monotonic epoch per registered component, with zero meaning that
		// component is not observed. A consumer interested in one component can
		// reject an unchanged frame without scanning every dirty-bit row in every
		// matching archetype.
		// Nonserialized evidence for consumers that can reuse unchanged source bytes.
		struct MutationEvidence {
			uint64_t Version = 0;
			bool Escaped = false;
		};
		std::vector<MutationEvidence> ComponentMutations;

		std::vector<uint64_t> ComponentChanges;

		// Write epochs at the last dirty-row clear, for consumers that may skip ticks.
		std::vector<uint64_t> ComponentClearedChanges;

		// One monotonic epoch per observed component, advanced when an entity
		// gains or loses that component, including when the entity is destroyed.
		std::vector<uint64_t> ComponentMembershipChanges;

		// The changed entity handles for each observed component, deduplicated by
		// the row's dirty bit. Row-wise consumers then scale with actual writes;
		// `DirtyBits` remains the source for consumers that need contiguous runs.
		std::vector<std::vector<Entity>> ChangedEntities;
		// Room `NoteCleared` keeps from one clear to the next.
		std::vector<ClearedRows> Cleared;
		// Entity ids still listed in `ChangedEntities` after a move dropped their
		// set bit, so removing and re-adding a component does not list them twice.
		// Empty unless that happened since the last clear.
		std::vector<std::unordered_set<uint64_t>> ListedWithoutBit;
		// Writes `KeepChanged` holds until the next signal flush.
		std::vector<std::pair<Entity, ComponentId>> KeptChanges;
		// Per component, the entity ids `KeptChanges` already holds.
		std::vector<std::unordered_set<uint64_t>> KeptEntities;
		uint64_t WatchEpoch = 0;
		uint64_t Changes = 0;

		// One registered change signal.
		struct Listener {
			// The component whose writes it wants.
			ComponentId Subject;

			// What `Connection` names, so a disconnect is a search for a number
			// rather than for a callable - two `std::function`s are not
			// comparable and never will be.
			uint64_t Id = 0;

			// Called with the store, the entity, and a pointer to the current
			// value. Re-fetched per entity rather than captured, because a
			// listener before it may have moved the row.
			std::function<void(Store &, Entity, const void *)> Body;
		};

		std::vector<Listener> Listeners;
		uint64_t NextConnection = 1;

		// Whether a flush is running. A listener that writes must not re-enter
		// the flush: the write it just made belongs to the *next* boundary, and
		// firing it now is the mid-batch behaviour signals exist to avoid.
		bool Flushing = false;

		// Reused across flushes so a world with signals stops allocating.
		//
		// Collected before anything fires, because a listener may add or remove
		// a component and move the rows out from under an iteration.
		std::vector<Entity> Firing;

		// The values the delta profiler compares writes with. Null while it is off.
		std::unique_ptr<WrittenValues, WrittenValuesDeleter> Written;
	};

	// None of what follows checks thread affinity. That belongs at the call the
	// caller actually made - `Store::DestroyInstance` is one abort site, not one
	// per row it touches - and a check inside a primitive would be able to fire
	// from the middle of a half-applied structural change.

	// The table for a set, creating it when this world has not needed one.
	//
	// @param state  The world to look in.
	// @param wanted The set the caller is after, before change tracking has had
	//               its say.
	// @return The table index, valid until the world is cleared.
	uint32_t TableFor(StoreState &state, const ComponentSet &wanted);

	// Starts recording writes to one component, and invalidates the edge cache.
	//
	// The only way `Watched` is added to. A second one would eventually be a
	// second one that forgot the epoch, and the symptom of that is a change
	// nothing reports rather than a crash - see the note on `Watched` itself.
	//
	// @param state The world to observe in.
	// @param id    The component whose writes to record.
	// @return `false` when it was already observed, so a caller can skip the
	//         table migration that follows a genuinely new one.
	bool WatchComponent(StoreState &state, ComponentId id);

	// Moves an entity's row into another table and fixes up whoever the removal
	// displaced.
	//
	// @param state   The world holding both tables.
	// @param index   The directory index of the entity to move.
	// @param from    Where its row is now, or a default location when it has no
	//                row yet.
	// @param toTable The table to move it into.
	void Relocate(StoreState &state, uint32_t index, EntityLocation from, uint32_t toTable);

	// Appends a first write of an observed component to its changed list, unless
	// a move since the last clear left the entity listed without its bit.
	//
	// @param state  The world.
	// @param id     The observed component.
	// @param entity The written entity.
	void ListChanged(StoreState &state, ComponentId id, Entity entity);

	// Drops an entity's row, leaving the directory alone.
	//
	// @param state The world holding the row.
	// @param from  The row to drop. A location with no archetype does nothing.
	void Vacate(StoreState &state, EntityLocation from);

	// Tells the membership journal and the lists of changed rows that a row
	// answers to another handle.
	void NoteRenamed(StoreState &state, Entity from, Entity to);

	// Hands the journal's readers the writes that are about to be cleared.
	void NoteCleared(StoreState &state);

	// Tells the delta profiler what was written since the last clear, by component: every
	// write, and how many of the entities they went to came out different. A component here
	// in each frame of a still world keeps everything that reads it busy.
	void ReportWritten(StoreState &state);

	// Takes a directory slot from one half of the index space.
	//
	// @param state The world to allocate in.
	// @param range Which half to mint from. Predicted is a replica minting
	//              something the authority has not confirmed yet.
	// @return A live handle carrying no components and occupying no row, or
	//         NULL_ENTITY when that range has issued every index it owns.
	Entity CreateEntity(StoreState &state, EntityRange range = EntityRange::Authoritative);

	// Calls `body(Entity)` for each live entity in order of index. The body may not
	// change the directory.
	//
	// The directory rather than the tables, because an entity carrying no
	// components at all is in no table and is still an entity.
	template <class Body> void EachLive(const SparseSet &directory, Body &&body) {
		// Every region. Walking to `Capacity()` alone would miss the rest silently,
		// since a directory with none behaves identically.
		const auto walk = [&](uint32_t base, size_t issued) {
			for (uint32_t local = 0; local < issued; local++) {
				const uint32_t index = base + local;
				if (directory.Live(index)) body(EntityId::Pack(index, directory.Generation(index)));
			}
		};
		walk(0, directory.Capacity());
		for (const SparseSet::BlockMark &mark : directory.BlockMarks())
			walk(mark.Block * SparseSet::BLOCK_INDICES, mark.Issued);
		walk(SparseSet::PREDICTED_BASE, directory.PredictedCapacity());
	}

	// Brackets a tree write whose root changes are attributed by
	// `MarkRootChanged`. Opening folds any unattributed write since the last
	// scope into `RootTracking::Unattributed`; closing records the columns'
	// versions as seen. No caller code may run inside one.
	class RootWriteScope {
	  public:
		explicit RootWriteScope(StoreState &state);
		~RootWriteScope();
		RootWriteScope(const RootWriteScope &) = delete;
		RootWriteScope &operator=(const RootWriteScope &) = delete;

	  private:
		StoreState &State;
	};

	// Advances the root revision of `id` and every class it derives from.
	// Called inside a `RootWriteScope` when an instance of `id` joins or
	// leaves the parentless set.
	void MarkRootChanged(StoreState &state, ClassId id);

	// Frees an entity's row, its name and its directory slot.
	//
	// Deferred when the world is collecting commands.
	//
	// @param state  The world to remove it from.
	// @param entity The generation to destroy. A stale handle does nothing.
	void DestroyEntity(StoreState &state, Entity entity);

	// Takes an entity's row, attributes and name away and keeps its handle, so
	// nothing else is ever created under it. The other half of `DestroyEntity`.
	void ShelveEntity(StoreState &state, Entity entity);

	// Reports whether a handle names a live entity at the generation it was
	// issued with.
	//
	// @param state  The world to ask.
	// @param entity The handle to inspect.
	// @return `false` for NULL_ENTITY, destroyed entities and stale generations.
	bool IsEntityAlive(const StoreState &state, Entity entity);

	// Adds or replaces one component value, moving the row when the component
	// is new to it.
	//
	// Deferred when the world is collecting commands, in which case the value
	// is copied and the copy owned by the command.
	//
	// @param state  The world to write into.
	// @param entity The entity that owns the component.
	// @param id     The component to write.
	// @param value  The value to copy in.
	void SetComponent(StoreState &state, Entity entity, ComponentId id, const void *value);

	// Gives live entities with no row here the row they have in `source`, cut to
	// the components of `kept`. See `Store::CopyRowsFrom`.
	//
	// @param state    The world to write into.
	// @param source   The world to read, which is another one.
	// @param entities The entities to fill.
	// @param kept     The components to take.
	// @param convert  Writes a value in place of the source's, or empty.
	void CopyRowsFrom(
		StoreState &state,
		const StoreState &source,
		std::span<const Entity> entities,
		std::span<const ComponentId> kept,
		const std::function<bool(ComponentId, Entity, const void *, void *)> &convert
	);

	// Reports whether an entity carries a component.
	//
	// @param state  The world to ask.
	// @param entity The entity to inspect.
	// @param id     The component to look for.
	// @return `true` when the component is present.
	bool HasComponent(const StoreState &state, Entity entity, ComponentId id);

	// Reads one component value.
	//
	// @param state  The world to read from.
	// @param entity The entity that owns the component.
	// @param id     The component to read.
	// @return A pointer into the row, or `nullptr` when the component is
	//         absent. A component with no data reports its column instead, so
	//         that present and absent stay distinguishable.
	const void *GetComponent(const StoreState &state, Entity entity, ComponentId id);

	// Reads one component value for writing, and records the write.
	//
	// @param state  The world to read from.
	// @param entity The entity that owns the component.
	// @param id     The component to read.
	// @return A pointer into the row, or `nullptr` when the component is absent.
	void *GetComponentMutable(StoreState &state, Entity entity, ComponentId id);

	// Removes one component, moving the row to the reduced set.
	//
	// Deferred when the world is collecting commands.
	//
	// @param state  The world to write into.
	// @param entity The entity to take it from.
	// @param id     The component to remove.
	void RemoveComponent(StoreState &state, Entity entity, ComponentId id);

	// Adds a tag to, or removes it from, every listed entity: the result of
	// `SetComponent` or `RemoveComponent` on each in turn.
	//
	// A table whose every row is listed, moving to a table with no rows yet,
	// moves whole: its columns are handed over instead of copied a row at a
	// time, so tagging an archetype of a hundred thousand rows allocates no
	// second copy of them. Its rows keep their order. Everything else, and
	// everything while commands are deferred, takes the one-row path.
	//
	// @param state    The world to write into.
	// @param entities The entities to change.
	// @param id       The tag, a component with no data.
	// @param value    Any non-null pointer to add the tag, null to remove it.
	void RetagEach(StoreState &state, std::span<const Entity> entities, ComponentId id, const void *value);

	// Adds or replaces one world-scoped value.
	//
	// @param state The world to write into.
	// @param id    The resource type.
	// @param value The value to copy in.
	void SetResourceValue(StoreState &state, ComponentId id, const void *value);

	// Reads one world-scoped value.
	//
	// @param state The world to read from.
	// @param id    The resource type.
	// @return A pointer to the value, or `nullptr` when unset.
	const void *GetResourceValue(const StoreState &state, ComponentId id);

	// Empties a world without allocating its replacement clock.
	// Used by snapshot recovery after the replacement clock is prepared.
	void ClearWorldWithoutClock(StoreState &state);

	// Empties a world and gives it a fresh clock.
	//
	// Signals survive. A listener is a registration made by whoever owns the
	// world rather than part of its contents, and dropping them here would
	// disconnect every consumer at the moment a snapshot was loaded.
	//
	// @param state The world to empty.
	void ClearWorld(StoreState &state);
}
