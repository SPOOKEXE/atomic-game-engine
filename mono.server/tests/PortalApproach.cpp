// The worlds a server opens early to a player: a wormhole mouth's interest is a
// sphere around it, reached from every side, and the nearest mouths win, one a
// destination.

#include "PortalApproach.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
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
	const float edge = reach + engine::game::PORTAL_APPROACH_DISTANCE;
	for (const Vector3 direction :
		 {Vector3{1, 0, 0}, Vector3{-1, 0, 0}, Vector3{0, 1, 0}, Vector3{0, 0, -1}}) {
		INFO(direction.X << "," << direction.Y << "," << direction.Z);
		const auto inside = server::NearestApproaches(
			Vector3{10.0f, 0.0f, 0.0f} + direction * (edge - 0.5f), "approach.near", mouths
		);
		REQUIRE(inside.size() == 1);
		CHECK(inside[0].Route == "approach.near/wormhole:Workspace.Mouth|Workspace.StandIn");
		CHECK(inside[0].Destination == "approach.far");
		CHECK((inside[0].Through.Frame.Position - Vector3{0.0f, 0.0f, 500.0f}).Magnitude() < 1e-4f);
		CHECK(
			server::NearestApproaches(
				Vector3{10.0f, 0.0f, 0.0f} + direction * (edge + 0.5f), "approach.near", mouths
			)
				.empty()
		);
	}
}

TEST_CASE("the nearest mouths win, one a destination, measured from the lens edge", "[server][wormhole]") {
	// The farther mouth has the larger lens, so its edge is nearer.
	std::vector<server::ApproachMouth> mouths{
		Mouth({20.0f, 0.0f, 0.0f}, 1.0f), Mouth({-12.0f, 0.0f, 0.0f}, 9.0f)
	};
	mouths[0].Route.DestinationWorld = Name("approach.small");
	mouths[0].MouthPath = "Workspace.Small";
	const auto from = [&](Vector3 eye) { return server::NearestApproaches(eye, "approach.near", mouths); };
	const auto both = from({5.0f, 0.0f, 0.0f});
	REQUIRE(both.size() == 2);
	CHECK(both[0].Destination == "approach.far");
	CHECK(both[1].Destination == "approach.small");

	// A second mouth to a world already opened only takes its place when nearer.
	mouths.push_back(Mouth({0.0f, 0.0f, 9.0f}, 5.0f));
	mouths[2].MouthPath = "Workspace.Second";
	const auto second = from({5.0f, 0.0f, 0.0f});
	REQUIRE(second.size() == 2);
	CHECK(second[0].Route == "approach.near/wormhole:Workspace.Second|Workspace.StandIn");

	// A mouth with no stand-in path is never approached.
	mouths[1].StandInPath.clear();
	mouths[2].StandInPath.clear();
	const auto other = from({5.0f, 0.0f, 0.0f});
	REQUIRE(other.size() == 1);
	CHECK(other[0].Route == "approach.near/wormhole:Workspace.Small|Workspace.StandIn");

	// More worlds than one player may look into: the nearest are kept.
	mouths.clear();
	for (int index = 0; index < 5; ++index) {
		mouths.push_back(Mouth({float(50 - 10 * index), 0.0f, 0.0f}, 1.0f));
		mouths.back().Route.DestinationWorld = Name("approach.many" + std::to_string(index));
	}
	const auto many = from({});
	REQUIRE(many.size() == engine::game::MAX_PORTAL_APPROACHES);
	CHECK(many[0].Destination == "approach.many4");
	CHECK(many[2].Destination == "approach.many2");
}
