#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scene.localization")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	std::string Text(const Store &store, Entity instance, std::string_view property) {
		std::string value = "unread";
		REQUIRE(store.GetProperty(instance, Name(property), &value, sizeof(value)));
		return value;
	}

	bool Write(Store &store, Entity instance, std::string_view property, std::string value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(value));
	}
}

TEST_CASE("a world's viewer chooses a locale and a server has none", "[scene][localization]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	Store store("localization.viewer");
	CHECK_FALSE(InstallLocalizationViewer(store, "fr"));
	CHECK(ViewerLocale(store) == "en");
	InstallServices(store);
	const Entity service = LocalizationServiceOf(store);
	REQUIRE(service != NULL_ENTITY);
	SyncReplicate(store);
	CHECK(VisibleToClients(store, service));

	// With nobody looking there is nothing to choose.
	CHECK_FALSE(SetViewerLocale(store, "fr"));
	CHECK_FALSE(Write(store, service, "LocaleId", "fr"));
	CHECK(Text(store, service, "LocaleId") == "en");

	REQUIRE(InstallLocalizationViewer(store, "fr_CA.UTF-8"));
	CHECK(ViewerLocale(store) == "fr-CA");
	CHECK(Text(store, service, "SystemLocaleId") == "fr-CA");
	// Nobody has chosen yet, so the interface follows the system.
	REQUIRE(InstallLocalizationViewer(store, "de"));
	CHECK(ViewerLocale(store) == "de");

	REQUIRE(Write(store, service, "LocaleId", "pt_br"));
	CHECK(Text(store, service, "LocaleId") == "pt-BR");
	CHECK_FALSE(Write(store, service, "LocaleId", "not a locale"));
	CHECK_FALSE(Write(store, service, "LocaleId", std::string(4096, 'a')));
	CHECK_FALSE(Write(store, service, "SystemLocaleId", "en"));
	REQUIRE(InstallLocalizationViewer(store, "ja"));
	CHECK(ViewerLocale(store) == "pt-BR");
	CHECK(Text(store, service, "SystemLocaleId") == "ja");
	REQUIRE(InstallLocalizationViewer(store, "???"));
	CHECK(Text(store, service, "SystemLocaleId") == "en");

	// A reader's locale does not follow the file.
	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	engine::core::ByteReader reader(writer.Bytes());
	Store loaded("localization.loaded");
	REQUIRE(loaded.Load(reader));
	CHECK(ViewerLocale(loaded) == "en");
}

TEST_CASE("a player's reported locale is checked before it is kept", "[scene][localization]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	Store store("localization.player");
	InstallServices(store);
	const Entity player = AddPlayer(store, "Ada");
	REQUIRE(player != NULL_ENTITY);
	CHECK(Text(store, player, "LocaleId").empty());
	CHECK_FALSE(SetPlayerLocale(store, player, ""));
	CHECK_FALSE(SetPlayerLocale(store, player, std::string(64, 'x')));
	CHECK_FALSE(SetPlayerLocale(store, LocalizationServiceOf(store), "fr"));
	CHECK_FALSE(SetPlayerLocale(store, NULL_ENTITY, "fr"));
	CHECK(Text(store, player, "LocaleId").empty());
	REQUIRE(SetPlayerLocale(store, player, "ZH_hant_tw"));
	CHECK(Text(store, player, "LocaleId") == "zh-Hant-TW");
	CHECK_FALSE(Write(store, player, "LocaleId", "fr"));
}

TEST_CASE("a localization table says which language its source is in", "[scene][localization]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	Store store("localization.table");
	const Entity table =
		store.CreateInstance(engine::ecs::Classes::Find(Name("LocalizationTable")), "Strings");
	REQUIRE(table != NULL_ENTITY);
	CHECK(Text(store, table, "SourceLocaleId") == "en");
	CHECK_FALSE(Write(store, table, "SourceLocaleId", "no such thing"));
	REQUIRE(Write(store, table, "SourceLocaleId", "ES-419"));

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	engine::core::ByteReader reader(writer.Bytes());
	Store loaded("localization.table.loaded");
	REQUIRE(loaded.Load(reader));
	CHECK(Text(loaded, loaded.FindFirstRoot("Strings"), "SourceLocaleId") == "es-419");
}
