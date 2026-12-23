#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>

#include <algorithm>

namespace engine::scene {

	TagBits TagTable::Find(const core::Name &name) const {
		if (!name.IsValid()) {
			return 0;
		}
		const auto found = std::find(Names.begin(), Names.end(), name);
		if (found == Names.end()) {
			return 0;
		}

		// A linear scan over at most sixty-four interned names, which is as
		// many integer compares. A map would be a hash and a pointer chase to
		// beat that.
		return TagBits{1} << static_cast<uint32_t>(found - Names.begin());
	}

	TagBits TagTable::Register(const core::Name &name) {
		if (!name.IsValid()) {
			return 0;
		}
		if (const TagBits existing = Find(name)) {
			return existing;
		}

		// A released slot first: its bit is set nowhere, which is what made
		// releasing it safe.
		const auto released =
			std::find_if(Names.begin(), Names.end(), [](const core::Name &slot) { return !slot.IsValid(); });
		if (released != Names.end()) {
			*released = name;
			return TagBits{1} << static_cast<uint32_t>(released - Names.begin());
		}

		if (Names.size() >= MAXIMUM) {
			// Refused rather than aliased onto an existing bit. An alias means
			// one tag's objects turning up in another's pass, which is
			// invisible until somebody notices the wrong thing reflected.
			return 0;
		}

		Names.push_back(name);
		return TagBits{1} << static_cast<uint32_t>(Names.size() - 1);
	}

	void TagTable::Record(TagChangeKind kind, ecs::Entity instance, const core::Name &tag) {
		if (Changes.size() >= CHANGE_CAPACITY) {
			// Half at a time, so a busy world does not shift the whole log on
			// every edit. A reader that fell this far behind misses the oldest.
			Changes.erase(
				Changes.begin(), Changes.begin() + static_cast<std::ptrdiff_t>(CHANGE_CAPACITY / 2)
			);
		}
		Changes.push_back(TagChange{NextChange++, kind, instance, tag});
	}

	std::vector<core::Name> TagTable::Describe(TagBits mask) const {
		std::vector<core::Name> named;
		for (size_t index = 0; index < Names.size(); index++) {
			if ((mask & (TagBits{1} << index)) != 0 && Names[index].IsValid()) {
				named.push_back(Names[index]);
			}
		}
		return named;
	}

	std::vector<core::Name> TagTable::Registered() const {
		std::vector<core::Name> named;
		for (const core::Name &name : Names) {
			if (name.IsValid()) {
				named.push_back(name);
			}
		}
		return named;
	}

	TagTable &TagsOf(ecs::Store &store) {
		if (!store.HasResource<TagTable>()) {
			store.SetResource(TagTable{});
		}
		return *store.ResourceMutable<TagTable>();
	}

	namespace {
		// Every bit a stored mask holds: the rows' tags and the cameras' filters. A
		// bit outside this set means nothing anywhere.
		TagBits BitsInUse(ecs::Store &store) {
			TagBits used = 0;
			store.Each<const Tags>([&used](ecs::Entity, const Tags &tags) { used |= tags.Mask; });
			store.Each<const SurfaceCamera>([&used](ecs::Entity, const SurfaceCamera &camera) {
				used |= camera.TagFilter;
			});
			store.Each<const Camera>([&used](ecs::Entity, const Camera &camera) {
				used |= camera.ShowTags | camera.HideTags;
			});
			return used;
		}
	}

	void KeepLocalTags(ecs::Store &store) {
		const LocalTagNames *held = store.AdoptOnly() ? store.Resource<LocalTagNames>() : nullptr;
		if (held == nullptr) return;
		// Read before anything is written: the usual beat has nothing to do.
		const TagTable *adopted = store.Resource<TagTable>();
		if (adopted != nullptr && adopted->Names.size() == TagTable::MAXIMUM &&
			std::ranges::equal(adopted->Names, held->Names, [](const core::Name &now, const core::Name &own) {
				return !own.IsValid() || now == own;
			})) {
			return;
		}

		LocalTagNames local = *held;
		TagTable &table = TagsOf(store);
		table.Names.resize(TagTable::MAXIMUM);
		for (size_t bit = 0; bit < local.Names.size(); bit++) {
			const core::Name name = local.Names[bit];
			if (!name.IsValid()) continue;
			const TagBits own = TagBits{1} << bit;
			const TagBits adoptedBit = table.Find(name);
			if (adoptedBit == own) continue;
			if (adoptedBit == 0 && !table.Names[bit].IsValid()) {
				table.Names[bit] = name;
				continue;
			}
			// Named by the authority as well, or its names have grown into this
			// bit. Either way the bit is no longer this replica's.
			local.Names[bit] = core::Name();
			const auto move = [own, adoptedBit](ecs::Entity instance, TagBits &mask) {
				if ((mask & own) == 0 || !ecs::Store::IsPredicted(instance)) return;
				mask = (mask & ~own) | adoptedBit;
			};
			store.Each<Tags>([&](ecs::Entity instance, Tags &tags) { move(instance, tags.Mask); });
			// A mirror's filter is the authority's to write, so it holds no local bit.
			store.Each<Camera>([&](ecs::Entity instance, Camera &camera) {
				move(instance, camera.ShowTags);
				move(instance, camera.HideTags);
			});
		}
		store.SetResource(local);
	}

	TagBits RegisterTag(ecs::Store &store, const core::Name &name, TagBits holding) {
		if (!name.IsValid()) {
			return 0;
		}
		KeepLocalTags(store);
		TagTable &table = TagsOf(store);
		if (const TagBits existing = table.Find(name)) {
			return existing;
		}

		if (store.AdoptOnly()) {
			table.Names.resize(TagTable::MAXIMUM);
			const auto free =
				std::find_if(table.Names.rbegin(), table.Names.rend(), [](const core::Name &slot) {
					return !slot.IsValid();
				});
			if (free == table.Names.rend()) return 0;
			*free = name;
			const auto bit = static_cast<size_t>(table.Names.rend() - free) - 1;
			LocalTagNames local;
			if (const LocalTagNames *held = store.Resource<LocalTagNames>()) local = *held;
			local.Names.resize(TagTable::MAXIMUM);
			local.Names[bit] = name;
			store.SetResource(local);
			return TagBits{1} << bit;
		}

		if (table.Names.size() >= TagTable::MAXIMUM &&
			std::all_of(table.Names.begin(), table.Names.end(), [](const core::Name &slot) {
				return slot.IsValid();
			})) {
			// Full: give back every name whose bit nothing holds. Walked only
			// here, so a world under the ceiling never pays for it.
			const TagBits used = BitsInUse(store) | holding;
			for (size_t index = 0; index < table.Names.size(); index++) {
				if ((used & (TagBits{1} << index)) == 0) {
					table.Record(TagChangeKind::TagReleased, ecs::NULL_ENTITY, table.Names[index]);
					table.Names[index] = core::Name();
				}
			}
		}

		const TagBits bit = table.Register(name);
		if (bit != 0) {
			table.Record(TagChangeKind::TagRegistered, ecs::NULL_ENTITY, name);
		}
		return bit;
	}

	bool AddTag(ecs::Store &store, ecs::Entity entity, const core::Name &name) {
		if (!store.Alive(entity) || !store.ClassOf(entity).IsValid()) {
			return false;
		}

		// The bit is taken before the write, so a full table fails without
		// having touched the row.
		const TagBits bit = RegisterTag(store, name);
		if (bit == 0) {
			return false;
		}

		Tags *tags = store.GetMutable<Tags>(entity);
		if (tags == nullptr) {
			store.Set(entity, Tags{});
			tags = store.GetMutable<Tags>(entity);
		}
		if ((tags->Mask & bit) != 0) {
			return true;
		}

		tags->Mask |= bit;
		TagsOf(store).Record(TagChangeKind::InstanceAdded, entity, name);
		return true;
	}

	bool RemoveTag(ecs::Store &store, ecs::Entity entity, const core::Name &name) {
		if (!store.Alive(entity) || !store.ClassOf(entity).IsValid()) {
			return false;
		}
		Tags *tags = store.GetMutable<Tags>(entity);
		const TagTable *table = store.Resource<TagTable>();
		if (tags == nullptr || table == nullptr) {
			return true;
		}

		// `Find` rather than `Register`: removing a tag a world has never heard
		// of should not put it in the table.
		const TagBits bit = table->Find(name);
		if ((tags->Mask & bit) == 0) {
			return true;
		}
		tags->Mask &= ~bit;
		TagsOf(store).Record(TagChangeKind::InstanceRemoved, entity, name);
		return true;
	}

	bool HasTag(const ecs::Store &store, ecs::Entity entity, const core::Name &name) {
		const Tags *tags = store.Get<Tags>(entity);
		const TagTable *table = store.Resource<TagTable>();
		if (tags == nullptr || table == nullptr) {
			return false;
		}

		const TagBits bit = table->Find(name);
		return bit != 0 && (tags->Mask & bit) != 0;
	}

	bool IsCollected(const ecs::Store &store, ecs::Entity entity) {
		return CollectedWalk(store)(entity);
	}

	CollectedWalk::CollectedWalk(const ecs::Store &store) : Store(store), Workspace(WorkspaceOf(store)) {}

	bool CollectedWalk::operator()(ecs::Entity entity) {
		if (Workspace == ecs::NULL_ENTITY) return true;
		const ecs::Entity parent = Store.ParentOf(entity);
		// Workspace is a `WorldRoot`, not a `Service`.
		if (parent == ecs::NULL_ENTITY) return entity == Workspace || Store.IsA(entity, ServiceClass());

		size_t climbed = 0;
		bool collected = false;
		ecs::Entity at = parent;
		for (;; climbed++) {
			if (const auto known = Known.find(at.Id); known != Known.end()) {
				collected = known->second;
				break;
			}
			const ecs::Entity above = Store.ParentOf(at);
			if (above == ecs::NULL_ENTITY) {
				collected = at == Workspace || Store.IsA(at, ServiceClass());
				climbed++;
				break;
			}
			at = above;
		}
		for (at = parent; climbed > 0; climbed--, at = Store.ParentOf(at))
			Known.emplace(at.Id, collected);
		return collected;
	}

	HeldTags::Row *HeldTags::RowOf(uint64_t id) {
		if (!Placed) {
			Places.clear();
			Places.reserve(Rows.size());
			for (size_t at = 0; at < Rows.size(); at++)
				Places.emplace(Rows[at].Id, at);
			Placed = true;
		}
		const auto found = Places.find(id);
		return found == Places.end() ? nullptr : &Rows[found->second];
	}

	TagBits *HeldTags::Find(uint64_t id) {
		Row *const row = RowOf(id);
		return row == nullptr ? nullptr : &row->Mask;
	}

	TagBits &HeldTags::operator[](uint64_t id) {
		if (Row *const row = RowOf(id)) return row->Mask;
		Places.emplace(id, Rows.size());
		return Rows.emplace_back(Row{id, 0}).Mask;
	}

	void HeldTags::Replace(std::vector<Row> rows) {
		// The same rows in the same order leave every place as it was.
		Placed = Placed && std::ranges::equal(Rows, rows, {}, &Row::Id, &Row::Id);
		Rows = std::move(rows);
	}

	namespace {
		// Moves a reader to the tags as they are, handing `report` each edge on
		// the way.
		template <typename Report> void CompareTags(ecs::Store &store, TagCursor &cursor, Report &&report) {
			store.Observe<Tags>();
			store.Observe<ecs::Hierarchy>();
			const TagTable *table = store.Resource<TagTable>();
			if (table == nullptr) return;
			const uint64_t version = store.ComponentChangeVersion<Tags>();
			const uint64_t treeVersion = store.ComponentChangeVersion<ecs::Hierarchy>();
			const uint64_t treeMembership = store.ComponentMembershipVersion<ecs::Hierarchy>();
			const bool renamed = cursor.Names != table->Names;
			if (cursor.Compares && !renamed && cursor.Version == version &&
				cursor.TreeVersion == treeVersion && cursor.TreeMembership == treeMembership)
				return;

			const auto nameOf = [](const std::vector<core::Name> &names, TagBits mask, size_t bit) {
				return bit < names.size() && (mask & (TagBits{1} << bit)) != 0 ? names[bit] : core::Name();
			};
			if (renamed) {
				for (size_t bit = 0; bit < std::max(cursor.Names.size(), table->Names.size()); bit++) {
					const core::Name before = nameOf(cursor.Names, ~TagBits{0}, bit);
					const core::Name after = nameOf(table->Names, ~TagBits{0}, bit);
					if (before == after) continue;
					if (before.IsValid()) report(TagChangeKind::TagReleased, ecs::NULL_ENTITY, before);
					if (after.IsValid()) report(TagChangeKind::TagRegistered, ecs::NULL_ENTITY, after);
				}
			}
			const auto compare = [&](ecs::Entity instance, TagBits before, TagBits after) {
				for (size_t bit = 0; bit < TagTable::MAXIMUM; bit++) {
					const core::Name was = nameOf(cursor.Names, before, bit);
					const core::Name now = nameOf(table->Names, after, bit);
					if (was == now) continue;
					if (was.IsValid()) report(TagChangeKind::InstanceRemoved, instance, was);
					if (now.IsValid()) report(TagChangeKind::InstanceAdded, instance, now);
				}
			};

			std::vector<HeldTags::Row> held;
			const std::vector<HeldTags::Row> &before = cursor.Held.All();
			held.reserve(before.size());
			size_t next = 0;
			size_t met = 0;
			CollectedWalk collected(store);
			store.Each<const Tags>([&](ecs::Entity instance, const Tags &tags) {
				if (tags.Mask == 0 || !collected(instance)) return;
				held.push_back({instance.Id, tags.Mask});
				// Rows come in the order of the last walk but for the few that
				// moved, so the one after the last match is tried first.
				TagBits mask = 0;
				if (next < before.size() && before[next].Id == instance.Id) {
					mask = before[next++].Mask;
					met++;
				} else if (const HeldTags::Row *row = cursor.Held.RowOf(instance.Id)) {
					mask = row->Mask;
					next = static_cast<size_t>(row - before.data()) + 1;
					met++;
				}
				if (renamed || mask != tags.Mask) compare(instance, mask, tags.Mask);
			});
			if (met < before.size()) {
				std::vector<uint64_t> ids;
				ids.reserve(held.size());
				for (const HeldTags::Row &row : held)
					ids.push_back(row.Id);
				std::ranges::sort(ids);
				std::vector<HeldTags::Row> left;
				for (const HeldTags::Row &row : before)
					if (!std::ranges::binary_search(ids, row.Id) && store.Alive(ecs::Entity{row.Id}))
						left.push_back(row);
				std::ranges::sort(left, {}, &HeldTags::Row::Id);
				for (const HeldTags::Row &row : left)
					compare(ecs::Entity{row.Id}, row.Mask, 0);
			}
			cursor.Held.Replace(std::move(held));
			cursor.Names = table->Names;
			cursor.Version = version;
			cursor.TreeVersion = treeVersion;
			cursor.TreeMembership = treeMembership;
			cursor.Compares = true;
		}
	}

	TagCursor FirstTagChange(ecs::Store &store) {
		TagCursor cursor;
		if (const TagTable *table = store.Resource<TagTable>()) cursor.Sequence = table->NextChange;
		CompareTags(store, cursor, [](TagChangeKind, ecs::Entity, const core::Name &) {});
		cursor.Compares = true;
		return cursor;
	}

	std::vector<TagChange> TakeTagChanges(ecs::Store &store, TagCursor &cursor) {
		std::vector<TagChange> out;
		if (store.AdoptOnly()) {
			KeepLocalTags(store);
			CompareTags(store, cursor, [&](TagChangeKind kind, ecs::Entity instance, const core::Name &tag) {
				out.push_back({cursor.Sequence++, kind, instance, tag});
			});
			return out;
		}
		const TagTable *table = store.Resource<TagTable>();
		if (table == nullptr) return out;
		if (cursor.Sequence > table->NextChange) {
			// A restored table counts from its own start; a cursor past it
			// would skip everything until the count caught up.
			cursor.Sequence = table->Changes.empty() ? table->NextChange : table->Changes.front().Sequence;
		}
		for (const TagChange &change : table->Changes) {
			if (change.Sequence < cursor.Sequence) continue;
			if (change.Kind == TagChangeKind::TagRegistered || change.Kind == TagChangeKind::TagReleased) {
				out.push_back(change);
				continue;
			}
			const TagBits bit = table->Find(change.Tag);
			TagBits *const held = cursor.Held.Find(change.Instance.Id);
			const bool known = held != nullptr && (*held & bit) != 0;
			if (change.Kind == TagChangeKind::InstanceAdded) {
				if (known || !store.Alive(change.Instance) || !IsCollected(store, change.Instance)) continue;
				cursor.Held[change.Instance.Id] |= bit;
			} else {
				if (!known) continue;
				*held &= ~bit;
			}
			out.push_back(change);
		}
		cursor.Sequence = table->NextChange;
		// The log has told of every name already.
		cursor.Names = table->Names;
		CompareTags(store, cursor, [&](TagChangeKind kind, ecs::Entity instance, const core::Name &tag) {
			out.push_back({cursor.Sequence, kind, instance, tag});
		});
		return out;
	}
}
