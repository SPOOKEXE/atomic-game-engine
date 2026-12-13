#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.gui.world_localization")
TEST_DEPENDS("engine.gui.localization_document")

using namespace engine;
using namespace engine::gui;

namespace {
	// Stand-ins for what `scene` declares, which this module names and never
	// links: the table class, its text and its source locale.
	struct TableText {
		std::string Value;
	};
	struct TableSource {
		std::string LocaleId = "en";
	};

	ecs::ClassId StandInTableClass() {
		static const ecs::ClassId table = [] {
			RegisterGuiClasses();
			ecs::Components::Register<TableText>("scene.TextContent");
			ecs::Components::Register<TableSource>("scene.LocalizationSource");
			const ecs::ClassId made = ecs::Classes::Register(
				"LocalizationTable",
				ecs::Classes::Find(core::Name("Instance")),
				std::array{ecs::Components::Of<TableText>(), ecs::Components::Of<TableSource>()}
			);
			ecs::Classes::Property<&TableText::Value>(made, "Value");
			ecs::Classes::Property<&TableSource::LocaleId>(made, "SourceLocaleId");
			return made;
		}();
		return table;
	}

	struct Words {
		ecs::Store Data{"gui.world_localization"};
		ecs::Entity Replicated;
		ecs::Entity Service;

		Words() {
			StandInTableClass();
			const ecs::ClassId folder = ecs::Classes::Find(core::Name("Instance"));
			Service = Data.CreateInstance(folder, "LocalizationService");
			Replicated = Data.CreateInstance(folder, "ReplicatedStorage");
		}

		ecs::Entity Table(ecs::Entity parent, std::string csv, const char *name = "Table") {
			const ecs::Entity table = Data.CreateInstance(StandInTableClass(), name);
			Data.SetParent(table, parent);
			Data.Set(table, TableText{std::move(csv)});
			return table;
		}

		std::string Says(std::string source, std::string_view locale) {
			LocalizedMessage message;
			message.Source = std::move(source);
			return WorldLocalization(Data).Resolve(message, locale);
		}
	};
}

TEST_CASE("the tables of a world become one catalogue", "[gui][localization]") {
	Words words;
	CHECK(WorldLocalization(words.Data).TextCount() == 0);

	const ecs::Entity shared = words.Table(words.Replicated, "Source,fr\nPlay,Jouer\nQuit,Quitter\n");
	const ecs::Entity own = words.Table(words.Service, "Source,fr\nPlay,Lancer\n");
	const ecs::Entity loose = words.Table(ecs::NULL_ENTITY, "Source,fr\nQuit,Partir\n");
	CHECK(LocalizationTables(words.Data) == std::vector{shared, own});

	// The service wins over what is shared, and a table elsewhere does not count.
	CHECK(words.Says("Play", "fr") == "Lancer");
	CHECK(words.Says("Quit", "fr-CA") == "Quitter");

	// A broken table is left out and the others still count.
	words.Data.Set(own, TableText{"Source,fr\nPlay,a\nPlay,b\n"});
	CHECK(words.Says("Play", "fr") == "Jouer");
	LocalizationDocument document;
	std::string sourceLocale;
	DocumentReport report;
	CHECK_FALSE(ReadLocalizationTable(words.Data, own, document, sourceLocale, report));
	REQUIRE_FALSE(report.Issues.empty());
	CHECK(report.Issues.front().SourceLine == 3);

	// Moving, editing and removing a table all show at the next read.
	words.Data.SetParent(loose, words.Service);
	CHECK(words.Says("Quit", "fr") == "Partir");
	REQUIRE(ReadLocalizationTable(words.Data, loose, document, sourceLocale, report));
	CHECK(sourceLocale == "en");
	REQUIRE(document.SetValue("Quit", "fr", "Fermer"));
	REQUIRE(WriteLocalizationTable(words.Data, loose, document));
	CHECK(words.Says("Quit", "fr") == "Fermer");
	words.Data.DestroyInstance(loose);
	CHECK(words.Says("Quit", "fr") == "Quitter");

	CHECK_FALSE(WriteLocalizationTable(words.Data, words.Service, document));
	CHECK_FALSE(ReadLocalizationTable(words.Data, loose, document, sourceLocale, report));
}

TEST_CASE("the catalogue is kept until a table changes", "[gui][localization]") {
	Words words;
	const ecs::Entity table = words.Table(words.Service, "Source,fr\nPlay,Jouer\n");
	(void)WorldLocalization(words.Data);
	const auto built = words.Data.Resource<LocalizationCache>()->Catalogue;
	REQUIRE(built != nullptr);

	// An unrelated instance, and a write of the same text, build nothing.
	words.Data.CreateInstance(ecs::Classes::Find(core::Name("Instance")), "Elsewhere");
	words.Data.Set(table, TableText{"Source,fr\nPlay,Jouer\n"});
	(void)WorldLocalization(words.Data);
	CHECK(words.Data.Resource<LocalizationCache>()->Catalogue == built);

	words.Data.Set(table, TableText{"Source,fr\nPlay,Lancer\n"});
	(void)WorldLocalization(words.Data);
	CHECK(words.Data.Resource<LocalizationCache>()->Catalogue != built);
}

TEST_CASE("a root table is read first for what is under it", "[gui][localization]") {
	Words words;
	words.Table(words.Service, "Key,Source,fr\n,Play,Jouer\nquit,Quit,Quitter\n");
	const ecs::Entity own = words.Table(ecs::NULL_ENTITY, "Source,fr\nPlay,Lancer\n", "Own");
	const ecs::Entity screen = words.Data.CreateInstance(GuiClass("ScreenGui"), "Screen");
	LocalizationScope scope;
	scope.RootLocalizationTable = own;
	words.Data.Set(screen, scope);
	const ecs::Entity label = words.Data.CreateInstance(GuiClass("TextLabel"), "Label");
	words.Data.SetParent(label, screen);
	const ecs::Entity other = words.Data.CreateInstance(GuiClass("TextLabel"), "Other");

	const LocalizationCatalogue &world = WorldLocalization(words.Data);
	const LocalizationCatalogue *root = RootCatalogue(words.Data, label, world);
	REQUIRE(root != nullptr);
	CHECK(root->HasSource("Play"));
	CHECK_FALSE(root->HasKey("quit"));
	CHECK(RootCatalogue(words.Data, other, world) == nullptr);

	TextResolutionRequest request;
	request.Catalogue = &world;
	request.Locale = "fr";
	Label text;
	text.Text = "Play";
	CHECK(ResolveText(words.Data, label, text, request) == "Lancer");
	CHECK(ResolveText(words.Data, other, text, request) == "Jouer");
	// What the root table lacks still comes from the world.
	text.Text = "Quit";
	CHECK(ResolveText(words.Data, label, text, request) == "Quitter");

	CHECK(LocalizesOwnText(words.Data, label));
	scope.AutoLocalize = false;
	words.Data.Set(screen, scope);
	CHECK_FALSE(LocalizesOwnText(words.Data, label));
	CHECK(LocalizesOwnText(words.Data, other));
}
