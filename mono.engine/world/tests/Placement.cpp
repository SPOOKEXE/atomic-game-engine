// Which host a world goes to, and when it stops being given one.

#include <engine/testing/Suite.hpp>
#include <engine/world/Placement.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.world.placement")
TEST_TIER("fast")

using engine::core::Name;
using engine::world::CountHostLoss;
using engine::world::DecidePlacement;
using engine::world::Isolation;
using engine::world::PlacementAction;
using engine::world::PlacementHost;
using engine::world::PlacementInputs;

namespace {
	PlacementHost Host(const char *name, uint32_t capacity, uint32_t worlds, float milliseconds = 0.0f) {
		PlacementHost host;
		host.Name = Name(name);
		host.Capacity = capacity;
		host.Worlds = worlds;
		host.Milliseconds = milliseconds;
		return host;
	}
}

TEST_CASE("a world goes to the host with the most room, in any listing order", "[world][placement]") {
	// Half full beats three quarters full, though both have one slot free and
	// the fuller one is cheaper to run.
	std::vector<PlacementHost> hosts = {Host("b", 4, 3, 0.1f), Host("a", 2, 1, 9.0f), Host("full", 1, 1)};
	CHECK(DecidePlacement({}, hosts).Host == Name("a"));
	std::reverse(hosts.begin(), hosts.end());
	CHECK(DecidePlacement({}, hosts).Host == Name("a"));

	// The same share of different capacities is a tie, which the cost of a tick
	// settles, and then the name.
	hosts = {Host("c", 6, 2, 2.0f), Host("b", 3, 1, 1.0f), Host("a", 3, 1, 1.0f)};
	CHECK(DecidePlacement({}, hosts).Host == Name("a"));
	hosts.pop_back();
	CHECK(DecidePlacement({}, hosts).Host == Name("b"));
}

TEST_CASE("a dedicated world shares with nobody", "[world][placement]") {
	PlacementInputs alone;
	alone.IsolationLevel = Isolation::Dedicated;
	CHECK(DecidePlacement(alone, std::vector{Host("busy", 8, 1)}).Action == PlacementAction::Wait);
	CHECK(DecidePlacement(alone, std::vector{Host("busy", 8, 1), Host("idle", 1, 0)}).Host == Name("idle"));

	// And nobody joins it afterwards, whatever its host offered to hold.
	PlacementHost taken = Host("taken", 8, 1);
	taken.Exclusive = true;
	CHECK(DecidePlacement({}, std::vector{taken}).Action == PlacementAction::Wait);
}

TEST_CASE("a world nothing can take is spawned for, or waits", "[world][placement]") {
	PlacementInputs world;
	CHECK(DecidePlacement(world, {}).Action == PlacementAction::Wait);
	world.CanSpawn = true;
	CHECK(DecidePlacement(world, {}).Action == PlacementAction::Spawn);

	// A host with room is always preferred to starting another process.
	const std::vector hosts{Host("roomy", 2, 1)};
	CHECK(DecidePlacement(world, hosts).Action == PlacementAction::Place);
}

TEST_CASE("a world that keeps taking hosts down is kept away, then held down", "[world][placement]") {
	// One loss: an empty host is preferred over an emptier share of a busy one,
	// so nobody shares the next crash. Without one it still goes somewhere.
	PlacementInputs world;
	world.Losses = CountHostLoss(0, 2.0);
	const std::vector hosts{Host("busy", 100, 1), Host("idle", 1, 0)};
	CHECK(DecidePlacement(world, hosts).Host == Name("idle"));
	CHECK(DecidePlacement(world, std::span(hosts).first(1)).Host == Name("busy"));

	world.Losses = CountHostLoss(world.Losses, 2.0);
	CHECK(DecidePlacement(world, hosts).Action == PlacementAction::Place);
	world.Losses = CountHostLoss(world.Losses, 2.0);
	world.CanSpawn = true;
	CHECK(DecidePlacement(world, hosts).Action == PlacementAction::HoldDown);

	// Having settled on the last host, the count starts again.
	CHECK(CountHostLoss(world.Losses, engine::world::SETTLED_SECONDS) == 1);
}
