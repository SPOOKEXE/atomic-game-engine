// Instances outside Workspace carry `OutsideWorld`, instances in it carry
// `InsideWorld`, and rows that are not instances carry neither.

#include <engine/core/Bytes.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.worldmembership")

namespace {
	using namespace engine;

	ecs::Entity Storage(const ecs::Store &store) {
		return scene::ServiceOf(store, ecs::Classes::Find(core::Name("ServerStorage")));
	}
}

TEST_CASE("only instances outside Workspace carry the outside marker", "[scene][world-membership]") {
	scene::RegisterSceneClasses();
	ecs::Store store("membership");
	scene::InstallServices(store);
	const ecs::Entity workspace = scene::WorkspaceOf(store);
	const ecs::Entity storage = Storage(store);
	REQUIRE(storage != ecs::NULL_ENTITY);

	const ecs::Entity floor = store.CreateInstance(scene::PartClass(), "Floor");
	REQUIRE(store.SetParent(floor, workspace));
	const ecs::Entity map = store.CreateInstance(scene::ModelClass(), "Map");
	REQUIRE(store.SetParent(map, storage));
	const ecs::Entity wall = store.CreateInstance(scene::PartClass(), "Wall");
	REQUIRE(store.SetParent(wall, map));
	const ecs::Entity loose = store.CreateInstance(scene::PartClass(), "Loose");

	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::OutsideWorld>(workspace));
	CHECK_FALSE(store.Has<scene::OutsideWorld>(floor));
	CHECK(store.Has<scene::OutsideWorld>(storage));
	CHECK(store.Has<scene::OutsideWorld>(map));
	CHECK(store.Has<scene::OutsideWorld>(wall));
	CHECK(store.Has<scene::OutsideWorld>(loose));

	// Moving a model moves everything under it.
	REQUIRE(store.SetParent(map, workspace));
	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::OutsideWorld>(map));
	CHECK_FALSE(store.Has<scene::OutsideWorld>(wall));

	// A move whose change record was cleared before the sync saw it still lands.
	REQUIRE(store.SetParent(map, storage));
	store.ClearChanges();
	scene::SyncWorldMembership(store);
	CHECK(store.Has<scene::OutsideWorld>(map));
	CHECK(store.Has<scene::OutsideWorld>(wall));
	CHECK_FALSE(store.Has<scene::OutsideWorld>(floor));
}

TEST_CASE("a world with no Workspace marks nothing", "[scene][world-membership]") {
	scene::RegisterSceneClasses();
	ecs::Store store("membership.bare");
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
	CHECK(scene::SyncWorldMembership(store) == 0);
	CHECK_FALSE(store.Has<scene::OutsideWorld>(part));
	CHECK_FALSE(store.Has<scene::InsideWorld>(part));
}

TEST_CASE("instances in Workspace carry the inside marker", "[scene][world-membership]") {
	scene::RegisterSceneClasses();
	ecs::Store store("membership.inside");
	scene::InstallServices(store);
	const ecs::Entity workspace = scene::WorkspaceOf(store);
	const ecs::Entity storage = Storage(store);
	const ecs::Entity model = store.CreateInstance(scene::ModelClass(), "Model");
	REQUIRE(store.SetParent(model, workspace));
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
	REQUIRE(store.SetParent(part, model));
	const ecs::Entity bare = store.Create();
	store.Set(bare, scene::Transform{});

	scene::SyncWorldMembership(store);
	for (const ecs::Entity inside : {workspace, model, part}) {
		CHECK(store.Has<scene::InsideWorld>(inside));
		CHECK_FALSE(store.Has<scene::OutsideWorld>(inside));
	}
	CHECK(store.Has<scene::OutsideWorld>(storage));
	CHECK_FALSE(store.Has<scene::InsideWorld>(storage));
	// A row that is not an instance is neither.
	CHECK_FALSE(store.Has<scene::InsideWorld>(bare));
	CHECK_FALSE(store.Has<scene::OutsideWorld>(bare));

	// Storage and back, through the subtree re-walk.
	REQUIRE(store.SetParent(model, storage));
	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::InsideWorld>(part));
	CHECK(store.Has<scene::OutsideWorld>(part));
	REQUIRE(store.SetParent(model, workspace));
	scene::SyncWorldMembership(store);
	CHECK(store.Has<scene::InsideWorld>(part));
	CHECK_FALSE(store.Has<scene::OutsideWorld>(part));

	// A Workspace that is no longer a root is no Workspace, and in a world
	// without one every instance loses both markers.
	REQUIRE(store.SetParent(workspace, storage));
	REQUIRE(scene::WorkspaceOf(store) == ecs::NULL_ENTITY);
	scene::SyncWorldMembership(store);
	CHECK_FALSE(store.Has<scene::InsideWorld>(part));
	CHECK(store.CountMatching<scene::InsideWorld>() == 0);
	CHECK(store.CountMatching<scene::OutsideWorld>() == 0);
}

TEST_CASE("instances created and destroyed between syncs are marked", "[scene][world-membership]") {
	scene::RegisterSceneClasses();
	ecs::Store store("membership.churn");
	scene::InstallServices(store);
	const ecs::Entity workspace = scene::WorkspaceOf(store);
	const ecs::Entity doomed = store.CreateInstance(scene::PartClass(), "Doomed");
	REQUIRE(store.SetParent(doomed, workspace));
	scene::SyncWorldMembership(store);

	// The churn a spawner makes: some parented, one left without a parent,
	// a model filled before it is parented, and an old part destroyed.
	const ecs::Entity placed = store.CreateInstance(scene::PartClass(), "Placed");
	REQUIRE(store.SetParent(placed, workspace));
	const ecs::Entity loose = store.CreateInstance(scene::PartClass(), "Loose");
	const ecs::Entity model = store.CreateInstance(scene::ModelClass(), "Model");
	const ecs::Entity inner = store.CreateInstance(scene::PartClass(), "Inner");
	REQUIRE(store.SetParent(inner, model));
	REQUIRE(store.SetParent(model, workspace));
	store.DestroyInstance(doomed);

	scene::SyncWorldMembership(store);
	for (const ecs::Entity inside : {placed, model, inner}) {
		CHECK(store.Has<scene::InsideWorld>(inside));
		CHECK_FALSE(store.Has<scene::OutsideWorld>(inside));
	}
	CHECK(store.Has<scene::OutsideWorld>(loose));
	CHECK(store.Has<scene::Unpresented>(loose));
	CHECK_FALSE(store.Has<scene::InsideWorld>(loose));

	// A part created inside a model that stays unparented is storage too.
	const ecs::Entity stored = store.CreateInstance(scene::ModelClass(), "Stored");
	const ecs::Entity storedPart = store.CreateInstance(scene::PartClass(), "StoredPart");
	REQUIRE(store.SetParent(storedPart, stored));
	scene::SyncWorldMembership(store);
	CHECK(store.Has<scene::OutsideWorld>(stored));
	CHECK(store.Has<scene::OutsideWorld>(storedPart));
}

TEST_CASE("a grown or edited world is walked whole only once", "[scene][world-membership][profile]") {
	scene::RegisterSceneClasses();
	ecs::Store store("membership.walks");
	const ecs::Entity workspace = scene::InstallServices(store);
	const auto walks = [] {
		double total = 0;
		for (const core::Counter &counter : core::Metrics::Drain())
			if (counter.Name == core::Name("scene.world_membership.walks")) total += counter.Value;
		return total;
	};
	core::Metrics::Clear();
	scene::SyncWorldMembership(store);
	CHECK(walks() == 1);

	ecs::Entity last = workspace;
	for (int round = 0; round < 20; round++) {
		const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
		REQUIRE(store.SetParent(part, round % 4 == 0 ? workspace : last));
		// A replicated row writes its class again with the same value.
		const ecs::InstanceClass made = *store.Get<ecs::InstanceClass>(part);
		store.Set(part, made);
		if (round % 2 == 0) store.ClearChanges();
		scene::SyncWorldMembership(store);
		CHECK(store.Has<scene::InsideWorld>(part));
		last = part;
	}
	CHECK(walks() == 0);

	// A loaded world has no list of what moved, so it is walked.
	core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	ecs::Store loaded("membership.walks.loaded");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	scene::SyncWorldMembership(loaded);
	CHECK(walks() == 1);
	CHECK(loaded.CountMatching<scene::InsideWorld>() == store.CountMatching<scene::InsideWorld>());
	CHECK(loaded.CountMatching<scene::OutsideWorld>() == store.CountMatching<scene::OutsideWorld>());
}
