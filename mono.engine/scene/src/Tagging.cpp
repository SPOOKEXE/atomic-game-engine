#include <engine/ecs/Store.hpp>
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

	uint32_t RegisterTag(ecs::Store &store, const core::Name &name, uint32_t holding) {
		if (!name.IsValid()) {
			return 0;
		}
		TagTable &table = TagsOf(store);
		if (const uint32_t existing = table.Find(name)) {
			return existing;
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

	uint64_t FirstTagChange(const ecs::Store &store) {
		const TagTable *table = store.Resource<TagTable>();
		return table == nullptr ? 1 : table->NextChange;
	}

	std::vector<TagChange> TakeTagChanges(const ecs::Store &store, uint64_t &cursor) {
		std::vector<TagChange> out;
		const TagTable *table = store.Resource<TagTable>();
		if (table == nullptr) {
			return out;
		}
		if (cursor > table->NextChange) {
			// A restored table counts from its own start; a cursor past it
			// would skip everything until the count caught up.
			cursor = table->Changes.empty() ? table->NextChange : table->Changes.front().Sequence;
		}
		for (const TagChange &change : table->Changes) {
			if (change.Sequence >= cursor) {
				out.push_back(change);
			}
		}
		cursor = table->NextChange;
		return out;
	}
}
