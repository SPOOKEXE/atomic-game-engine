#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/script/Nameplates.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.script.nameplates")

using namespace engine;

TEST_CASE("a player's character shows its display name over its head and follows renames", "[nameplate]") {
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store store("nameplates");
	scene::InstallServices(store);
	REQUIRE(scene::WorkspaceOf(store) != ecs::NULL_ENTITY);
	const auto player = scene::AddPlayer(store, "player_one", false, 7);
	store.GetMutable<scene::PlayerIdentity>(player)->DisplayName = core::Name("Captain One");
	CHECK(script::SyncNameplates(store) == 0);
	const auto model = scene::LoadCharacter(store, player);
	REQUIRE(model != ecs::NULL_ENTITY);

	CHECK(script::SyncNameplates(store) == 1);
	const auto plate = store.FindFirstChild(model, script::NAMEPLATE_NAME);
	REQUIRE(plate != ecs::NULL_ENTITY);
	const auto *billboard = store.Get<gui::Billboard>(plate);
	REQUIRE(billboard != nullptr);
	CHECK(billboard->Adornee == store.FindFirstChild(model, "Head"));
	CHECK(billboard->PlayerToHideFrom == player);
	const auto label = store.FindFirstChild(plate, "DisplayName");
	REQUIRE(store.Get<gui::Label>(label) != nullptr);
	CHECK(store.Get<gui::Label>(label)->Text == "Captain One");
	CHECK(script::SyncNameplates(store) == 0);

	store.GetMutable<scene::PlayerIdentity>(player)->DisplayName = core::Name("Admiral");
	CHECK(script::SyncNameplates(store) == 1);
	CHECK(store.Get<gui::Label>(label)->Text == "Admiral");

	// An empty display name falls back to the player's instance name.
	store.GetMutable<scene::PlayerIdentity>(player)->DisplayName = core::Name();
	CHECK(script::SyncNameplates(store) == 1);
	CHECK(store.Get<gui::Label>(label)->Text == "player_one");
	// Every world with a player has one, so it may not cost every publish a look at all labels.
	CHECK_FALSE(store.ComponentMutationEscaped(ecs::Components::Of<gui::Label>()));

	// On the underside of a planet over its head is down, and it stays there.
	const auto planet = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	scene::TerrainPlanet row;
	row.Position = {0.0f, 1'000.0f, 0.0f};
	row.Radius = 900.0f;
	store.Set(planet, row);
	store.SetParent(planet, scene::TerrainInstanceOf(store));
	const auto root = store.Get<scene::Character>(model)->Root;
	auto &placed = store.GetMutable<scene::Transform>(root)->Frame;
	placed = scene::StoodUpright(placed, -core::Vector3::YAxis);
	CHECK(script::SyncNameplates(store) == 1);
	billboard = store.Get<gui::Billboard>(plate);
	CHECK(billboard->StudsOffsetWorldSpace.Y < -0.999f);
	CHECK(billboard->ExtentsOffsetWorldSpace == billboard->StudsOffsetWorldSpace);
	CHECK(script::SyncNameplates(store) == 0);
	store.DestroyInstance(planet);
	CHECK(script::SyncNameplates(store) == 1);
	CHECK(store.Get<gui::Billboard>(plate)->StudsOffsetWorldSpace == core::Vector3::YAxis);
}
