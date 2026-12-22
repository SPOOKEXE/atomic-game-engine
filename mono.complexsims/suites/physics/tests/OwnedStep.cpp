// A client stepping the car its player owns: that car moves and nothing else
// does, its own claim coming back changes nothing, and the server overruling it
// does.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/OwnedStep.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.physics.owned-step")
TEST_DEPENDS("engine.physics.owned-state")

using namespace engine;
using Catch::Approx;
using core::Vector3;
using physics::testing::Car;
using physics::testing::VehicleWorld;

namespace {
	// Whether every row of `part` is what it was.
	bool Kept(
		const ecs::Store &store, ecs::Entity part, const scene::Transform &placed, const scene::Motion &moving
	) {
		const scene::Transform &now = *store.Get<scene::Transform>(part);
		const scene::Motion *still = store.Get<scene::Motion>(part);
		return now.Frame.Position == placed.Frame.Position &&
			   now.Frame.QuaternionW == placed.Frame.QuaternionW &&
			   (still == nullptr || (still->Linear == moving.Linear && still->Angular == moving.Angular));
	}
}

TEST_CASE("a client steps what its player owns and gives way to the server", "[physics][owned-step]") {
	VehicleWorld world(60.0f);
	const Car mine = world.Build({0, 0, 0});
	const Car theirs = world.Build({10, 0, 0});
	world.Run(1.0f);
	const ecs::Entity crate = world.Box({-10, 5, 0}, {0.5f, 0.5f, 0.5f}, 10.0f);
	const ecs::Entity ada = scene::AddPlayer(world.Store, "Ada");
	REQUIRE(scene::SetNetworkOwner(world.Store, mine.Chassis, ada));
	// A character's root is the server's to place even when its player owns it.
	const ecs::Entity root = world.Box({-14, 5, 0}, {0.5f, 0.5f, 0.5f}, 10.0f);
	world.Store.Set(root, scene::CharacterRoot{});
	world.Store.Set(root, scene::NetworkOwner{ada});
	// A replica holds no `WheelState`; a wheel without one would not roll.
	for (const ecs::Entity joint : mine.Joints)
		world.Store.Remove<scene::WheelState>(joint);
	scene::PrepareGravity(world.Store);
	const std::vector<ecs::Entity> parts = scene::ConstrainedAssembly(world.Store, mine.Chassis);
	REQUIRE(parts.size() == 5);
	for (const ecs::Entity part : parts)
		world.Store.Set(part, scene::Motion{{0, 0, -6}, {}});

	std::vector<ecs::Entity> others{crate, root, theirs.Chassis};
	others.insert(others.end(), theirs.Wheels.begin(), theirs.Wheels.end());
	std::vector<scene::Transform> placed;
	std::vector<scene::Motion> moving;
	for (const ecs::Entity other : others) {
		placed.push_back(*world.Store.Get<scene::Transform>(other));
		const scene::Motion *had = world.Store.Get<scene::Motion>(other);
		moving.push_back(had == nullptr ? scene::Motion{} : *had);
	}

	physics::OwnedStep state;
	const auto tick = [&](ecs::Entity player = ecs::NULL_ENTITY) {
		world.Store.AdvanceTick(world.Delta);
		return physics::StepOwned(world.Store, state, player == ecs::NULL_ENTITY ? ada : player, {});
	};

	// Only the owned car rolls on; the other car and the crate in the air stay.
	const float start = world.Frame(mine.Chassis).Position.Z;
	for (int step = 0; step < 30; step++) {
		const std::span<const ecs::Entity> stepped = tick();
		REQUIRE(stepped.size() == 5);
		CHECK(std::equal(stepped.begin(), stepped.end(), parts.begin(), parts.end()));
	}
	const float rolled = world.Frame(mine.Chassis).Position.Z;
	CHECK(rolled < start - 1.5f);
	CHECK(world.Frame(mine.Chassis).Position.Y == Approx(0.8f).margin(0.1f));
	CHECK(world.Wheel(mine, 2).Ground == world.Floor);
	for (size_t at = 0; at < others.size(); at++)
		CHECK(Kept(world.Store, others[at], placed[at], moving[at]));
	CHECK(state.Corrections == 0);

	// Its own claim coming back, a few ticks old, is not followed.
	const ecs::Entity chassis = mine.Chassis;
	const scene::Transform now = *world.Store.Get<scene::Transform>(chassis);
	const scene::Motion pace = *world.Store.Get<scene::Motion>(chassis);
	scene::Transform echo = now;
	echo.Frame.Position.Z += 0.3f;
	world.Store.Set(chassis, echo);
	tick();
	CHECK(world.Frame(chassis).Position.Z < now.Frame.Position.Z);
	CHECK(
		world.Frame(chassis).Position.Z ==
		Approx(now.Frame.Position.Z + pace.Linear.Z * world.Delta).margin(0.05f)
	);
	CHECK(state.Corrections == 0);

	// The server putting the car somewhere it never was is followed, the whole
	// car with it.
	for (const ecs::Entity part : parts) {
		scene::Transform moved = *world.Store.Get<scene::Transform>(part);
		moved.Frame.Position.X += 6.0f;
		world.Store.Set(part, moved);
	}
	tick();
	CHECK(state.Corrections == 1);
	CHECK(world.Frame(chassis).Position.X == Approx(6.0f).margin(0.1f));
	CHECK(world.Frame(mine.Wheels[0]).Position.X == Approx(6.0f - 1.1f).margin(0.1f));
	tick();
	CHECK(state.Corrections == 1);

	// Given back to the server, nothing here moves it.
	REQUIRE(scene::SetNetworkOwner(world.Store, chassis, ecs::NULL_ENTITY));
	const scene::Transform left = *world.Store.Get<scene::Transform>(chassis);
	CHECK(tick().empty());
	CHECK(Kept(world.Store, chassis, left, *world.Store.Get<scene::Motion>(chassis)));

	// The world's own step still moves everything: nothing stayed parked.
	world.Run(0.5f);
	CHECK(world.Frame(crate).Position.Y < 4.0f);
}
