#include "StoreState.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/ChangeChannel.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Time.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <new>
#include <span>

namespace engine::ecs {

	namespace {
		// Whether a component's writes are recorded in this world.
		bool Watching(const StoreState &state, ComponentId id) {
			return std::find(state.Watched.begin(), state.Watched.end(), id) != state.Watched.end();
		}

		// The world's membership journal, or null in a world nobody reads it in.
		MembershipJournal *JournalOf(StoreState &state) {
			const ComponentId id = Components::Assigned<MembershipJournal>();
			Column *column = id.IsValid() ? state.Resources.Find(id.Index) : nullptr;
			return column == nullptr || column->Empty() ? nullptr
														: static_cast<MembershipJournal *>(column->At(0));
		}

		// Row removal cannot be represented by ChangedRows, so cache consumers
		// also get an epoch for observed components entering or leaving a table.
		// `rows` is how many rows entered or left at once.
		void MarkMembershipChanged(
			StoreState &state, MembershipJournal *journal, ComponentId id, uint64_t rows = 1
		) {
			if (journal != nullptr) journal->Count(id, rows);
			if (state.ComponentMutations.size() <= id.Index) {
				state.ComponentMutations.resize(static_cast<size_t>(id.Index) + 1);
			}
			state.ComponentMutations[id.Index].Version += rows;
			if (id.Index < state.ComponentMembershipChanges.size() &&
				state.ComponentMembershipChanges[id.Index] != 0) {
				state.ComponentMembershipChanges[id.Index] += rows;
			}
		}

		// Membership epochs for every component one set has and the other lacks,
		// as `rows` rows move from `fromSet` to `toSet`.
		void MarkMembershipMoved(
			StoreState &state,
			MembershipJournal *journal,
			const ComponentSet &fromSet,
			const ComponentSet &toSet,
			uint64_t rows
		) {
			for (const ComponentId id : fromSet.Ids()) {
				if (!toSet.Contains(id)) MarkMembershipChanged(state, journal, id, rows);
			}
			for (const ComponentId id : toSet.Ids()) {
				if (!fromSet.Contains(id)) MarkMembershipChanged(state, journal, id, rows);
			}
		}

		// Calls `body` for every observed component of a row that was written since
		// the last clear.
		template <class Body>
		void EachListed(const StoreState &state, const Archetype &table, size_t row, const Body &body) {
			const Column *bits = table.Find(Components::Of<DirtyBits>());
			if (bits == nullptr) return;
			const uint64_t mask = static_cast<const DirtyBits *>(bits->At(row))->Mask;
			const std::span<const ComponentId> ids = table.Set().Ids();
			for (size_t position = 0; mask != 0 && position < ids.size() && position < DirtyBits::CAPACITY;
				 position++) {
				const ComponentId id = ids[position];
				if ((mask & (uint64_t{1} << position)) == 0) continue;
				if (id.Index < state.ComponentChanges.size() && state.ComponentChanges[id.Index] != 0)
					body(id);
			}
		}

		// A dropped component with its bit set stays in its changed list, so a
		// re-add before the next clear must not list the entity again.
		void KeepDroppedListed(
			StoreState &state, const Archetype &source, size_t row, const ComponentSet &toSet, Entity entity
		) {
			EachListed(state, source, row, [&](ComponentId id) {
				if (toSet.Contains(id)) return;
				if (state.ListedWithoutBit.size() <= id.Index) state.ListedWithoutBit.resize(id.Index + 1);
				state.ListedWithoutBit[id.Index].insert(entity.Id);
			});
		}

		// Reports, once per component set, a tracked table too wide for its bits.
		// Components past `DirtyBits::CAPACITY` keep their versions and lists but
		// `Changed` and the run visitors cannot see them.
		void ReportUntrackable(const ComponentSet &set) {
			static std::unordered_set<uint64_t> reported;
			if (set.Size() <= DirtyBits::CAPACITY || !reported.insert(set.Id()).second) return;
			ENGINE_ERROR(
				"ecs: a table of {} components carries change bits for only the first {}",
				set.Size(),
				DirtyBits::CAPACITY
			);
		}

		// The set a table actually holds, which gains a DirtyBits column when
		// any member of it is observed.
		//
		// Done here rather than at every call site so that there is one answer
		// to "does this table track changes" and no way to create a table that
		// should have tracked and does not.
		const ComponentSet &Tracked(const StoreState &state, const ComponentSet &set) {
			if (state.Watched.empty() || set.IsEmpty()) {
				return set;
			}

			for (const ComponentId id : set.Ids()) {
				if (Watching(state, id)) {
					const ComponentSet &tracked = set.With(Components::Of<DirtyBits>());
					ReportUntrackable(tracked);
					return tracked;
				}
			}
			return set;
		}

		// Records that one component of one row was written.
		//
		// The bit index is the component's position in the table's sorted set,
		// which is the same position its column sits at - so this is an index
		// the caller already has rather than a second lookup.
		void MarkWritten(StoreState &state, uint32_t table, uint32_t row, ComponentId id) {
			if (state.ComponentMutations.size() <= id.Index) {
				state.ComponentMutations.resize(static_cast<size_t>(id.Index) + 1);
			}
			state.ComponentMutations[id.Index].Version++;
			if (state.Watched.empty()) {
				return;
			}

			Archetype &archetype = state.Tables[table];
			Column *bits = archetype.Find(Components::Of<DirtyBits>());
			if (bits == nullptr) {
				return;
			}

			const std::span<const ComponentId> ids = archetype.Set().Ids();
			const auto at = std::lower_bound(ids.begin(), ids.end(), id);
			if (at == ids.end() || *at != id) {
				return;
			}

			// Bits are kept for observed components only. A bit set while nobody
			// observed the component would read as "already written" once
			// somebody did, so its next real write would not be listed and
			// `EachChanged` would never report it.
			if (id.Index < state.ComponentChanges.size() && state.ComponentChanges[id.Index] != 0) {
				const size_t position = static_cast<size_t>(at - ids.begin());
				auto *dirty = static_cast<DirtyBits *>(bits->At(row));
				const bool firstWrite = !dirty->Test(position);
				dirty->Mark(position);
				state.ComponentChanges[id.Index]++;
				if (firstWrite) {
					ListChanged(state, id, archetype.Entities()[row]);
				}
			}
			state.Changes++;
		}
	}

	bool WatchComponent(StoreState &state, ComponentId id) {
		if (!id.IsValid() || Watching(state, id)) {
			return false;
		}

		state.Watched.push_back(id);
		if (state.ComponentChanges.size() <= id.Index) {
			state.ComponentChanges.resize(static_cast<size_t>(id.Index) + 1, 0);
			state.ChangedEntities.resize(static_cast<size_t>(id.Index) + 1);
		}
		if (state.ComponentMembershipChanges.size() <= id.Index) {
			state.ComponentMembershipChanges.resize(static_cast<size_t>(id.Index) + 1, 0);
		}
		state.ComponentChanges[id.Index] = 1;
		if (state.ComponentClearedChanges.size() <= id.Index) {
			state.ComponentClearedChanges.resize(static_cast<size_t>(id.Index) + 1, 0);
		}
		state.ComponentClearedChanges[id.Index] = 0;
		state.ComponentMembershipChanges[id.Index] = 1;

		// The edges are now wrong rather than merely cold: a table holding this
		// component needs a `DirtyBits` column from here on, so a transition
		// into it has a different destination than the one already recorded.
		state.WatchEpoch++;
		state.Edges.Forget();
		return true;
	}

	uint32_t TableFor(StoreState &state, const ComponentSet &wanted) {
		const ComponentSet &set = Tracked(state, wanted);
		const auto found = state.TableBySet.find(set.Id());
		if (found != state.TableBySet.end()) {
			return found->second;
		}

		const auto index = static_cast<uint32_t>(state.Tables.size());
		state.Tables.emplace_back(set);
		state.TableBySet.emplace(set.Id(), index);
		return index;
	}

	void ListChanged(StoreState &state, ComponentId id, Entity entity) {
		if (id.Index < state.ListedWithoutBit.size()) {
			auto &listed = state.ListedWithoutBit[id.Index];
			if (!listed.empty() && listed.erase(entity.Id) != 0) return;
		}
		state.ChangedEntities[id.Index].push_back(entity);
	}

	void Relocate(StoreState &state, uint32_t index, EntityLocation from, uint32_t toTable) {
		if (from.Archetype == toTable) {
			// Tracking columns are derived from the requested component set. A
			// removal can therefore resolve back to this table when it only drops
			// DirtyBits, which has to preserve the row rather than move it into
			// itself and then remove its source.
			return;
		}
		state.LayoutRevision++;

		Archetype &destination = state.Tables[toTable];
		const Entity entity = EntityId::Pack(index, state.Directory.Generation(index));
		const ComponentSet &fromSet = from.Archetype == EntityLocation::NO_ARCHETYPE
										  ? ComponentSet::Empty()
										  : state.Tables[from.Archetype].Set();
		const ComponentSet &toSet = destination.Set();
		// DirtyBits can change with tracking setup, but observed user membership
		// only changes when one of these watched IDs differs between the sets.
		MembershipJournal *journal = JournalOf(state);
		MarkMembershipMoved(state, journal, fromSet, toSet, 1);
		if (journal != nullptr) journal->Note(fromSet, toSet, entity);

		uint32_t row = 0;
		if (from.Archetype == EntityLocation::NO_ARCHETYPE) {
			row = static_cast<uint32_t>(destination.Append(entity));
		} else {
			Archetype &source = state.Tables[from.Archetype];
			KeepDroppedListed(state, source, from.Row, toSet, entity);
			row = static_cast<uint32_t>(destination.AdoptRow(source, from.Row, entity));

			const Entity moved = source.RemoveSwapBack(from.Row);
			if (moved != NULL_ENTITY) {
				// The swap-back put somebody else where this row was, and their
				// directory entry still says otherwise.
				state.Directory.Relocate(EntityId::Of(moved).Index, EntityLocation{from.Archetype, from.Row});
			}
		}

		state.Directory.Relocate(index, EntityLocation{toTable, row});
	}

	void Vacate(StoreState &state, EntityLocation from) {
		if (from.Archetype == EntityLocation::NO_ARCHETYPE) {
			return;
		}
		state.LayoutRevision++;

		Archetype &table = state.Tables[from.Archetype];
		MembershipJournal *journal = JournalOf(state);
		for (const ComponentId id : table.Set().Ids()) {
			MarkMembershipChanged(state, journal, id);
		}
		if (journal != nullptr) journal->Note(table.Set(), ComponentSet::Empty(), table.EntityAt(from.Row));
		const Entity moved = table.RemoveSwapBack(from.Row);
		if (moved != NULL_ENTITY) {
			state.Directory.Relocate(EntityId::Of(moved).Index, EntityLocation{from.Archetype, from.Row});
		}
	}

	Entity CreateEntity(StoreState &state, EntityRange range) {
		const uint32_t index = state.Directory.Allocate(range);
		if (index == SparseSet::NO_INDEX) {
			// The range is full. Handed back as the null handle so that every
			// caller's existing "did this work" check covers it, rather than as
			// an index from the other range that would silently collide.
			return NULL_ENTITY;
		}
		return EntityId::Pack(index, state.Directory.Generation(index));
	}

	namespace {
		// Drops one entity's attributes, reaching the resource through the state
		// rather than through `Store`.
		//
		// **`ecs::Attributes.hpp`'s functions take a `Store` and this is below
		// one**, so the table is reached the way every other resource is at this
		// layer: by component id out of `ResourceTable`. The alternative was to
		// hook two `Store` methods instead of one point, and the version that did
		// that missed `DestroyInstance` - which is the bug this exists to have
		// fixed rather than a hypothetical.
		void DropAttributes(StoreState &state, Entity entity) {
			Column *column = state.Resources.Find(Components::Of<AttributeTable>().Index);
			if (column == nullptr || column->Size() == 0) {
				// **The ordinary case, and it has to cost nothing.** A world with
				// no attributes has no table, and this runs on every destroyed row
				// of every world - so the miss is one sorted-vector lookup over a
				// handful of entries and nothing else.
				return;
			}

			if (auto *table = static_cast<AttributeTable *>(column->At(0))) {
				table->EraseRow(static_cast<uint32_t>(entity.Id));
			}
		}
	}

	namespace {
		uint64_t MutationVersionOf(const StoreState &state, ComponentId id) {
			return id.IsValid() && id.Index < state.ComponentMutations.size()
					   ? state.ComponentMutations[id.Index].Version
					   : 0;
		}
	}

	RootWriteScope::RootWriteScope(StoreState &state) : State(state) {
		StoreState::RootTracking &roots = state.Roots;
		if (MutationVersionOf(state, Components::Assigned<Hierarchy>()) != roots.SeenParents ||
			MutationVersionOf(state, Components::Assigned<InstanceClass>()) != roots.SeenClasses)
			roots.Unattributed++;
	}

	RootWriteScope::~RootWriteScope() {
		State.Roots.SeenParents = MutationVersionOf(State, Components::Assigned<Hierarchy>());
		State.Roots.SeenClasses = MutationVersionOf(State, Components::Assigned<InstanceClass>());
	}

	void NoteRenamed(StoreState &state, Entity from, Entity to) {
		if (MembershipJournal *journal = JournalOf(state); journal != nullptr) {
			journal->Note(from);
			journal->Note(to);
		}
		// Its set bits keep another write from being listed, and the lists name a
		// handle that is dead now.
		const EntityLocation at = *state.Directory.Locate(EntityId::Of(to).Index);
		EachListed(state, state.Tables[at.Archetype], at.Row, [&](ComponentId id) {
			state.ChangedEntities[id.Index].push_back(to);
		});
	}

	namespace {
		// Fewer rows than this are looked up sooner than the workers are woken.
		constexpr size_t LOCATE_GRAIN = 4096;

		// The table each entity's row is in, or `NO_ARCHETYPE` for one that is dead or has none.
		void LocateEach(
			const StoreState &state, std::span<const Entity> entities, std::vector<uint32_t> &tables
		) {
			tables.resize(entities.size());
			parallel::Jobs::For(
				entities.size(),
				LOCATE_GRAIN,
				[&state, entities, into = tables.data()](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++) {
						const EntityId key = EntityId::Of(entities[at]);
						const EntityLocation *const row = state.Directory.Locate(key.Index, key.Generation);
						into[at] = row != nullptr ? row->Archetype : EntityLocation::NO_ARCHETYPE;
					}
				},
				LOCATE_GRAIN * 2
			);
		}
	}

	void NoteCleared(StoreState &state) {
		MembershipJournal *journal = JournalOf(state);
		if (journal == nullptr) return;
		// Most readers watch the same few components, and finding where a row is costs more than
		// all else here, so that is done once for each component.
		std::vector<ClearedRows> &located = state.Cleared;
		size_t used = 0;
		const auto tablesOf = [&](ComponentId written) -> const std::vector<uint32_t> & {
			for (size_t at = 0; at < used; at++)
				if (located[at].Written == written) return located[at].Tables;
			if (used == located.size()) located.emplace_back();
			ClearedRows &rows = located[used++];
			rows.Written = written;
			LocateEach(state, state.ChangedEntities[written.Index], rows.Tables);
			return rows.Tables;
		};
		for (MembershipJournal::Reader &reader : journal->Readers) {
			for (const ComponentId written : reader.Written) {
				if (reader.Lost) break;
				if (written.Index >= state.ChangedEntities.size()) continue;
				const std::vector<Entity> &entities = state.ChangedEntities[written.Index];
				if (entities.empty()) continue;
				const uint32_t *const tables = tablesOf(written).data();
				// Neighbours in the list are mostly in one table.
				uint32_t asked = EntityLocation::NO_ARCHETYPE;
				bool wanted = false;
				for (size_t at = 0; at < entities.size(); at++) {
					if (tables[at] != asked) {
						asked = tables[at];
						wanted =
							asked != EntityLocation::NO_ARCHETYPE &&
							!(reader.Without.IsValid() && state.Tables[asked].Set().Contains(reader.Without));
					}
					if (wanted) reader.Add(entities[at]);
				}
			}
		}
	}

	void MarkRootChanged(StoreState &state, ClassId id) {
		std::vector<uint64_t> &byClass = state.Roots.ByClass;
		for (const ClassId ancestor : Classes::Describe(id).Ancestry) {
			if (byClass.size() <= ancestor.Index) byClass.resize(static_cast<size_t>(ancestor.Index) + 1);
			byClass[ancestor.Index]++;
		}
	}

	void ShelveEntity(StoreState &state, Entity entity) {
		const EntityId id = EntityId::Of(entity);
		// **Attributes go with the row, because entity ids are reused.** The
		// table is keyed by id and a freed slot is handed straight to the next
		// `Create`, so an entry left behind surfaces as somebody else's attribute
		// on a freshly made part - at a distance of however many entities were
		// created in between, which is the worst kind of bug to find.
		//
		// **Here rather than in `Store::Destroy`, because that is not the only
		// door.** `DestroyInstance` walks a subtree and calls `DestroyEntity`
		// directly, so a script's `:Destroy()` never passed through the first
		// version of this and the attribute outlived the instance. This is the
		// one point every row leaves by; `ecs/tests` and the script suite both
		// pin it.
		DropAttributes(state, entity);

		// An instance's row leaving moves the tree columns inside a scope, so
		// only a parentless one counts as a root change.
		const auto *node =
			static_cast<const Hierarchy *>(GetComponent(state, entity, Components::Assigned<Hierarchy>()));
		if (node != nullptr) {
			const RootWriteScope scope(state);
			if (node->Parent == NULL_ENTITY) {
				const auto *declared = static_cast<const InstanceClass *>(
					GetComponent(state, entity, Components::Assigned<InstanceClass>())
				);
				if (declared != nullptr) MarkRootChanged(state, declared->Class);
			}
			Vacate(state, *state.Directory.Locate(id.Index));
		} else {
			Vacate(state, *state.Directory.Locate(id.Index));
		}

		const auto named = state.NamesByIndex.find(id.Index);
		if (named != state.NamesByIndex.end()) {
			state.EntitiesByName.erase(named->second);
			state.NamesByIndex.erase(named);
		}

		state.Directory.Relocate(id.Index, EntityLocation{});
	}

	void DestroyEntity(StoreState &state, Entity entity) {
		const EntityId id = EntityId::Of(entity);
		if (!state.Directory.Alive(id.Index, id.Generation)) {
			return;
		}

		if (state.DeferDepth > 0) {
			state.Commands.push_back(Command{Command::Kind::Destroy, entity, ComponentId{}, nullptr});
			return;
		}

		ShelveEntity(state, entity);
		state.Directory.Free(id.Index);
	}

	bool IsEntityAlive(const StoreState &state, Entity entity) {
		if (entity.Id == 0) {
			return false;
		}
		const EntityId id = EntityId::Of(entity);
		return state.Directory.Alive(id.Index, id.Generation);
	}

	void SetComponent(StoreState &state, Entity entity, ComponentId id, const void *value) {
		const EntityId key = EntityId::Of(entity);
		if (!state.Directory.Alive(key.Index, key.Generation) || !id.IsValid()) {
			return;
		}

		if (state.DeferDepth > 0) {
			const TypeDescriptor descriptor = Components::Describe(id);

			// The value can outlive the caller's temporary. Keep it owned until
			// the command is published, including if construction or queue growth fails.
			struct PendingPayload {
				const TypeDescriptor &Descriptor;
				void *Data = nullptr;
				bool Constructed = false;
				~PendingPayload() noexcept {
					if (Data == nullptr) return;
					if (Constructed) Descriptor.Destruct(Data, 1);
					::operator delete(Data, std::align_val_t(Descriptor.Alignment));
				}
			} pending{descriptor};
			if (descriptor.Size > 0) {
				pending.Data = ::operator new(descriptor.Size, std::align_val_t(descriptor.Alignment));
				descriptor.CopyConstruct(pending.Data, value, 1);
				pending.Constructed = true;
			}

			state.Commands.push_back(Command{Command::Kind::Set, entity, id, pending.Data});
			pending.Data = nullptr;
			return;
		}

		const EntityLocation location = *state.Directory.Locate(key.Index);

		if (location.Archetype != EntityLocation::NO_ARCHETYPE) {
			if (Column *column = state.Tables[location.Archetype].Find(id); column != nullptr) {
				// Already present, so this is an overwrite and nothing moves.
				column->Assign(location.Row, value);
				MarkWritten(state, location.Archetype, location.Row, id);
				return;
			}
		}

		// An entity with no row yet has no table to hang an edge off, so the
		// cache covers table-to-table transitions only. That is the case worth
		// covering: the first component an entity gains happens once, and the
		// ones after it happen every time anything toggles.
		uint32_t destination = location.Archetype == EntityLocation::NO_ARCHETYPE
								   ? ArchetypeEdges::NO_TABLE
								   : state.Edges.Added(state.WatchEpoch, location.Archetype, id);

		if (destination == ArchetypeEdges::NO_TABLE) {
			const ComponentSet &current = location.Archetype == EntityLocation::NO_ARCHETYPE
											  ? ComponentSet::Empty()
											  : state.Tables[location.Archetype].Set();

			destination = TableFor(state, current.With(id));

			if (location.Archetype != EntityLocation::NO_ARCHETYPE) {
				state.Edges.RecordAddition(state.WatchEpoch, location.Archetype, id, destination);
			}
		}

		Relocate(state, key.Index, location, destination);

		const EntityLocation moved = *state.Directory.Locate(key.Index);
		state.Tables[moved.Archetype].Find(id)->Assign(moved.Row, value);

		// A component that has just appeared has changed as surely as one that
		// was overwritten, and a consumer rebuilding from a delta needs it.
		MarkWritten(state, moved.Archetype, moved.Row, id);
	}

	void CopyRowsFrom(
		StoreState &state,
		const StoreState &source,
		std::span<const Entity> entities,
		std::span<const ComponentId> kept,
		const std::function<bool(ComponentId, Entity, const void *, void *)> &convert
	) {
		std::vector<bool> wanted;
		for (const ComponentId id : kept) {
			if (!id.IsValid()) continue;
			if (wanted.size() <= id.Index) wanted.resize(static_cast<size_t>(id.Index) + 1, false);
			wanted[id.Index] = true;
		}

		// The rows each source table gives, so a column is walked at a time and
		// each table's part of `kept` is worked out once.
		struct Taken {
			Entity Instance;
			uint32_t From;
		};
		std::vector<std::vector<Taken>> taken(source.Tables.size());
		for (const Entity entity : entities) {
			const EntityId key = EntityId::Of(entity);
			const EntityLocation *from = source.Directory.Locate(key.Index, key.Generation);
			if (from == nullptr || from->Archetype == EntityLocation::NO_ARCHETYPE) continue;
			const EntityLocation *here = state.Directory.Locate(key.Index, key.Generation);
			if (here == nullptr || here->Archetype != EntityLocation::NO_ARCHETYPE) continue;
			taken[from->Archetype].push_back({entity, from->Row});
		}

		std::vector<ComponentId> ids;
		for (size_t table = 0; table < taken.size(); table++) {
			if (taken[table].empty()) continue;
			const Archetype &origin = source.Tables[table];
			ids.clear();
			for (const ComponentId id : origin.Set().Ids())
				if (id.Index < wanted.size() && wanted[id.Index]) ids.push_back(id);
			if (ids.empty()) continue;

			const uint32_t to = TableFor(state, ComponentSet::Intern(ids));
			const size_t first = state.Tables[to].Rows();
			state.Tables[to].Reserve(first + taken[table].size());
			size_t rows = 0;
			for (const Taken &row : taken[table]) {
				// An entity listed twice has its row from the first time.
				const uint32_t index = EntityId::Of(row.Instance).Index;
				if (state.Directory.Locate(index)->Archetype != EntityLocation::NO_ARCHETYPE) continue;
				Relocate(state, index, EntityLocation{}, to);
				taken[table][rows++] = row;
			}
			for (const ComponentId id : ids) {
				const Column &from = *origin.Find(id);
				Column &column = *state.Tables[to].Find(id);
				for (size_t at = 0; at < rows; at++) {
					const Taken &row = taken[table][at];
					const void *value = from.At(row.From);
					if (!convert || !convert(id, row.Instance, value, column.At(first + at)))
						column.Assign(first + at, value);
					MarkWritten(state, to, static_cast<uint32_t>(first + at), id);
				}
			}
		}
	}

	bool HasComponent(const StoreState &state, Entity entity, ComponentId id) {
		const EntityId key = EntityId::Of(entity);
		if (!state.Directory.Alive(key.Index, key.Generation) || !id.IsValid()) {
			return false;
		}

		const EntityLocation *location = state.Directory.Locate(key.Index);
		if (location->Archetype == EntityLocation::NO_ARCHETYPE) {
			return false;
		}
		return state.Tables[location->Archetype].Set().Contains(id);
	}

	const void *GetComponent(const StoreState &state, Entity entity, ComponentId id) {
		const EntityId key = EntityId::Of(entity);
		const EntityLocation *location = state.Directory.Locate(key.Index, key.Generation);
		if (location == nullptr || !id.IsValid() || location->Archetype == EntityLocation::NO_ARCHETYPE) {
			return nullptr;
		}

		const Column *column = state.Tables[location->Archetype].Find(id);
		if (column == nullptr) {
			return nullptr;
		}

		// A component with no data has no bytes to point at, but present and
		// absent still have to be distinguishable - so a tag reports the column
		// itself. Dereferencing it is meaningless for an empty type either way;
		// what matters is that null means absent.
		return column->IsTag() ? static_cast<const void *>(column) : column->At(location->Row);
	}

	void *GetComponentMutable(StoreState &state, Entity entity, ComponentId id) {
		void *value = const_cast<void *>(GetComponent(state, entity, id));

		// Handing out a mutable pointer counts as a write. Whether the caller
		// used it is not knowable from here, and a change reported that did not
		// happen costs a consumer one wasted rebuild - where a change missed
		// costs it correctness.
		if (value != nullptr) {
			const EntityId key = EntityId::Of(entity);
			const EntityLocation *location = state.Directory.Locate(key.Index);
			if (location != nullptr && location->Archetype != EntityLocation::NO_ARCHETYPE) {
				MarkWritten(state, location->Archetype, location->Row, id);
			}
		}

		return value;
	}

	void RemoveComponent(StoreState &state, Entity entity, ComponentId id) {
		const EntityId key = EntityId::Of(entity);
		if (!state.Directory.Alive(key.Index, key.Generation) || !id.IsValid()) {
			return;
		}

		if (state.DeferDepth > 0) {
			state.Commands.push_back(Command{Command::Kind::Remove, entity, id, nullptr});
			return;
		}

		const EntityLocation location = *state.Directory.Locate(key.Index);
		if (location.Archetype == EntityLocation::NO_ARCHETYPE) {
			return;
		}

		const uint32_t cached = state.Edges.Removed(state.WatchEpoch, location.Archetype, id);
		if (cached != ArchetypeEdges::NO_TABLE) {
			// Only a transition that produced a table is ever recorded, so a hit
			// here already means the component was present and something was
			// left over - both of the checks below have been answered once and
			// cannot have changed, because a table's set does not.
			Relocate(state, key.Index, location, cached);
			return;
		}

		const ComponentSet &current = state.Tables[location.Archetype].Set();
		if (!current.Contains(id)) {
			return;
		}

		const ComponentSet &reduced = current.Without(id);
		if (reduced.IsEmpty()) {
			// Back to no components at all, which is a directory slot and no row
			// rather than a row in a table of nothing. Deliberately not cached:
			// there is no destination table to name, and a sentinel meaning
			// "nowhere" would be a second thing every reader has to handle.
			Vacate(state, location);
			state.Directory.Relocate(key.Index, EntityLocation{});
			return;
		}

		const uint32_t destination = TableFor(state, reduced);
		state.Edges.RecordRemoval(state.WatchEpoch, location.Archetype, id, destination);
		Relocate(state, key.Index, location, destination);
	}

	namespace {
		// The table a row of `table` lands in when it gains (`add`) or loses
		// `id`, or `NO_TABLE` when losing it leaves no components at all.
		uint32_t RetagDestination(StoreState &state, uint32_t table, ComponentId id, bool add) {
			if (add) {
				uint32_t destination = state.Edges.Added(state.WatchEpoch, table, id);
				if (destination != ArchetypeEdges::NO_TABLE) return destination;
				destination = TableFor(state, state.Tables[table].Set().With(id));
				state.Edges.RecordAddition(state.WatchEpoch, table, id, destination);
				return destination;
			}
			uint32_t destination = state.Edges.Removed(state.WatchEpoch, table, id);
			if (destination != ArchetypeEdges::NO_TABLE) return destination;
			const ComponentSet &reduced = state.Tables[table].Set().Without(id);
			if (reduced.IsEmpty()) return ArchetypeEdges::NO_TABLE;
			destination = TableFor(state, reduced);
			state.Edges.RecordRemoval(state.WatchEpoch, table, id, destination);
			return destination;
		}

		// Moves every row of `from` into the empty table `to`, recording what
		// `Relocate` (and, for an added tag, `MarkWritten`) records per row.
		void RetagTable(StoreState &state, uint32_t from, uint32_t to, ComponentId id, bool add) {
			Archetype &source = state.Tables[from];
			Archetype &destination = state.Tables[to];
			const size_t rows = source.Rows();
			state.LayoutRevision += rows;
			MembershipJournal *journal = JournalOf(state);
			MarkMembershipMoved(state, journal, source.Set(), destination.Set(), rows);
			if (journal != nullptr) {
				for (size_t row = 0; row < rows; row++)
					journal->Note(source.Set(), destination.Set(), source.EntityAt(row));
			}
			for (size_t row = 0; row < rows; row++) {
				KeepDroppedListed(state, source, row, destination.Set(), source.EntityAt(row));
			}
			destination.AdoptAll(source);
			for (size_t row = 0; row < rows; row++) {
				const uint32_t index = EntityId::Of(destination.EntityAt(row)).Index;
				state.Directory.Relocate(index, EntityLocation{to, static_cast<uint32_t>(row)});
			}
			if (!add) return;
			for (size_t row = 0; row < rows; row++) {
				MarkWritten(state, to, static_cast<uint32_t>(row), id);
			}
		}
	}

	void RetagEach(StoreState &state, std::span<const Entity> entities, ComponentId id, const void *value) {
		if (!id.IsValid()) return;
		const bool add = value != nullptr;
		std::vector<bool> handled(entities.size(), false);

		if (state.DeferDepth == 0) {
			// (table, row) of each listed entity that would move, and where in
			// `entities` it was listed. Sorted, so each table's rows are one run.
			struct Listed {
				uint64_t At;
				size_t Position;
			};
			std::vector<Listed> listed;
			listed.reserve(entities.size());
			for (size_t position = 0; position < entities.size(); position++) {
				const EntityId key = EntityId::Of(entities[position]);
				if (!state.Directory.Alive(key.Index, key.Generation)) continue;
				const EntityLocation location = *state.Directory.Locate(key.Index);
				if (location.Archetype == EntityLocation::NO_ARCHETYPE) continue;
				if (state.Tables[location.Archetype].Set().Contains(id) == add) continue;
				listed.push_back({(uint64_t{location.Archetype} << 32) | location.Row, position});
			}
			std::sort(listed.begin(), listed.end(), [](const Listed &a, const Listed &b) {
				return a.At != b.At ? a.At < b.At : a.Position < b.Position;
			});

			for (size_t begin = 0; begin < listed.size();) {
				const auto table = static_cast<uint32_t>(listed[begin].At >> 32);
				size_t end = begin;
				size_t distinct = 0;
				while (end < listed.size() && (listed[end].At >> 32) == table) {
					if (end == begin || listed[end].At != listed[end - 1].At) distinct++;
					end++;
				}
				if (distinct == state.Tables[table].Rows()) {
					const uint32_t destination = RetagDestination(state, table, id, add);
					if (destination != ArchetypeEdges::NO_TABLE && destination != table &&
						state.Tables[destination].Rows() == 0) {
						RetagTable(state, table, destination, id, add);
						// A repeat of an entity is left to the one-row path below,
						// which treats it as sequential calls would.
						for (size_t at = begin; at < end; at++) {
							if (at == begin || listed[at].At != listed[at - 1].At)
								handled[listed[at].Position] = true;
						}
					}
				}
				begin = end;
			}
		}

		for (size_t position = 0; position < entities.size(); position++) {
			if (handled[position]) continue;
			if (add)
				SetComponent(state, entities[position], id, value);
			else
				RemoveComponent(state, entities[position], id);
		}
	}

	void SetResourceValue(StoreState &state, ComponentId id, const void *value) {
		if (!id.IsValid()) {
			return;
		}

		Column &column = state.Resources.Reach(id);
		if (column.Empty()) {
			column.PushCopy(value);
		} else {
			column.Assign(0, value);
		}
	}

	const void *GetResourceValue(const StoreState &state, ComponentId id) {
		const Column *found = state.Resources.Find(id.Index);
		if (found == nullptr || found->Empty()) {
			return nullptr;
		}

		const Column &column = *found;
		return column.IsTag() ? static_cast<const void *>(&column) : column.At(0);
	}

	void ClearWorldWithoutClock(StoreState &state) {
		state.LayoutRevision++;
		state.RootLookups = {};
		state.Tables.clear();
		state.TableBySet.clear();

		// Before anything else creates a table: an edge names a table by index,
		// and index zero is about to belong to a different world.
		state.Edges.Forget();
		state.Directory.Clear();
		state.NamesByIndex.clear();
		state.EntitiesByName.clear();
		state.Resources.Clear();
		state.Plans.clear();
		state.Commands.clear();
		state.Watched.clear();
		state.ComponentChanges.clear();
		state.ComponentClearedChanges.clear();
		state.ComponentMembershipChanges.clear();
		state.ChangedEntities.clear();
		state.ListedWithoutBit.clear();
		state.TreeChanges.clear();
		for (StoreState::TreeReader &reader : state.TreeReaders)
			reader.Pending.clear();
		state.DeferDepth = 0;
	}

	void ClearWorld(StoreState &state) {
		ClearWorldWithoutClock(state);
		const WorldTime clock{};
		SetResourceValue(state, Components::Of<WorldTime>(), &clock);
	}
}
