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
		engine::game::PropertyValue before;
		if (property == nullptr || !engine::game::ReadProperty(store, instance, *property, before) ||
			engine::game::ValuesEqual(before, after) ||
			!engine::game::WriteAuthoredProperty(store, instance, *property, after))
			return false;
		commands.RecordProperty(world, instance, key, before, after, description);
		return true;
	}
}
