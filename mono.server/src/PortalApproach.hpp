#pragma once

// Which cross-world crossing a player is about to take, so the server can
// approach its destination world early.
//
// A wormhole mouth is reachable from every side, so its interest is a sphere:
// the approach distance from the edge of its lens sphere
// (`scene::WormholeRoute::Reach`). The nearest mouth within reach wins.

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/portals/PortalTransform.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace server {

	// How near a player's eye must be to a mouth's lens sphere for its
	// destination to be approached.
	inline constexpr float PORTAL_APPROACH_DISTANCE = 20.0f;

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

	// The nearest crossing an eye in world `source` is within reach of, or none.
	std::optional<ApproachCrossing> NearestApproach(
		const engine::core::Vector3 &eye, std::string_view source, std::span<const ApproachMouth> mouths
	);
}
