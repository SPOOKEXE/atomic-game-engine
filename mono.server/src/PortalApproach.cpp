#include "PortalApproach.hpp"

#include <algorithm>

namespace server {

	std::vector<ApproachCrossing> NearestApproaches(
		const engine::core::Vector3 &eye, std::string_view source, std::span<const ApproachMouth> mouths
	) {
		using namespace engine;
		struct Near {
			const ApproachMouth *Mouth = nullptr;
			float Distance = 0.0f;
		};
		std::vector<Near> near;
		for (const ApproachMouth &mouth : mouths) {
			if (mouth.MouthPath.empty() || mouth.StandInPath.empty() ||
				!mouth.Route.DestinationWorld.IsValid())
				continue;
			const float distance = (mouth.Route.MouthFrame.Position - eye).Magnitude() - mouth.Route.Reach;
			if (distance >= game::PORTAL_APPROACH_DISTANCE) continue;
			const auto known = std::ranges::find_if(near, [&](const Near &other) {
				return other.Mouth->Route.DestinationWorld == mouth.Route.DestinationWorld;
			});
			if (known == near.end())
				near.push_back({&mouth, distance});
			else if (distance < known->Distance)
				*known = {&mouth, distance};
		}
		std::ranges::stable_sort(near, {}, &Near::Distance);
		if (near.size() > game::MAX_PORTAL_APPROACHES) near.resize(game::MAX_PORTAL_APPROACHES);

		std::vector<ApproachCrossing> crossings;
		for (const Near &found : near) {
			const ApproachMouth &mouth = *found.Mouth;
			ApproachCrossing &crossing = crossings.emplace_back();
			crossing.Route = std::string(source) + "/wormhole:" + mouth.MouthPath + "|" + mouth.StandInPath;
			crossing.Destination = std::string(mouth.Route.DestinationWorld.Text());
			// The stand-in is placed where the far mouth is.
			crossing.Through.Frame =
				(mouth.Route.StandInFrame * mouth.Route.MouthFrame.Inverse()).Orthonormalize();
			crossing.Through.Origin = {};
			crossing.Through.Scale = 1.0f;
		}
		return crossings;
	}
}
