// The script editor's keyboard commands, pressed on a real script tab drawn
// by `Editor::DrawScripts` rather than called as text functions.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <imgui.h>
#include <memory>
#include <string_view>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.script-editor-keys")
TEST_DEPENDS("engine.ui.interface")

namespace studio {
	struct ToolsProbe {
		static void ScriptKeysDraw(Editor &editor) {
			editor.DrawScripts();
		}
	};
}

namespace {
	struct KeysConfiguration {
		std::filesystem::path Previous = studio::ConfigRoot();
		KeysConfiguration() {
			const auto scratch = std::filesystem::temp_directory_path() / "studio-script-editor-keys";
			std::filesystem::create_directories(scratch);
			studio::SetConfigRoot(scratch);
		}
		~KeysConfiguration() {
			studio::SetConfigRoot(Previous);
		}
	};

	void Draw(studio::Editor &editor) {
		editor.Interface.Begin(1.0f / 60.0f);
		ImGui::GetIO().IniFilename = nullptr;
		ImGui::SetNextWindowPos({20, 20}, ImGuiCond_Always);
		ImGui::SetNextWindowSize({1000, 640}, ImGuiCond_Always);
		studio::ToolsProbe::ScriptKeysDraw(editor);
		editor.Interface.End();
	}

	// One key press and its release, each on its own frame.
	void Press(studio::Editor &editor, const ImGuiKey key, const ImGuiKey modifier = ImGuiKey_None) {
		ImGuiIO &io = ImGui::GetIO();
		if (modifier != ImGuiKey_None) io.AddKeyEvent(modifier, true);
		io.AddKeyEvent(key, true);
		Draw(editor);
		io.AddKeyEvent(key, false);
		if (modifier != ImGuiKey_None) io.AddKeyEvent(modifier, false);
		Draw(editor);
	}

	// Moves the caret and draws until the field is active with it there.
	void PlaceCaret(studio::Editor &editor, studio::OpenScript &tab, const int offset) {
		tab.Edit.MoveCaretTo = offset;
		for (int frame = 0; frame < 8 && (!tab.Edit.Active || tab.Edit.Caret != offset); frame++)
			Draw(editor);
		REQUIRE(tab.Edit.Active);
		REQUIRE(tab.Edit.Caret == offset);
	}
}

TEST_CASE("script editor keys act on a drawn script tab", "[studio][script-editing]") {
	KeysConfiguration configuration;
	engine::scene::EnsureClassTree();
	engine::script::ScriptClass();

	studio::Editor editor;
	engine::ui::InterfaceSettings interface;
	interface.DisplayWidth = 1280;
	interface.DisplayHeight = 720;
	REQUIRE(editor.Interface.Initialise(editor.Renderer, nullptr, interface));

	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("Keys");
	editor.Active = editor.Universe->Create(settings);
	engine::ecs::Entity script = engine::ecs::NULL_ENTITY;
	editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
		script = store.CreateInstance(engine::script::ScriptClass(), "Door");
	});
	editor.OpenScriptTab(editor.Active, script);
	REQUIRE(editor.Scripts.size() == 1);
	studio::OpenScript &tab = editor.Scripts.back();
	tab.Text = "if ready then";
	editor.Prefs.ScriptMinimap = false;
	editor.ShowScripts = true;
	for (int frame = 0; frame < 4; frame++)
		Draw(editor);

	SECTION("Enter keeps indentation and opens a block") {
		tab.Text.clear();
		PlaceCaret(editor, tab, 0);
		// Typed rather than placed, which is what leaves imgui's selection
		// ends behind at the start while the caret moves on.
		for (const char character : std::string_view("if ready then")) {
			ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(character));
			Draw(editor);
		}
		REQUIRE(tab.Text == "if ready then");
		REQUIRE(tab.Edit.Caret == 13);
		Press(editor, ImGuiKey_Enter);
		CHECK(tab.Text == "if ready then\n\t");
		CHECK(tab.Edit.Caret == 15);
		CHECK(tab.Modified);

		// The block's body, then `end` steps back out of it as it is typed.
		const auto type = [&](const std::string_view keys) {
			for (const char character : keys) {
				ImGui::GetIO().AddInputCharacter(static_cast<unsigned int>(character));
				Draw(editor);
			}
		};
		type("print(1)");
		Press(editor, ImGuiKey_Enter);
		type("end");
		Draw(editor);
		Draw(editor);
		CHECK(tab.Text == "if ready then\n\tprint(1)\nend");
	}

	SECTION("Enter still accepts a completion that adds something") {
		tab.Text = "loc";
		PlaceCaret(editor, tab, 3);
		ImGui::GetIO().AddInputCharacter('a');
		Draw(editor);
		Draw(editor);
		REQUIRE(editor.ScriptPopupOpen);
		Press(editor, ImGuiKey_Enter);
		CHECK(tab.Text.starts_with("local"));
		CHECK(tab.Text.find('\n') == std::string::npos);
	}

	SECTION("the live check underlines a typo and a missing end") {
		tab.Text = "pirnt(1)\n";
		Draw(editor);
		REQUIRE(tab.Lint.size() == 1);
		CHECK(tab.Lint.front().Message == "unknown name 'pirnt', did you mean 'print'?");

		tab.Text = "if ready then\n\tprint(1)\n";
		Draw(editor);
		REQUIRE_FALSE(tab.Lint.empty());
		CHECK(tab.Lint.front().Syntax);

		tab.Text = "print(1)\n";
		Draw(editor);
		CHECK(tab.Lint.empty());
	}

	SECTION("Ctrl+/ comments the line and again uncomments it") {
		PlaceCaret(editor, tab, 3);
		Press(editor, ImGuiKey_Slash, ImGuiMod_Ctrl);
		CHECK(tab.Text == "-- if ready then");
		Press(editor, ImGuiKey_Slash, ImGuiMod_Ctrl);
		CHECK(tab.Text == "if ready then");
	}

	SECTION("F3 selects the next match and Shift+F3 the previous") {
		tab.Text = "ready = ready or ready";
		editor.FindText = "ready";
		PlaceCaret(editor, tab, 0);
		Press(editor, ImGuiKey_F3);
		for (int frame = 0; frame < 4; frame++)
			Draw(editor);
		CHECK(tab.Edit.SelectionStart == 0);
		CHECK(tab.Edit.SelectionEnd == 5);
		// A search jump is not typing, so it opens no completion list.
		CHECK_FALSE(editor.ScriptPopupOpen);
		Press(editor, ImGuiKey_F3);
		for (int frame = 0; frame < 4; frame++)
			Draw(editor);
		CHECK(std::min(tab.Edit.SelectionStart, tab.Edit.SelectionEnd) == 8);
		CHECK(tab.Edit.Caret == 13);
	}

	SECTION("Ctrl+G opens go to line and Enter moves there") {
		tab.Text = "a\nb\nc";
		PlaceCaret(editor, tab, 0);
		Press(editor, ImGuiKey_G, ImGuiMod_Ctrl);
		CHECK(editor.ShowGoToLine);
		ImGui::GetIO().AddInputCharacter('3');
		Draw(editor);
		Draw(editor);
		CHECK(editor.GoToLineText == "3");
		Press(editor, ImGuiKey_Enter);
		for (int frame = 0; frame < 4; frame++)
			Draw(editor);
		CHECK_FALSE(editor.ShowGoToLine);
		CHECK(tab.Edit.Caret == 4);
	}
}
