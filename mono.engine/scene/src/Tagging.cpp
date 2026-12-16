#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>

#include <algorithm>

namespace engine::scene {

	uint32_t TagTable::Find(const core::Name &name) const {
		if (!name.IsValid()) {
			return 0;
		}
		const auto found = std::find(Names.begin(), Names.end(), name);
		if (found == Names.end()) {
			return 0;
		}

		// A linear scan over at most thirty-two interned names, which is
		// thirty-two integer compares. A map would be a hash and a pointer
		// chase to beat that.
		return 1u << static_cast<uint32_t>(found - Names.begin());
	}

	uint32_t TagTable::Register(const core::Name &name) {
		if (!name.IsValid()) {
			return 0;
		}
		if (const uint32_t existing = Find(name)) {
			return existing;
		}

		// A released slot first: its bit is set nowhere, which is what made
		// releasing it safe.
		const auto released =
			std::find_if(Names.begin(), Names.end(), [](const core::Name &slot) { return !slot.IsValid(); });
		if (released != Names.end()) {
			*released = name;
			return 1u << static_cast<uint32_t>(released - Names.begin());
		}

		if (Names.size() >= MAXIMUM) {
			// Refused rather than aliased onto an existing bit. An alias means
			// one tag's objects turning up in another's pass, which is
			// invisible until somebody notices the wrong thing reflected.
			return 0;
		}

		Names.push_back(name);
		return 1u << static_cast<uint32_t>(Names.size() - 1);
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

	std::vector<core::Name> TagTable::Describe(uint32_t mask) const {
		std::vector<core::Name> named;
		for (size_t index = 0; index < Names.size(); index++) {
			if ((mask & (1u << index)) != 0 && Names[index].IsValid()) {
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
		// Every bit a stored mask holds: the rows' tags and the surface
		// cameras' filters. A bit outside this set means nothing anywhere.
		uint32_t BitsInUse(ecs::Store &store) {
			uint32_t used = 0;
			store.Each<const Tags>([&used](ecs::Entity, const Tags &tags) { used |= tags.Mask; });
			store.Each<const SurfaceCamera>([&used](ecs::Entity, const SurfaceCamera &camera) {
				used |= camera.TagFilter;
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
			const uint32_t own = 1u << bit;
			const uint32_t adoptedBit = table.Find(name);
			if (adoptedBit == own) continue;
			if (adoptedBit == 0 && !table.Names[bit].IsValid()) {
				table.Names[bit] = name;
				continue;
			}
			// Named by the authority as well, or its names have grown into this
			// bit. Either way the bit is no longer this replica's.
			local.Names[bit] = core::Name();
			store.Each<Tags>([&](ecs::Entity instance, Tags &tags) {
				if ((tags.Mask & own) == 0 || !ecs::Store::IsPredicted(instance)) return;
				tags.Mask = (tags.Mask & ~own) | adoptedBit;
			});
		}
		store.SetResource(local);
	}

	uint32_t RegisterTag(ecs::Store &store, const core::Name &name, uint32_t holding) {
		if (!name.IsValid()) {
			return 0;
		}
		KeepLocalTags(store);
		TagTable &table = TagsOf(store);
		if (const uint32_t existing = table.Find(name)) {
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
			return 1u << bit;
		}

		if (table.Names.size() >= TagTable::MAXIMUM &&
			std::all_of(table.Names.begin(), table.Names.end(), [](const core::Name &slot) {
				return slot.IsValid();
			})) {
			// Full: give back every name whose bit nothing holds. Walked only
			// here, so a world under the ceiling never pays for it.
			const uint32_t used = BitsInUse(store) | holding;
			for (size_t index = 0; index < table.Names.size(); index++) {
				if ((used & (1u << index)) == 0) {
					table.Record(TagChangeKind::TagReleased, ecs::NULL_ENTITY, table.Names[index]);
					table.Names[index] = core::Name();
				}
			}
		}

		const uint32_t bit = table.Register(name);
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
		const uint32_t bit = RegisterTag(store, name);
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
		const uint32_t bit = table->Find(name);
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

		const uint32_t bit = table->Find(name);
		return bit != 0 && (tags->Mask & bit) != 0;
	}

	bool IsCollected(const ecs::Store &store, ecs::Entity entity) {
		const ecs::Entity workspace = WorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) return true;
		for (ecs::Entity parent = store.ParentOf(entity); parent != ecs::NULL_ENTITY;
			 parent = store.ParentOf(entity)) {
			entity = parent;
		}
		// Workspace is a `WorldRoot`, not a `Service`.
		return entity == workspace || store.IsA(entity, ServiceClass());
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

			const auto nameOf = [](const std::vector<core::Name> &names, uint32_t mask, size_t bit) {
				return bit < names.size() && (mask & (1u << bit)) != 0 ? names[bit] : core::Name();
			};
			if (renamed) {
				for (size_t bit = 0; bit < std::max(cursor.Names.size(), table->Names.size()); bit++) {
					const core::Name before = nameOf(cursor.Names, ~0u, bit);
					const core::Name after = nameOf(table->Names, ~0u, bit);
					if (before == after) continue;
					if (before.IsValid()) report(TagChangeKind::TagReleased, ecs::NULL_ENTITY, before);
					if (after.IsValid()) report(TagChangeKind::TagRegistered, ecs::NULL_ENTITY, after);
				}
			}
			const auto compare = [&](ecs::Entity instance, uint32_t before, uint32_t after) {
				for (size_t bit = 0; bit < TagTable::MAXIMUM; bit++) {
					const core::Name was = nameOf(cursor.Names, before, bit);
					const core::Name now = nameOf(table->Names, after, bit);
					if (was == now) continue;
					if (was.IsValid()) report(TagChangeKind::InstanceRemoved, instance, was);
					if (now.IsValid()) report(TagChangeKind::InstanceAdded, instance, now);
				}
			};

			std::map<uint64_t, uint32_t> held;
			store.Each<const Tags>([&](ecs::Entity instance, const Tags &tags) {
				if (tags.Mask == 0 || !IsCollected(store, instance)) return;
				held.emplace(instance.Id, tags.Mask);
				const auto before = cursor.Held.find(instance.Id);
				compare(instance, before == cursor.Held.end() ? 0 : before->second, tags.Mask);
			});
			for (const auto &[id, mask] : cursor.Held) {
				const ecs::Entity instance{id};
				if (!held.contains(id) && store.Alive(instance)) compare(instance, mask, 0);
			}
			cursor.Held = std::move(held);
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
			const uint32_t bit = table->Find(change.Tag);
			const auto held = cursor.Held.find(change.Instance.Id);
			const bool known = held != cursor.Held.end() && (held->second & bit) != 0;
			if (change.Kind == TagChangeKind::InstanceAdded) {
				if (known || !store.Alive(change.Instance) || !IsCollected(store, change.Instance)) continue;
				cursor.Held[change.Instance.Id] |= bit;
			} else {
				if (!known) continue;
				held->second &= ~bit;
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
