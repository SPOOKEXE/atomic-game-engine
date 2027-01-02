#include "TextValues.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/world/World.hpp>

#include <studio/Commands.hpp>
#include <utility>

namespace studio {
	bool WriteTextValue(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		CommandLog &commands,
		std::string description,
		std::string text,
		bool &changed
	) {
		using engine::core::Name;
		changed = false;
		const engine::ecs::PropertyDescriptor *value = nullptr;
		for (const auto &property : store.PropertiesOf(instance))
			if (property.Name == Name("Value")) value = &property;
		engine::game::PropertyValue before;
		engine::game::PropertyValue after;
		after.Type = engine::ecs::PropertyType::String;
		after.String = std::move(text);
		if (value == nullptr || !engine::game::ReadProperty(store, instance, *value, before)) return false;
		if (engine::game::ValuesEqual(before, after)) return true;
		if (!engine::game::WriteAuthoredProperty(store, instance, *value, after)) return false;
		commands.RecordProperty(world, instance, Name("Value"), before, after, std::move(description));
		changed = true;
		return true;
	}
}
