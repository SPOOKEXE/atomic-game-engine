// The studio's configuration folder.
//
// **Every case points the root at a scratch directory first.** A suite that
// wrote into `~/Documents/atomic-game-engine/studio` would overwrite a real
// person's preferences the first time anybody ran it, which is why
// `SetConfigRoot` exists at all.
//
// What is worth asserting is not that a round trip works - it is the behaviour
// around the edges, because those are what a person meets: a fresh install with
// no files, a file somebody edited by hand and broke, and a recent list that has
// to stay in "most recent first" order across a save and a load.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.config")

using nlohmann::json;
using studio::ConfigPath;
using studio::ConfigRoot;
using studio::LodMinimumDistances;
using studio::Preferences;
using studio::ReadConfigDocument;
using studio::RecentProjects;
using studio::SetConfigRoot;
using studio::WriteConfigDocument;

namespace studio {
	struct ToolsProbe {
		static void
		SetLifecycle(Editor &editor, bool automatic, engine::world::IdleSleep mode, float seconds) {
			editor.AutoManageWorlds = automatic;
			editor.IdleSleepMode = mode;
			editor.IdleCloseSeconds = seconds;
		}
		static void SetIdleOverride(Editor &editor, float seconds) {
			editor.Settings.IdleCloseSecondsAuthored = true;
			editor.IdleCloseSeconds = seconds;
		}
		static void SaveConfiguration(Editor &editor) {
			editor.SaveConfiguration();
		}
		static void LoadConfiguration(Editor &editor) {
			editor.LoadConfiguration();
		}
		static bool AutomaticWorlds(const Editor &editor) {
			return editor.AutoManageWorlds;
		}
		static engine::world::IdleSleep SleepMode(const Editor &editor) {
			return editor.IdleSleepMode;
		}
		static float SleepSeconds(const Editor &editor) {
			return editor.IdleCloseSeconds;
		}
		static void DrawGeneralSettings(Editor &editor) {
			editor.DrawGeneralSettings();
		}
	};
}

namespace {
	// A scratch config folder, restored on the way out so one case cannot
	// decide where the next one writes.
	struct Scratch {
		std::filesystem::path Root;

		Scratch() {
			Root = std::filesystem::temp_directory_path() /
				   ("atomic-studio-config-" +
					std::to_string(
						std::filesystem::hash_value(std::filesystem::temp_directory_path() / "studio-config")
					));
			std::filesystem::remove_all(Root);
			SetConfigRoot(Root);
		}

		~Scratch() {
			SetConfigRoot({});
			std::filesystem::remove_all(Root);
		}

		void Write(const char *leaf, const char *text) {
			std::filesystem::create_directories(Root);
			std::ofstream out(Root / leaf);
			out << text;
		}
	};
}

TEST_CASE("a studio that never loaded its configuration leaves the files alone", "[studio][config]") {
	// A start that fails before the configuration is read, such as a renderer
	// with no supported pipeline tier, still shuts down and saves.
	Scratch scratch;
	scratch.Write("preferences.json", R"({"frameRates": {"uncapped": false, "interfaceActive": 30.0}})");
	{
		studio::Editor failed;
		studio::ToolsProbe::SaveConfiguration(failed);
	}
	json document;
	std::string error;
	REQUIRE(ReadConfigDocument("preferences.json", document, error));
	CHECK(document["frameRates"]["uncapped"] == false);
	CHECK(document["frameRates"]["interfaceActive"] == 30.0);
}

TEST_CASE("editing the idle slider replaces a command line override", "[studio][config][input]") {
	Scratch scratch;
	studio::Editor editor;
	studio::ToolsProbe::SetIdleOverride(editor, 60.0f);
	studio::ToolsProbe::LoadConfiguration(editor);
	ImGuiContext *context = ImGui::CreateContext();
	auto &io = ImGui::GetIO();
	io.DisplaySize = ImVec2(1000, 900);
	io.DeltaTime = 1.0f / 60.0f;
	io.IniFilename = nullptr;
	io.Fonts->AddFontDefault();
	io.Fonts->Build();
	const auto frame = [&]() {
		ImGui::NewFrame();
		ImGui::SetNextWindowPos({20, 20}, ImGuiCond_Always);
		ImGui::SetNextWindowSize({700, 800}, ImGuiCond_Always);
		ImGui::SetNextWindowFocus();
		ImGui::Begin("Lifecycle settings", nullptr, ImGuiWindowFlags_NoTitleBar);
		studio::ToolsProbe::DrawGeneralSettings(editor);
		const ImGuiID slider = ImGui::GetID("Close after");
		ImGui::End();
		ImGui::Render();
		return slider;
	};
	const ImGuiID slider = frame();
	ImGui::ActivateItemByID(slider);
	frame();
	io.AddKeyEvent(ImGuiKey_RightArrow, true);
	frame();
	io.AddKeyEvent(ImGuiKey_RightArrow, false);
	frame();
	const float edited = studio::ToolsProbe::SleepSeconds(editor);
	CHECK(edited != 60.0f);
	ImGui::DestroyContext(context);
	studio::ToolsProbe::SaveConfiguration(editor);
	studio::Editor reopened;
	studio::ToolsProbe::LoadConfiguration(reopened);
	CHECK(studio::ToolsProbe::SleepSeconds(reopened) == edited);
}

TEST_CASE("LOD distance preferences feed live viewport settings", "[studio][config][lod]") {
	Preferences preferences;
	preferences.LOD1Distance = 17.0f;
	preferences.LOD2Distance = 43.0f;
	preferences.LOD3Distance = 91.0f;

	CHECK(LodMinimumDistances(preferences) == std::array<float, 3>{17.0f, 43.0f, 91.0f});

	// The accessor reads current fields rather than a load-time copy, so a slider
	// edit reaches the next viewport presentation without reopening the scene.
	preferences.LOD2Distance = 57.0f;
	CHECK(LodMinimumDistances(preferences) == std::array<float, 3>{17.0f, 57.0f, 91.0f});
}

TEST_CASE("the preferences document is found, created and read without throwing", "[studio][config]") {
	SECTION("the root is overridable and every path derives from it") {
		Scratch scratch;

		CHECK(ConfigRoot() == scratch.Root);
		CHECK(ConfigPath("preferences.json") == scratch.Root / "preferences.json");
		CHECK(ConfigPath("recent.json").parent_path() == scratch.Root);

		// The default is somewhere under a home directory, and naming the exact
		// path here would pin an environment rather than the behaviour.
		SetConfigRoot({});
		CHECK(ConfigRoot().filename() == "studio");
		CHECK(ConfigRoot().parent_path().filename() == "atomic-game-engine");
	}

	SECTION("a missing document is not an error") {
		Scratch scratch;

		// A fresh install has none of these. A caller has to be able to tell that
		// from a file it could not read, which is what an empty error says.
		json document;
		std::string error;
		CHECK_FALSE(ReadConfigDocument("preferences.json", document, error));
		CHECK(error.empty());

		// Fresh defaults are capped and coupled, so an idle editor sleeps at
		// the idle rate rather than spinning a core and the GPU.
		Preferences preferences;
		CHECK_FALSE(preferences.Load());
		CHECK_FALSE(preferences.Uncapped);
		CHECK_FALSE(preferences.DecoupledDisplay);
		CHECK(preferences.InterfaceIdleHz < 361.0f);

		RecentProjects recent;
		CHECK_FALSE(recent.Load());
		CHECK(recent.Paths.empty());
	}

	SECTION("a document that is not JSON says so once") {
		Scratch scratch;
		scratch.Write("preferences.json", "{ this is not json");

		json document;
		std::string error;
		CHECK_FALSE(ReadConfigDocument("preferences.json", document, error));
		CHECK_FALSE(error.empty());

		// And the defaults survive it. An editor that quietly forgot every
		// preference with no line anywhere saying why is the failure this is
		// written against.
		Preferences preferences;
		preferences.SnapDistance = 4.0f;
		CHECK_FALSE(preferences.Load());
		CHECK(preferences.SnapDistance == 4.0f);
	}

	SECTION("writing a document creates the folder") {
		Scratch scratch;
		REQUIRE_FALSE(std::filesystem::exists(scratch.Root));

		std::string error;
		REQUIRE(WriteConfigDocument("thing.json", json{{"value", 7}}, error));
		CHECK(error.empty());
		CHECK(std::filesystem::is_regular_file(scratch.Root / "thing.json"));

		json read;
		REQUIRE(ReadConfigDocument("thing.json", read, error));
		CHECK(read["value"] == 7);
	}

	SECTION("a field of the wrong type falls back rather than throwing") {
		Scratch scratch;
		scratch.Write("preferences.json", R"({"gridStep": "half a stud", "showGrid": 1})");

		Preferences preferences;
		preferences.SnapDistance = 3.0f;
		preferences.ShowGrid = true;

		REQUIRE(preferences.Load());
		CHECK(preferences.SnapDistance == 3.0f);
		CHECK(preferences.ShowGrid);
	}
}

TEST_CASE("preferences round trip and a hand-edited value is clamped", "[studio][config]") {
	SECTION("studio double buffers frames by default") {
		CHECK(studio::Options{}.FramesInFlight == 2);
		CHECK_FALSE(studio::Options{}.Uncapped);
		CHECK(studio::Options{}.TickRate == 60.0);
	}

	SECTION("world lifecycle settings survive restarting Studio") {
		Scratch scratch;
		studio::Editor written;
		studio::ToolsProbe::LoadConfiguration(written);
		studio::ToolsProbe::SetLifecycle(written, false, engine::world::IdleSleep::Never, 123.0f);
		studio::ToolsProbe::SaveConfiguration(written);
		studio::Editor restored;
		studio::ToolsProbe::LoadConfiguration(restored);
		CHECK_FALSE(studio::ToolsProbe::AutomaticWorlds(restored));
		CHECK(studio::ToolsProbe::SleepMode(restored) == engine::world::IdleSleep::Never);
		CHECK(studio::ToolsProbe::SleepSeconds(restored) == 123.0f);
		studio::Editor overridden;
		studio::ToolsProbe::SetIdleOverride(overridden, 5.0f);
		studio::ToolsProbe::LoadConfiguration(overridden);
		CHECK(studio::ToolsProbe::SleepSeconds(overridden) == 5.0f);
		studio::ToolsProbe::SaveConfiguration(overridden);
		studio::Editor reopened;
		studio::ToolsProbe::LoadConfiguration(reopened);
		CHECK(studio::ToolsProbe::SleepSeconds(reopened) == 123.0f);
	}

	SECTION("preferences round trip and are read forward") {
		Scratch scratch;

		Preferences written;
		written.Scale = 1.25f;
		written.ShowGrid = false;
		written.ShowParticleEmitters = false;
		written.EnableLODCulling = false;
		written.LOD1Distance = 24.0f;
		written.LOD2Distance = 48.0f;
		written.LOD3Distance = 96.0f;
		written.ViewDistance = 8000.0f;
		written.DataStoreEnabled = true;
		written.DataStoreRoot = "/tmp/atomic-stores";
		written.DataStoreEnvironment = engine::world::SharedStoreEnvironment::Live;
		written.DataStoreProvider = engine::datastore::Provider::Http;
		written.DataStoreHttpEndpoint = "127.0.0.1:9090";
		written.DataStoreHttpHost = "stores.test";
		written.DataStoreHttpPrefix = "/atomic/";
		written.DataStoreHttpAuthorization = "Bearer test";
		written.SourceEditor.Kind = studio::ExternalEditorKind::VisualStudioCode;
		written.SourceEditor.Executable = "/opt/code/bin/code";
		written.SourceEditor.Arguments = "--wait {file}";
		written.SourceEditor.StagingFolder = "/tmp/atomic-staged";
		written.SourceEditor.OpenOnOpen = true;
		written.SourceEditor.SaveOnChange = true;
		written.ScriptBackground = IM_COL32(0x12, 0x23, 0x34, 0xE0);
		written.ScriptMinimap = false;
		written.SnapEnabled = true;
		written.SnapDistance = 0.25f;
		written.SnapDegrees = 45.0f;
		written.PivotEditing = true;
		written.ControlPort = 9001;
		written.Sides = studio::ScaleSide::BothHalf;
		written.Uncapped = true;
		written.InterfaceActiveHz = 144.0f;
		written.InterfaceIdleHz = 24.0f;
		written.RendererFocusedHz = 100.0f;
		written.RendererUnfocusedHz = 12.0f;
		REQUIRE(written.Save());

		Preferences read;
		REQUIRE(read.Load());
		CHECK(read.Scale == 1.25f);
		CHECK_FALSE(read.ShowGrid);
		CHECK_FALSE(read.ShowParticleEmitters);
		CHECK_FALSE(read.EnableLODCulling);
		CHECK(read.LOD1Distance == 24.0f);
		CHECK(read.LOD2Distance == 48.0f);
		CHECK(read.LOD3Distance == 96.0f);
		CHECK(read.ViewDistance == 8000.0f);
		CHECK(read.DataStoreEnabled);
		CHECK(read.DataStoreRoot == "/tmp/atomic-stores");
		CHECK(read.DataStoreEnvironment == engine::world::SharedStoreEnvironment::Live);
		CHECK(read.DataStoreProvider == engine::datastore::Provider::Http);
		CHECK(read.DataStoreHttpEndpoint == "127.0.0.1:9090");
		CHECK(read.DataStoreHttpHost == "stores.test");
		CHECK(read.DataStoreHttpPrefix == "/atomic/");
		CHECK(read.DataStoreHttpAuthorization == "Bearer test");
		CHECK(read.SourceEditor.Kind == studio::ExternalEditorKind::VisualStudioCode);
		CHECK(read.SourceEditor.Executable == "/opt/code/bin/code");
		CHECK(read.SourceEditor.Arguments == "--wait {file}");
		CHECK(read.SourceEditor.StagingFolder == "/tmp/atomic-staged");
		CHECK(read.SourceEditor.OpenOnOpen);
		CHECK(read.SourceEditor.SaveOnChange);
		CHECK(read.ScriptBackground == IM_COL32(0x12, 0x23, 0x34, 0xE0));
		CHECK_FALSE(read.ScriptMinimap);
		CHECK(read.SnapEnabled);
		CHECK(read.SnapDistance == 0.25f);
		CHECK(read.SnapDegrees == 45.0f);
		CHECK(read.PivotEditing);
		CHECK(read.ControlPort == 9001);
		CHECK(read.Uncapped);
		CHECK(read.InterfaceActiveHz == 144.0f);
		CHECK(read.InterfaceIdleHz == 24.0f);
		CHECK(read.RendererFocusedHz == 100.0f);
		CHECK(read.RendererUnfocusedHz == 12.0f);

		// **Written as its name rather than its index**, so reordering `ScaleSide`
		// cannot silently change how everybody's scale drag behaves. A name nobody
		// knows leaves the default alone rather than landing on whichever member
		// happens to be first.
		CHECK(read.Sides == studio::ScaleSide::BothHalf);

		scratch.Write("preferences.json", R"({"scaleSides": "Sideways"})");
		Preferences unknown;
		unknown.Sides = studio::ScaleSide::Both;
		REQUIRE(unknown.Load());
		CHECK(unknown.Sides == studio::ScaleSide::Both);

		// **A document written by an older build leaves what it does not mention
		// alone**, which is what makes adding a field a change rather than a
		// migration.
		scratch.Write("preferences.json", R"({"gridStep": 2.0})");

		Preferences partial;
		partial.SnapDegrees = 30.0f;
		REQUIRE(partial.Load());
		CHECK(partial.SnapDistance == 2.0f);
		CHECK(partial.SnapDegrees == 30.0f);
	}

	SECTION("datastore preferences default safely and reject unknown environments") {
		Scratch scratch;
		scratch.Write(
			"preferences.json",
			R"({"dataStore": {"enabled": true, "root": "shared", "environment": "production"}})"
		);

		Preferences preferences;
		REQUIRE(preferences.Load());
		CHECK(preferences.DataStoreEnabled);
		CHECK(preferences.DataStoreRoot == "shared");
		CHECK(preferences.DataStoreEnvironment == engine::world::SharedStoreEnvironment::Mock);
	}

	SECTION("a panel's colours round trip, and a broken one is skipped") {
		Scratch scratch;

		// **The one preference that is a document rather than a number**, and the
		// only one somebody would plausibly hand-edit a colour into - so what is
		// worth asserting is that a name nobody knows, a colour that is not one,
		// and a panel with nothing left in it each cost only themselves.
		Preferences written;
		written.PanelColours["Explorer"][engine::ui::ThemeColour::Surface] = IM_COL32(0x2E, 0x34, 0x40, 0xFF);
		written.PanelColours["Output"][engine::ui::ThemeColour::Accent] = IM_COL32(0xFF, 0x00, 0x80, 0xC0);
		REQUIRE(written.Save());

		Preferences read;
		REQUIRE(read.Load());
		REQUIRE(read.PanelColours.count("Explorer") == 1);
		CHECK(
			read.PanelColours["Explorer"][engine::ui::ThemeColour::Surface] ==
			IM_COL32(0x2E, 0x34, 0x40, 0xFF)
		);
		CHECK(
			read.PanelColours["Output"][engine::ui::ThemeColour::Accent] == IM_COL32(0xFF, 0x00, 0x80, 0xC0)
		);

		// Nothing else was pinned by writing one colour, which is what keeps a
		// recoloured panel following the theme in every other respect.
		CHECK_FALSE(read.PanelColours["Explorer"][engine::ui::ThemeColour::Accent].has_value());

		// Written the way a person reads a colour, not the way imgui packs one.
		json document;
		std::string error;
		REQUIRE(studio::ReadConfigDocument("preferences.json", document, error));
		CHECK(document["panelColours"]["Explorer"]["Surface"] == "2E3440FF");

		scratch.Write(
			"preferences.json",
			R"({"panelColours": {
				"Explorer": {"Surface": "#1A1A1A", "Sparkle": "FFFFFFFF", "Accent": "not a colour"},
				"Ghost": {"Accent": "zzz"},
				"Empty": {}
			}})"
		);

		Preferences salvaged;
		REQUIRE(salvaged.Load());
		CHECK(
			salvaged.PanelColours["Explorer"][engine::ui::ThemeColour::Surface] ==
			IM_COL32(0x1A, 0x1A, 0x1A, 0xFF)
		);
		CHECK_FALSE(salvaged.PanelColours["Explorer"][engine::ui::ThemeColour::Accent].has_value());

		// A panel whose every line was unreadable is not a panel - an entry with
		// nothing in it would be written straight back out on the next save.
		CHECK(salvaged.PanelColours.count("Ghost") == 0);
		CHECK(salvaged.PanelColours.count("Empty") == 0);
	}

	SECTION("a hand-edited preference is clamped rather than obeyed") {
		Scratch scratch;

		// Every one of these is one typo away in a file this format exists to let
		// somebody edit. A scale of zero is a window nobody can read.
		scratch.Write(
			"preferences.json",
			R"({"scale": 0.0, "gridStep": -4.0, "rotationStep": -1.0, "controlPort": 99999, "lod1Distance": 90.0, "lod2Distance": 60.0, "lod3Distance": -1.0})"
		);

		Preferences preferences;
		REQUIRE(preferences.Load());
		CHECK(preferences.Scale >= 0.5f);

		// A step of zero would round every drag onto one point. Snapping is turned
		// off with the checkbox, never by writing nothing in the box.
		CHECK(preferences.SnapDistance > 0.0f);
		CHECK(preferences.SnapDegrees > 0.0f);
		CHECK(preferences.ControlPort == 65535);
		CHECK(preferences.LOD1Distance == 30.0f);
		CHECK(preferences.LOD2Distance == 60.0f);
		CHECK(preferences.LOD3Distance == 120.0f);
	}

	SECTION("LOD minimum coarse distances must be positive and ordered") {
		Scratch scratch;
		scratch.Write(
			"preferences.json", R"({"lod1Distance": 0.0, "lod2Distance": 60.0, "lod3Distance": 120.0})"
		);

		Preferences preferences;
		REQUIRE(preferences.Load());
		CHECK(preferences.LOD1Distance == 30.0f);
		CHECK(preferences.LOD2Distance == 60.0f);
		CHECK(preferences.LOD3Distance == 120.0f);
	}

	SECTION("each scene's open panels survive restarting Studio") {
		Scratch scratch;
		const std::string saved = studio::ScenePanels::Key("/games/castle.agame", "Keep");
		const std::string untitled = studio::ScenePanels::Key({}, "World 1");

		studio::ScenePanels written;
		written.Scenes[saved].Open = {{"explorer", false}, {"debugger", true}};
		written.Scenes[saved].Viewports = 2;
		written.Scenes[untitled].Open = {{"output", true}};
		REQUIRE(written.Save());

		studio::ScenePanels read;
		REQUIRE(read.Load());
		REQUIRE(read.Scenes.size() == 2);
		CHECK(read.Scenes[saved].Open == written.Scenes[saved].Open);
		CHECK(read.Scenes[saved].Viewports == 2);
		CHECK(read.Scenes[untitled].Open == written.Scenes[untitled].Open);

		// Two worlds of one game are two scenes, not one.
		CHECK(
			studio::ScenePanels::Key("/games/castle.agame", "Keep") !=
			studio::ScenePanels::Key("/games/castle.agame", "Moat")
		);
	}
}

TEST_CASE("the recent list keeps the newest first across a save and a hand edit", "[studio][config]") {
	SECTION("the recent list keeps the newest first and drops the oldest") {
		Scratch scratch;
		RecentProjects recent;

		for (int index = 1; index <= 7; index++) {
			recent.Remember("game" + std::to_string(index) + ".agame");
		}

		REQUIRE(recent.Paths.size() == RecentProjects::LIMIT);
		CHECK(recent.Paths.front() == "game7.agame");
		CHECK(recent.Paths.back() == "game3.agame");

		// **Moved rather than added when it is already there**, which is what "most
		// recent" means - otherwise opening one file five times would fill the menu
		// with five copies of it.
		recent.Remember("game3.agame");
		CHECK(recent.Paths.size() == RecentProjects::LIMIT);
		CHECK(recent.Paths.front() == "game3.agame");

		// An empty path is not a project to return to.
		recent.Remember({});
		CHECK(recent.Paths.size() == RecentProjects::LIMIT);

		recent.Forget("game3.agame");
		CHECK(recent.Paths.size() == RecentProjects::LIMIT - 1);
		CHECK(recent.Paths.front() != "game3.agame");
	}

	SECTION("the recent list survives a save and a load in order") {
		Scratch scratch;

		RecentProjects written;
		written.Remember("first.agame");
		written.Remember("second.agame");
		written.Remember("third.agame");
		REQUIRE(written.Save());

		RecentProjects read;
		REQUIRE(read.Load());
		REQUIRE(read.Paths.size() == 3);
		CHECK(read.Paths[0] == "third.agame");
		CHECK(read.Paths[1] == "second.agame");
		CHECK(read.Paths[2] == "first.agame");
	}

	SECTION("a hand-edited recent list comes back obeying the same rules") {
		Scratch scratch;

		// Seven entries with a duplicate among them, which is more than a session
		// could have produced.
		scratch.Write("recent.json", R"({"projects": ["a", "b", "c", "d", "e", "f", "b", 7]})");

		RecentProjects recent;
		REQUIRE(recent.Load());
		CHECK(recent.Paths.size() == RecentProjects::LIMIT);

		// The duplicate moved to the front of the file's order, and the number was
		// skipped rather than read as a path.
		CHECK(recent.Paths.front() == "a");
		for (const std::filesystem::path &path : recent.Paths) {
			CHECK_FALSE(path.empty());
		}
	}
}
