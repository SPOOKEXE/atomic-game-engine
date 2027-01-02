#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/InstanceShim.hpp>

#include <algorithm>
#include <utility>

namespace engine::script {
	static_assert(static_cast<uint32_t>(DATA_MODEL.Id) == ecs::SparseSet::NO_INDEX);

	namespace {
		const DataModelAttributes::Entry *EntryOf(const ecs::Store &store, core::Name name) {
			const auto *held = store.Resource<DataModelAttributes>();
			if (held == nullptr) return nullptr;
			const auto found = std::ranges::find(held->Entries, name, &DataModelAttributes::Entry::Name);
			return found == held->Entries.end() ? nullptr : &*found;
		}

		void WriteDataModelAttributes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *held = static_cast<const DataModelAttributes *>(source);
			for (size_t index = 0; index < count; index++) {
				const auto live = std::ranges::count_if(held[index].Entries, [](const auto &entry) {
					return entry.Value.Type != ecs::PropertyType::Opaque;
				});
				writer.WriteUInt32(static_cast<uint32_t>(live));
				for (const DataModelAttributes::Entry &entry : held[index].Entries) {
					if (entry.Value.Type == ecs::PropertyType::Opaque) continue;
					writer.WriteString(entry.Name.Text());
					ecs::WriteAttributeValue(writer, entry.Value);
				}
			}
		}

		void ReadDataModelAttributes(core::ByteReader &reader, void *destination, size_t count) {
			auto *held = static_cast<DataModelAttributes *>(destination);
			for (size_t index = 0; index < count; index++) {
				DataModelAttributes read;
				const uint32_t entries = reader.ReadUInt32();
				for (uint32_t entry = 0; entry < entries && !reader.Failed(); entry++) {
					const core::Name name(reader.ReadString());
					ecs::AttributeValue value = ecs::ReadAttributeValue(reader);
					if (reader.Failed()) break;
					read.Entries.push_back({name, std::move(value), ++read.Revision});
				}
				held[index] = std::move(read);
			}
		}
	}

	bool DataModelIsA(std::string_view className) {
		return className == DATA_MODEL_CLASS || className == "ServiceProvider" || className == "Instance";
	}

	bool UnderDataModel(const ecs::Store &store, ecs::Entity instance) {
		if (!store.Alive(instance)) return false;
		ecs::Entity root = instance;
		for (ecs::Entity above = store.ParentOf(root); above != ecs::NULL_ENTITY;
			 above = store.ParentOf(root))
			root = above;
		return IsGameService(store, root);
	}

	bool IsScriptDescendantOf(const ecs::Store &store, ecs::Entity instance, ecs::Entity ancestor) {
		return ancestor == DATA_MODEL ? UnderDataModel(store, instance)
									  : store.IsDescendantOf(instance, ancestor);
	}

	void RegisterDataModelComponents() {
		ecs::Components::Register<DataModelAttributes>(
			"script.DataModelAttributes", WriteDataModelAttributes, ReadDataModelAttributes
		);
	}

	bool ReadScriptAttribute(
		const ecs::Store &store, ecs::Entity instance, core::Name name, ecs::AttributeValue &out
	) {
		if (instance != DATA_MODEL) return ecs::GetAttribute(store, instance, name, out);
		const DataModelAttributes::Entry *entry = EntryOf(store, name);
		if (entry == nullptr || entry->Value.Type == ecs::PropertyType::Opaque) return false;
		out = entry->Value;
		return true;
	}

	bool WriteScriptAttribute(
		ecs::Store &store, ecs::Entity instance, core::Name name, const ecs::AttributeValue &value
	) {
		if (instance != DATA_MODEL) return ecs::SetAttribute(store, instance, name, value);
		const bool removing = value.Type == ecs::PropertyType::Opaque;
		if (!name.IsValid() || (!removing && !ecs::AttributeTypeAllowed(value.Type))) return false;
		if (removing && EntryOf(store, name) == nullptr) return true;
		if (store.Resource<DataModelAttributes>() == nullptr) store.SetResource(DataModelAttributes{});
		auto *held = store.ResourceMutable<DataModelAttributes>();
		if (held == nullptr) return false;
		const uint64_t revision = ++held->Revision;
		const auto found = std::ranges::find(held->Entries, name, &DataModelAttributes::Entry::Name);
		if (found == held->Entries.end()) {
			held->Entries.push_back({name, value, revision});
		} else {
			found->Value = value;
			found->Revision = revision;
		}
		return true;
	}

	std::vector<core::Name> ScriptAttributeNames(const ecs::Store &store, ecs::Entity instance) {
		if (instance != DATA_MODEL) return ecs::AttributeNames(store, instance);
		std::vector<core::Name> names;
		if (const auto *held = store.Resource<DataModelAttributes>()) {
			for (const DataModelAttributes::Entry &entry : held->Entries)
				if (entry.Value.Type != ecs::PropertyType::Opaque) names.push_back(entry.Name);
		}
		std::ranges::sort(names, {}, [](core::Name name) { return name.Text(); });
		return names;
	}

	uint64_t ScriptAttributeRevision(const ecs::Store &store, ecs::Entity instance, core::Name name) {
		if (instance != DATA_MODEL) return ecs::AttributeRevision(store, instance, name);
		const DataModelAttributes::Entry *entry = EntryOf(store, name);
		return entry == nullptr ? 0 : entry->Revision;
	}

	uint64_t DataModelAttributesRevision(const ecs::Store &store) {
		const auto *held = store.Resource<DataModelAttributes>();
		return held == nullptr ? 0 : held->Revision;
	}
}
