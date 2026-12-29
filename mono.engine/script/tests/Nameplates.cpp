#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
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
}
