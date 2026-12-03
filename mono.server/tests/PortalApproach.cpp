// The crossing a server approaches early for a player: a wormhole mouth's
// interest is a sphere around it, reached from every side, and the nearest
// crossing within reach wins over a portal pane.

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

TEST_CASE("a wormhole mouth is approached from any side within a sphere around its lens", "[server][wormhole]") {
	const float reach = 6.0f;
	const std::vector<server::ApproachMouth> mouths{Mouth({10.0f, 0.0f, 0.0f}, reach)};
	const float edge = reach + server::PORTAL_APPROACH_DISTANCE;
	for (const Vector3 direction : {Vector3{1, 0, 0}, Vector3{-1, 0, 0}, Vector3{0, 1, 0}, Vector3{0, 0, -1}}) {
		INFO(direction.X << "," << direction.Y << "," << direction.Z);
		const auto inside = server::NearestApproach(
			Vector3{10.0f, 0.0f, 0.0f} + direction * (edge - 0.5f), "approach.near", {}, mouths
		);
		REQUIRE(inside);
		CHECK(inside->Route == "approach.near/wormhole:Workspace.Mouth|Workspace.StandIn");
		CHECK(inside->Destination == "approach.far");
		CHECK((inside->Through.Frame.Position - Vector3{0.0f, 0.0f, 500.0f}).Magnitude() < 1e-4f);
		CHECK_FALSE(server::NearestApproach(
			Vector3{10.0f, 0.0f, 0.0f} + direction * (edge + 0.5f), "approach.near", {}, mouths
		));
	}
}

TEST_CASE("the nearest crossing wins, measured from a mouth's lens edge", "[server][wormhole]") {
	engine::scene::PortalSeam seam;
	seam.Crosses = true;
	seam.DestinationWorld = Name("approach.portal");
	seam.PanePath = "Workspace.Pane";
	seam.FarPath = "Workspace.Far";
	seam.Centre = {0.0f, 0.0f, 0.0f};
	const std::vector<engine::scene::PortalSeam> seams{seam};
	// A large mouth whose centre is farther than the pane but whose lens edge is nearer.
	const std::vector<server::ApproachMouth> mouths{Mouth({12.0f, 0.0f, 0.0f}, 9.0f)};
	const auto chosen = server::NearestApproach({5.0f, 0.0f, 0.0f}, "approach.near", seams, mouths);
	REQUIRE(chosen);
	CHECK(chosen->Destination == "approach.far");
	// A mouth with no stand-in path is never approached.
	std::vector<server::ApproachMouth> unnamed = mouths;
	unnamed[0].StandInPath.clear();
	const auto portal = server::NearestApproach({5.0f, 0.0f, 0.0f}, "approach.near", seams, unnamed);
	REQUIRE(portal);
	CHECK(portal->Route == "approach.near/Workspace.Pane|Workspace.Far");
}
