// Constraint joints: hinges, ropes, springs, limits and drive caps.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.physics.joints")

using namespace engine;

namespace {
	constexpr float STEP_SECONDS = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"physics_joints"};
		ecs::Entity Workspace;

		World() {
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4.0f);
		}

		ecs::Entity Part(const core::Vector3 &position, bool anchored = false) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass(), "Part");
			Store.SetParent(part, Workspace);
			Store.Set(part, scene::Transform{core::CFrame(position)});
			if (!anchored) {
				Store.Set(part, scene::Simulated{});
				Store.Set(part, scene::Motion{});
			}
			return part;
		}

		ecs::Entity Attach(ecs::Entity part, const core::CFrame &frame) {
			const ecs::Entity attachment = Store.CreateInstance(scene::AttachmentClass(), "Attachment");
			Store.SetParent(attachment, part);
			Store.Set(attachment, scene::Attachment{frame, {}});
			return attachment;
		}

		// A constraint of `className` with its prototype row, edited by `edit`.
		template <class Edit>
		ecs::Entity Join(const char *className, ecs::Entity attachment0, ecs::Entity attachment1, Edit edit) {
			const ecs::Entity owner =
				Store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
			Store.SetParent(owner, Workspace);
			scene::Constraint joint = *Store.Get<scene::Constraint>(owner);
			joint.Attachment0 = attachment0;
			joint.Attachment1 = attachment1;
			edit(joint);
			Store.Set(owner, joint);
			return owner;
		}

		// One fixed step: weight, integration, then the joint pass.
		void Step(float gravity) {
			Store.AdvanceTick(STEP_SECONDS);
			Store.Each<scene::Motion>([&](ecs::Entity, scene::Motion &motion) {
				motion.Linear.Y -= gravity * STEP_SECONDS;
			});
			physics::IntegrateMotion(Store);
			physics::Solve(Store);
			physics::Publish(Store);
		}

		core::Vector3 Position(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.Position;
		}
	};

	// Attachment frame whose X axis points along world Z, the hinge axis below.
	core::CFrame AlongZ(const core::Vector3 &position) {
		return core::CFrame(position) *
			   core::CFrame::FromAxisAngle(core::Vector3::YAxis, -std::numbers::pi_v<float> / 2.0f);
	}
}

TEST_CASE("a hinge swings its arm around the hinge axis only", "[physics][joints]") {
	World world;
	const ecs::Entity base = world.Part({0.0f, 0.0f, 0.0f}, true);
	const ecs::Entity arm = world.Part({2.0f, 0.0f, 0.0f});
	world.Join(
		"HingeConstraint",
		world.Attach(base, AlongZ({0.0f, 0.0f, 0.0f})),
		world.Attach(arm, AlongZ({-2.0f, 0.0f, 0.0f})),
		[](scene::Constraint &) {}
	);

	for (int step = 0; step < 30; step++)
		world.Step(9.81f);

	const core::Vector3 position = world.Position(arm);
	CHECK(position.Y < -0.5f);
	CHECK(std::abs(position.Z) < 0.01f);
	CHECK(std::abs(position.Magnitude() - 2.0f) < 0.05f);
	const core::Vector3 spin = world.Store.Get<scene::Motion>(arm)->Angular;
	CHECK(std::abs(spin.Z) > 1.0f);
	CHECK(std::abs(spin.X) < 0.05f);
	CHECK(std::abs(spin.Y) < 0.05f);

	// The arm turned about Z with the swing: its X axis still lies in the XY plane.
	const core::Vector3 right = world.Store.Get<scene::Transform>(arm)->Frame.RightVector();
	CHECK(std::abs(right.Z) < 0.01f);
	CHECK(right.Dot(position.Unit()) > 0.99f);
}

TEST_CASE("a rope pinned to the world holds the distance and Enabled turns it off", "[physics][joints]") {
	World world;
	const ecs::Entity held = world.Part({0.0f, 0.0f, 0.0f});
	const ecs::Entity loose = world.Part({10.0f, 0.0f, 0.0f});
	const auto rope = [](scene::Constraint &joint) { joint.LinearUpper[0] = 3.0f; };
	world.Join("RopeConstraint", world.Attach(held, core::CFrame()), ecs::NULL_ENTITY, rope);
	world.Join(
		"RopeConstraint",
		world.Attach(loose, core::CFrame()),
		ecs::NULL_ENTITY,
		[&](scene::Constraint &joint) {
			rope(joint);
			joint.Enabled = false;
		}
	);

	// A sideways kick: inside the slack it flies free, then the rope catches it.
	world.Store.Set(held, scene::Motion{{2.0f, 0.0f, 0.0f}, {}});
	float farthest = 0.0f;
	for (int step = 0; step < 180; step++) {
		world.Step(9.81f);
		farthest = std::max(farthest, world.Position(held).Magnitude());
	}

	CHECK(farthest < 3.05f);
	CHECK(world.Position(held).Magnitude() > 2.9f);
	CHECK(world.Position(held).Y < -2.0f);
	CHECK(world.Position(loose).Y < -30.0f);
}

TEST_CASE("a spring oscillates about its rest length and damping decays it", "[physics][joints]") {
	World world;
	const ecs::Entity top = world.Part({0.0f, 0.0f, 0.0f}, true);
	const ecs::Entity bob = world.Part({0.0f, -3.0f, 0.0f});
	world.Join(
		"SpringConstraint",
		world.Attach(top, core::CFrame()),
		world.Attach(bob, core::CFrame()),
		[](scene::Constraint &joint) {
			joint.Target = core::CFrame(core::Vector3{0.0f, 2.0f, 0.0f});
			joint.Stiffness = 200.0f;
			joint.Damping = 5.0f;
		}
	);

	float shortest = 10.0f;
	float firstSwing = 0.0f;
	float lastSwing = 0.0f;
	for (int step = 0; step < 300; step++) {
		world.Step(0.0f);
		const float stretch = std::abs(world.Position(bob).Magnitude() - 2.0f);
		shortest = std::min(shortest, world.Position(bob).Magnitude());
		if (step >= 10 && step < 60) firstSwing = std::max(firstSwing, stretch);
		if (step >= 240) lastSwing = std::max(lastSwing, stretch);
	}

	CHECK(shortest < 1.6f);
	CHECK(firstSwing > 0.3f);
	CHECK(lastSwing < firstSwing * 0.5f);
}

TEST_CASE("linear and angular limits clamp a joint", "[physics][joints]") {
	SECTION("a prismatic slider stops at its upper limit") {
		World world;
		const ecs::Entity rail = world.Part({0.0f, 0.0f, 0.0f}, true);
		const ecs::Entity slider = world.Part({0.0f, 0.0f, 0.0f});
		world.Join(
			"PrismaticConstraint",
			world.Attach(rail, core::CFrame()),
			world.Attach(slider, core::CFrame()),
			[](scene::Constraint &joint) {
				joint.Linear[0] = scene::ConstraintMotion::Limited;
				joint.LinearLower[0] = -0.5f;
				joint.LinearUpper[0] = 1.0f;
			}
		);
		world.Store.Set(slider, scene::Motion{{5.0f, 3.0f, 0.0f}, {}});
		for (int step = 0; step < 60; step++)
			world.Step(0.0f);

		const core::Vector3 position = world.Position(slider);
		CHECK(position.X < 1.02f);
		CHECK(position.X > 0.9f);
		CHECK(std::abs(position.Y) < 0.02f);
	}

	SECTION("a hinge with stops swings no further than its upper angle") {
		World world;
		const ecs::Entity base = world.Part({0.0f, 0.0f, 0.0f}, true);
		const ecs::Entity arm = world.Part({2.0f, 0.0f, 0.0f});
		world.Join(
			"HingeConstraint",
			world.Attach(base, AlongZ({0.0f, 0.0f, 0.0f})),
			world.Attach(arm, AlongZ({-2.0f, 0.0f, 0.0f})),
			[](scene::Constraint &joint) {
				joint.Angular[0] = scene::ConstraintMotion::Limited;
				joint.AngularLower[0] = -0.3f;
				joint.AngularUpper[0] = 0.3f;
			}
		);
		float lowest = 0.0f;
		for (int step = 0; step < 120; step++) {
			world.Step(9.81f);
			const core::Vector3 position = world.Position(arm);
			lowest = std::min(lowest, std::atan2(position.Y, position.X));
		}
		// Gravity turns the arm about world -Z, the attachments' -X, so the lower
		// stop holds it.
		CHECK(lowest > -0.33f);
		CHECK(lowest < -0.25f);
	}
}

TEST_CASE("MaxForce caps the impulse a drive applies in one step", "[physics][joints]") {
	const auto speedAfterOneStep = [](float maxForce, float &mass) {
		World world;
		const ecs::Entity rail = world.Part({0.0f, 0.0f, 0.0f}, true);
		const ecs::Entity slider = world.Part({0.0f, 0.0f, 0.0f});
		mass = scene::MassOf(
			*world.Store.Get<scene::Collider>(slider), *world.Store.Get<scene::RigidBody>(slider), nullptr
		);
		world.Join(
			"PrismaticConstraint",
			world.Attach(rail, core::CFrame()),
			world.Attach(slider, core::CFrame()),
			[&](scene::Constraint &joint) {
				joint.Target = core::CFrame(core::Vector3{5.0f, 0.0f, 0.0f});
				joint.Stiffness = 1.0e6f;
				joint.MaxForce = maxForce;
			}
		);
		world.Step(0.0f);
		return world.Store.Get<scene::Motion>(slider)->Linear.X;
	};

	float mass = 0.0f;
	const float capped = speedAfterOneStep(2.0f, mass);
	CHECK(capped > 0.0f);
	CHECK(capped <= 2.0f * STEP_SECONDS / mass * 1.001f);
	CHECK(speedAfterOneStep(1.0e9f, mass) > capped * 10.0f);
}
