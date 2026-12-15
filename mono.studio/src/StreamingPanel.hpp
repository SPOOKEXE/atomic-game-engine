#pragma once

// What the World Streaming panel remembers between frames. Cells, residency
// and rings are read from the world each frame it is open.

#include "StreamingCells.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/world/CellGrid.hpp>

#include <optional>
#include <string>
#include <vector>

namespace studio {
	struct StreamingPanel {
		// The cell picked in the table.
		std::optional<engine::world::CellCoordinate> Picked;
		std::string Filter;
		// Problems the last Validate found.
		std::vector<std::string> Issues;
		bool Validated = false;
		// Eye positions taken while recording, at most `PATH_POINTS`.
		std::vector<engine::core::Vector3> Path;
		bool Recording = false;
		std::optional<StreamingBudget> Budget;
		std::string Status;

		static constexpr size_t PATH_POINTS = 4096;
	};
}
