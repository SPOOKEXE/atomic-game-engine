#pragma once

// What the World Streaming panel remembers between frames. Cells, residency
// and rings are read from the world each frame it is open.

#include "StreamedWorlds.hpp"
#include "StreamingCells.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/world/CellGrid.hpp>

#include <map>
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
		std::optional<StreamingPortalCost> Portals;
		// A bake or a comparison under way, and the world it is of.
		std::optional<WorldBake> Bake;
		std::optional<WorldProxyBake> ProxyBake;
		// Whether proxies are to be baked as soon as nothing else is.
		bool WantsProxies = false;
		engine::world::WorldId BakeWorld;
		// What the last one found, and the world and edit history it read.
		std::map<engine::world::CellCoordinate, CellBakeNote> Notes;
		engine::world::WorldId NotesWorld;
		uint64_t NotesHistory = 0;
		// Cells of a running world kept under an edit.
		EditedCells Edited;
		// The store and the declarations the membership was last worked out for.
		uint64_t MemberWorld = 0;
		uint64_t MemberVersion = 0;
		// What the edit viewport draws in place of the cells, and the store and
		// declarations it was last set for.
		StandInPreview Preview = StandInPreview::Cells;
		StandInPreview Previewed = StandInPreview::Cells;
		engine::world::WorldId PreviewWorld;
		uint64_t PreviewVersion = 0;
		std::string Status;

		static constexpr size_t PATH_POINTS = 4096;
	};
}
