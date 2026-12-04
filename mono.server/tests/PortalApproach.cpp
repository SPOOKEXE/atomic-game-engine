// The crossing a server approaches early for a player: a wormhole mouth's
// interest is a sphere around it, reached from every side, and the nearest
// mouth within reach wins.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <server/PortalApproach.hpp>
#include <vector>

TEST_SUITE_ID("server.portalapproach")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;

namespace {
	server::ApproachMouth Mouth(Vector3 at, float reach) {
		server::ApproachMouth mouth;
		mouth.Route.MouthFrame = CFrame{at};
		mouth.Route.StandInFrame = CFrame{at + Vector3{0.0f, 0.0f, 500.0f}};
		mouth.Route.Reach = reach;
		mouth.Route.DestinationWorld = Name("approach.far");
		mouth.MouthPath = "Workspace.Mouth";
		mouth.StandInPath = "Workspace.StandIn";
		return mouth;
	}
}

TEST_CASE(
	"a wormhole mouth is approached from any side within a sphere around its lens", "[server][wormhole]"
) {
	const float reach = 6.0f;
	const std::vector<server::ApproachMouth> mouths{Mouth({10.0f, 0.0f, 0.0f}, reach)};
	const float edge = reach + server::PORTAL_APPROACH_DISTANCE;
	for (const Vector3 direction :
		 {Vector3{1, 0, 0}, Vector3{-1, 0, 0}, Vector3{0, 1, 0}, Vector3{0, 0, -1}}) {
		INFO(direction.X << "," << direction.Y << "," << direction.Z);
		const auto inside = server::NearestApproach(
			Vector3{10.0f, 0.0f, 0.0f} + direction * (edge - 0.5f), "approach.near", mouths
		);
		REQUIRE(inside);
		CHECK(inside->Route == "approach.near/wormhole:Workspace.Mouth|Workspace.StandIn");
		CHECK(inside->Destination == "approach.far");
		CHECK((inside->Through.Frame.Position - Vector3{0.0f, 0.0f, 500.0f}).Magnitude() < 1e-4f);
		CHECK_FALSE(
			server::NearestApproach(
				Vector3{10.0f, 0.0f, 0.0f} + direction * (edge + 0.5f), "approach.near", mouths
			)
		);
	}
}

TEST_CASE("the nearest mouth wins, measured from its lens edge", "[server][wormhole]") {
	// The farther mouth has the larger lens, so its edge is nearer.
	std::vector<server::ApproachMouth> mouths{
		Mouth({20.0f, 0.0f, 0.0f}, 1.0f), Mouth({12.0f, 0.0f, 0.0f}, 9.0f)
	};
	mouths[0].Route.DestinationWorld = Name("approach.small");
	mouths[0].MouthPath = "Workspace.Small";
	mouths[1].Route.MouthFrame = CFrame{Vector3{-12.0f, 0.0f, 0.0f}};
	const auto chosen = server::NearestApproach({5.0f, 0.0f, 0.0f}, "approach.near", mouths);
	REQUIRE(chosen);
	CHECK(chosen->Destination == "approach.far");
	// A mouth with no stand-in path is never approached.
	mouths[1].StandInPath.clear();
	const auto other = server::NearestApproach({5.0f, 0.0f, 0.0f}, "approach.near", mouths);
	REQUIRE(other);
	CHECK(other->Route == "approach.near/wormhole:Workspace.Small|Workspace.StandIn");
}
