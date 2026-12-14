#pragma once

// What the Physics Settings panel remembers between frames. The tables it edits
// are always read from the world.

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace studio {
	struct PhysicsSettingsPanel {
		// The name being typed into a row, and which row of the open tab.
		std::string Draft;
		int DraftRow = -1;

		std::string NewGroup;
		std::string NewSurface;

		// The number being dragged, by widget id: the world keeps the old value
		// until the drag ends, so one drag is one undo step.
		uint32_t DragId = 0;
		float DragValue = 0.0f;

		// The two sides the contact rules tab resolves, by material and group.
		engine::core::Name PairMaterial[2];
		engine::core::Name PairGroup[2];

		std::string Status;

		// How many colliders are in each group and how many parts name each
		// material, kept while neither changed.
		std::unordered_map<engine::core::Name, size_t> Members;
		std::unordered_map<engine::core::Name, size_t> Materials;
		uint64_t Store = 0;
		uint64_t Version = 0;
	};
}
