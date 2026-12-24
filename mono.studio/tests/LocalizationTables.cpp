#include "LocalizationTables.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <studio/Commands.hpp>

TEST_SUITE_ID("studio.localization_tables")
TEST_DEPENDS("engine.gui.localization_document")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::gui::LocalizationDocument;

namespace {
	struct LocalizationJobs {
		LocalizationJobs() {
			engine::parallel::Jobs::Start(1);
		}
		~LocalizationJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	Entity AddLabel(Store &store, Entity parent, const char *name, std::string text) {
		const Entity label = store.CreateInstance(engine::gui::GuiClass("TextLabel"), name);
		store.SetParent(label, parent);
		store.SetProperty(label, Name("Text"), &text, sizeof(text));
		return label;
	}

	// Runs one recorded edit and answers whether it changed the world.
	template <class Body>
	bool Record(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		studio::CommandLog &commands,
		Body &&body
	) {
		const auto recording = commands.TryBeginRecording("localization");
		REQUIRE(recording.has_value());
		bool changed = false;
		universe.Enter(world, [&](Store &store) { changed = body(store); });
		REQUIRE(commands.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	}
}

TEST_CASE("a table is created, captured into, edited and undone", "[studio][localization]") {
	LocalizationJobs jobs;
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();
	engine::inputactions::RegisterInputActionClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("studio.localization")});
	studio::CommandLog commands(universe);
	engine::gui::DocumentReport report;
	Entity table;

	universe.Enter(world, [](Store &store) {
		engine::scene::InstallServices(store);
		const Entity gui = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "Menu");
		store.SetParent(gui, store.FindFirstRoot("ReplicatedStorage"));
		AddLabel(store, gui, "Play", "Play");
		AddLabel(store, gui, "PlayAgain", "Play");
		AddLabel(store, gui, "Score", "100");
		const bool off = false;
		store.SetProperty(
			AddLabel(store, gui, "Name", "Player one"), Name("AutoLocalize"), &off, sizeof(off)
		);
		const Name key("shop.title");
		store.SetProperty(AddLabel(store, gui, "Shop", "Shop"), Name("LocalizationKey"), &key, sizeof(key));
		const Entity map = store.CreateInstance(
			engine::ecs::Classes::Find(Name(engine::inputactions::MAP_CLASS)), "Controls"
		);
		store.SetParent(map, store.FindFirstRoot("ReplicatedStorage"));
		// One that reads like a label, and one no player is told of.
		std::string source = R"({"version": 1, "actions": [
			{"name": "Grab", "displayName": "Pick up", "category": "Hands", "bindings": [{"control": "keyboard/e"}]},
			{"name": "Play", "bindings": [{"control": "keyboard/p"}]},
			{"name": "Hidden", "rebindable": false, "bindings": [{"control": "keyboard/h"}]}]})";
		REQUIRE(store.SetProperty(map, Name("Value"), &source, sizeof(source)));
	});

	REQUIRE(Record(universe, world, commands, [&](Store &store) {
		table = studio::CreateLocalizationTable(store, world, commands);
		return table != engine::ecs::NULL_ENTITY;
	}));
	const auto edit = [&](const std::function<bool(Store &, LocalizationDocument &)> &body) {
		return Record(universe, world, commands, [&](Store &store) {
			return studio::EditLocalizationTable(
				store,
				world,
				table,
				commands,
				"edit",
				[&](LocalizationDocument &document) { return body(store, document); },
				report
			);
		});
	};
	const auto read = [&] {
		LocalizationDocument document;
		std::string source;
		universe.Enter(world, [&](Store &store) {
			CHECK(studio::LocalizationTablesOf(store) == std::vector{table});
			CHECK(engine::gui::ReadLocalizationTable(store, table, document, source, report));
		});
		return document;
	};

	// Each message once, with the keyed label by its key. A number and a label
	// that does not localize are left out.
	size_t added = 0;
	const auto capture = [&](Store &store, LocalizationDocument &document) {
		added = studio::CaptureLabelText(store, document);
		return added > 0;
	};
	REQUIRE(edit(capture));
	CHECK(added == 4);
	LocalizationDocument document = read();
	REQUIRE(document.Rows.size() == 4);
	REQUIRE(document.Find("Pick up") != nullptr);
	CHECK(document.Find("Pick up")->Context.ends_with("Controls, Grab"));
	CHECK(document.Find("Hands") != nullptr);
	REQUIRE(document.Find("Play") != nullptr);
	CHECK(document.Find("Play")->Context.find("Menu") != std::string::npos);
	REQUIRE(document.Find("shop.title") != nullptr);
	CHECK(document.Find("shop.title")->Source == "Shop");

	// Nothing new: no edit is recorded.
	CHECK_FALSE(edit(capture));

	REQUIRE(edit([](Store &, LocalizationDocument &rows) { return rows.SetValue("Play", "fr", "Jouer"); }));
	universe.Enter(world, [](Store &store) {
		engine::gui::LocalizedMessage message;
		message.Source = "Play";
		CHECK(engine::gui::WorldLocalization(store).Resolve(message, "fr") == "Jouer");
	});

	REQUIRE(commands.Undo());
	CHECK(read().Locales.empty());
	REQUIRE(commands.Redo());
	document = read();
	CHECK(document.Find("Play")->Values == std::vector<std::string>{"Jouer"});

	// A file round trip gives the same table, and a bad file changes nothing.
	const auto path =
		std::filesystem::temp_directory_path() /
		("atomic-localization-" + std::to_string(reinterpret_cast<uintptr_t>(&universe)) + ".csv");
	REQUIRE(studio::WriteLocalizationFile(path, document, report));
	LocalizationDocument loaded;
	REQUIRE(studio::ReadLocalizationFile(path, loaded, report));
	CHECK(engine::gui::EncodeLocalizationCsv(loaded) == engine::gui::EncodeLocalizationCsv(document));
	std::ofstream(path, std::ios::trunc) << "Key,Source\na,b\na,c\n";
	CHECK_FALSE(studio::ReadLocalizationFile(path, loaded, report));
	CHECK(loaded.Rows.size() == 4);
	std::filesystem::remove(path);
	CHECK_FALSE(studio::WriteLocalizationFile("/no/such/folder/table.csv", document, report));
	CHECK_FALSE(report.Issues.empty());
}
