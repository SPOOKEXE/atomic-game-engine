// A real Studio script tab kept in step with its staged file, both ways.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <studio/Editor.hpp>
#include <thread>

TEST_SUITE_ID("studio.external-editor-sync")

namespace {
	std::string ReadAll(const std::filesystem::path &path) {
		std::ifstream input(path, std::ios::binary);
		std::stringstream text;
		text << input.rdbuf();
		return text.str();
	}

	// Writes as an external editor would, with a stamp no coarse clock can
	// confuse with the previous write.
	void WriteExternally(const std::filesystem::path &path, const std::string_view text) {
		std::filesystem::file_time_type before = std::filesystem::last_write_time(path);
		{
			std::ofstream output(path, std::ios::binary | std::ios::trunc);
			output << text;
		}
		std::filesystem::last_write_time(path, before + std::chrono::seconds(2));
	}
}

TEST_CASE("a script tab and its staged file follow each other", "[studio][external-editor]") {
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / "atomic-studio-external-sync-test";
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);

	engine::scene::EnsureClassTree();
	engine::script::ScriptClass();

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("Sync");
	editor.Active = editor.Universe->Create(settings);
	REQUIRE(editor.Active.IsValid());

	// `true` stands in for the desktop editor: it starts and leaves at once.
	editor.Prefs.SourceEditor.Kind = studio::ExternalEditorKind::Custom;
	editor.Prefs.SourceEditor.Executable = "true";
	editor.Prefs.SourceEditor.StagingFolder = root.string();

	engine::ecs::Entity script = engine::ecs::NULL_ENTITY;
	editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
		script = store.CreateInstance(engine::script::ScriptClass(), "Door");
	});
	editor.OpenScriptTab(editor.Active, script);
	REQUIRE(editor.Scripts.size() == 1);
	studio::OpenScript &tab = editor.Scripts.back();
	tab.Text = "print('studio')";
	tab.Modified = true;

	editor.OpenScriptExternally(tab);
	REQUIRE(tab.External.Active());
	const std::filesystem::path staged = tab.External.Path;
	CHECK(staged.string().starts_with(root.string()));
	CHECK(staged.extension() == ".luau");
	CHECK(ReadAll(staged) == "print('studio')");

	// Studio to file.
	tab.Text = "print('typed in studio')";
	REQUIRE(editor.RefreshExternalScript(tab, true));
	CHECK(ReadAll(staged) == "print('typed in studio')");

	// File to Studio, left unsaved by default.
	WriteExternally(staged, "print('typed outside')");
	REQUIRE(editor.RefreshExternalScript(tab, true));
	CHECK(tab.Text == "print('typed outside')");
	CHECK(tab.Modified);

	// File to Studio and on into the game.
	editor.Prefs.SourceEditor.SaveOnChange = true;
	WriteExternally(staged, "print('saved from outside')");
	tab.ExternalCheckAt = 0.0;
	REQUIRE(editor.RefreshExternalScript(tab));
	CHECK(tab.Text == "print('saved from outside')");
	CHECK_FALSE(tab.Modified);
	CHECK(tab.SourceBaseline == "print('saved from outside')");

	// Both sides changing differently is a conflict, not a silent overwrite.
	tab.Text = "print('studio side')";
	WriteExternally(staged, "print('editor side')");
	REQUIRE(editor.RefreshExternalScript(tab, true));
	CHECK(tab.External.Conflict);
	CHECK(tab.Text == "print('studio side')");
	CHECK(ReadAll(staged) == "print('editor side')");

	// Closing the tab removes its staged file, and the world's folder it was alone in.
	const std::filesystem::path slot = staged.parent_path();
	editor.CloseScriptTab(0);
	CHECK_FALSE(std::filesystem::exists(staged));
	CHECK_FALSE(std::filesystem::exists(slot));

	std::filesystem::remove_all(root, ignored);
}

#if !defined(_WIN32)
TEST_CASE("a launched editor's save reaches the script", "[studio][external-editor]") {
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / "atomic-studio-external-launch-test";
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);

	engine::scene::EnsureClassTree();
	engine::script::ScriptClass();

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("Launch");
	editor.Active = editor.Universe->Create(settings);

	// A real process given the argument template, standing in for a desktop
	// editor that writes the file it was handed and exits. The template is
	// long enough to live on the heap, so a launch reading it after it was
	// freed sends the program garbage rather than this.
	editor.Prefs.SourceEditor.Kind = studio::ExternalEditorKind::Custom;
	editor.Prefs.SourceEditor.Executable = "sh";
	editor.Prefs.SourceEditor.Arguments = "-c \"printf 'print(42)' > $0\" {file}";
	editor.Prefs.SourceEditor.StagingFolder = root.string();
	editor.Prefs.SourceEditor.SaveOnChange = true;

	engine::ecs::Entity script = engine::ecs::NULL_ENTITY;
	editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
		script = store.CreateInstance(engine::script::ScriptClass(), "Launched");
	});
	editor.OpenScriptTab(editor.Active, script);
	REQUIRE(editor.Scripts.size() == 1);
	studio::OpenScript &tab = editor.Scripts.back();
	tab.Text = "print(1)";
	tab.Modified = true;

	editor.OpenScriptExternally(tab);
	REQUIRE(tab.External.Active());
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (tab.Text != "print(42)" && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		tab.ExternalCheckAt = 0.0;
		REQUIRE(editor.RefreshExternalScript(tab));
	}
	CHECK(tab.Text == "print(42)");
	CHECK_FALSE(tab.Modified);
	CHECK(tab.SourceBaseline == "print(42)");

	editor.CloseScriptTab(0);
	std::filesystem::remove_all(root, ignored);
}
#endif
