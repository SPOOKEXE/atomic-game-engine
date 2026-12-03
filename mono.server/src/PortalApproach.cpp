#include <server/PortalApproach.hpp>

namespace server {

	std::optional<ApproachCrossing> NearestApproach(
		const engine::core::Vector3 &eye,
		std::string_view source,
		std::span<const engine::scene::PortalSeam> seams,
		std::span<const ApproachMouth> mouths
	) {
		using namespace engine;
		std::optional<ApproachCrossing> nearest;
		float nearestDistance = PORTAL_APPROACH_DISTANCE;
		for (const scene::PortalSeam &seam : seams) {
			if (!seam.Crosses || !seam.DestinationWorld.IsValid() || seam.PanePath.empty() || seam.FarPath.empty())
				continue;
			const float distance = (seam.Centre - eye).Magnitude();
			if (distance >= nearestDistance) continue;
			nearestDistance = distance;
			nearest = ApproachCrossing{
				std::string(source) + "/" + seam.PanePath + "|" + seam.FarPath,
				std::string(seam.DestinationWorld.Text()),
				scene::SeamMapping(seam),
			};
		}
		for (const ApproachMouth &mouth : mouths) {
			if (mouth.MouthPath.empty() || mouth.StandInPath.empty() || !mouth.Route.DestinationWorld.IsValid())
				continue;
			const float distance = (mouth.Route.MouthFrame.Position - eye).Magnitude() - mouth.Route.Reach;
			if (distance >= nearestDistance) continue;
			nearestDistance = distance;
			ApproachCrossing crossing;
			crossing.Route = std::string(source) + "/wormhole:" + mouth.MouthPath + "|" + mouth.StandInPath;
			crossing.Destination = std::string(mouth.Route.DestinationWorld.Text());
			// The stand-in is placed where the far mouth is.
			crossing.Through.Frame = (mouth.Route.StandInFrame * mouth.Route.MouthFrame.Inverse()).Orthonormalize();
			crossing.Through.Origin = {};
			crossing.Through.Scale = 1.0f;
			nearest = std::move(crossing);
		}
		return nearest;
	}
}
