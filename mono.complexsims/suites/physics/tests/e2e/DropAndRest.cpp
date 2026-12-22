// One goal: parts dropped on a floor land, come to rest, fall asleep and stay
// put, and a part dropped on a sleeping stack wakes it and it settles again.
//
// One world through the whole pipeline: a box, a cylinder on its flat end, a
// cylinder on its side and a stack of four boxes, far enough apart that no two
// of them touch. Along the way it checks the landing contact event and its
// timing, the resting heights the multi-point manifolds give each shape, tilt
// and sideways drift, sleeping, ten quiet seconds, and the contact wake.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>

TEST_SUITE_ID("engine.physics.e2e.drop_and_rest")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.pipeline")
TEST_DEPENDS("engine.physics.solver")
TEST_DEPENDS("engine.physics.narrowphase")

using Catch::Matchers::WithinAbs;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::physics::ContactPhase;
using engine::physics::PhysicsWorld;
using engine::scene::BodyKind;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Transform;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;
	constexpr float QUARTER_TURN = 1.5707963268f;
	// The solver's steady-state overlap at a resting contact is about a
	// millimetre and a half; a resting height is held to a few times that.
	constexpr float REST = 0.01f;
	// A part that is asleep or truly at rest moves by float noise at most.
	constexpr float STILL = 0.0005f;

	struct Part {
		Vector3 Position{};
		Vector3 Extent{0.5f, 0.5f, 0.5f};
		ShapeKind Shape = ShapeKind::Box;
		CFrame Rotation{};
		bool Anchored = false;
	};

	Entity Place(Store &store, const Part &part) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{CFrame{part.Position, part.Rotation.Rotation()}});
		Collider collider;
		collider.Shape = part.Shape;
		collider.Extent = part.Extent;
		store.Set<Collider>(entity, collider);
		store.Set<RigidBody>(entity, RigidBody{});
		if (!part.Anchored) {
			store.Set<Simulated>(entity, Simulated{});
			store.Set<Motion>(entity, Motion{});
		}
		return entity;
	}

	// Weight as a host adds it: physics has no built-in down.
	void ApplyGravity(Store &store) {
		const float delta = store.Time().Delta;
		store.Each<Motion, const RigidBody>([delta](Entity, Motion &motion, const RigidBody &body) {
			if (body.Kind == BodyKind::Dynamic) motion.Linear.Y -= GRAVITY * delta;
		});
	}

	Vector3 PositionOf(const Store &store, Entity entity) {
		return store.Get<Transform>(entity)->Frame.Position;
	}

	// How far the up vector has tipped from world up, in radians.
	float TiltOf(const Store &store, Entity entity) {
		const float up = store.Get<Transform>(entity)->Frame.UpVector().Dot(Vector3::YAxis);
		return std::acos(std::fmin(1.0f, std::fmax(-1.0f, up)));
	}

	bool Began(const PhysicsWorld &world, Entity a, Entity b) {
		for (const auto &event : world.Events()) {
			const bool pair = (event.A == a && event.B == b) || (event.A == b && event.B == a);
			if (pair && event.Phase == ContactPhase::Began) return true;
		}
		return false;
	}
}

TEST_CASE("parts dropped on a floor land, rest, sleep and stay put", "[physics][e2e]") {
	Store store("physics_e2e.drop_and_rest");
	engine::physics::PreparePhysicsWorld(store, 4.0f);
	Scheduler scheduler;
	scheduler.Add("test.gravity", Phase::PreSimulation, ApplyGravity);
	engine::physics::RegisterPhysicsSystems(scheduler);
	const auto tick = [&] { scheduler.Tick(store, STEP); };
	const PhysicsWorld &physics = *store.Resource<PhysicsWorld>();

	// The floor's top face is at zero.
	const Entity floor =
		Place(store, Part{.Position = {0.0f, -1.0f, 0.0f}, .Extent = {16.0f, 1.0f, 16.0f}, .Anchored = true});
	const Entity crate = Place(store, Part{.Position = {-7.5f, 3.0f, 0.0f}});
	const Entity upright = Place(
		store,
		Part{.Position = {-2.5f, 2.0f, 0.0f}, .Extent = {0.5f, 1.0f, 0.0f}, .Shape = ShapeKind::Cylinder}
	);
	const Entity lying = Place(
		store,
		Part{
			.Position = {2.5f, 2.0f, 0.0f},
			.Extent = {0.5f, 1.5f, 0.0f},
			.Shape = ShapeKind::Cylinder,
			.Rotation = CFrame::Angles(0.0f, 0.0f, QUARTER_TURN),
		}
	);
	std::array<Entity, 4> stack{};
	for (size_t index = 0; index < stack.size(); index++)
		stack[index] = Place(store, Part{.Position = {7.5f, 0.5f + float(index) * 1.02f, 0.0f}});

	// The crate falls freely and lands when free fall says it should: its
	// bottom starts 2.5 m up, which takes sqrt(2 * 2.5 / g) = 0.71 s.
	tick();
	CHECK(PositionOf(store, crate).Y < 3.0f);
	CHECK_FALSE(Began(physics, crate, floor));
	int landed = 0;
	for (int step = 2; step <= 120 && landed == 0; step++) {
		tick();
		if (Began(physics, crate, floor)) landed = step;
	}
	CAPTURE(landed);
	// Within a few ticks of 43: contacts begin inside the speculative margin.
	CHECK(landed >= 38);
	CHECK(landed <= 46);

	for (int step = landed; step < 240; step++)
		tick();

	// Each shape rests at its own height. A box or an upright cylinder needs a
	// manifold wider than a point not to tip, and a lying cylinder needs a line
	// of contact not to roll or sink.
	CHECK_THAT(PositionOf(store, crate).Y, WithinAbs(0.5, REST));
	CHECK_THAT(TiltOf(store, crate), WithinAbs(0.0, 0.01));
	CHECK_THAT(PositionOf(store, upright).Y, WithinAbs(1.0, REST));
	CHECK_THAT(TiltOf(store, upright), WithinAbs(0.0, 0.02));
	CHECK_THAT(PositionOf(store, upright).X, WithinAbs(-2.5, REST));
	CHECK_THAT(PositionOf(store, upright).Z, WithinAbs(0.0, REST));
	CHECK_THAT(PositionOf(store, lying).Y, WithinAbs(0.5, REST));
	// A stack: each box a metre above the one below, still in its column.
	for (size_t index = 0; index < stack.size(); index++) {
		CAPTURE(index);
		CHECK_THAT(PositionOf(store, stack[index]).Y, WithinAbs(0.5 + double(index), 2.0 * REST));
		CHECK_THAT(PositionOf(store, stack[index]).X, WithinAbs(7.5, 2.0 * REST));
		CHECK_THAT(PositionOf(store, stack[index]).Z, WithinAbs(0.0, 2.0 * REST));
	}
	// Asleep, so it has stopped costing anything, and has no Motion left for
	// gravity to reach.
	CHECK(physics.Sleeping(crate));
	CHECK_FALSE(store.Has<Motion>(crate));

	// Ten quiet seconds change nothing. Sinking is a drift, not an offset, so
	// this is the check a too-weak correction fails.
	std::array<Vector3, 7> settled{};
	const std::array<Entity, 7> parts{crate, upright, lying, stack[0], stack[1], stack[2], stack[3]};
	for (size_t index = 0; index < parts.size(); index++)
		settled[index] = PositionOf(store, parts[index]);
	for (int step = 0; step < 600; step++)
		tick();
	for (size_t index = 0; index < parts.size(); index++) {
		CAPTURE(index);
		CHECK_THAT(PositionOf(store, parts[index]).X, WithinAbs(settled[index].X, STILL));
		CHECK_THAT(PositionOf(store, parts[index]).Y, WithinAbs(settled[index].Y, STILL));
		CHECK_THAT(PositionOf(store, parts[index]).Z, WithinAbs(settled[index].Z, STILL));
	}
	for (const Entity box : stack)
		REQUIRE(physics.Sleeping(box));

	// A fifth box dropped on the sleeping stack wakes it through the contact,
	// and the five settle into a column and sleep again.
	const Entity dropped = Place(store, Part{.Position = {7.5f, 5.0f, 0.0f}});
	bool woke = false;
	for (int step = 0; step < 300; step++) {
		tick();
		woke = woke || !physics.Sleeping(stack[3]);
	}
	CHECK(woke);
	CHECK_THAT(PositionOf(store, dropped).Y, WithinAbs(4.5, 2.0 * REST));
	CHECK_THAT(PositionOf(store, dropped).X, WithinAbs(7.5, 2.0 * REST));
	for (size_t index = 0; index < stack.size(); index++) {
		CAPTURE(index);
		CHECK_THAT(PositionOf(store, stack[index]).Y, WithinAbs(0.5 + double(index), 2.0 * REST));
	}
	CHECK(physics.Sleeping(dropped));
	// The parts nowhere near the stack never woke.
	CHECK(physics.Sleeping(crate));
}
