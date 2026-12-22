#include <engine/ecs/Store.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/ClientLocale.hpp>
#include <string>

TEST_SUITE_ID("client.locale")
TEST_DEPENDS("engine.scene.localization")

using namespace engine;

TEST_CASE("a platform locale becomes a canonical tag or the default", "[client][localization]") {
	CHECK(client::LocaleFromPlatform("fr", "CA") == "fr-CA");
	CHECK(client::LocaleFromPlatform("de", nullptr) == "de");
	CHECK(client::LocaleFromPlatform("ja", "") == "ja");
	CHECK(client::LocaleFromPlatform("C", nullptr) == scene::DEFAULT_LOCALE);
	CHECK(client::LocaleFromPlatform(nullptr, nullptr) == scene::DEFAULT_LOCALE);
}

TEST_CASE("the latest of the player's choice and a script is shown", "[client][localization]") {
	scene::RegisterSceneClasses();
	ecs::Store first("client.locale.first");
	ecs::Store bare("client.locale.bare");
	scene::InstallServices(first);
	const world::WorldId shown{1};
	client::LocaleFollower follower;
	std::string choice;

	// Nobody chose, so the world follows the system, and a system change.
	CHECK(follower.Follow(first, shown, choice, "de") == "de");
	CHECK(follower.Follow(first, shown, choice, "fr-CA") == "fr-CA");
	CHECK(choice.empty());

	// The player chooses, then a script does, then the player again.
	choice = "es";
	CHECK(follower.Follow(first, shown, choice, "fr-CA") == "es");
	REQUIRE(scene::SetViewerLocale(first, "ja"));
	CHECK(follower.Follow(first, shown, choice, "fr-CA") == "ja");
	CHECK(choice == "ja");
	choice.clear();
	CHECK(follower.Follow(first, shown, choice, "fr-CA") == "fr-CA");

	// A world never shown before takes the choice, whatever it last held.
	choice = "ko";
	ecs::Store second("client.locale.second");
	scene::InstallServices(second);
	REQUIRE(scene::InstallLocalizationViewer(second, "pl"));
	CHECK(follower.Follow(second, world::WorldId{2}, choice, "fr-CA") == "ko");
	CHECK(choice == "ko");

	// A world with no service says nothing and changes nothing.
	CHECK(follower.Follow(bare, world::WorldId{3}, choice, "fr-CA").empty());
	CHECK(choice == "ko");
}
