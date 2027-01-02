#pragma once

// Authored writes that undo knows about, for panels that edit the world outside
// the Properties panel.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/game/Values.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
	struct PropertyDescriptor;
}

namespace studio {
	class CommandLog;

	// Writes one property as an author would, and records it. Called inside
	// `Universe::Enter` while a recording is open.
	//
	// @return False when it holds that already or will not take it.
	bool WriteRecorded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		std::string_view name,
		const engine::game::PropertyValue &after,
		const char *description,
		CommandLog &commands
	);

	// The same for a property the caller has found, for authored edits and for those of a client's
	// view, which undo does not know. A choice that fills in several other properties, such as
	// `Lighting.RaytraceProfile`, is recorded as those: its own old value could not bring them back.
	//
	// @param commands Where to record it, or null.
	// @return Whether anything changed.
	bool WriteRecorded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		const engine::ecs::PropertyDescriptor &property,
		const engine::game::PropertyValue &value,
		const std::string &description,
		CommandLog *commands
	);

	// A component's registered bytes, as `CommandLog::RecordComponent` takes them.
	template <class T> std::vector<std::byte> ComponentBytes(const T &value) {
		const engine::ecs::TypeDescriptor &type =
			engine::ecs::Components::Describe(engine::ecs::Components::Of<T>());
		engine::core::ByteWriter writer;
		type.Write(writer, &value, 1);
		return writer.TakeBytes();
	}
}
