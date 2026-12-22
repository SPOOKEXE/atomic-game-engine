// Welded parts as one body: what it weighs, how it is pushed, and how it rests.
// Each case runs at every physics rate a world is likely to pick.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.physics.assemblies")

using namespace engine;
using Catch::Approx;

namespace {
	constexpr float RATES[] = {30.0f, 60.0f, 120.0f, 240.0f};

	struct World {
		ecs::Store Store{"physics_assemblies"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;
		float Delta;

		explicit World(float rate) : Delta(1.0f / rate) {
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Systems);
		}

		// A box of `half` extents. A mass of zero anchors it.
		ecs::Entity Box(const core::Vector3 &position, const core::Vector3 &half, float mass) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass(), "Box");
			Store.SetParent(part, Workspace);
			Store.Set(part, scene::Transform{core::CFrame(position)});
			scene::Collider collider = *Store.Get<scene::Collider>(part);
			collider.Extent = half;
			Store.Set(part, collider);
			if (mass > 0.0f) {
				scene::RigidBody body = *Store.Get<scene::RigidBody>(part);
				body.Mass = mass;
				Store.Set(part, body);
				Store.Set(part, scene::Simulated{});
				Store.Set(part, scene::Motion{});
			}
			return part;
		}

		ecs::Entity Weld(ecs::Entity first, ecs::Entity second) {
			const ecs::Entity weld =
				Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Weld");
			Store.SetParent(weld, Workspace);
			Store.Set(weld, scene::WeldConstraint{first, second});
			return weld;
		}

		void Run(float seconds, float gravity) {
			const int steps = static_cast<int>(std::lround(seconds / Delta));
			for (int step = 0; step < steps; step++) {
				Store.Each<scene::Motion>([&](ecs::Entity, scene::Motion &motion) {
					motion.Linear.Y -= gravity * Delta;
				});
				Systems.Tick(Store, Delta);
			}
		}

		const core::CFrame &Frame(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame;
		}
	};
}

TEST_CASE("an impulse on one part moves and turns everything welded to it", "[physics][assemblies]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		World world(rate);
		const ecs::Entity light = world.Box({0, 0, 0}, {0.5f, 0.5f, 0.5f}, 2.0f);
		const ecs::Entity heavy = world.Box({2, 0, 0}, {0.5f, 0.5f, 0.5f}, 6.0f);
		world.Weld(light, heavy);
		world.Run(2.0f * world.Delta, 0.0f);

		// The centre of mass is at x = 1.5 and the moment about z is each box's
		// own m/6 plus 2 * 1.5^2 + 6 * 0.5^2.
		constexpr float MOMENT = 2.0f / 6.0f + 6.0f / 6.0f + 4.5f + 1.5f;
		constexpr float SPIN = 0.5f * 8.0f / MOMENT;
		REQUIRE(physics::ApplyImpulse(world.Store, heavy, {0, 8, 0}));
		world.Run(1.0f, 0.0f);

		const core::CFrame relative = world.Frame(light).ToObjectSpace(world.Frame(heavy));
		CHECK(relative.FuzzyEq(core::CFrame(core::Vector3{2, 0, 0}), 1e-4f));
		const core::Vector3 centre = world.Frame(light).PointToWorldSpace({1.5f, 0, 0});
		CHECK(centre.X == Approx(1.5f).margin(1e-3));
		CHECK(centre.Y == Approx(1.0f).margin(1e-3));
		const core::Vector3 right = world.Frame(light).RightVector();
		CHECK(std::atan2(right.Y, right.X) == Approx(SPIN).margin(2e-3));
		CHECK(physics::AngularVelocity(world.Store, heavy).Z == Approx(SPIN).margin(1e-3));

		// A velocity given to one part is the whole assembly's at once.
		REQUIRE(physics::SetAngularVelocity(world.Store, heavy, {}));
		REQUIRE(physics::SetLinearVelocity(world.Store, heavy, {0, 0, 3}));
		world.Run(2.0f * world.Delta, 0.0f);
		CHECK(physics::LinearVelocity(world.Store, light).Z == Approx(3.0f).margin(1e-3));
		CHECK(physics::LinearVelocity(world.Store, heavy).Z == Approx(3.0f).margin(1e-3));
	}
}

TEST_CASE("a velocity given before the first step speaks for the whole assembly", "[physics][assemblies]") {
	World world(60.0f);
	const ecs::Entity light = world.Box({0, 0, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
	const ecs::Entity heavy = world.Box({0, 2, 0}, {0.5f, 0.5f, 0.5f}, 50.0f);
	world.Weld(light, heavy);
	REQUIRE(physics::SetLinearVelocity(world.Store, light, {4, 0, 0}));
	world.Run(1.0f, 0.0f);
	CHECK(world.Frame(light).Position.X == Approx(4.0f).margin(1e-3));
	CHECK(world.Frame(heavy).Position.X == Approx(4.0f).margin(1e-3));
}

TEST_CASE("an assembly is held, tips and rests by the parts that touch", "[physics][assemblies]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		World world(rate);
		world.Box({0, -0.5f, 0}, {20, 0.5f, 20}, 0.0f);
		// A post under the far end of an overhanging pair: nothing holds the near
		// end but the weld, so the pair has to tip over the post.
		world.Box({3, 1, 0}, {0.5f, 1, 0.5f}, 0.0f);
		const ecs::Entity near = world.Box({1, 2.5f, 0}, {0.5f, 0.5f, 0.5f}, 2.0f);
		const ecs::Entity far = world.Box({3, 2.5f, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
		const ecs::Entity weld = world.Weld(near, far);
		world.Run(0.4f, 9.81f);
		CHECK(world.Frame(near).Position.Y < 2.3f);
		CHECK(world.Frame(near).Position.Y > 1.0f);
		CHECK(world.Frame(far).Position.Y > 2.2f);

		world.Run(8.0f, 9.81f);
		const physics::PhysicsWorld &solved = *world.Store.Resource<physics::PhysicsWorld>();
		const core::CFrame rested = world.Frame(near);
		CHECK(rested.ToObjectSpace(world.Frame(far)).FuzzyEq(core::CFrame(core::Vector3{2, 0, 0}), 1e-4f));
		CHECK(rested.Position.Y < 1.0f);
		CHECK(solved.Sleeping(near));
		CHECK(solved.Sleeping(far));
		CHECK_FALSE(world.Store.Has<scene::Motion>(near));
		CHECK_FALSE(world.Store.Has<scene::Motion>(far));

		// Asleep it stays put, and one touched part wakes both at once.
		world.Run(0.5f, 9.81f);
		CHECK(world.Frame(near).Position == rested.Position);
		REQUIRE(physics::ApplyImpulse(world.Store, far, {0, 30, 0}));
		world.Run(world.Delta, 9.81f);
		CHECK_FALSE(solved.Sleeping(near));
		CHECK(world.Store.Has<scene::Motion>(near));
		CHECK(world.Store.Has<scene::Motion>(far));
		world.Run(0.1f, 9.81f);
		CHECK(world.Frame(far).Position.Y > rested.Position.Y);

		// Without the weld each is a body of its own again.
		world.Store.DestroyInstance(weld);
		world.Run(8.0f, 9.81f);
		CHECK(solved.RigidAssemblyRoot(near) == ecs::NULL_ENTITY);
		CHECK(world.Frame(near).Position.Y == Approx(0.5f).margin(0.01));
	}
}

TEST_CASE("cutting a weld wakes what it held up", "[physics][assemblies]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		World world(rate);
		world.Box({0, -0.5f, 0}, {1, 0.5f, 1}, 0.0f);
		const ecs::Entity resting = world.Box({0, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, 20.0f);
		const ecs::Entity hanging = world.Box({2, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, 1.0f);
		const ecs::Entity weld = world.Weld(resting, hanging);
		world.Run(2.0f, 9.81f);
		REQUIRE(world.Store.Resource<physics::PhysicsWorld>()->Sleeping(hanging));
		CHECK(world.Frame(hanging).Position.Y == Approx(0.5f).margin(0.01));
		world.Store.DestroyInstance(weld);
		world.Run(0.5f, 9.81f);
		CHECK(world.Frame(hanging).Position.Y < -0.5f);
		CHECK(world.Frame(resting).Position.Y == Approx(0.5f).margin(0.01));
	}
}
