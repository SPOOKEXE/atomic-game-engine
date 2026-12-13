#include "fixtures/CellSizeParity.hpp"
#include "fixtures/SteppingScene.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.observation")
TEST_DEPENDS("engine.physics.pipeline")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::HookConsumer;
using engine::core::HookFamily;
using engine::core::HookMask;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using namespace engine::physics;
using engine::scene::Collider;
using engine::scene::Motion;
using engine::scene::Transform;
using Boundary = PhysicsObservationBoundary;
using Field = PhysicsField;

namespace {
	// Every record one Workspace tick of one step makes.
	constexpr size_t RECORDS_PER_TICK = PHYSICS_OBSERVATION_BOUNDARY_COUNT;

	Entity AddBox(Store &store, Vector3 position, Vector3 velocity) {
		const Entity entity = store.Create();
		store.Set<Transform>(entity, Transform{CFrame{position}});
		store.Set<Motion>(entity, Motion{velocity, Vector3::Zero});
		Collider collider;
		collider.Extent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<Collider>(entity, collider);
		return entity;
	}

	const PhysicsObservationRecord &
	At(const std::vector<PhysicsObservationRecord> &records, Boundary boundary) {
		const auto found = std::find_if(records.begin(), records.end(), [boundary](const auto &record) {
			return record.Boundary == boundary;
		});
		REQUIRE(found != records.end());
		return *found;
	}
}

TEST_CASE("a tick leaves one record of every stage", "[physics][observation]") {
	const std::string name(200, 'w');
	Store store{name};
	store.AskHooks(HookConsumer::Host, HookFamily::Physics);
	PreparePhysicsWorld(store, 1.0f);
	AddBox(store, Vector3{-0.4f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f});
	AddBox(store, Vector3{0.4f, 0.0f, 0.0f}, Vector3{-1.0f, 0.0f, 0.0f});

	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, 1.0f / 60.0f);

	const std::vector<PhysicsObservationRecord> records = CopyPhysicsObservationRecords(store);
	REQUIRE(records.size() == RECORDS_PER_TICK);
	for (size_t at = 0; at < records.size(); at++) {
		const PhysicsObservationRecord &record = records[at];
		CAPTURE(record.Hook());
		CHECK(record.Boundary == static_cast<Boundary>(at));
		CHECK(record.Hook() == PhysicsObservationHooks()[at]);
		CHECK(record.World.Text() == name);
		CHECK(record.Root == 0);
		CHECK(record.Sequence == at + 1);
		CHECK(record.Tick == 1);
		CHECK(record.Stepped);
		CHECK(record.PhysicsStep == 1);
		CHECK(record.StepInTick == 1);
		CHECK(record.StepSeconds == Approx(1.0f / 60.0f));
		CHECK(record.Timed() == (record.StageNanoseconds > 0));
		// A stage measures all its fields, apart from what did not happen: a tree
		// sync, and the joint count of a world without joints.
		for (const PhysicsFieldInfo &field : PhysicsFieldsOf(record.Boundary)) {
			CAPTURE(field.Name);
			const bool absent = field.Field == Field::EscapedLeaves || field.Field == Field::CountedJoints ||
								field.Field == Field::InactiveJoints;
			CHECK(record.Value(field.Field).has_value() != absent);
		}
		CHECK_FALSE(record.Value(at == 0 ? Field::Pairs : Field::MovingBodies).has_value());
	}
	CHECK(At(records, Boundary::PostIntegration).Value(Field::MovingBodies) == 2);
	CHECK(At(records, Boundary::BroadPhaseIndex).Value(Field::DynamicProxies) == 2);
	CHECK(At(records, Boundary::BroadPhaseIndex).Value(Field::StaticRebuilds) == 1);
	CHECK(At(records, Boundary::BroadPhase).Value(Field::Pairs) == 1);
	CHECK(At(records, Boundary::PreSolve).Value(Field::Manifolds) == 1);
	CHECK(At(records, Boundary::CompletedSolver).Value(Field::SolverBodies) == 2);
	// Neither box is simulated, so the solver has nothing to move.
	CHECK(At(records, Boundary::CompletedSolver).Value(Field::SolverRows) == 0);
	CHECK(At(records, Boundary::Publish).Value(Field::WrittenBodies) == 0);
	CHECK(At(records, Boundary::ContactEvents).Value(Field::BeganContacts) == 1);
	CHECK(LastPhysicsValue(store, Field::Pairs) == 1);
	CHECK_FALSE(LastPhysicsValue(store, Field::Pairs, 7).has_value());
}

TEST_CASE("every field has its own name and metric, and every hook its own fields", "[physics][observation]") {
	std::set<std::string_view> hooks(PhysicsObservationHooks().begin(), PhysicsObservationHooks().end());
	CHECK(hooks.size() == PHYSICS_OBSERVATION_BOUNDARY_COUNT);
	std::set<std::string_view> metrics;
	size_t fields = 0;
	for (size_t at = 0; at < PHYSICS_OBSERVATION_BOUNDARY_COUNT; at++) {
		std::set<std::string_view> names;
		const auto boundary = static_cast<Boundary>(at);
		for (const PhysicsFieldInfo &field : PhysicsFieldsOf(boundary)) {
			CAPTURE(field.Name);
			CHECK(field.Boundary == boundary);
			CHECK(names.insert(field.Name).second);
			CHECK(metrics.insert(field.Metric).second);
			fields++;
		}
	}
	CHECK(fields == PHYSICS_FIELD_COUNT);
	CHECK(PhysicsFields().size() == PHYSICS_FIELD_COUNT);
}

TEST_CASE("a pile's records follow it from falling to asleep", "[physics][observation]") {
	const auto store = engine::physics::testing::BuildScene(engine::physics::testing::Layout::Fast, 16, 0.0f);
	store->AskHooks(HookConsumer::Host, HookFamily::Physics);
	const Vector3 gallery{9000.0f, 500.0f, 0.0f};
	const Entity wall = AddBox(*store, gallery, Vector3::Zero);
	store->Remove<Motion>(wall);
	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	// The first tick builds the static index a sweep reads.
	scheduler.Tick(*store, 1.0f / 60.0f);
	// Fast enough to pass the whole wall in one step, far from the pile.
	const Entity shot = AddBox(*store, gallery - Vector3{3.0f, 0.0f, 0.0f}, Vector3{300.0f, 0.0f, 0.0f});
	store->Set<engine::scene::RigidBody>(shot, engine::scene::RigidBody{});
	store->Set<engine::scene::Simulated>(shot, engine::scene::Simulated{});
	uint64_t swept = 0;
	uint64_t slept = 0;
	uint64_t began = 0;
	for (int tick = 0; tick < 400; tick++) {
		scheduler.Tick(*store, 1.0f / 60.0f);
		swept += LastPhysicsValue(*store, Field::SweptBodies).value();
		slept += LastPhysicsValue(*store, Field::SleptBodies).value();
		began += LastPhysicsValue(*store, Field::BeganContacts).value();
		const PhysicsWorld &world = *store->Resource<PhysicsWorld>();
		CHECK(LastPhysicsValue(*store, Field::Pairs) == world.Pairs().size());
		CHECK(LastPhysicsValue(*store, Field::Manifolds) == world.Manifolds().size());
		CHECK(LastPhysicsValue(*store, Field::SleepingBodies) == world.SleepingBodies());
		CHECK(LastPhysicsValue(*store, Field::MovingBodies) <= 17);
	}
	CHECK(swept > 0);
	CHECK(swept == store->Resource<PhysicsWorld>()->SweptBodies());
	CHECK(began > 0);
	CHECK(slept >= LastPhysicsValue(*store, Field::SleepingBodies));
	CHECK(OverwrittenPhysicsObservationRecords(*store) > 0);
	ClearPhysicsObservations(*store);
	CHECK(CopyPhysicsObservationRecords(*store).empty());
	CHECK(OverwrittenPhysicsObservationRecords(*store) == 0);
}

TEST_CASE("the queries of a tick are one record", "[physics][observation]") {
	Store store{"physics-observation-queries"};
	PreparePhysicsWorld(store);
	AddBox(store, Vector3{0.0f, 0.0f, 0.0f}, Vector3::Zero);
	AddBox(store, Vector3{5.0f, 0.0f, 0.0f}, Vector3::Zero);
	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, 1.0f / 60.0f);

	const auto ask = [&store] {
		const engine::core::Ray across{Vector3{-5.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}};
		const engine::core::Ray away{Vector3{-5.0f, 0.0f, 0.0f}, Vector3{-1.0f, 0.0f, 0.0f}};
		REQUIRE(Raycast(store, across, 100.0f).has_value());
		REQUIRE_FALSE(Raycast(store, away, 100.0f).has_value());
		Entity found[4];
		REQUIRE(
			OverlapSphere(store, Vector3::Zero, 20.0f, {}, found).Written == 2
		);
	};
	// Asked while nobody reads, so never counted.
	ask();
	store.AskHooks(HookConsumer::Host, HookFamily::Physics);
	ask();
	scheduler.Tick(store, 1.0f / 60.0f);
	CHECK(LastPhysicsValue(store, Field::Queries) == 3);
	CHECK(LastPhysicsValue(store, Field::QueryHits) == 3);
	CHECK(LastPhysicsValue(store, Field::TestedColliders).value() >= 3);
	scheduler.Tick(store, 1.0f / 60.0f);
	CHECK(LastPhysicsValue(store, Field::Queries) == 0);
}

TEST_CASE("a world without a physics clock numbers no step", "[physics][observation]") {
	Store store{"physics-observation-no-clock"};
	store.AskHooks(HookConsumer::Host, HookFamily::Physics);
	PreparePhysicsWorld(store);
	store.RemoveResource<PhysicsClock>();
	Scheduler scheduler;
	RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, 1.0f / 60.0f);

	const std::vector<PhysicsObservationRecord> records = CopyPhysicsObservationRecords(store);
	REQUIRE(records.size() == RECORDS_PER_TICK);
	for (const PhysicsObservationRecord &record : records) {
		CHECK(record.Tick == 1);
		CHECK_FALSE(record.Stepped);
		CHECK(record.StepSeconds == Approx(1.0f / 60.0f));
	}
}

TEST_CASE("no mask of hook families changes what the simulation computes", "[physics][observation]") {
	using engine::physics::testing::Layout;
	constexpr uint32_t MASKS = 1u << engine::core::HOOK_FAMILY_COUNT;
	for (const Layout layout : {Layout::Pile, Layout::Fast}) {
		engine::physics::testing::CellSizeSnapshot expected;
		uint64_t version = 0;
		std::vector<float> distances;
		for (uint32_t mask = 0; mask < MASKS; mask++) {
			CAPTURE(static_cast<int>(layout), mask);
			HookMask families;
			for (size_t family = 0; family < engine::core::HOOK_FAMILY_COUNT; family++)
				if ((mask >> family & 1) != 0) families = families | HookMask{static_cast<HookFamily>(family)};
			const auto store = engine::physics::testing::BuildScene(layout, 48, 0.0f);
			store->AskHooks(HookConsumer::Host, families);
			Scheduler scheduler;
			RegisterPhysicsSystems(scheduler);
			std::vector<float> answered;
			for (int tick = 0; tick < 30; tick++) {
				scheduler.Tick(*store, 1.0f / 60.0f);
				const engine::core::Ray down{Vector3{0.0f, 50.0f, 0.0f}, Vector3{0.0f, -1.0f, 0.0f}};
				const auto hit = Raycast(*store, down, 100.0f);
				answered.push_back(hit ? hit->Distance : -1.0f);
			}
			CHECK(CopyPhysicsObservationRecords(*store).empty() == !families.Has(HookFamily::Physics));
			const auto state = engine::physics::testing::Capture(*store);
			if (mask == 0) {
				expected = state;
				version = store->ChangeVersion();
				distances = answered;
			}
			CHECK(engine::physics::testing::SameSnapshot(state, expected));
			CHECK(store->ChangeVersion() == version);
			CHECK(answered == distances);
		}
	}
}
