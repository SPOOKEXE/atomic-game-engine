#pragma once

// Which cross-world crossings a player can see or may be about to take, so the
// server can open their destination worlds to them early.
//
// A wormhole mouth is reachable from every side, so its interest is a sphere:
// the approach distance from the edge of its lens sphere
// (`scene::WormholeRoute::Reach`). The nearest mouths win, one a destination.

#include <engine/core/types/Vector3.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/scene/portals/PortalTransform.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace server {

	// A cross-world mouth with the instance paths the approach route names.
	struct ApproachMouth {
		engine::scene::WormholeRoute Route;
		std::string MouthPath;
		std::string StandInPath;
	};

	// The crossing an approach is opened for.
	struct ApproachCrossing {
		// `<source>/wormhole:<mouth>|<stand-in>`.
		std::string Route;
		std::string Destination;
		// Source to destination: the stand-in over the mouth.
		engine::scene::PortalTransform Through;
	};

	// The crossings an eye in world `source` is within reach of, nearest first:
	// the nearest mouth of each destination, `game::MAX_PORTAL_APPROACHES` at most.
	std::vector<ApproachCrossing> NearestApproaches(
		const engine::core::Vector3 &eye, std::string_view source, std::span<const ApproachMouth> mouths
	);
}
