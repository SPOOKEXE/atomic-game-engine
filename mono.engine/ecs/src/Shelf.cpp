#include "Instances.hpp"
#include "StoreState.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Shelf.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::ecs {

	// What `Store::Shelve` writes, in order:
	//
	// - magic and version;
	// - each instance, parents first, with its parent, and for a root the sibling
	//   that stood after it;
	// - the component names the rows use, then the rows by component set, as a
	//   snapshot writes a table;
	// - the attributes of those instances.
	namespace {
		constexpr uint32_t SHELF_MAGIC = 0x464C4853; // "SHLF"
		constexpr uint16_t SHELF_VERSION = 1;

		struct ShelvedNode {
			Entity Instance;
			Entity Parent;
			// The next sibling of a root. Null for anything below one.
			Entity Next;
		};

		// The set a row is written with: the tree goes separately, and change
		// tracking belongs to the store.
		const ComponentSet &WrittenSet(const ComponentSet &set) {
			const ComponentSet *written = &set;
			for (const ComponentId id : {Components::Of<DirtyBits>(), Components::Of<Hierarchy>()})
				if (written->Contains(id)) written = &written->Without(id);
			return *written;
		}

		// Every instance of the subtrees, parents first. False when one of them
		// may not leave.
		bool CollectShelved(
			const StoreState &state, std::span<const Entity> roots, std::vector<ShelvedNode> &nodes
		) {
			nodes.clear();
			std::unordered_set<uint64_t> taken;
			std::unordered_set<const ComponentSet *> checked;
			std::vector<Entity> open;
			const ComponentId hierarchy = Components::Of<Hierarchy>();
			for (const Entity root : roots) {
				open.push_back(root);
				while (!open.empty()) {
					const Entity at = open.back();
					open.pop_back();
					const EntityId key = EntityId::Of(at);
					const auto *link = static_cast<const Hierarchy *>(GetComponent(state, at, hierarchy));
					if (link == nullptr || Store::IsPredicted(at) || !taken.insert(at.Id).second ||
						state.Protected.contains(at.Id) || state.NamesByIndex.contains(key.Index))
						return false;
					const ComponentSet &set =
						state.Tables[state.Directory.Locate(key.Index)->Archetype].Set();
					if (checked.insert(&set).second)
						for (const ComponentId id : WrittenSet(set).Ids())
							if (const auto type = Components::Describe(id);
								!type.Serialisable && type.Size > 0)
								return false;
					nodes.push_back({at, link->Parent, at == root ? link->NextSibling : NULL_ENTITY});
					const auto first = static_cast<std::ptrdiff_t>(open.size());
					EachChild(state, at, [&](Entity child) { open.push_back(child); });
					std::reverse(open.begin() + first, open.end());
				}
			}
			return !nodes.empty();
		}
	}

	std::optional<std::vector<Entity>> ShelvedInstances(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt32() != SHELF_MAGIC || reader.ReadUInt16() != SHELF_VERSION) return std::nullopt;
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count > reader.Remaining() / (3 * sizeof(uint64_t))) return std::nullopt;
		std::vector<Entity> instances(count);
		for (Entity &instance : instances) {
			instance = Entity{reader.ReadUInt64()};
			(void)reader.Skip(2 * sizeof(uint64_t));
		}
		return instances;
	}

	bool Store::Shelve(std::span<const Entity> roots, core::ByteWriter &writer) {
		RequireOwningThread("Shelve");
		StoreState &state = *State;
		if (state.DeferDepth > 0) return false;

		std::vector<ShelvedNode> nodes;
		if (!CollectShelved(state, roots, nodes)) return false;
		for (const Entity root : roots) {
			if (state.BeforeDestroying && Alive(root)) {
				const auto observer = state.BeforeDestroying;
				(*observer)(root);
			}
			if (Alive(root)) AnnounceRemoval(state, root);
		}
		// A listener may have changed what it was told about.
		if (!CollectShelved(state, roots, nodes)) return false;

		std::vector<Archetype> tables;
		std::unordered_map<const ComponentSet *, size_t> tableOf;
		std::vector<Entity> instances;
		instances.reserve(nodes.size());
		for (const ShelvedNode &node : nodes) {
			instances.push_back(node.Instance);
			const EntityLocation at = *state.Directory.Locate(EntityId::Of(node.Instance).Index);
			const Archetype &source = state.Tables[at.Archetype];
			const ComponentSet &set = WrittenSet(source.Set());
			const auto [found, fresh] = tableOf.try_emplace(&set, tables.size());
			if (fresh) tables.emplace_back(set);
			Archetype &table = tables[found->second];
			const size_t row = table.Append(node.Instance);
			for (const ComponentId id : set.Ids())
				table.Find(id)->Assign(row, source.Find(id)->At(at.Row));
		}

		std::vector<ComponentId> mentioned;
		std::unordered_map<uint32_t, uint32_t> ordinals;
		for (const Archetype &table : tables)
			for (const ComponentId id : table.Set().Ids())
				if (ordinals.try_emplace(id.Index, static_cast<uint32_t>(mentioned.size())).second)
					mentioned.push_back(id);

		writer.WriteUInt32(SHELF_MAGIC);
		writer.WriteUInt16(SHELF_VERSION);
		writer.WriteUInt32(static_cast<uint32_t>(nodes.size()));
		for (const ShelvedNode &node : nodes) {
			writer.WriteUInt64(node.Instance.Id);
			writer.WriteUInt64(node.Parent.Id);
			writer.WriteUInt64(node.Next.Id);
		}
		writer.WriteUInt32(static_cast<uint32_t>(mentioned.size()));
		for (const ComponentId id : mentioned)
			writer.WriteName(Components::Describe(id).Name);
		writer.WriteUInt32(static_cast<uint32_t>(tables.size()));
		for (const Archetype &table : tables) {
			writer.WriteUInt32(static_cast<uint32_t>(table.Set().Size()));
			for (const ComponentId id : table.Set().Ids())
				writer.WriteUInt32(ordinals.at(id.Index));
			writer.WriteUInt32(static_cast<uint32_t>(table.Rows()));
			if (!table.Write(writer)) return false;
		}
		const AttributeTable attributes = SelectAttributes(*this, instances);
		Components::Describe(Components::Of<AttributeTable>()).Write(writer, &attributes, 1);

		ShelveInstances(state, instances);
		return true;
	}

	bool Store::Unshelve(core::ByteReader &reader, std::vector<Entity> &roots) {
		RequireOwningThread("Unshelve");
		StoreState &state = *State;
		roots.clear();
		if (state.DeferDepth > 0) return false;
		if (reader.ReadUInt32() != SHELF_MAGIC || reader.ReadUInt16() != SHELF_VERSION) return false;

		// Everything is read and checked before the world is touched.
		const uint32_t count = reader.ReadUInt32();
		if (reader.Failed() || count == 0 || count > reader.Remaining() / (3 * sizeof(uint64_t)))
			return false;
		std::vector<ShelvedNode> nodes;
		nodes.reserve(count);
		std::unordered_map<uint64_t, bool> waiting;
		for (uint32_t at = 0; at < count; at++) {
			const Entity instance{reader.ReadUInt64()};
			const Entity parent{reader.ReadUInt64()};
			const Entity next{reader.ReadUInt64()};
			const EntityId key = EntityId::Of(instance);
			// A handle that is live and empty is one `Shelve` left behind.
			const EntityLocation *location = state.Directory.Alive(key.Index, key.Generation)
												 ? state.Directory.Locate(key.Index)
												 : nullptr;
			if (reader.Failed() || location == nullptr ||
				location->Archetype != EntityLocation::NO_ARCHETYPE ||
				!waiting.try_emplace(instance.Id, true).second)
				return false;
			nodes.push_back({instance, parent, next});
		}

		const uint32_t names = reader.ReadUInt32();
		if (reader.Failed() || names > reader.Remaining()) return false;
		std::vector<ComponentId> mentioned;
		mentioned.reserve(names);
		for (uint32_t at = 0; at < names; at++) {
			mentioned.push_back(Components::Find(reader.ReadName()));
			if (reader.Failed() || !mentioned.back().IsValid()) return false;
		}
		const uint32_t tableCount = reader.ReadUInt32();
		if (reader.Failed() || tableCount > count) return false;
		std::vector<Archetype> tables;
		size_t filled = 0;
		for (uint32_t at = 0; at < tableCount; at++) {
			const uint32_t members = reader.ReadUInt32();
			if (reader.Failed() || members > mentioned.size()) return false;
			std::vector<ComponentId> order;
			for (uint32_t member = 0; member < members; member++) {
				const uint32_t ordinal = reader.ReadUInt32();
				if (reader.Failed() || ordinal >= mentioned.size()) return false;
				order.push_back(mentioned[ordinal]);
			}
			const uint32_t rows = reader.ReadUInt32();
			if (reader.Failed() || rows > count - filled) return false;
			tables.emplace_back(ComponentSet::Intern(order));
			if (tables.back().Set().Size() != members || !tables.back().Read(reader, rows, order))
				return false;
			for (const Entity instance : tables.back().Entities()) {
				const auto found = waiting.find(instance.Id);
				if (found == waiting.end() || !found->second) return false;
				found->second = false;
			}
			filled += rows;
		}
		AttributeTable attributes;
		Components::Describe(Components::Of<AttributeTable>()).Read(reader, &attributes, 1);
		if (reader.Failed() || filled != count) return false;

		static const Hierarchy BLANK{};
		const ComponentId hierarchy = Components::Of<Hierarchy>();
		for (const Archetype &table : tables) {
			const uint32_t whole = TableFor(state, table.Set().With(hierarchy));
			const Column *classes = table.Find(Components::Of<InstanceClass>());
			for (size_t row = 0; row < table.Rows(); row++) {
				const Entity instance = table.EntityAt(row);
				const uint32_t index = EntityId::Of(instance).Index;
				const RootWriteScope scope(state);
				Relocate(state, index, *state.Directory.Locate(index), whole);
				engine::ecs::SetComponent(state, instance, hierarchy, &BLANK);
				for (const ComponentId id : table.Set().Ids())
					engine::ecs::SetComponent(state, instance, id, table.Find(id)->At(row));
				if (classes != nullptr)
					MarkRootChanged(state, static_cast<const InstanceClass *>(classes->At(row))->Class);
			}
		}
		if (attributes.HasValues()) {
			if (!HasResource<AttributeTable>()) SetResource(AttributeTable{});
			AttributeTable *live = ResourceMutable<AttributeTable>();
			for (const AttributeRow &row : attributes.Rows()) {
				AttributeRow back = row;
				for (AttributeSlot &slot : back.Slots)
					slot.Revision = live->TakeRevision();
				live->ReplaceRow(std::move(back));
			}
		}
		// Parents first, so a child always finds its own. A root whose parent has
		// gone comes back without one.
		for (const ShelvedNode &node : nodes) {
			if (!waiting.contains(node.Parent.Id)) roots.push_back(node.Instance);
			if (node.Parent != NULL_ENTITY && ClassOf(node.Parent).IsValid())
				(void)engine::ecs::SetParent(state, node.Instance, node.Parent);
		}
		for (auto node = nodes.rbegin(); node != nodes.rend(); ++node)
			if (node->Next != NULL_ENTITY) (void)engine::ecs::PlaceBefore(state, node->Instance, node->Next);
		return true;
	}

	void Store::DiscardShelved(std::span<const Entity> shelved) {
		RequireOwningThread("Discard");
		for (const Entity instance : shelved) {
			const EntityId key = EntityId::Of(instance);
			if (!State->Directory.Alive(key.Index, key.Generation)) continue;
			if (State->Directory.Locate(key.Index)->Archetype == EntityLocation::NO_ARCHETYPE)
				State->Directory.Free(key.Index);
		}
	}
}
