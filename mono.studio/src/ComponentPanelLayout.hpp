#pragma once

// Which rows the Components panel has for one instance.
//
// This holds what classes and component definitions declare and no value of the world.
// Finding the rows matches every property of the class against every attached component,
// which is too much to do on each frame.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/ComponentId.hpp>
#include <engine/ecs/Store.hpp>

#include <cstdint>
#include <vector>

namespace studio {
	struct ComponentPanelLayout {
		// The components the instance holds, in the order the panel shows them.
		std::vector<engine::ecs::ComponentId> Attached;
		// For each of `Attached`, the places in `Store::PropertiesOf` that read it.
		std::vector<std::vector<uint32_t>> Properties;
		// What the panel's "Add component" list offers.
		std::vector<engine::ecs::ComponentId> Attachable;
		// Whether an attached component has a field marked for the quick-tuning rows.
		bool HasExposedFields = false;

		// Makes the lists those of `instance`. Does nothing while its class, its set of
		// components and all definitions are the same.
		void Refresh(const engine::ecs::Store &store, engine::ecs::Entity instance);

	  private:
		engine::ecs::ClassId Class;
		uint64_t ClassesRevision = 0;
		uint64_t SchemasRevision = 0;
	};
}
