#include "RecordedWrite.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>

#include <studio/Commands.hpp>

namespace studio {
	bool WriteRecorded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		std::string_view name,
		const engine::game::PropertyValue &after,
		const char *description,
		CommandLog &commands
	) {
		const engine::core::Name key(name);
		const engine::ecs::PropertyDescriptor *property = nullptr;
		for (const auto &candidate : store.PropertiesOf(instance))
			if (candidate.Name == key) property = &candidate;
		return property != nullptr &&
			   WriteRecorded(store, world, instance, *property, after, description, &commands);
	}

	bool WriteRecorded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		const engine::ecs::PropertyDescriptor &property,
		const engine::game::PropertyValue &value,
		const std::string &description,
		CommandLog *commands
	) {
		using engine::ecs::PropertyDescriptor;
		using engine::ecs::PropertyType;
		using engine::game::PropertyValue;
		struct Part {
			const PropertyDescriptor *Property;
			PropertyValue Before;
		};
		std::vector<Part> parts;
		const auto keep = [&](const PropertyDescriptor &part) {
			PropertyValue before;
			if (engine::game::ReadProperty(store, instance, part, before))
				parts.push_back({&part, std::move(before)});
		};
		// What a document leaves out is in the properties it writes for the same components.
		if (!property.DocumentWritable && property.Writes != nullptr &&
			(property.Type == PropertyType::Enum || property.Type == PropertyType::Name))
			for (const PropertyDescriptor &part : store.PropertiesOf(instance))
				if (part.DocumentWritable && part.Writable && part.Writes == property.Writes &&
					part.Type != PropertyType::Opaque)
					keep(part);
		const size_t filled = parts.size();
		keep(property);
		if (parts.size() == filled || engine::game::ValuesEqual(parts.back().Before, value) ||
			!engine::game::WriteAuthoredProperty(store, instance, property, value))
			return false;

		bool changed = false;
		for (size_t index = 0; index < parts.size(); index++) {
			// The property itself, unless the ones it filled in say it all.
			if (index == filled && changed) break;
			const Part &part = parts[index];
			PropertyValue after;
			if (!engine::game::ReadProperty(store, instance, *part.Property, after) ||
				engine::game::ValuesEqual(part.Before, after))
				continue;
			changed = true;
			if (commands != nullptr)
				commands->RecordProperty(
					world, instance, part.Property->Name, part.Before, after, description
				);
		}
		return changed;
	}
}
