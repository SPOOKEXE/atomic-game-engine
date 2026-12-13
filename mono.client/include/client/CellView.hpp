#pragma once

// What one world's streaming cells need from this client between frames.
//
// @tier client

#include <engine/core/Name.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/world/CellDemand.hpp>

#include <client/ContentResidency.hpp>
#include <cstdint>
#include <limits>
#include <vector>

namespace client {

	// The cells of one world, as this client shows them.
	struct CellView {
		// Builds scenery cells and follows the others.
		engine::game::CellStreamer Streamer{{.Role = engine::game::CellRole::Viewer, .Retry = {}}};
		// What the world and its cells still need of the renderer.
		ContentResidency Residency;
		// The tick the cells were last looked at on.
		uint64_t Tick = std::numeric_limits<uint64_t>::max();
		// The lease list `Residency` was last told.
		uint64_t LeaseRevision = 0;
		// How long content nothing names is kept.
		double GraceSeconds = 0.0;
		// Scratch.
		std::vector<engine::world::InterestSource> Sources;
		std::vector<engine::core::Name> Names;
	};
}
