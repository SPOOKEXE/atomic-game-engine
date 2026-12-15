#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.physics.pairfilter")
// The groups and the mask rewrites a matrix edit makes.
TEST_DEPENDS("engine.scene.collisiongroups")
TEST_DEPENDS("engine.physics.pipeline")
// Sleeping, which is what a filter change has to undo.
TEST_DEPENDS("engine.physics.behaviour")

using namespace engine;
using core::Vector3;
using ecs::Entity;
using physics::DiagnosePair;
using physics::PairExclusionStatus;
using physics::PairVerdict;
using physics::SetPairExcluded;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	Entity Box(ecs::Store &store, const Vector3 &position, const Vector3 &extent, bool anchored) {
		const Entity entity = store.Create();
		store.Set(entity, scene::Transform{core::CFrame{position}});
		scene::Collider collider;
		collider.Extent = extent;
		store.Set(entity, collider);
		store.Set(entity, scene::RigidBody{});
		if (!anchored) {
			store.Set(entity, scene::Simulated{});
			store.Set(entity, scene::Motion{});
		}
		return entity;
	}

	// A crate on each of two slabs, run until both sleep.
	struct RestingScene {
		ecs::Store Store{"physics.pairfilter"};
		ecs::Scheduler Scheduler;
		Entity Slab;
		Entity Crate;
		Entity OtherSlab;
		Entity OtherCrate;

		RestingScene() {
			physics::PreparePhysicsWorld(Store, 4.0f);
			Slab = Box(Store, {0, -0.5f, 0}, {3, 0.5f, 3}, true);
			Crate = Box(Store, {0, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, false);
			OtherSlab = Box(Store, {20, -0.5f, 0}, {3, 0.5f, 3}, true);
			OtherCrate = Box(Store, {20, 0.5f, 0}, {0.5f, 0.5f, 0.5f}, false);
			Scheduler.Add("test.gravity", ecs::Phase::PreSimulation, [](ecs::Store &store) {
				store.Each<scene::Motion, const scene::RigidBody>(
					[](Entity, scene::Motion &motion, const scene::RigidBody &) {
						motion.Linear.Y -= 9.81f * TICK;
					}
				);
			});
			physics::RegisterPhysicsSystems(Scheduler);
			for (int tick = 0; tick < 120; tick++)
				Scheduler.Tick(Store, TICK);
		}

		// How many events of one phase name `entity` in the last tick.
		size_t Events(Entity entity, physics::ContactPhase phase) const {
			const auto events = Store.Resource<physics::PhysicsWorld>()->Events();
			return static_cast<size_t>(std::count_if(events.begin(), events.end(), [&](const auto &event) {
				return (event.A == entity || event.B == entity) && event.Phase == phase;
			}));
		}
	};
}

TEST_CASE("a pair is refused for the first reason in the filter order", "[physics][pairfilter]") {
	// Instances in Workspace, because only those can be welded.
	scene::RegisterSceneClasses();
	ecs::Store store("physics.pairfilter.order");
	const Entity workspace = scene::InstallServices(store);
	physics::PreparePhysicsWorld(store, 4.0f);
	const auto part = [&](float x) {
		const Entity made = store.CreateInstance(scene::PartClass(), "Part");
		store.SetParent(made, workspace);
		store.Set(made, scene::Transform{core::CFrame{Vector3{x, 0, 0}}});
		store.Set(made, scene::Simulated{});
		store.Set(made, scene::Motion{});
		return made;
	};
	const Entity a = part(0.0f);
	const Entity b = part(0.8f);
	const Entity bare = store.Create();

	CHECK(DiagnosePair(store, a, b) == PairVerdict::Admitted);
	CHECK(DiagnosePair(store, a, bare) == PairVerdict::NotACollider);
	CHECK(DiagnosePair(store, a, a) == PairVerdict::NotACollider);

	// From the last filter to the first, each hiding the one before it.
	store.GetMutable<scene::Collider>(a)->Mask = spatial::LayerMask{};
	CHECK(DiagnosePair(store, a, b) == PairVerdict::MasksApart);

	REQUIRE(scene::RegisterCollisionGroup(store, "Debris") == scene::CollisionGroupStatus::Ok);
	scene::Collider debris = *store.Get<scene::Collider>(b);
	REQUIRE(
		scene::SetCollisionGroup(scene::CollisionGroupsOf(store), debris, core::Name("Debris")) ==
		scene::CollisionGroupStatus::Ok
	);
	store.Set(b, debris);
	REQUIRE(
		scene::SetCollisionGroupsCollidable(store, "Debris", "Default", false) ==
		scene::CollisionGroupStatus::Ok
	);
	CHECK(DiagnosePair(store, a, b) == PairVerdict::GroupsApart);

	REQUIRE(SetPairExcluded(store, b, a, true) == PairExclusionStatus::Ok);
	CHECK(SetPairExcluded(store, a, b, true) == PairExclusionStatus::Ok);
	CHECK(store.Resource<physics::PairExclusions>()->Pairs.size() == 1);
	CHECK(physics::PairExcluded(store, a, b));
	CHECK(DiagnosePair(store, a, b) == PairVerdict::Excluded);

	const Entity weld = store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Weld");
	store.SetParent(weld, a);
	store.Set(weld, scene::WeldConstraint{a, b});
	ecs::Scheduler scheduler;
	physics::RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, TICK);
	CHECK(DiagnosePair(store, b, a) == PairVerdict::SameAssembly);

	CHECK(SetPairExcluded(store, a, a, true) == PairExclusionStatus::InvalidPart);
	CHECK(SetPairExcluded(store, a, bare, true) == PairExclusionStatus::InvalidPart);
	CHECK(SetPairExcluded(store, a, bare, false) == PairExclusionStatus::Ok);

	// A snapshot carries the pairs. A destroyed part takes its own with it.
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	ecs::Store loaded("physics.pairfilter.loaded");
	core::ByteReader reader(saved.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(
		loaded.Resource<physics::PairExclusions>()->Pairs == store.Resource<physics::PairExclusions>()->Pairs
	);
	store.Destroy(b);
	CHECK(DiagnosePair(store, a, b) == PairVerdict::NotACollider);
	scheduler.Tick(store, TICK);
	CHECK(store.Resource<physics::PairExclusions>()->Pairs.empty());
}

TEST_CASE("a change under a sleeping body ends its touch once and wakes it", "[physics][pairfilter]") {
	enum class Change { Destroy, Exclude, Group, MoveSlab, MoveCrate, Streamed };
	const Change change = GENERATE(
		Change::Destroy, Change::Exclude, Change::Group, Change::MoveSlab, Change::MoveCrate, Change::Streamed
	);
	CAPTURE(static_cast<int>(change));
	RestingScene scene;
	ecs::Store &store = scene.Store;
	REQUIRE(physics::Sleeping(store, scene.Crate));
	REQUIRE(physics::Sleeping(store, scene.OtherCrate));
	const auto &world = *store.Resource<physics::PhysicsWorld>();
	REQUIRE(world.RestsAgainst(scene.Crate, scene.Slab));
	REQUIRE(scene.Events(scene.Crate, physics::ContactPhase::Persisted) == 0);

	switch (change) {
	case Change::Destroy:
		store.Destroy(scene.Slab);
		break;
	case Change::Exclude:
		REQUIRE(SetPairExcluded(store, scene.Crate, scene.Slab, true) == PairExclusionStatus::Ok);
		break;
	case Change::Group: {
		REQUIRE(scene::RegisterCollisionGroup(store, "Ghost") == scene::CollisionGroupStatus::Ok);
		scene::Collider ghost = *store.Get<scene::Collider>(scene.Crate);
		REQUIRE(
			scene::SetCollisionGroup(scene::CollisionGroupsOf(store), ghost, core::Name("Ghost")) ==
			scene::CollisionGroupStatus::Ok
		);
		store.Set(scene.Crate, ghost);
		REQUIRE(
			scene::SetCollisionGroupsCollidable(store, "Ghost", "Default", false) ==
			scene::CollisionGroupStatus::Ok
		);
		break;
	}
	case Change::MoveSlab:
		store.Set(scene.Slab, scene::Transform{core::CFrame{Vector3{0, -0.5f, 50}}});
		break;
	case Change::MoveCrate:
		store.Set(scene.Crate, scene::Transform{core::CFrame{Vector3{0, 30, 50}}});
		break;
	case Change::Streamed:
		store.Remove<scene::Collider>(scene.Slab);
		break;
	}

	size_t ended = 0;
	size_t began = 0;
	const float before = store.Get<scene::Transform>(scene.Crate)->Frame.Position.Y;
	for (int tick = 0; tick < 60; tick++) {
		scene.Scheduler.Tick(store, TICK);
		ended += scene.Events(scene.Crate, physics::ContactPhase::Ended);
		began += scene.Events(scene.Crate, physics::ContactPhase::Began);
		CHECK(
			scene.Events(scene.OtherCrate, physics::ContactPhase::Persisted) +
				world.RestsAgainst(scene.OtherCrate, scene.OtherSlab) ==
			1
		);
	}
	CHECK(ended == 1);
	CHECK(began == 0);
	CHECK(store.Get<scene::Transform>(scene.Crate)->Frame.Position.Y < before - 0.5f);
	CHECK(physics::Sleeping(store, scene.OtherCrate));
}
