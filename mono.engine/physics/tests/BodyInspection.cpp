// What debug views read of bodies and contacts: every moving body whether or not
// anything touches it, and which way and how hard each contact pushed.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyInspection.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.physics.bodyinspection")
TEST_DEPENDS("engine.physics.contactreports")

using namespace engine;
using Catch::Approx;
using core::Name;
using core::Vector3;
using ecs::Entity;

namespace {
	struct World {
		ecs::Store Store{"physics.bodyinspection"};
		ecs::Scheduler Scheduler;
		Entity Workspace;

		World() {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Scheduler);
			scene::InstallServices(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Workspace = scene::WorkspaceOf(Store);
		}

		Entity Box(const Vector3 &at, const Vector3 &size, float mass, bool anchored) {
			const Entity part = scene::MakePart(
				Store, {.Frame = core::CFrame{at}, .Size = size, .Simulated = !anchored}
			);
			Store.GetMutable<scene::RigidBody>(part)->Mass = mass;
			REQUIRE(Store.SetParent(part, Workspace));
			return part;
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Scheduler.Tick(Store, 1.0f / 60.0f);
		}
	};
}

TEST_CASE("a falling, a welded and a sleeping body all have their mass read", "[physics][bodyinspection]") {
	World world;
	(void)world.Box({0, -0.5f, 0}, {40, 1, 40}, 1, true);
	const Entity falling = world.Box({10, 50, 0}, {1, 1, 1}, 6, false);
	const Entity left = world.Box({0, 50, 0}, {1, 1, 1}, 2, false);
	const Entity right = world.Box({2, 50, 0}, {1, 1, 1}, 2, false);
	const Entity weld = world.Store.CreateInstance(ecs::Classes::Find(Name("WeldConstraint")), "Weld");
	world.Store.Set(weld, scene::WeldConstraint{left, right});
	REQUIRE(world.Store.SetParent(weld, left));
	const Entity resting = world.Box({-10, 0.5f, 0}, {1, 1, 1}, 3, false);

	// Before any step nothing is known to be welded.
	CHECK(physics::InspectBodyMasses(world.Store).size() == 4);

	world.Run(3);
	const physics::PhysicsWorld &physics = *world.Store.Resource<physics::PhysicsWorld>();
	for (const physics::SolverBody &body : physics.Bodies())
		CHECK(body.Owner != falling);
	auto rows = physics::InspectBodyMasses(world.Store);
	REQUIRE(rows.size() == 3);
	const auto find = [&](Entity root) {
		for (const physics::BodyMass &row : rows)
			if (row.Root == root) return row;
		FAIL("no such body");
		return physics::BodyMass{};
	};
	// A one metre cube: m / 6 about each axis.
	const physics::BodyMass alone = find(falling);
	CHECK(alone.Mass == Approx(6));
	CHECK(alone.Parts == 1);
	CHECK(alone.Centre.X == Approx(10));
	CHECK(alone.Inertia[0] == Approx(1));
	CHECK(alone.Turns);
	// Two of them a metre each side of the middle: the same about X, and
	// 2 m d^2 more about Y and Z.
	const physics::BodyMass pair = find(physics.RigidAssemblyRoot(left));
	CHECK(pair.Parts == 2);
	CHECK(pair.Mass == Approx(4));
	CHECK(pair.Centre.X == Approx(1));
	CHECK(pair.Inertia[0] == Approx(4.0f / 6.0f));
	CHECK(pair.Inertia[1] == Approx(4.0f / 6.0f + 4.0f));

	// Asleep and out of the solver, the resting one is still there.
	for (int tick = 0; tick < 300 && !physics.Sleeping(resting); tick++)
		world.Run(1);
	REQUIRE(physics.Sleeping(resting));
	rows = physics::InspectBodyMasses(world.Store);
	CHECK(find(resting).Mass == Approx(3));
}

TEST_CASE("a contact's push says how hard, which way and between what", "[physics][bodyinspection]") {
	World world;
	const Entity floor = world.Box({0, -0.5f, 0}, {60, 1, 60}, 1, true);
	const Entity crate = world.Box({0, 0.5f, 0}, {1, 1, 1}, 10, false);
	world.Store.GetMutable<scene::Surface>(floor)->Material = Name("Ice");
	world.Store.GetMutable<scene::Surface>(crate)->Material = Name("Wood");
	world.Run(5);
	const physics::PhysicsWorld &physics = *world.Store.Resource<physics::PhysicsWorld>();

	// The push on the crate, whichever side of the pair it is.
	const auto onCrate = [&] {
		Vector3 total;
		const auto manifolds = physics.Manifolds();
		const auto pushes = physics::InspectContactPushes(physics, 100);
		REQUIRE(pushes.size() == manifolds.size());
		for (size_t at = 0; at < manifolds.size(); at++)
			for (const Vector3 &point : pushes[at].Points)
				total = total + (manifolds[at].B == crate ? point : point * -1.0f);
		return total;
	};
	REQUIRE(physics.Manifolds().size() == 1);
	const physics::ContactPush push = physics::InspectContactPushes(physics, 1)[0];
	const bool first = physics.Manifolds()[0].A == floor;
	CHECK((first ? push.MaterialA : push.MaterialB) == Name("Ice"));
	CHECK((first ? push.MaterialB : push.MaterialA) == Name("Wood"));
	// What holds ten kilograms up for a sixtieth of a second.
	CHECK(push.Normal == Approx(10.0f * 9.81f / 60.0f).epsilon(0.1f));
	CHECK(onCrate().Y == Approx(push.Normal).epsilon(0.01f));
	CHECK(push.StaticFriction >= push.DynamicFriction);
	CHECK(physics::InspectContactPushes(physics, 0).empty());

	// Sliding, the friction points back the way it came.
	REQUIRE(physics::SetLinearVelocity(world.Store, crate, {6, 0, 0}));
	world.Run(2);
	CHECK(onCrate().X < -0.01f);
	CHECK(physics::InspectContactPushes(physics, 1)[0].Friction > 0.01f);

	// A trigger is touched and pushes nothing.
	world.Store.GetMutable<scene::Collider>(floor)->Trigger = true;
	world.Run(1);
	for (const physics::ContactPush &row : physics::InspectContactPushes(physics, 100))
		CHECK(row.Normal == 0.0f);
}
