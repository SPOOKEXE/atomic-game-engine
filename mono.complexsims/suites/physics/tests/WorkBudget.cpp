// Scheduled work admission, sticky refusal, and complete checkpoint recovery.

#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "ShapeSupport.hpp"
#include "WorkBudgetInternal.hpp"
#include "fixtures/CellSizeParity.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.physics.work-budget")
TEST_DEPENDS("engine.physics.pipeline")
TEST_DEPENDS("engine.physics.clock")
TEST_DEPENDS("engine.ecs.snapshot")

using namespace engine;
using namespace engine::physics;

namespace {
	bool Same(const core::CFrame &a, const core::CFrame &b) {
		return a.Position == b.Position && a.Rotation() == b.Rotation();
	}
	constexpr float TICK = 1.0f / 60.0f;

	ecs::Entity Drift(ecs::Store &store, core::Vector3 position = {}) {
		const ecs::Entity body = store.Create();
		store.Set(body, scene::Transform{core::CFrame{position}});
		store.Set(body, scene::Motion{core::Vector3{1, 0, 0}, core::Vector3::Zero});
		return body;
	}

	void ContactScene(ecs::Store &store) {
		PreparePhysicsWorld(store, 4.0f);
		const ecs::Entity moving = Drift(store, {0, 0.9f, 0});
		store.Set(moving, scene::Collider{});
		store.Set(moving, scene::RigidBody{});
		store.Set(moving, scene::Simulated{});
		const ecs::Entity ground = store.Create();
		store.Set(ground, scene::Transform{core::CFrame{core::Vector3{0, 0, 0}}});
		store.Set(ground, scene::Collider{});
	}

	std::vector<std::byte> Save(const ecs::Store &store) {
		core::ByteWriter writer;
		REQUIRE(store.Save(writer));
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	void Load(ecs::Store &store, const std::vector<std::byte> &bytes) {
		core::ByteReader reader(bytes);
		REQUIRE(store.Load(reader));
	}

	struct WorkerPool {
		const bool OwnsPool = parallel::Jobs::WorkerCount() == 0;
		WorkerPool() {
			if (OwnsPool) parallel::Jobs::Start(1);
		}
		~WorkerPool() {
			if (OwnsPool) parallel::Jobs::Stop();
		}
	};

	struct ComputeContext {
		const bool WasSerial = parallel::ForceSerialCompute();
		~ComputeContext() {
			parallel::SetForceSerialCompute(WasSerial);
		}
	};
}

TEST_CASE("work charges accept the exact limit and retain one sticky refusal", "[physics][work-budget]") {
	ecs::Store store("work.exact");
	CHECK(PhysicsWorkBudgetOf(store) == nullptr);
	PreparePhysicsWorld(store);
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 7;
	SetPhysicsWorkLimits(store, limits);
	store.AdvanceTick(TICK);
	BeginPhysicsWorkTick(store);
	REQUIRE(PhysicsWorkActive(store));
	const uint64_t admitted = PhysicsWorkBudgetOf(store)->Used;
	REQUIRE(admitted <= limits.WorkPerTick);
	ChargePhysicsWork(store, PhysicsWorkStage::Integration, limits.WorkPerTick - admitted);
	CHECK(PhysicsWorkBudgetOf(store)->Used == limits.WorkPerTick);
	BeginPhysicsWorkTick(store);
	CHECK(PhysicsWorkBudgetOf(store)->Used == limits.WorkPerTick);
	REQUIRE_THROWS_AS(ChargePhysicsWork(store, PhysicsWorkStage::Solver, 1), std::runtime_error);
	CHECK(PhysicsWorkBudgetOf(store)->Used == limits.WorkPerTick);
	CHECK(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(PhysicsWorkBudgetOf(store)->ExhaustedStage == PhysicsWorkStage::Solver);

	SetPhysicsWorkLimits(store, PhysicsWorkLimits{});
	SetPhysicsPaused(store, true);
	SetPhysicsPaused(store, false);
	PreparePhysicsWorld(store);
	store.AdvanceTick(TICK);
	REQUIRE_THROWS_AS(BeginPhysicsWorkTick(store), std::runtime_error);
	REQUIRE_THROWS_AS(IntegrateMotion(store), std::runtime_error);
	CHECK(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(PhysicsWorkBudgetOf(store)->ExhaustedStage == PhysicsWorkStage::Solver);
}

TEST_CASE("row admission refuses before any body integrates", "[physics][work-budget]") {
	ecs::Store store("work.admission");
	store.AskHooks(core::HookConsumer::Host, core::HookFamily::Physics);
	PreparePhysicsWorld(store);
	const ecs::Entity body = Drift(store);
	PhysicsWorkLimits limits;
	SECTION("moving rows") {
		limits.MovingBodies = 0;
	}
	SECTION("collider rows") {
		store.Set(body, scene::Collider{});
		limits.Colliders = 0;
	}
	SECTION("editable geometry") {
		// Only a mesh some collider names is resident collision geometry.
		scene::EditableMesh mesh;
		mesh.Positions.resize(2);
		const ecs::Entity owner = store.Create();
		store.Set(owner, mesh);
		scene::Collider collider;
		collider.Shape = scene::ShapeKind::Mesh;
		collider.Geometry = scene::EditableMeshContentName(store, owner);
		store.Set(body, collider);
		limits.GeometryElements = 1;
	}
	SetPhysicsWorkLimits(store, limits);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(store.Get<scene::Transform>(body)->Frame.Position.X == 0.0f);
	CHECK_FALSE(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(PhysicsWorkBudgetOf(store)->Failures == 1);
	CHECK(PhysicsWorkBudgetOf(store)->ExhaustedStage == PhysicsWorkStage::Admission);
	const auto observations = CopyPhysicsObservationRecords(store);
	CHECK(std::none_of(observations.begin(), observations.end(), [](const auto &record) {
		return record.Boundary != PhysicsObservationBoundary::Queries;
	}));
}

TEST_CASE("meshes that no collider names are drawn and are no physics work", "[physics][work-budget]") {
	ecs::Store store("work.drawn");
	PreparePhysicsWorld(store);
	PhysicsWorkLimits limits;
	limits.EditableMeshes = 2;
	SetPhysicsWorkLimits(store, limits);
	const auto mesh = [&](bool collides) {
		const ecs::Entity owner = store.CreateInstance(scene::EditableMeshClass(), "Leaf");
		scene::EditableMesh made;
		made.Positions = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
		made.Indices = {0, 2, 1, 0, 1, 3, 1, 2, 3, 2, 0, 3};
		store.Set(owner, std::move(made));
		if (!collides) return;
		scene::Collider collider;
		collider.Shape = scene::ShapeKind::Mesh;
		collider.Geometry = scene::EditableMeshContentName(store, owner);
		store.Set(owner, scene::Transform{});
		store.Set(owner, collider);
	};
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	for (int count = 0; count < 40; ++count)
		mesh(count % 20 == 0);
	CHECK_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(PhysicsWorkBudgetOf(store)->Failures == 0);
	mesh(true);
	CHECK_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(PhysicsWorkBudgetOf(store)->Failures == 1);
}

TEST_CASE("a world of a million still parts opens within the default limits", "[physics][work-budget]") {
	ecs::Store store("work.million");
	PreparePhysicsWorld(store);
	const ecs::Entity body = Drift(store);
	store.Set(body, scene::Collider{});
	constexpr int SIDE = 1'000;
	for (int at = 0; at < SIDE * SIDE; at++) {
		const ecs::Entity part = store.Create();
		const core::Vector3 place{3.0f * float(at % SIDE), -5.0f, 3.0f * float(at / SIDE)};
		store.Set(part, scene::Transform{core::CFrame{place}});
		store.Set(part, scene::Collider{});
	}
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	for (int tick = 0; tick < 3; tick++) {
		store.ClearChanges();
		REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	}
	const PhysicsWorkBudget &budget = *PhysicsWorkBudgetOf(store);
	CHECK_FALSE(budget.Blocked);
	// Nothing of a tick goes to what stands still.
	CHECK(budget.Used < 10'000);
	CHECK(store.Resource<PhysicsWorld>()->StaticColliders() == size_t(SIDE) * SIDE);
	CHECK(store.Get<scene::Transform>(body)->Frame.Position.X > 0.0f);
}

// A region with more moving bodies than the cap simulates a rotating window
// instead of faulting: each tick moves exactly the cap there, every body gets
// a turn, a humanoid body is never parked, and the turn survives a checkpoint.
TEST_CASE("a crowded region rotates its moving window through every body", "[physics][work-budget]") {
	ecs::Store store("work.window");
	PreparePhysicsWorld(store);
	std::vector<ecs::Entity> bodies;
	for (int index = 0; index < 5; index++)
		bodies.push_back(Drift(store));
	const ecs::Entity character = Drift(store, {1000.0f, 0.0f, 0.0f});
	store.Set(character, scene::Humanoid{});
	PhysicsWorkLimits limits;
	limits.MovingBodies = 3;
	SetPhysicsWorkLimits(store, limits);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);

	const auto turns = [&](ecs::Entity body, float start) {
		return (store.Get<scene::Transform>(body)->Frame.Position.X - start) / TICK;
	};
	for (int tick = 1; tick <= 5; tick++) {
		REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
		CHECK(turns(character, 1000.0f) == Catch::Approx(tick).margin(0.01));
		float moved = 0.0f;
		for (const ecs::Entity body : bodies)
			moved += turns(body, 0.0f);
		CHECK(moved == Catch::Approx(3.0f * tick));
	}
	// Fifteen turns over five bodies, three consecutive a tick: each body three.
	for (const ecs::Entity body : bodies)
		CHECK(turns(body, 0.0f) == Catch::Approx(3.0f));

	const uint64_t turn = PhysicsWorkBudgetOf(store)->WindowTurn;
	CHECK(turn == 5);
	ecs::Store restored("work.window");
	Load(restored, Save(store));
	CHECK(PhysicsWorkBudgetOf(restored)->WindowTurn == turn);
}

// Being parked costs a body time and gives it nothing: it lands at the speed of
// the height it fell, and holds still against what touches it whatever velocity
// it waits with.
TEST_CASE("a parked body gains no speed and pushes nothing", "[physics][work-budget]") {
	const auto crowd = [](ecs::Store &store, ecs::Scheduler &scheduler) {
		PreparePhysicsWorld(store);
		scene::PrepareGravity(store);
		PhysicsWorkLimits limits;
		limits.MovingBodies = 1;
		SetPhysicsWorkLimits(store, limits);
		RegisterPhysicsSystems(scheduler);
		scene::RegisterGravitySystem(scheduler);
		REQUIRE(scheduler.Validate().Status == ecs::SystemScheduleStatus::Ready);
	};
	const auto box = [](ecs::Store &store, core::Vector3 at, core::Vector3 velocity) {
		const ecs::Entity body = store.Create();
		store.Set(body, scene::Transform{core::CFrame{at}});
		store.Set(body, scene::Motion{velocity, {}});
		store.Set(body, scene::Collider{});
		store.Set(body, scene::RigidBody{});
		store.Set(body, scene::Simulated{});
		return body;
	};

	SECTION("falling") {
		ecs::Store store("work.parked-fall");
		ecs::Scheduler scheduler;
		crowd(store, scheduler);
		const std::array bodies{box(store, {0, 30, 0}, {}), box(store, {5, 30, 0}, {})};
		constexpr int TICKS = 80;
		for (int tick = 0; tick < TICKS; tick++)
			scheduler.Tick(store, TICK);
		for (const ecs::Entity body : bodies) {
			const float fell = 30.0f - store.Get<scene::Transform>(body)->Frame.Position.Y;
			const float speed = -store.Get<scene::Motion>(body)->Linear.Y;
			// Each moved half the ticks and was weighed on those alone.
			CHECK(speed == Catch::Approx(9.81f * TICK * TICKS / 2));
			CHECK(speed * speed == Catch::Approx(2.0f * 9.81f * fell).epsilon(0.05));
		}
	}

	SECTION("touching") {
		ecs::Store store("work.parked-touch");
		ecs::Scheduler scheduler;
		crowd(store, scheduler);
		scene::Gravity none;
		none.Acceleration = {};
		store.SetResource(none);
		// The lower id moves first, under one that waits with a fast fall.
		const ecs::Entity below = box(store, {0, 0, 0}, {});
		const ecs::Entity above = box(store, {0, 0.99f, 0}, {0, -20, 0});
		scheduler.Tick(store, TICK);
		CHECK(store.Get<scene::Motion>(below)->Linear.Magnitude() < 0.5f);
		CHECK(store.Get<scene::Motion>(above)->Linear.Y == -20.0f);
	}
}

TEST_CASE("meshes and local parts that stand still cost a tick nothing", "[physics][work-budget]") {
	// A streamed world holds hundreds of baked chunks, each a client-local root.
	// What a tick is charged must be the same for ten of them as for four hundred.
	const auto still = [](int count, uint64_t &shapes) {
		ecs::Store store("work.still-meshes");
		PreparePhysicsWorld(store);
		const auto instance = ecs::Classes::RegisterInstanceRoot();
		std::vector<ecs::Entity> owners;
		for (int index = 0; index < count; ++index) {
			const ecs::Entity owner = store.CreateInstance(instance);
			scene::EditableMesh mesh;
			mesh.Positions = {{0, 0, 0}, {4, 0, 0}, {0, 0, 4}, {0, 2, 0}};
			mesh.Indices = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};
			mesh.Revision = 1;
			store.Set(owner, std::move(mesh));
			store.Set(owner, scene::Transform{core::CFrame{core::Vector3{float(index) * 8.0f, 0, 0}}});
			scene::Collider collider;
			collider.Shape = scene::ShapeKind::Mesh;
			collider.Geometry = scene::EditableMeshContentName(store, owner);
			store.Set(owner, collider);
			owners.push_back(owner);
		}
		const auto tick = [&] {
			store.AdvanceTick(TICK);
			BeginPhysicsWorkTick(store);
			SyncMeshCollision(store);
			const uint64_t used = PhysicsWorkBudgetOf(store)->Used;
			SyncBroadphase(store);
			FinishPhysicsWorkTick(store);
			store.ClearChanges();
			return used;
		};
		const uint64_t baking = tick();
		CHECK(baking > uint64_t(count) * 4);
		CHECK(scene::CollisionShapesOf(store)->Meshes.size() == size_t(count));
		(void)tick();
		const uint64_t standing = tick();
		CHECK(scene::ShapedCollidersMet(store).Unsettled().empty());

		// One that is written costs its own bake, and none of the others.
		store.GetMutable<scene::EditableMesh>(owners.back())->Revision++;
		const uint64_t edition = scene::CollisionShapesOf(store)->Edition();
		CHECK(tick() < standing + 200);
		std::vector<core::Name> changed;
		REQUIRE(scene::CollisionShapesOf(store)->ChangedSince(edition, changed));
		CHECK(changed.size() == 1);
		shapes = scene::ShapedCollidersOf(store).ResidentElements();
		return standing;
	};
	uint64_t few = 0, many = 0;
	CHECK(still(10, few) == still(400, many));
	CHECK(few == 10 * 16);
	CHECK(many == 400 * 16);
}

TEST_CASE(
	"resident editable geometry is admitted without spending per-element work", "[physics][work-budget]"
) {
	// A streamed terrain keeps millions of resident elements. They are bounded
	// by GeometryElements; admitting them reads sizes and is not per-tick work.
	ecs::Store store("work.resident-geometry");
	PreparePhysicsWorld(store);
	const ecs::Entity body = Drift(store);
	scene::EditableMesh mesh;
	mesh.Positions.resize(4096);
	mesh.Indices.resize(4096);
	store.Set(store.Create(), mesh);
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 4096;
	SetPhysicsWorkLimits(store, limits);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK_FALSE(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(store.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(TICK));
}

TEST_CASE("editable mesh bakes over a tick's share wait for later ticks", "[physics][work-budget]") {
	// Two static meshes whose bakes fit one per tick: the second waits a tick
	// instead of refusing the world, and both end up resident.
	ecs::Store store("work.deferred-bake");
	PreparePhysicsWorld(store);
	std::vector<core::Name> names;
	for (int which = 0; which < 2; ++which) {
		scene::EditableMesh mesh;
		for (uint32_t triangle = 0; triangle < 1000; ++triangle) {
			const float x = static_cast<float>(triangle) + which * 2000.0f;
			for (const core::Vector3 corner :
				 {core::Vector3{x, 0, 0}, core::Vector3{x + 1, 0, 0}, core::Vector3{x, 0, 1}}) {
				mesh.Indices.push_back(static_cast<uint32_t>(mesh.Positions.size()));
				mesh.Positions.push_back(corner);
			}
		}
		const ecs::Entity owner = store.Create();
		store.Set(owner, mesh);
		store.Set(owner, scene::Transform{});
		scene::Collider collider;
		collider.Shape = scene::ShapeKind::Mesh;
		collider.Geometry = scene::EditableMeshContentName(store, owner);
		store.Set(owner, collider);
		names.push_back(collider.Geometry);
	}
	// One bake is 3,000 points and 1,000 triangles times 18: 21,000 units;
	// bakes may use half the tick's work.
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 60'000;
	SetPhysicsWorkLimits(store, limits);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	// Meshes baked whole. One still waiting holds an empty shape, so it
	// collides with nothing rather than as its bound.
	const auto resident = [&] {
		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
		size_t count = 0;
		for (const core::Name name : names) {
			const auto *shape = shapes != nullptr ? shapes->FindMesh(name) : nullptr;
			REQUIRE(shape != nullptr);
			count += shape->TriangleCount() == 1000 ? 1 : 0;
		}
		return count;
	};
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(resident() == 1);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(resident() == 2);
	CHECK_FALSE(PhysicsWorkBudgetOf(store)->Blocked);
}

TEST_CASE(
	"a static mesh collider resolves its shape again after a bake outside the tick", "[physics][work-budget]"
) {
	// Studio bakes the shapes of the world it shows between ticks. The static index
	// holds pointers to the shapes of the table, and a bake may put another shape in
	// the place of one: Terrain in Play crashed in the narrow phase.
	ecs::Store store("work.outside-bake");
	PreparePhysicsWorld(store);
	scene::EditableMesh mesh;
	for (const core::Vector3 corner :
		 {core::Vector3{0, 0, 0}, core::Vector3{1, 0, 0}, core::Vector3{0, 0, 1}}) {
		mesh.Indices.push_back(static_cast<uint32_t>(mesh.Positions.size()));
		mesh.Positions.push_back(corner);
	}
	const ecs::Entity owner = store.Create();
	store.Set(owner, mesh);
	store.Set(owner, scene::Transform{});
	scene::Collider collider;
	collider.Shape = scene::ShapeKind::Mesh;
	collider.Geometry = scene::EditableMeshContentName(store, owner);
	store.Set(owner, collider);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));

	PhysicsWorld &world = *store.ResourceMutable<PhysicsWorld>();
	const auto held = [&]() -> const collision::TriangleMesh * {
		for (const PlacedCollider &placed : PipelineInternals::StaticShapes(world))
			if (placed.Shape.Shape == scene::ShapeKind::Mesh) return placed.Shape.Mesh;
		return nullptr;
	};
	const collision::TriangleMesh *before = scene::CollisionShapesOf(store)->FindMesh(collider.Geometry);
	REQUIRE(before != nullptr);
	REQUIRE(held() == before);

	// Neither more shapes nor a copy of the table in its place move a shape.
	scene::CollisionShapes *shapes = store.ResourceMutable<scene::CollisionShapes>();
	for (int extra = 0; extra < 1000; ++extra)
		shapes->SetMesh(core::Name("outside-bake-" + std::to_string(extra)), collision::TriangleMesh{});
	REQUIRE(shapes->FindMesh(collider.Geometry) == before);
	store.SetResource(scene::CollisionShapes(*shapes));
	shapes = store.ResourceMutable<scene::CollisionShapes>();
	REQUIRE(shapes->FindMesh(collider.Geometry) == before);

	// Another shape under the name has another address, and the index keeps a good one
	// until it is built again.
	shapes->SetMesh(collider.Geometry, std::make_shared<const collision::TriangleMesh>(*before));
	const std::weak_ptr<const collision::TriangleMesh> second = shapes->MeshRowOf(collider.Geometry)->Shape;
	REQUIRE(shapes->FindMesh(collider.Geometry) != before);
	CHECK(shapes->HoldsReplaced());
	CHECK(held() == before);
	MarkCollisionShapesChanged(store);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	REQUIRE(scene::CollisionShapesOf(store)->FindMesh(collider.Geometry) == second.lock().get());
	CHECK(held() == second.lock().get());
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK_FALSE(scene::CollisionShapesOf(store)->HoldsReplaced());

	// So does a shape that is forgotten, and it goes once the index is without it.
	store.ResourceMutable<scene::CollisionShapes>()->Forget(collider.Geometry);
	MarkCollisionShapesChanged(store);
	REQUIRE_FALSE(second.expired());
	CHECK(held() == second.lock().get());
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(held() == scene::CollisionShapesOf(store)->FindMesh(collider.Geometry));
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(second.expired());
}

TEST_CASE("a large static mesh collider collides through cells cut at run time", "[physics][work-budget]") {
	// 20,000 triangles in two 512-unit cells. The owner's own mesh bakes empty;
	// the cells bake, follow the owner, and go when the owner stops splitting.
	ecs::Store store("work.split-collision");
	PreparePhysicsWorld(store);
	scene::EditableMesh mesh;
	mesh.Revision = 1;
	for (uint32_t triangle = 0; triangle < 20'000; ++triangle) {
		const float x = triangle < 10'000 ? 10.0f : 600.0f;
		const float z = static_cast<float>(triangle % 400);
		for (const core::Vector3 corner :
			 {core::Vector3{x, 0, z}, core::Vector3{x + 1, 0, z}, core::Vector3{x, 0, z + 1}}) {
			mesh.Indices.push_back(static_cast<uint32_t>(mesh.Positions.size()));
			mesh.Positions.push_back(corner);
		}
	}
	const ecs::Entity source = store.Create();
	store.Set(source, mesh);
	const ecs::Entity owner = store.Create();
	store.Set(owner, scene::Transform{});
	scene::Collider collider;
	collider.Shape = scene::ShapeKind::Mesh;
	collider.Geometry = scene::EditableMeshContentName(store, source);
	store.Set(owner, collider);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	REQUIRE(store.Query<const scene::SplitCollisionCell>().Count() == 2);
	const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
	REQUIRE(shapes != nullptr);
	REQUIRE(shapes->FindMesh(collider.Geometry) != nullptr);
	CHECK(shapes->FindMesh(collider.Geometry)->TriangleCount() == 0);
	size_t baked = 0;
	store.Each<const scene::SplitCollisionCell>([&](ecs::Entity cell, const scene::SplitCollisionCell &) {
		const auto *shape = shapes->FindMesh(store.Get<scene::Collider>(cell)->Geometry);
		baked += shape != nullptr && shape->TriangleCount() == 10'000 ? 1 : 0;
		// Local to this host: never sent, and cut by a replica for itself.
		CHECK(ecs::Store::IsPredicted(cell));
	});
	CHECK(baked == 2);

	// To every query the cells are the owner, and it is found once.
	const core::Ray down{{10.25f, 5, 0.25f}, {0, -1, 0}};
	const auto hit = Raycast(store, down, 10);
	REQUIRE(hit);
	CHECK(hit->Owner == owner);
	std::array<ColliderHit, 4> hits;
	CHECK(RaycastAll(store, {{0, 0.0f, 0.25f}, {1, 0, 0}}, 700, {}, hits).Written <= 1);
	std::array<ecs::Entity, 4> found;
	CHECK(OverlapBox(store, {{-700, -1, -700}, {700, 1, 700}}, PhysicsQueryParams{}, found).Written == 1);
	CHECK(found[0] == owner);
	const std::array ignored{owner};
	PhysicsQueryParams params;
	params.Ignore = ignored;
	CHECK_FALSE(Raycast(store, down, 10, params));
	const auto nearest = ClosestPointOn(store, owner, {10.25f, 5, 0.25f});
	REQUIRE(nearest);
	CHECK(nearest->SignedDistance == Catch::Approx(5.0f));
	// A cell holds corners and triangles alone, and a recording still writes it.
	core::ByteWriter recorded;
	CHECK(store.Save(recorded));

	store.Set(owner, scene::Transform{core::CFrame{core::Vector3{0, 5, 0}}});
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	store.Each<const scene::SplitCollisionCell>([&](ecs::Entity cell, const scene::SplitCollisionCell &) {
		CHECK(store.Get<scene::Transform>(cell)->Frame.Position.Y == Catch::Approx(5.0f));
		// Each cell bounds only itself: 1 unit wide on X around its own centre.
		CHECK(store.Get<scene::Collider>(cell)->Extent.X == Catch::Approx(0.5f));
	});

	store.Set(owner, scene::Motion{});
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(store.Query<const scene::SplitCollisionCell>().Count() == 0);
}

TEST_CASE("a body beside a mesh is charged for what it reaches of it", "[physics][work-budget]") {
	// A sheet of 2 * SIDE * SIDE triangles, a unit a square.
	constexpr uint32_t SIDE = 100;
	std::vector<core::Vector3> corners;
	std::vector<uint32_t> indices;
	for (uint32_t z = 0; z <= SIDE; ++z)
		for (uint32_t x = 0; x <= SIDE; ++x)
			corners.push_back({static_cast<float>(x), 0, static_cast<float>(z)});
	for (uint32_t z = 0; z < SIDE; ++z)
		for (uint32_t x = 0; x < SIDE; ++x) {
			const uint32_t at = z * (SIDE + 1) + x;
			for (const uint32_t corner : {at, at + SIDE + 1, at + 1, at + 1, at + SIDE + 1, at + SIDE + 2})
				indices.push_back(corner);
		}
	const collision::TriangleMesh mesh = collision::BuildTriangleMesh(corners, indices);
	REQUIRE(mesh.TriangleCount() == 20'000);
	const ShapeInstance sheet{core::CFrame(), core::Vector3::One, scene::ShapeKind::Mesh, nullptr, &mesh};
	const auto box = [](const core::Vector3 &at, const core::Vector3 &half) {
		return ShapeInstance{core::CFrame(at), half, scene::ShapeKind::Box, nullptr, nullptr};
	};
	const ShapeInstance small = box({50.5f, 0, 50.5f}, {0.4f, 0.4f, 0.4f});
	const uint64_t standing = PhysicsPairWork(small, sheet);
	CHECK(standing > 10);
	CHECK(standing < 500);
	CHECK(PhysicsPairWork(sheet, small) == standing);
	CHECK(PhysicsPairWork(small, sheet, 20.0f) > standing);
	// Clear of the sheet, and as wide as it.
	CHECK(PhysicsPairWork(box({50, 5, 50}, {0.4f, 0.4f, 0.4f}), sheet) == 1);
	CHECK(PhysicsPairWork(box({50, 0, 50}, {60, 1, 60}), sheet) > mesh.TriangleCount());
	// Two meshes have no contact to look for.
	CHECK(PhysicsPairWork(sheet, sheet) == 1);
}

TEST_CASE("decorative local hierarchies spend broadphase synchronization work", "[physics][work-budget]") {
	ecs::Store store("work.decorative-hierarchy");
	PreparePhysicsWorld(store);
	const auto instance = ecs::Classes::RegisterInstanceRoot();
	const auto root = store.CreateInstance(instance, "LocalDecoration");
	store.Set(root, ecs::ClientLocal{});
	for (int index = 0; index < 2; ++index) {
		const auto child = store.CreateInstance(instance);
		REQUIRE(store.SetParent(child, root));
	}
	REQUIRE(store.CountMatching<scene::Collider>() == 0);
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 1;
	SetPhysicsWorkLimits(store, limits);
	store.AdvanceTick(TICK);
	BeginPhysicsWorkTick(store);
	REQUIRE(PhysicsWorkBudgetOf(store)->Used == 0);
	REQUIRE_THROWS_AS(SyncBroadphase(store), std::runtime_error);
	CHECK(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(PhysicsWorkBudgetOf(store)->ExhaustedStage == PhysicsWorkStage::BroadphaseSync);
	CHECK(PhysicsWorkBudgetOf(store)->Used == limits.WorkPerTick);
	CHECK(store.Resource<PhysicsWorld>()->StaticRebuilds() == 0);
}

TEST_CASE("one engine tick shares its work across every physics substep", "[physics][work-budget]") {
	ecs::Store reference("work.substeps");
	PreparePhysicsWorld(reference);
	Drift(reference);
	SetPhysicsTickRate(reference, 120.0);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(reference, TICK);
	REQUIRE(PhysicsClockOf(reference)->Steps == 2);
	const uint64_t completeWork = PhysicsWorkBudgetOf(reference)->Used;
	REQUIRE(completeWork > 0);

	ecs::Store limited("work.substeps");
	PreparePhysicsWorld(limited);
	const ecs::Entity held = Drift(limited);
	SetPhysicsTickRate(limited, 120.0);
	PhysicsWorkLimits limits;
	limits.WorkPerTick = completeWork - 1;
	SetPhysicsWorkLimits(limited, limits);
	REQUIRE_NOTHROW(scheduler.Tick(limited, TICK));
	CHECK(PhysicsWorkBudgetOf(limited)->Failures == 1);
	// The first step was solved and stands. The second is undone.
	CHECK(limited.Get<scene::Transform>(held)->Frame.Position.X == Catch::Approx(TICK / 2));
	CHECK(PhysicsWorkBudgetOf(limited)->Used <= limits.WorkPerTick);

	ecs::Store exact("work.substeps");
	PreparePhysicsWorld(exact);
	const ecs::Entity body = Drift(exact);
	SetPhysicsTickRate(exact, 120.0);
	limits.WorkPerTick = completeWork;
	SetPhysicsWorkLimits(exact, limits);
	REQUIRE_NOTHROW(scheduler.Tick(exact, TICK));
	CHECK_FALSE(PhysicsWorkBudgetOf(exact)->Blocked);
	CHECK(PhysicsWorkBudgetOf(exact)->Used == completeWork);
	CHECK(exact.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(TICK));
	CHECK(PhysicsClock::MAXIMUM_STEPS_PER_TICK == 8);
}

TEST_CASE("a later refusal stops completed solver output after integration", "[physics][work-budget]") {
	ecs::Store store("work.later-failure");
	store.AskHooks(core::HookConsumer::Host, core::HookFamily::Physics);
	ContactScene(store);
	ecs::Entity moving;
	store.Each<const scene::Motion>([&](ecs::Entity entity, const scene::Motion &) { moving = entity; });
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Add(
		"work.limit-after-integration",
		ecs::Phase::Simulation,
		[](ecs::Store &integrated) {
			auto limits = PhysicsWorkBudgetOf(integrated)->Limits;
			limits.WorkPerTick = PhysicsWorkBudgetOf(integrated)->Used;
			SetPhysicsWorkLimits(integrated, limits);
		},
		ecs::SystemOrder{{}, {"physics.simulation"}}
	);
	const core::CFrame before = store.Get<scene::Transform>(moving)->Frame;
	REQUIRE_NOTHROW(scheduler.Tick(store, TICK));
	CHECK(Same(store.Get<scene::Transform>(moving)->Frame, before));
	CHECK(PhysicsWorkBudgetOf(store)->Failures == 1);
	const auto observations = CopyPhysicsObservationRecords(store);
	REQUIRE_FALSE(observations.empty());
	CHECK(std::none_of(observations.begin(), observations.end(), [](const auto &record) {
		return record.Boundary == PhysicsObservationBoundary::CompletedSolver;
	}));
}

TEST_CASE(
	"admitted ticks preserve complete output across serial and worker paths", "[physics][work-budget]"
) {
	ComputeContext restoreCompute;
	WorkerPool pool;
	ecs::Store serial("work.parity");
	ecs::Store threaded("work.parity");
	ContactScene(serial);
	ContactScene(threaded);
	SECTION("contacts") {}
	SECTION("integration crosses the worker dispatch floor") {
		// Eight grains admit the parallel integrator while keeping collider work tiny.
		constexpr size_t MOVING_BODIES = 8 * INTEGRATE_GRAIN;
		for (size_t index = 1; index < MOVING_BODIES; ++index) {
			Drift(serial, {0, 10, 0});
			Drift(threaded, {0, 10, 0});
		}
	}
	// Parity covers the whole world, so no body is parked by the window.
	for (ecs::Store *store : {&serial, &threaded}) {
		PhysicsWorkLimits limits;
		limits.MovingBodies = 1'000'000;
		SetPhysicsWorkLimits(*store, limits);
		PreparedWorkBudgetMutable(*store)->RegionQuota = limits.MovingBodies;
	}
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	for (int tick = 0; tick < 3; ++tick) {
		parallel::SetForceSerialCompute(true);
		scheduler.Tick(serial, TICK);
		parallel::SetForceSerialCompute(false);
		scheduler.Tick(threaded, TICK);
		CHECK(
			physics::testing::SameSnapshot(
				physics::testing::Capture(serial), physics::testing::Capture(threaded)
			)
		);
		CHECK(PhysicsWorkBudgetOf(serial)->Used == PhysicsWorkBudgetOf(threaded)->Used);
		CHECK(Save(serial) == Save(threaded));
	}
	CHECK_FALSE(serial.Resource<PhysicsWorld>()->Manifolds().empty());
}

TEST_CASE("broadphase leases keep exact limits and canonical batch charges", "[physics][work-budget]") {
	ComputeContext restoreCompute;
	WorkerPool pool;
	size_t extraBodies = 0;
	SECTION("one lease boundary") {}
	SECTION("multiple canonical batches") {
		extraBodies = 1024;
	}
	const auto build = [extraBodies](ecs::Store &store) {
		ContactScene(store);
		for (size_t index = 0; index < extraBodies; ++index) {
			const auto body = Drift(store, {4.0f * static_cast<float>(index + 1), 10, 0});
			store.Set(body, scene::Collider{});
		}
		store.AdvanceTick(TICK);
		SyncBroadphase(store);
		BeginPhysicsWorkTick(store);
	};
	ecs::Store serial("work.leases");
	parallel::SetForceSerialCompute(true);
	build(serial);
	const uint64_t admitted = PhysicsWorkBudgetOf(serial)->Used;
	BroadPhase(serial);
	const uint64_t complete = PhysicsWorkBudgetOf(serial)->Used;
	REQUIRE(complete - admitted >= spatial::TraversalBudget::LEASE_UNITS);

	ecs::Store threaded("work.leases");
	parallel::SetForceSerialCompute(false);
	build(threaded);
	BroadPhase(threaded);
	CHECK(PhysicsWorkBudgetOf(threaded)->Used == complete);
	CHECK(
		physics::testing::SameSnapshot(physics::testing::Capture(serial), physics::testing::Capture(threaded))
	);

	uint64_t failedUsed = std::numeric_limits<uint64_t>::max();
	for (const bool forceSerial : {true, false}) {
		CAPTURE(forceSerial);
		parallel::SetForceSerialCompute(forceSerial);
		for (const bool oneShort : {false, true}) {
			CAPTURE(oneShort);
			ecs::Store boundary("work.leases");
			build(boundary);
			auto limits = PhysicsWorkBudgetOf(boundary)->Limits;
			limits.WorkPerTick = complete - static_cast<uint64_t>(oneShort);
			SetPhysicsWorkLimits(boundary, limits);
			if (oneShort) {
				REQUIRE_THROWS_AS(BroadPhase(boundary), std::runtime_error);
				CHECK(PhysicsWorkBudgetOf(boundary)->ExhaustedStage == PhysicsWorkStage::Broadphase);
				if (forceSerial)
					failedUsed = PhysicsWorkBudgetOf(boundary)->Used;
				else
					CHECK(PhysicsWorkBudgetOf(boundary)->Used == failedUsed);
			} else {
				REQUIRE_NOTHROW(BroadPhase(boundary));
				CHECK(PhysicsWorkBudgetOf(boundary)->Used == complete);
				CHECK(
					physics::testing::SameSnapshot(
						physics::testing::Capture(serial), physics::testing::Capture(boundary)
					)
				);
			}
			CHECK(PhysicsWorkBudgetOf(boundary)->Used <= limits.WorkPerTick);
		}
	}
}

TEST_CASE("retired contacts remain budgeted after every collider is removed", "[physics][work-budget]") {
	ecs::Store store("work.retained");
	ContactScene(store);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, TICK);
	auto &world = *store.ResourceMutable<PhysicsWorld>();
	REQUIRE_FALSE(world.Bodies().empty());
	REQUIRE_FALSE(PipelineInternals::Resting(world).empty());
	REQUIRE_FALSE(PipelineInternals::TouchingLast(world).empty());
	std::vector<ecs::Entity> removed;
	store.EachEntity([&](ecs::Entity entity) { removed.push_back(entity); });
	for (const auto entity : removed)
		store.Destroy(entity);
	store.AdvanceTick(TICK);
	SyncBroadphase(store);
	BroadPhase(store);
	NarrowPhase(store);
	REQUIRE(world.Manifolds().empty());
	REQUIRE(store.CountMatching<scene::Collider>() == 0);

	const auto beforeOwners = PipelineInternals::BodyOwners(world);
	const auto beforeIndex = PipelineInternals::Solver(world).BodyIndex.Slots;
	const auto beforeResting = PipelineInternals::Resting(world);
	const auto beforeTouching = PipelineInternals::TouchingLast(world);
	const auto beforeEvents = physics::testing::Capture(store).Events;
	const size_t beforeBodies = world.Bodies().size();
	bool publish = false;
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 0;
	SECTION("retiring solver bodies") {}
	SECTION("carrying old resting rows") {
		limits.WorkPerTick = beforeBodies;
	}
	SECTION("retiring published touching pairs") {
		publish = true;
	}
	SetPhysicsWorkLimits(store, limits);
	BeginPhysicsWorkTick(store);
	if (publish)
		REQUIRE_THROWS_AS(Publish(store), std::runtime_error);
	else
		REQUIRE_THROWS_AS(Solve(store), std::runtime_error);
	CHECK(PhysicsWorkBudgetOf(store)->Blocked);
	CHECK(PhysicsWorkBudgetOf(store)->ExhaustedStage == PhysicsWorkStage::Solver);
	CHECK(PhysicsWorkBudgetOf(store)->Used <= limits.WorkPerTick);
	CHECK(world.Bodies().size() == beforeBodies);
	CHECK(PipelineInternals::BodyOwners(world) == beforeOwners);
	CHECK(PipelineInternals::Solver(world).BodyIndex.Slots == beforeIndex);
	REQUIRE(PipelineInternals::Resting(world).size() == beforeResting.size());
	for (size_t index = 0; index < beforeResting.size(); ++index) {
		const auto &after = PipelineInternals::Resting(world)[index];
		CHECK(after.Owner == beforeResting[index].Owner);
		CHECK(after.RestingSeconds == beforeResting[index].RestingSeconds);
		CHECK(after.Asleep == beforeResting[index].Asleep);
	}
	CHECK(PipelineInternals::TouchingLast(world) == beforeTouching);
	CHECK(physics::testing::Capture(store).Events == beforeEvents);
}

TEST_CASE("inactive standalone integration keeps its original unlimited contract", "[physics][work-budget]") {
	ecs::Store store("work.standalone");
	PreparePhysicsWorld(store);
	const auto body = Drift(store);
	PhysicsWorkLimits limits;
	limits.WorkPerTick = 0;
	limits.MovingBodies = 0;
	SetPhysicsWorkLimits(store, limits);
	SECTION("an installed inactive budget") {}
	SECTION("a legacy prepared store without the resource") {
		store.RemoveResource<PhysicsWorkBudget>();
	}
	store.AdvanceTick(TICK);
	REQUIRE_NOTHROW(IntegrateMotion(store));
	CHECK(store.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(TICK));
	if (PhysicsWorkBudgetOf(store) == nullptr) return;
	CHECK(PhysicsWorkBudgetOf(store)->Used == 0);
	CHECK_FALSE(PhysicsWorkBudgetOf(store)->Blocked);
	REQUIRE_THROWS_AS(BeginPhysicsWorkTick(store), std::runtime_error);
}

TEST_CASE("checkpoints preserve completed and blocked work state", "[physics][work-budget][snapshot]") {
	bool legacy = false;
	bool configured = false;
	SECTION("complete and failed modern checkpoints") {}
	SECTION("a legacy checkpoint seeds default limits on its first scheduled tick") {
		legacy = true;
	}
	SECTION("explicit limits apply before a legacy checkpoint's first scheduled tick") {
		legacy = true;
		configured = true;
	}
	ecs::Store source("work.checkpoint");
	PreparePhysicsWorld(source);
	const ecs::Entity body = Drift(source);
	ecs::Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(source, TICK);
	const auto good = Save(source);
	ecs::Store restored("work.checkpoint");
	if (legacy) {
		source.RemoveResource<PhysicsWorkBudget>();
		Load(restored, Save(source));
		CHECK(PhysicsWorkBudgetOf(restored) == nullptr);
		if (configured) {
			PhysicsWorkLimits limits;
			limits.MovingBodies = 0;
			SetPhysicsWorkLimits(restored, limits);
			REQUIRE(PhysicsWorkBudgetOf(restored));
			CHECK(PhysicsWorkBudgetOf(restored)->Limits.MovingBodies == 0);
			REQUIRE_NOTHROW(scheduler.Tick(restored, TICK));
			CHECK(restored.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(TICK));
			CHECK_FALSE(PhysicsWorkBudgetOf(restored)->Blocked);
			CHECK(PhysicsWorkBudgetOf(restored)->Failures == 1);
		} else {
			REQUIRE_NOTHROW(scheduler.Tick(restored, TICK));
			REQUIRE(PhysicsWorkBudgetOf(restored));
			CHECK(PhysicsWorkBudgetOf(restored)->Used > 0);
			CHECK_FALSE(PhysicsWorkBudgetOf(restored)->Blocked);
			CHECK(restored.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(2 * TICK));
		}
		return;
	}
	Load(restored, good);
	CHECK(Save(restored) == good);
	REQUIRE_NOTHROW(scheduler.Tick(restored, TICK));
	CHECK(restored.Get<scene::Transform>(body)->Frame.Position.X == Catch::Approx(2 * TICK));

	source.AdvanceTick(TICK);
	BeginPhysicsWorkTick(source);
	REQUIRE_THROWS_AS(FailPhysicsWork(source, PhysicsWorkStage::Narrowphase), std::runtime_error);
	const auto blocked = Save(source);
	Load(restored, blocked);
	CHECK(PhysicsWorkBudgetOf(restored)->Blocked);
	CHECK(PhysicsWorkBudgetOf(restored)->ExhaustedStage == PhysicsWorkStage::Narrowphase);
	REQUIRE_THROWS_AS(scheduler.Tick(restored, TICK), std::runtime_error);
	Load(restored, good);
	REQUIRE_NOTHROW(scheduler.Tick(restored, TICK));
	CHECK_FALSE(PhysicsWorkBudgetOf(restored)->Blocked);

	ecs::Store active("work.checkpoint");
	Load(active, good);
	active.AdvanceTick(TICK);
	BeginPhysicsWorkTick(active);
	IntegrateMotion(active);
	Load(restored, Save(active));
	CHECK(PhysicsWorkBudgetOf(restored)->Blocked);
	CHECK_FALSE(PhysicsWorkActive(restored));
	REQUIRE_THROWS_AS(scheduler.Tick(restored, TICK), std::runtime_error);
}

TEST_CASE(
	"work state decoding refuses malformed batches transactionally", "[physics][work-budget][snapshot]"
) {
	RegisterPhysicsComponents();
	const auto id = ecs::Components::Find(core::Name("physics.PhysicsWorkBudget"));
	REQUIRE(id.IsValid());
	const auto &descriptor = ecs::Components::Describe(id);
	REQUIRE(descriptor.Write != nullptr);
	REQUIRE(descriptor.Read != nullptr);
	PhysicsWorkBudget invalid;
	bool truncate = false;
	bool wrongVersion = false;
	SECTION("a truncated second record") {
		truncate = true;
	}
	SECTION("an unknown version") {
		wrongVersion = true;
	}
	SECTION("an unknown stage") {
		invalid.ExhaustedStage = static_cast<PhysicsWorkStage>(255);
	}
	SECTION("a failure stage without a latch") {
		invalid.ExhaustedStage = PhysicsWorkStage::Solver;
	}
	std::array<PhysicsWorkBudget, 2> source{};
	source[0].Used = 3;
	source[1] = invalid;
	core::ByteWriter writer;
	descriptor.Write(writer, source.data(), source.size());
	std::array<PhysicsWorkBudget, 2> destination{};
	destination[0].Used = 17;
	destination[1].Used = 19;
	std::vector<std::byte> bytes(writer.Bytes().begin(), writer.Bytes().end());
	if (truncate) bytes.pop_back();
	if (wrongVersion) bytes[0] = std::byte{255};
	core::ByteReader reader(bytes);
	descriptor.Read(reader, destination.data(), destination.size());
	CHECK(reader.Failed());
	CHECK(destination[0].Used == 17);
	CHECK(destination[1].Used == 19);
}

TEST_CASE("work state survives its formats and a wait", "[physics][work-budget][snapshot]") {
	RegisterPhysicsComponents();
	const auto &descriptor =
		ecs::Components::Describe(ecs::Components::Find(core::Name("physics.PhysicsWorkBudget")));
	PhysicsWorkBudget waiting;
	waiting.Used = 3;
	waiting.RegionQuota = 64;
	waiting.ExhaustedStage = PhysicsWorkStage::Solver;
	waiting.Failures = 4;
	waiting.RetryTick = 90;
	core::ByteWriter writer;
	descriptor.Write(writer, &waiting, 1);
	PhysicsWorkBudget read;
	core::ByteReader reader(writer.Bytes());
	descriptor.Read(reader, &read, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(read.ExhaustedStage == PhysicsWorkStage::Solver);
	CHECK(read.Failures == 4);
	CHECK(read.RetryTick == 90);

	// Version 2 ends before the failures.
	waiting.ExhaustedStage = PhysicsWorkStage::None;
	core::ByteWriter older;
	descriptor.Write(older, &waiting, 1);
	std::vector<std::byte> bytes(older.Bytes().begin(), older.Bytes().end());
	bytes.resize(bytes.size() - sizeof(uint32_t) - sizeof(uint64_t));
	bytes[0] = std::byte{2};
	core::ByteReader olderReader(bytes);
	descriptor.Read(olderReader, &read, 1);
	CHECK_FALSE(olderReader.Failed());
	CHECK(read.RegionQuota == 64);
	CHECK(read.Failures == 0);
	CHECK(read.RetryTick == 0);
}

// A heap that falls on a floor among sleepers, a weld and a thrown body, and the
// limit a tick of it may spend.
namespace {
	struct Overloaded {
		ecs::Store Store{"work.overloaded"};
		ecs::Scheduler Scheduler;
		std::vector<ecs::Entity> Bodies;
		ecs::Entity Extra;

		ecs::Entity Block(core::Vector3 at, bool moves) {
			const ecs::Entity part = Store.Create();
			Store.Set(part, scene::Transform{core::CFrame{at}});
			Store.Set(part, scene::PreviousTransform{core::CFrame{at}});
			Store.Set(part, scene::Collider{});
			if (!moves) return part;
			Store.Set(part, scene::RigidBody{});
			Store.Set(part, scene::Simulated{});
			Store.Set(part, scene::Motion{});
			Bodies.push_back(part);
			return part;
		}

		Overloaded() {
			PreparePhysicsWorld(Store, 4.0f);
			scene::PrepareGravity(Store);
			const ecs::Entity floor = Block({0, -10, 0}, false);
			scene::Collider wide;
			wide.Extent = {60, 10, 60};
			Store.Set(floor, wide);
			for (int x = 0; x < 6; x++)
				for (int y = 0; y < 4; y++)
					for (int z = 0; z < 6; z++)
						Block({x * 1.1f, 0.6f + y * 1.1f, z * 1.1f}, true);
			RegisterPhysicsSystems(Scheduler);
			scene::RegisterGravitySystem(Scheduler);
		}

		void Limit(uint64_t work) {
			PhysicsWorkLimits limits;
			limits.WorkPerTick = work;
			SetPhysicsWorkLimits(Store, limits);
		}

		void Tick(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++)
				Scheduler.Tick(Store, TICK);
		}

		std::vector<core::CFrame> Poses() const {
			std::vector<core::CFrame> poses;
			for (const ecs::Entity body : Bodies)
				poses.push_back(Store.Get<scene::Transform>(body)->Frame);
			return poses;
		}
	};
}

TEST_CASE(
	"a world over its work limit holds still and goes on once the work fits",
	"[physics][work-budget][determinism]"
) {
	// The stage that runs out depends on the limit: admission, integration, the
	// indexes, contacts or the solver.
	const uint64_t limit = GENERATE(0, 200, 900, 2'000, 6'000);
	CAPTURE(limit);
	std::vector<std::byte> first;
	for (int run = 0; run < 2; run++) {
		Overloaded world;
		world.Tick(20);
		const auto before = world.Poses();
		std::vector<core::Vector3> speeds;
		for (const ecs::Entity body : world.Bodies)
			speeds.push_back(world.Store.Get<scene::Motion>(body)->Linear);

		world.Limit(limit);
		for (int tick = 0; tick < 100; tick++) {
			const auto was = world.Poses();
			const uint32_t failures = PhysicsWorkBudgetOf(world.Store)->Failures;
			REQUIRE_NOTHROW(world.Tick());
			const PhysicsWorkBudget &budget = *PhysicsWorkBudgetOf(world.Store);
			CHECK_FALSE(budget.Blocked);
			CHECK_FALSE(budget.InProgress);
			// Nothing of a tick that did not finish is seen.
			if (budget.Failures != 0) {
				const auto now = world.Poses();
				bool still = true;
				for (size_t at = 0; at < now.size(); at++)
					still = still && Same(now[at], was[at]);
				CHECK(still);
				CHECK(budget.Failures >= failures);
				CHECK(HasPhysicsWorld(world.Store));
				// What characters ask in the meantime.
				CHECK(Raycast(world.Store, core::Ray{{30, 5, 30}, {0, -1, 0}}, 20.0f).has_value());
			}
		}
		if (limit == 0) {
			CHECK(PhysicsWorkBudgetOf(world.Store)->Failures > 1);
			for (size_t at = 0; at < before.size(); at++)
				CHECK(Same(world.Poses()[at], before[at]));
			// A hundred ticks of waiting are not a hundred ticks of falling.
			for (size_t at = 0; at < speeds.size(); at++)
				CHECK(
					(world.Store.Get<scene::Motion>(world.Bodies[at])->Linear - speeds[at]).Magnitude() <
					1.0e-3f
				);
		}

		SetPhysicsWorkLimits(world.Store, PhysicsWorkLimits{});
		world.Tick(600);
		CHECK(PhysicsWorkBudgetOf(world.Store)->Failures == 0);
		for (const core::CFrame &pose : world.Poses()) {
			CHECK(pose.Position.Y > 0.3f);
			CHECK(pose.Position.Y < 5.0f);
		}
		if (run == 0)
			first = Save(world.Store);
		else
			CHECK(Save(world.Store) == first);
	}
}

TEST_CASE("a step that is undone leaves sleepers and welds as they were", "[physics][work-budget][sleep]") {
	Overloaded world;
	world.Tick(900);
	REQUIRE(world.Store.Resource<PhysicsWorld>()->SleepingBodies() == world.Bodies.size());
	const auto rest = world.Poses();

	// One that lands on the sleepers, with one welded beside it.
	const ecs::Entity thrown = world.Block({2.2f, 9.0f, 2.2f}, true);
	const ecs::Entity beside = world.Block({3.2f, 9.0f, 2.2f}, true);
	const ecs::Entity weld = world.Store.Create();
	scene::WeldConstraint joined;
	joined.Part0 = thrown;
	joined.Part1 = beside;
	world.Store.Set(weld, joined);
	world.Tick(2);
	const auto offset = [&] {
		return world.Store.Get<scene::Transform>(beside)->Frame.Position -
			   world.Store.Get<scene::Transform>(thrown)->Frame.Position;
	};
	const core::Vector3 apart = offset();
	// Under what the falling pair needs in some stage of every one of these ticks.
	world.Limit(40);
	world.Tick(64);
	CHECK(PhysicsWorkBudgetOf(world.Store)->Failures > 0);
	CHECK((offset() - apart).Magnitude() < 1.0e-4f);
	for (size_t at = 0; at < rest.size(); at++)
		CHECK(Same(world.Poses()[at], rest[at]));

	SetPhysicsWorkLimits(world.Store, PhysicsWorkLimits{});
	world.Tick(900);
	// The pair settles on a slant; a weld gives a few thousandths there.
	CHECK((offset().Magnitude() - apart.Magnitude()) == Catch::Approx(0).margin(5.0e-3));
	CHECK(world.Store.Get<scene::Transform>(thrown)->Frame.Position.Y < 6.0f);
	CHECK(world.Store.Get<scene::Transform>(thrown)->Frame.Position.Y > 0.3f);
	CHECK(world.Store.Resource<PhysicsWorld>()->SleepingBodies() == world.Bodies.size());
}
