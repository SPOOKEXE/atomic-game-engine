#pragma once

// Shared value controls for the property and component inspectors.
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/world/Universe.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace studio {
	class CommandLog;
	// A selection-scoped membership edit. Rename only moves memberships that carry Before.
	struct CollectionTagEdit {
		engine::core::Name Before;
		engine::core::Name After;
		bool Wanted = false;
	};
	bool CanApplyCollectionTagEdit(
		engine::ecs::Store &store,
		std::span<const engine::ecs::Entity> selection,
		const CollectionTagEdit &edit
	);
	bool ApplyCollectionTagEdit(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		std::span<const engine::ecs::Entity> selection,
		const CollectionTagEdit &edit,
		CommandLog *commands
	);
	// Data components the instance's writable structural properties can attach
	// but that it does not hold yet, such as `LODAuto` on a fresh `MeshPart`.
	// Tags are left out: their presence is a behaviour switch with its own property.
	std::vector<engine::ecs::ComponentId>
	AttachableComponents(const engine::ecs::Store &store, engine::ecs::Entity instance);
	// Attaches default storage for `component` to every selected instance that
	// offers it, recording each attach so undo removes it. Returns whether any changed.
	bool AttachComponent(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		std::span<const engine::ecs::Entity> selection,
		engine::ecs::ComponentId component,
		CommandLog *commands
	);
	// Identifies both current and legacy property spellings that configure an
	// automatically generated mesh LOD's retained-triangle fraction.
	bool IsAutomaticLodRatioProperty(std::string_view spelling);
	float StepFor(float value);
	// Picks an instance from the world. A valid `referenceClass` offers only
	// instances of that class, since the property refuses any other.
	bool DrawReference(
		const engine::ecs::Store &store,
		engine::ecs::Entity &reference,
		engine::core::Name referenceClass = {}
	);
	bool DrawTransform(engine::core::CFrame &frame);
	bool DrawSchemaValue(
		const engine::ecs::Store &store,
		const engine::ecs::FieldDescriptor &field,
		engine::game::PropertyValue &value,
		std::string &draft
	);
}
