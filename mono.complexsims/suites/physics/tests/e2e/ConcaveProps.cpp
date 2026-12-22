// One goal: concave props dropped into a yard use their hollows, settle, fall
// asleep and stay put.
//
// One world through the whole pipeline: a ring tossed over a post, a bowl that
// catches three balls, and a heap of rings and bowls inside four walls. Along
// the way it checks that nothing sinks or leaves, that everything sleeps, ten
// quiet seconds, and that the caught balls go where their bowl is pushed.

#include "../../../../../mono.engine/collision/tests/fixtures/ConcaveMeshes.hpp"

#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.e2e.concave_props")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.compounds")
TEST_DEPENDS("engine.physics.pipeline")
TEST_DEPENDS("engine.scene.compoundshapes")

using Catch::Matchers::WithinAbs;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Store;
using engine::physics::PhysicsWorld;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Transform;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;
	constexpr float RING = 1.0f;
	constexpr float TUBE = 0.25f;
	constexpr float BOWL = 1.0f;
	constexpr float WALL = 0.25f;
	// The split of either mesh stays within this of its surface.
	constexpr float FIT = 0.09f;
	constexpr float BALL = 0.2f;

	Entity Place(Store &store, const Collider &collider, const CFrame &at, bool anchored) {
		const Entity part = store.Create();
		store.Set<Transform>(part, Transform{at});
		store.Set<Collider>(part, collider);
		store.Set<RigidBody>(part, RigidBody{});
		if (!anchored) {
			store.Set<Simulated>(part, Simulated{});
			store.Set<Motion>(part, Motion{});
		}
		return part;
	}

	Entity Block(Store &store, const Vector3 &half, const Vector3 &at) {
		Collider collider;
		collider.Extent = half;
		return Place(store, collider, CFrame{at}, true);
	}

	Entity Prop(Store &store, std::string_view mesh, const CFrame &at) {
		Collider collider;
		collider.Shape = ShapeKind::Compound;
		collider.Geometry = Name(mesh);
		collider.Extent =
			mesh == "ring" ? Vector3{RING + TUBE, TUBE, RING + TUBE} : Vector3{BOWL, BOWL * 0.5f, BOWL};
		return Place(store, collider, at, false);
	}

	CFrame At(const Store &store, Entity part) {
		return store.Get<Transform>(part)->Frame;
	}
}

TEST_CASE("concave props settle in a yard and use their hollows", "[physics][e2e]") {
	Store store("physics_e2e.concave_props");
	engine::physics::PreparePhysicsWorld(store, 4.0f);
	engine::ecs::Scheduler scheduler;
	scheduler.Add("test.gravity", Phase::PreSimulation, [](Store &rows) {
		const float delta = rows.Time().Delta;
		rows.Each<Motion>([delta](Entity, Motion &motion) { motion.Linear.Y -= GRAVITY * delta; });
	});
	engine::physics::RegisterPhysicsSystems(scheduler);
	const auto run = [&](int ticks) {
		for (int tick = 0; tick < ticks; tick++)
			scheduler.Tick(store, STEP);
	};
	const PhysicsWorld &physics = *store.Resource<PhysicsWorld>();

	engine::scene::CollisionShapes shapes;
	const auto ringMesh = concave_fixture::Torus(RING, TUBE);
	const auto bowlMesh = concave_fixture::Bowl(BOWL, WALL);
	shapes.SetMesh(Name("ring"), engine::collision::BuildTriangleMesh(ringMesh.Vertices, ringMesh.Indices));
	shapes.SetMesh(Name("bowl"), engine::collision::BuildTriangleMesh(bowlMesh.Vertices, bowlMesh.Indices));
	store.SetResource(std::move(shapes));

	// The floor's top face is at zero.
	(void)Block(store, {30.0f, 1.0f, 30.0f}, {0.0f, -1.0f, 0.0f});
	// A post a ring fits over with a hand's width to spare.
	(void)Block(store, {0.3f, 1.5f, 0.3f}, {-12.0f, 1.5f, 0.0f});
	const Entity hoop = Prop(store, "ring", CFrame{Vector3{-11.9f, 4.5f, 0.05f}});

	const Entity bowl = Prop(store, "bowl", CFrame{Vector3{0.0f, BOWL, 0.0f}});
	std::array<Entity, 3> balls{};
	for (size_t index = 0; index < balls.size(); index++) {
		Collider ball;
		ball.Shape = ShapeKind::Sphere;
		ball.Extent = Vector3{BALL, BALL, BALL};
		const float turn = 2.1f * float(index);
		const Vector3 at{0.3f * std::cos(turn), BOWL + 0.8f + 0.5f * float(index), 0.3f * std::sin(turn)};
		balls[index] = Place(store, ball, CFrame{at}, false);
	}

	constexpr float YARD = 3.0f;
	const Vector3 yard{12.0f, 0.0f, 0.0f};
	for (const float side : {-1.0f, 1.0f}) {
		(void)Block(store, {0.5f, 8.0f, YARD + 1.0f}, yard + Vector3{side * (YARD + 0.5f), 8.0f, 0.0f});
		(void)Block(store, {YARD + 1.0f, 8.0f, 0.5f}, yard + Vector3{0.0f, 8.0f, side * (YARD + 0.5f)});
	}
	std::vector<Entity> heap;
	for (int index = 0; index < 12; index++) {
		const float turn = 0.8f * float(index);
		const Vector3 at =
			yard + Vector3{1.2f * std::cos(turn), 1.5f + 1.1f * float(index), 1.2f * std::sin(turn)};
		heap.push_back(Prop(
			store,
			index % 2 == 0 ? "ring" : "bowl",
			CFrame{at} * CFrame::Angles(0.5f * float(index), turn, 0.3f * float(index))
		));
	}
	REQUIRE(engine::scene::RefreshCompoundShapes(store) == 2);

	run(900);

	// The ring lies on the floor with the post through it.
	const CFrame tossed = At(store, hoop);
	CHECK_THAT(tossed.Position.Y, WithinAbs(TUBE, 0.03));
	CHECK(std::abs(tossed.UpVector().Y) > 0.99f);
	CHECK(std::hypot(tossed.Position.X + 12.0f, tossed.Position.Z) < RING - TUBE);

	// Every ball is in the bowl, below its rim and above its inner floor.
	const auto caught = [&] {
		for (const Entity ball : balls) {
			const Vector3 inside = At(store, bowl).PointToObjectSpace(At(store, ball).Position);
			CAPTURE(inside.X, inside.Y, inside.Z);
			CHECK(inside.Y < 0.0f);
			CHECK(inside.Magnitude() < BOWL - WALL - BALL + FIT);
		}
	};
	caught();
	CHECK_THAT(At(store, bowl).Position.Y, WithinAbs(BOWL, 0.05));

	// Nothing in the heap sank, left the yard or is still moving. The lowest a
	// prop's frame can sit is a ring lying flat.
	for (const Entity prop : heap) {
		const Vector3 at = At(store, prop).Position - yard;
		CAPTURE(prop.Id, at.X, at.Y, at.Z);
		CHECK(at.Y > TUBE - FIT);
		CHECK(std::abs(at.X) < YARD);
		CHECK(std::abs(at.Z) < YARD);
		CHECK(physics.Sleeping(prop));
	}
	CHECK(physics.Sleeping(hoop));

	// Ten quiet seconds change nothing.
	std::vector<Vector3> settled;
	for (const Entity prop : heap)
		settled.push_back(At(store, prop).Position);
	run(600);
	for (size_t index = 0; index < heap.size(); index++) {
		CAPTURE(index);
		CHECK((At(store, heap[index]).Position - settled[index]).Magnitude() < 0.0005f);
	}

	// Slid along the floor, the bowl takes its balls with it.
	const Vector3 before = At(store, bowl).Position;
	REQUIRE(engine::physics::SetLinearVelocity(store, bowl, {0.0f, 0.0f, 3.0f}));
	run(300);
	const Vector3 moved = At(store, bowl).Position - before;
	CHECK(moved.Z > 0.05f);
	CHECK(std::abs(moved.X) < 0.5f);
	caught();
}
