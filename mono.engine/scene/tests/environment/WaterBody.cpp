// The water classes: what an inserted one carries and what a script may write.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.waterbody")

using namespace engine;

TEST_CASE("inserted water carries its rows and stands in the world", "[scene][water]") {
	scene::RegisterSceneClasses();
	ecs::Store store{"water-classes"};
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
	store.SetParent(lake, workspace);
	CHECK(store.Has<scene::Transform>(lake));
	CHECK(store.Has<scene::WaterBody>(lake));
	CHECK(store.Has<scene::WaterWaves>(lake));
	CHECK(store.Has<scene::WaterBalance>(lake));
	CHECK(store.Has<scene::WaterLedger>(lake));
	CHECK(store.Has<scene::WaterAppearance>(lake));
	CHECK(store.Has<scene::WaterCells>(lake));
	CHECK_FALSE(store.Has<scene::Collider>(lake));
	const ecs::Entity spring = store.CreateInstance(scene::WaterSourceClass(), "Spring");
	CHECK(store.Has<scene::Transform>(spring));
	CHECK(store.Has<scene::WaterSource>(spring));
	const ecs::Entity tile = store.CreateInstance(scene::WaterTileClass(), "Tile");
	CHECK(store.Has<scene::WaterTile>(tile));
	const ecs::Entity point = store.CreateInstance(scene::WaterPointClass(), "Point");
	store.SetParent(point, lake);
	CHECK(store.Has<scene::Transform>(point));
	CHECK(store.Has<scene::WaterPoint>(point));
	const ecs::Entity floats = store.CreateInstance(scene::BuoyancyClass(), "Buoyancy");
	CHECK(store.Get<scene::Buoyancy>(floats)->Enabled);
	CHECK_FALSE(store.Has<scene::Transform>(floats));

	for (const char *name : {"WaterBody", "WaterPoint", "WaterSource", "WaterTile", "Buoyancy"})
		CHECK(ecs::Classes::Find(core::Name(name)).IsValid());
	for (const char *name :
		 {"scene.WaterBody",
		  "scene.WaterWaves",
		  "scene.WaterBalance",
		  "scene.WaterLedger",
		  "scene.WaterAppearance",
		  "scene.WaterPoint",
		  "scene.WaterCells",
		  "scene.WaterSource",
		  "scene.WaterTile",
		  "scene.Buoyancy"}) {
		INFO(name);
		CHECK(ecs::Components::Find(core::Name(name)).IsValid());
	}
	// A second registration changes nothing.
	const auto before = scene::WaterBodyClass();
	scene::RegisterSceneClasses();
	CHECK(scene::WaterBodyClass() == before);
}
