#pragma once

// Which cross-world crossing a player is about to take, so the server can
// approach its destination world early.
//
// A planar portal is reached through its pane, so its reach is a distance from
// the pane's centre. A wormhole mouth is reachable from every side, so its
// interest is a sphere: the approach distance from the edge of its lens sphere
// (`scene::WormholeRoute::Reach`). The nearest crossing within reach wins.

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace server {

	// How near a player's eye must be to a crossing for its destination to be
	// approached: from a portal pane's centre, or from a mouth's lens sphere.
	inline constexpr float PORTAL_APPROACH_DISTANCE = 20.0f;

	// A cross-world mouth with the instance paths the approach route names.
	struct ApproachMouth {
		engine::scene::WormholeRoute Route;
		std::string MouthPath;
		std::string StandInPath;
	};

	// The crossing an approach is opened for.
	struct ApproachCrossing {
		// `<source>/<pane>|<far>` for a portal, `<source>/wormhole:<mouth>|<stand-in>` for a mouth.
		std::string Route;
		std::string Destination;
		// Source to destination: the seam mapping, or the stand-in over the mouth.
		engine::scene::SeamTransform Through;
	};

	// The nearest crossing an eye in world `source` is within reach of, or none.
	std::optional<ApproachCrossing> NearestApproach(
		const engine::core::Vector3 &eye,
		std::string_view source,
		std::span<const engine::scene::PortalSeam> seams,
		std::span<const ApproachMouth> mouths
	);
}
