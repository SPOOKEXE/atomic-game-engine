// The UI authoring panel is checked through a backend-free ImGui frame. The
// test follows its canonical values through Studio's command log.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Animation.hpp>
#include <engine/gui/Binding.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Style.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Host.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <imgui.h>
#include <imgui_internal.h>
#include <initializer_list>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Plugins.hpp>
#include <type_traits>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.ui-authoring")
TEST_DEPENDS("engine.gui.services")

namespace studio {
	struct UiAuthoringProbe {
		static void Draw(Editor &editor) {
			editor.DrawUiAuthoring();
		}
		static void Select(Editor &editor, engine::world::WorldId world, engine::ecs::Entity instance) {
			editor.Select(world, instance, false);
		}

		// The ImGui ID of a widget under the selected instance's ID scope,
		// reached through `path`: each element is a pushed string ID and the
		// last is the widget's own label.
		static ImGuiID SelectedItemId(const Editor &editor, std::initializer_list<const char *> path) {
			ImGuiWindow *window = ImGui::FindWindowByName("UI Authoring");
			if (window == nullptr || editor.Selection.empty()) return 0;
			const int world = static_cast<int>(editor.SelectionWorld.Index);
			const int low = static_cast<int>(editor.Selection.front().Id);
			const int high = static_cast<int>(editor.Selection.front().Id >> 32U);
			ImGuiID id = ImHashData(&world, sizeof(world), window->ID);
			id = ImHashData(&low, sizeof(low), id);
			id = ImHashData(&high, sizeof(high), id);
			const int epoch = static_cast<int>(editor.UiAuthoringDraftEpoch);
			id = ImHashData(&epoch, sizeof(epoch), id);
			for (const char *segment : path)
				id = ImHashStr(segment, 0, id);
			return id;
		}

		static bool Hovered(const Editor &editor, std::initializer_list<const char *> path) {
			return ImGui::GetCurrentContext()->HoveredId == SelectedItemId(editor, path);
		}

		static bool ExtractButtonHovered(const Editor &editor) {
			return Hovered(editor, {"Extract to theme"});
		}

		static bool RuleClassHovered(const Editor &editor) {
			return Hovered(editor, {"Class"});
		}

		static engine::ecs::Entity Insert(
			Editor &editor,
			engine::world::WorldId world,
			engine::ecs::ClassId klass,
			engine::ecs::Entity parent = {}
		) {
			return editor.InsertInstance(world, klass, parent);
		}
	};
}

namespace {
	class Context {
	  public:
		Context() {
			IMGUI_CHECKVERSION();
			Handle = ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280.0f, 720.0f);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}

		~Context() {
			ImGui::DestroyContext(Handle);
		}

	  private:
		ImGuiContext *Handle = nullptr;
	};

	class Jobs {
	  public:
		Jobs() {
			engine::parallel::Jobs::Start(1);
		}
		~Jobs() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("UI authoring text editing stays with its selected world", "[studio][ui-authoring][input]") {
	Context context;
	Jobs jobs;
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const auto firstWorld = editor.Universe->Create({.Name = engine::core::Name("draft-first")});
	const auto secondWorld = editor.Universe->Create({.Name = engine::core::Name("draft-second")});
	engine::ecs::Entity first;
	engine::ecs::Entity second;
	const auto makeStyle = [&](auto world, const char *name, engine::ecs::Entity &entity) {
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			entity = store.CreateInstance(engine::gui::GuiClass("UIStyle"), "Style");
			engine::gui::UIStyle style;
			style.Rule.Class = engine::core::Name(name);
			store.Set(entity, style);
		});
	};
	makeStyle(firstWorld, "aaaaa", first);
	makeStyle(secondWorld, "bbbbb", second);
	REQUIRE(first == second);
	editor.SelectionWorld = firstWorld;
	editor.Selection = {first};
	editor.ShowUiAuthoring = true;
	const auto frame = [&](float x, float y, bool down) {
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(x, y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::LogToBuffer();
		ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(640, 480), ImGuiCond_Always);
		studio::UiAuthoringProbe::Draw(editor);
		const bool hovered = studio::UiAuthoringProbe::RuleClassHovered(editor);
		const std::string log = GImGui->LogBuffer.c_str();
		ImGui::LogFinish();
		ImGui::Render();
		return std::pair(hovered, log);
	};
	float fieldY = 0.0f;
	for (float y = 20.0f; y < 500.0f; y += 2.0f) {
		if (!frame(250.0f, y, false).first) continue;
		fieldY = y;
		break;
	}
	REQUIRE(fieldY > 0.0f);
	frame(250.0f, fieldY, true);
	frame(250.0f, fieldY, false);
	ImGui::GetIO().AddInputCharacter('X');
	REQUIRE(frame(250.0f, fieldY, false).second.find('X') != std::string::npos);
	editor.SelectionWorld = secondWorld;
	editor.Selection = {second};
	const std::string secondLog = frame(250.0f, fieldY, false).second;
	CHECK(secondLog.find("bbbbb") != std::string::npos);
	CHECK(secondLog.find('X') == std::string::npos);
	frame(250.0f, fieldY, false);
	frame(250.0f, fieldY, true);
	frame(250.0f, fieldY, false);
	ImGui::GetIO().AddInputCharacter('Z');
	REQUIRE(frame(250.0f, fieldY, false).second.find('Z') != std::string::npos);
	frame(900.0f, 650.0f, false);
	frame(900.0f, 650.0f, true);
	frame(900.0f, 650.0f, false);
	editor.Universe->Enter(firstWorld, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::UIStyle>(first)->Rule.Class == engine::core::Name("aaaaa"));
	});
	editor.Universe->Enter(secondWorld, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::UIStyle>(second)->Rule.Class.Text().find('Z') != std::string_view::npos);
	});
}

TEST_CASE(
	"UI authoring discards drafts when their selection or store changes", "[studio][ui-authoring][input]"
) {
	Context context;
	Jobs jobs;
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const auto world = editor.Universe->Create({.Name = engine::core::Name("rebuilt-ui-draft")});
	engine::ecs::Entity selected;
	const auto create = [&](engine::ecs::Store &store, const char *name) {
		const auto entity = store.CreateInstance(engine::gui::GuiClass("UIStyle"), "Style");
		engine::gui::UIStyle style;
		style.Rule.Class = engine::core::Name(name);
		store.Set(entity, style);
		return entity;
	};
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) { selected = create(store, "aaaaa"); });
	editor.SelectionWorld = world;
	editor.Selection = {selected};
	editor.ShowUiAuthoring = true;
	const auto frame = [&](float x, float y, bool down, bool collapsed = false) {
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(x, y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::LogToBuffer();
		ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(640, 480), ImGuiCond_Always);
		if (editor.ShowUiAuthoring) ImGui::SetNextWindowCollapsed(collapsed, ImGuiCond_Always);
		studio::UiAuthoringProbe::Draw(editor);
		const bool hovered = studio::UiAuthoringProbe::RuleClassHovered(editor);
		const std::string log = GImGui->LogBuffer.c_str();
		ImGui::LogFinish();
		ImGui::Render();
		return std::pair(hovered, log);
	};
	float fieldY = 0.0f;
	for (float y = 20.0f; y < 500.0f; y += 2.0f) {
		if (!frame(250.0f, y, false).first) continue;
		fieldY = y;
		break;
	}
	REQUIRE(fieldY > 0.0f);
	frame(250.0f, fieldY, true);
	frame(250.0f, fieldY, false);
	ImGui::GetIO().AddInputCharacter('X');
	REQUIRE(frame(250.0f, fieldY, false).second.find('X') != std::string::npos);
	engine::ecs::Entity replacement = selected;
	const char *expected = "aaaaa";
	SECTION("world store is rebuilt") {
		REQUIRE(editor.Universe->Destroy(world) == engine::world::WorldStatus::Ok);
		const auto rebuilt = editor.Universe->Create({.Name = engine::core::Name("rebuilt-ui-draft-again")});
		REQUIRE(rebuilt == world);
		editor.Universe->Enter(rebuilt, [&](engine::ecs::Store &store) {
			replacement = create(store, "bbbbb");
		});
		REQUIRE(replacement == selected);
		expected = "bbbbb";
	}
	SECTION("selection becomes empty") {
		editor.Selection.clear();
		frame(250.0f, fieldY, false);
		editor.Selection = {selected};
	}
	SECTION("selection changes to a non-UI instance") {
		engine::ecs::Entity other;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			other = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Other");
		});
		editor.Selection = {other};
		frame(250.0f, fieldY, false);
		editor.Selection = {selected};
	}
	SECTION("selection contains multiple instances") {
		engine::ecs::Entity other;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			other = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Other");
		});
		editor.Selection = {selected, other};
		frame(250.0f, fieldY, false);
		editor.Selection = {selected};
	}
	SECTION("selection changes while the panel is hidden") {
		editor.ShowUiAuthoring = false;
		editor.Selection.clear();
		frame(250.0f, fieldY, false);
		editor.Selection = {selected};
		frame(250.0f, fieldY, false);
		editor.ShowUiAuthoring = true;
	}
	SECTION("selection changes while the panel is collapsed") {
		editor.Selection.clear();
		frame(250.0f, fieldY, false, true);
		editor.Selection = {selected};
		frame(250.0f, fieldY, false, true);
	}
	SECTION("hiding the panel without changing selection retains the draft") {
		editor.ShowUiAuthoring = false;
		frame(250.0f, fieldY, false);
		editor.ShowUiAuthoring = true;
		CHECK(frame(250.0f, fieldY, false).second.find('X') != std::string::npos);
		return;
	}
	SECTION("selection changes away and back between hidden frames") {
		engine::ecs::Entity other;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			other = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Other");
		});
		editor.ShowUiAuthoring = false;
		frame(250.0f, fieldY, false);
		studio::UiAuthoringProbe::Select(editor, world, other);
		studio::UiAuthoringProbe::Select(editor, world, selected);
		editor.ShowUiAuthoring = true;
	}
	SECTION("public selection writes change away and back between frames") {
		engine::ecs::Entity other;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			other = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Other");
		});
		editor.Selection = {other};
		editor.Selection = {selected};
	}
	SECTION("direct public world index changes away and back") {
		const auto other = editor.Universe->Create({.Name = engine::core::Name("other-selection-world")});
		editor.SelectionWorld.Index = other.Index;
		editor.SelectionWorld.Index = world.Index;
	}
	SECTION("root selection changes away and back") {
		editor.UniverseSelected = true;
		editor.UniverseSelected = false;
	}
	SECTION("reselecting the same instance preserves the draft") {
		studio::UiAuthoringProbe::Select(editor, world, selected);
		editor.Selection = {selected};
		editor.SelectionWorld = world;
		CHECK(frame(250.0f, fieldY, false).second.find('X') != std::string::npos);
		return;
	}
	SECTION("plugin adds and removes an instance between frames") {
		engine::ecs::Entity other;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			other = store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Other");
		});
		engine::ecs::Store pluginStore("ui-selection-plugin");
		studio::LoadedPlugin plugin;
		auto surface = studio::MakePluginSurface(editor, plugin, pluginStore);
		using engine::script::HostValue;
		const std::array arguments{HostValue::List({HostValue::Of(other)})};
		HostValue result;
		std::string error;
		REQUIRE(surface->Call("Selection.Add", arguments, result, error));
		REQUIRE(surface->Call("Selection.Remove", arguments, result, error));
	}
	SECTION("plugin setting the same instance preserves the draft") {
		engine::ecs::Store pluginStore("ui-selection-plugin");
		studio::LoadedPlugin plugin;
		auto surface = studio::MakePluginSurface(editor, plugin, pluginStore);
		using engine::script::HostValue;
		const std::array arguments{HostValue::List({HostValue::Of(selected)})};
		HostValue result;
		std::string error;
		REQUIRE(surface->Call("Selection.Set", arguments, result, error));
		CHECK(frame(250.0f, fieldY, false).second.find('X') != std::string::npos);
		return;
	}
	const std::string displayed = frame(250.0f, fieldY, false).second;
	CHECK(displayed.find(expected) != std::string::npos);
	CHECK(displayed.find('X') == std::string::npos);
	frame(900.0f, 650.0f, false);
	frame(900.0f, 650.0f, true);
	frame(900.0f, 650.0f, false);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::UIStyle>(replacement)->Rule.Class == engine::core::Name(expected));
	});
}

TEST_CASE("inactive UI authoring text follows external property edits", "[studio][ui-authoring]") {
	Context context;
	Jobs jobs;
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const auto world = editor.Universe->Create({.Name = engine::core::Name("ui-draft")});
	engine::ecs::Entity style;
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		style = store.CreateInstance(engine::gui::GuiClass("UIStyle"), "Style");
		engine::gui::UIStyle authored;
		authored.Rule.Class = engine::core::Name("before");
		store.Set(style, authored);
	});
	editor.SelectionWorld = world;
	editor.Selection = {style};
	editor.ShowUiAuthoring = true;
	const auto frame = [&] {
		ImGui::NewFrame();
		ImGui::LogToBuffer();
		ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(600, 500), ImGuiCond_Always);
		studio::UiAuthoringProbe::Draw(editor);
		const std::string log = GImGui->LogBuffer.c_str();
		ImGui::LogFinish();
		ImGui::Render();
		return log;
	};
	CHECK(frame().find("before") != std::string::npos);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		auto updated = *store.Get<engine::gui::UIStyle>(style);
		updated.Rule.Class = engine::core::Name("after");
		store.Set(style, updated);
	});
	const std::string updated = frame();
	CHECK(updated.find("after") != std::string::npos);
	CHECK(updated.find("before") == std::string::npos);
}

TEST_CASE("inserting a ScreenGui places its visible tree in StarterGui", "[studio][ui-authoring][gui]") {
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const engine::world::WorldId world = editor.Universe->Create({.Name = engine::core::Name("ui_insert")});
	editor.Universe->Enter(world, [](engine::ecs::Store &store) {
		engine::scene::InstallServices(store);
		engine::gui::InstallGuiServices(store);
	});

	const engine::ecs::Entity screen =
		studio::UiAuthoringProbe::Insert(editor, world, engine::gui::GuiClass("ScreenGui"));
	REQUIRE(screen != engine::ecs::NULL_ENTITY);
	const engine::ecs::Entity label =
		studio::UiAuthoringProbe::Insert(editor, world, engine::gui::GuiClass("TextLabel"), screen);
	REQUIRE(label != engine::ecs::NULL_ENTITY);

	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const engine::ecs::Entity starterGui =
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("StarterGui")));
		REQUIRE(starterGui != engine::ecs::NULL_ENTITY);
		CHECK(store.ParentOf(screen) == starterGui);
		CHECK(store.ParentOf(label) == screen);

		engine::gui::Element element = *store.Get<engine::gui::Element>(label);
		element.Size = engine::core::UDim2{0.0f, 100.0f, 0.0f, 100.0f};
		store.Set(label, element);
		engine::gui::Background background = *store.Get<engine::gui::Background>(label);
		background.Color = {0.125f, 0.125f, 0.125f};
		background.Transparency = 0.0f;
		store.Set(label, background);

		engine::gui::CompileRequest request;
		request.Display = {.Width = 800.0f, .Height = 600.0f};
		request.ScreenGuis = engine::gui::ScreenGuiSource::StarterGui;
		engine::gui::Compiled compiled;
		REQUIRE(compiled.Rebuild(store, request));

		bool foundBackground = false;
		for (const engine::gui::DrawCommand &command : compiled.Commands().Commands) {
			if (command.Source != label || command.Kind != engine::gui::DrawKind::Rectangle) continue;
			foundBackground = command.Tint == background.Color && command.Transparency == 0.0f;
		}
		CHECK(foundBackground);
	});
}

TEST_CASE("UI authoring exposes canonical values and preserves opaque undo", "[studio][ui-authoring]") {
	Context context;
	Jobs jobs;
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const engine::world::WorldId world = editor.Universe->Create({.Name = engine::core::Name("ui")});
	engine::ecs::Entity screen;
	engine::ecs::Entity frame;
	engine::ecs::Entity label;
	engine::ecs::Entity theme;
	engine::ecs::Entity style;
	engine::ecs::Entity animation;
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		screen = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "ScreenGui");
		frame = store.CreateInstance(engine::gui::GuiClass("Frame"), "Frame");
		store.SetParent(frame, screen);
		label = store.CreateInstance(engine::gui::GuiClass("TextLabel"), "Label");
		store.SetParent(label, frame);
		store.Set(label, engine::gui::LabelLocalizationArguments{});
		theme = store.CreateInstance(engine::gui::GuiClass("UITheme"), "Theme");
		style = store.CreateInstance(engine::gui::GuiClass("UIStyle"), "Style");
		animation = store.CreateInstance(engine::gui::GuiClass("UIAnimation"), "Animation");
		store.SetParent(animation, frame);
		engine::gui::UITheme authoredTheme;
		REQUIRE(authoredTheme.Tokens.Set(
			{engine::core::Name("surface"), engine::gui::StyleValue::FromColor({0.2f, 0.3f, 0.4f})}
		));
		store.Set(theme, authoredTheme);
		engine::gui::ThemeBinding *themeBinding = store.GetMutable<engine::gui::ThemeBinding>(screen);
		REQUIRE(themeBinding != nullptr);
		themeBinding->Theme = theme;
		engine::gui::StyleClass frameClasses;
		REQUIRE(frameClasses.Names.Add(engine::core::Name("hud")));
		store.Set(frame, frameClasses);
		engine::gui::UIStyle authoredStyle;
		authoredStyle.Rule.Class = engine::core::Name("hud");
		REQUIRE(authoredStyle.Rule.Declarations.Set(
			{engine::core::Name("BackgroundTransparency"), engine::gui::StyleValue::FromNumber(0.25f)}
		));
		REQUIRE(authoredStyle.Rule.Declarations.Set(
			{engine::core::Name("BackgroundColor3"), engine::gui::StyleValue::FromColor({0.2f, 0.3f, 0.4f})}
		));
		store.Set(style, authoredStyle);
		store.SetParent(style, frame);
		engine::gui::PresentationTrack track;
		track.Property = engine::gui::PresentationProperty::BackgroundTransparency;
		REQUIRE(track.Add({0.0f, engine::gui::PresentationValue::FromNumber(0.0f)}));
		REQUIRE(track.Add({1.0f, engine::gui::PresentationValue::FromNumber(1.0f)}));
		engine::gui::AnimationPlayback playback;
		REQUIRE(playback.Clip.AddTrack(track));
		REQUIRE(playback.Clip.AddMarker({engine::core::Name("start"), 0.25f}));
		REQUIRE(playback.Clip.AddMarker({engine::core::Name("middle"), 0.5f}));
		store.Set(animation, playback);
	});
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		engine::gui::Compiled compiled;
		engine::gui::CompileRequest request;
		request.Display.Width = 800.0f;
		request.Display.Height = 600.0f;
		REQUIRE(compiled.Rebuild(store, request));
		engine::gui::ResolvedStyle resolved;
		REQUIRE(resolved.Values.Set(
			{engine::core::Name("BackgroundColor3"), engine::gui::StyleValue::FromColor({0.2f, 0.3f, 0.4f})}
		));
		REQUIRE(resolved.Values.Set(
			{engine::core::Name("surface"), engine::gui::StyleValue::FromColor({0.2f, 0.3f, 0.4f})}
		));
		REQUIRE(resolved.Values.Set(
			{engine::core::Name("BackgroundTransparency"), engine::gui::StyleValue::FromNumber(0.25f)}
		));
		store.Set(frame, resolved);
	});
	REQUIRE(screen != engine::ecs::NULL_ENTITY);
	REQUIRE(frame != engine::ecs::NULL_ENTITY);
	REQUIRE(theme != engine::ecs::NULL_ENTITY);
	REQUIRE(style != engine::ecs::NULL_ENTITY);
	REQUIRE(animation != engine::ecs::NULL_ENTITY);

	editor.SelectionWorld = world;
	editor.Selection = {frame};
	editor.ShowUiAuthoring = true;
	ImGui::NewFrame();
	ImGui::LogToBuffer();
	ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(600.0f, 500.0f), ImGuiCond_Always);
	studio::UiAuthoringProbe::Draw(editor);
	const std::string log = GImGui->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::Render();
	CHECK(log.find("Style") != std::string::npos);
	CHECK(log.find("Resolved values") != std::string::npos);
	CHECK(log.find("BackgroundColor3") != std::string::npos);
	CHECK(log.find("class rule") != std::string::npos);
	// The frame's style and animation children are listed as its modifiers.
	CHECK(log.find("Modifiers") != std::string::npos);
	CHECK(log.find("UIStyle") != std::string::npos);
	CHECK(log.find("UIAnimation") != std::string::npos);
	CHECK(log.find("Accessibility") != std::string::npos);

	editor.Selection = {style};
	ImGui::NewFrame();
	ImGui::LogToBuffer();
	studio::UiAuthoringProbe::Draw(editor);
	const std::string styleLog = GImGui->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::Render();
	CHECK(styleLog.find("Style rule") != std::string::npos);
	CHECK(styleLog.find("Add colour") != std::string::npos);

	editor.Selection = {label};
	ImGui::NewFrame();
	ImGui::LogToBuffer();
	studio::UiAuthoringProbe::Draw(editor);
	const std::string localizationLog = GImGui->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::Render();
	CHECK(localizationLog.find("Add argument") != std::string::npos);

	editor.Selection = {theme};
	ImGui::NewFrame();
	ImGui::LogToBuffer();
	studio::UiAuthoringProbe::Draw(editor);
	const std::string themeLog = GImGui->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::Render();
	CHECK(themeLog.find("Theme tokens") != std::string::npos);
	CHECK(themeLog.find("surface") != std::string::npos);

	editor.Selection = {animation};
	ImGui::NewFrame();
	ImGui::LogToBuffer();
	studio::UiAuthoringProbe::Draw(editor);
	const std::string animationLog = GImGui->LogBuffer.c_str();
	ImGui::LogFinish();
	ImGui::Render();
	CHECK(animationLog.find("BackgroundTransparency") != std::string::npos);
	CHECK(animationLog.find("Markers") != std::string::npos);
	CHECK(animationLog.find("middle") != std::string::npos);

	const auto serialise = [](const auto &value) {
		const auto &type =
			engine::ecs::Components::Describe(engine::ecs::Components::Of<std::decay_t<decltype(value)>>());
		engine::core::ByteWriter writer;
		type.Write(writer, &value, 1);
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	};
	const auto edit = editor.Commands->TryBeginRecording("Edit UI theme token");
	REQUIRE(edit.has_value());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto before = *store.Get<engine::gui::UITheme>(theme);
		auto changed = before;
		REQUIRE(changed.Tokens.Set(
			{engine::core::Name("surface"), engine::gui::StyleValue::FromColor({0.9f, 0.8f, 0.7f})}
		));
		store.Set(theme, changed);
		editor.Commands->RecordComponent(
			world,
			theme,
			engine::core::Name("gui.UITheme"),
			serialise(before),
			serialise(changed),
			"Edit UI theme token"
		);
	});
	editor.Commands->FinishRecording(*edit, studio::FinishOperation::Commit);
	REQUIRE(editor.Commands->Undo());
	const engine::ecs::Entity restored = editor.Commands->Resolve(editor.Commands->Redoable().back().Subject);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *value = store.Get<engine::gui::UITheme>(restored);
		REQUIRE(value != nullptr);
		const auto *surface = value->Tokens.Find(engine::core::Name("surface"));
		REQUIRE(surface != nullptr);
		CHECK(surface->Color.R == 0.2f);
	});
	REQUIRE(editor.Commands->Redo());

	const engine::ecs::Entity redone = editor.Commands->Resolve(editor.Commands->Undoable().back().Subject);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *value = store.Get<engine::gui::UITheme>(redone);
		REQUIRE(value != nullptr);
		const auto *surface = value->Tokens.Find(engine::core::Name("surface"));
		REQUIRE(surface != nullptr);
		CHECK(surface->Color.R == 0.9f);
	});
	const auto animationEdit = editor.Commands->TryBeginRecording("Edit UI animation keyframe");
	REQUIRE(animationEdit.has_value());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto before = *store.Get<engine::gui::AnimationPlayback>(animation);
		auto changed = before;
		changed.Playing = false;
		store.Set(animation, changed);
		editor.Commands->RecordComponent(
			world,
			animation,
			engine::core::Name("gui.AnimationPlayback"),
			serialise(before),
			serialise(changed),
			"Edit UI animation keyframe"
		);
	});
	editor.Commands->FinishRecording(*animationEdit, studio::FinishOperation::Commit);
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::AnimationPlayback>(animation)->Playing);
	});
	REQUIRE(editor.Commands->Redo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK_FALSE(store.Get<engine::gui::AnimationPlayback>(animation)->Playing);
	});
	const auto markerEdit = editor.Commands->TryBeginRecording("Move UI animation marker");
	REQUIRE(markerEdit.has_value());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto before = *store.Get<engine::gui::AnimationPlayback>(animation);
		auto changed = before;
		engine::gui::UIAnimation rebuilt;
		for (const auto &track : before.Clip.Tracks())
			REQUIRE(rebuilt.AddTrack(track));
		std::vector<engine::gui::AnimationMarker> markers(
			before.Clip.Markers().begin(), before.Clip.Markers().end()
		);
		for (auto &marker : markers) {
			if (marker.Name == engine::core::Name("start")) marker.Time = 0.5f;
			if (marker.Name == engine::core::Name("middle")) marker.Time = 0.25f;
		}
		std::sort(markers.begin(), markers.end(), [](const auto &left, const auto &right) {
			return left.Time < right.Time;
		});
		for (const auto marker : markers) {
			REQUIRE(rebuilt.AddMarker(marker));
		}
		changed.Clip = rebuilt;
		store.Set(animation, changed);
		editor.Commands->RecordComponent(
			world,
			animation,
			engine::core::Name("gui.AnimationPlayback"),
			serialise(before),
			serialise(changed),
			"Move UI animation marker"
		);
	});
	REQUIRE(editor.Commands->FinishRecording(*markerEdit, studio::FinishOperation::Commit));
	const auto markerTime = [](const engine::gui::AnimationPlayback &playback, engine::core::Name name) {
		for (const auto marker : playback.Clip.Markers())
			if (marker.Name == name) return marker.Time;
		return -1.0f;
	};
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *playback = store.Get<engine::gui::AnimationPlayback>(animation);
		CHECK(markerTime(*playback, engine::core::Name("start")) == 0.5f);
		CHECK(markerTime(*playback, engine::core::Name("middle")) == 0.25f);
	});
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *playback = store.Get<engine::gui::AnimationPlayback>(animation);
		CHECK(markerTime(*playback, engine::core::Name("start")) == 0.25f);
		CHECK(markerTime(*playback, engine::core::Name("middle")) == 0.5f);
	});
	REQUIRE(editor.Commands->Redo());

	// A drag spans three ImGui frames. The authoring panel keeps the in-flight
	// color value outside ECS and records only when the item deactivates.
	editor.Selection = {theme};
	const auto drawAuthoring = [&](ImVec2 pointer, bool pressed) {
		ImGuiIO &io = ImGui::GetIO();
		io.AddMousePosEvent(pointer.x, pointer.y);
		io.AddMouseButtonEvent(0, pressed);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(600.0f, 680.0f), ImGuiCond_Always);
		studio::UiAuthoringProbe::Draw(editor);
		ImGui::Render();
	};
	// Value fields sit at the left of their rows. Finds the row whose widget
	// at `x` has the ID `path`, so a layout change cannot aim a drag at a
	// different field.
	const auto findRow = [&](float x, std::initializer_list<const char *> path) {
		for (float y = 20.0f; y < 700.0f; y += 2.0f) {
			drawAuthoring({x, y}, false);
			if (studio::UiAuthoringProbe::Hovered(editor, path)) return y;
		}
		return -1.0f;
	};
	const size_t beforeDrag = editor.Commands->Undoable().size();
	const float tokenRow = findRow(60.0f, {"surface", "##value", "##X"});
	REQUIRE(tokenRow > 0.0f);
	drawAuthoring({60.0f, tokenRow}, false);
	drawAuthoring({60.0f, tokenRow}, true);
	drawAuthoring({20.0f, tokenRow}, true);
	drawAuthoring({20.0f, tokenRow}, false);
	REQUIRE(editor.Commands->Undoable().size() == beforeDrag + 1);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *surface =
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("surface"));
		REQUIRE(surface != nullptr);
		CHECK((surface->Color.R != 0.9f || surface->Color.G != 0.8f || surface->Color.B != 0.7f));
	});
	CHECK(editor.Commands->Undoable().size() == beforeDrag + 1);
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *surface =
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("surface"));
		REQUIRE(surface != nullptr);
		CHECK(surface->Color.R == 0.9f);
		CHECK(surface->Color.G == 0.8f);
		CHECK(surface->Color.B == 0.7f);
	});
	REQUIRE(editor.Commands->Redo());

	// A new text label owns an empty argument component through its class set.
	// Clicking the authoring action records a value replacement, so undo restores
	// the empty component and redo restores the first slot.
	editor.Selection = {label};
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		if (store.Get<engine::gui::LabelLocalizationArguments>(label) == nullptr)
			store.Set(label, engine::gui::LabelLocalizationArguments{});
	});
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *arguments = store.Get<engine::gui::LabelLocalizationArguments>(label);
		REQUIRE(arguments != nullptr);
		CHECK(arguments->Count == 0);
	});
	const size_t beforeArgument = editor.Commands->Undoable().size();
	const float addArgumentRow = findRow(60.0f, {"Add argument"});
	REQUIRE(addArgumentRow > 0.0f);
	drawAuthoring({60.0f, addArgumentRow}, true);
	drawAuthoring({60.0f, addArgumentRow}, false);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *arguments = store.Get<engine::gui::LabelLocalizationArguments>(label);
		REQUIRE(arguments != nullptr);
		CHECK(arguments->Count == 1);
	});
	REQUIRE(editor.Commands->Undoable().size() == beforeArgument + 1);
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::LabelLocalizationArguments>(label)->Count == 0);
	});
	REQUIRE(editor.Commands->Redo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(store.Get<engine::gui::LabelLocalizationArguments>(label)->Count == 1);
	});

	// Style declaration widgets keep their draft outside ECS while active. A
	// complete drag becomes one component replacement and one undo step.
	editor.Selection = {style};
	const size_t beforeStyleDrag = editor.Commands->Undoable().size();
	const float numberRow = findRow(60.0f, {"BackgroundTransparency", "##value"});
	REQUIRE(numberRow > 0.0f);
	drawAuthoring({60.0f, numberRow}, false);
	drawAuthoring({60.0f, numberRow}, true);
	drawAuthoring({115.0f, numberRow}, true);
	drawAuthoring({115.0f, numberRow}, false);
	REQUIRE(editor.Commands->Undoable().size() == beforeStyleDrag + 1);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *value = store.Get<engine::gui::UIStyle>(style);
		REQUIRE(value != nullptr);
		const auto *number = value->Rule.Declarations.Find(engine::core::Name("BackgroundTransparency"));
		REQUIRE(number != nullptr);
		CHECK(number->Number != 0.25f);
	});
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *number = store.Get<engine::gui::UIStyle>(style)->Rule.Declarations.Find(
			engine::core::Name("BackgroundTransparency")
		);
		REQUIRE(number != nullptr);
		CHECK(number->Number == 0.25f);
	});
	REQUIRE(editor.Commands->Redo());
	const size_t beforeStyleColor = editor.Commands->Undoable().size();
	const float colourRow = findRow(60.0f, {"BackgroundColor3", "##value", "##X"});
	REQUIRE(colourRow > 0.0f);
	drawAuthoring({60.0f, colourRow}, false);
	drawAuthoring({60.0f, colourRow}, true);
	drawAuthoring({20.0f, colourRow}, true);
	drawAuthoring({20.0f, colourRow}, false);
	REQUIRE(editor.Commands->Undoable().size() == beforeStyleColor + 1);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *color = store.Get<engine::gui::UIStyle>(style)->Rule.Declarations.Find(
			engine::core::Name("BackgroundColor3")
		);
		REQUIRE(color != nullptr);
		CHECK((color->Color.R != 0.2f || color->Color.G != 0.3f || color->Color.B != 0.4f));
	});
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *color = store.Get<engine::gui::UIStyle>(style)->Rule.Declarations.Find(
			engine::core::Name("BackgroundColor3")
		);
		REQUIRE(color != nullptr);
		CHECK(color->Color.R == 0.2f);
		CHECK(color->Color.G == 0.3f);
		CHECK(color->Color.B == 0.4f);
	});
	REQUIRE(editor.Commands->Redo());
}

TEST_CASE(
	"UI authoring extracts repeated direct values as one reversible theme edit", "[studio][ui-authoring]"
) {
	Context context;
	Jobs jobs;
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	engine::gui::RegisterGuiClasses();

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const engine::world::WorldId world = editor.Universe->Create({.Name = engine::core::Name("extract")});
	engine::ecs::Entity screen;
	engine::ecs::Entity first;
	engine::ecs::Entity second;
	engine::ecs::Entity theme;
	const engine::core::Color3 colour{0.3f, 0.5f, 0.7f};
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		screen = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "ScreenGui");
		first = store.CreateInstance(engine::gui::GuiClass("Frame"), "First");
		second = store.CreateInstance(engine::gui::GuiClass("Frame"), "Second");
		store.SetParent(first, screen);
		store.SetParent(second, screen);
		theme = store.CreateInstance(engine::gui::GuiClass("UITheme"), "Theme");
		auto *binding = store.GetMutable<engine::gui::ThemeBinding>(screen);
		REQUIRE(binding != nullptr);
		binding->Theme = theme;
		for (const engine::ecs::Entity frame : {first, second}) {
			auto background = *store.Get<engine::gui::Background>(frame);
			background.Color = colour;
			store.Set(frame, background);
			auto direct = *store.Get<engine::gui::StyleDirect>(frame);
			direct.Set(engine::gui::StyleDirectProperty::BackgroundColor);
			store.Set(frame, direct);
		}
	});
	editor.SelectionWorld = world;
	editor.Selection = {screen};
	editor.ShowUiAuthoring = true;
	const size_t beforeExtraction = editor.Commands->Undoable().size();
	const auto draw = [&](float x, float y, bool down) {
		ImGuiIO &io = ImGui::GetIO();
		io.AddMousePosEvent(x, y);
		io.AddMouseButtonEvent(0, down);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
		studio::UiAuthoringProbe::Draw(editor);
		const bool extractHovered = studio::UiAuthoringProbe::ExtractButtonHovered(editor);
		ImGui::Render();
		return extractHovered;
	};
	const auto clickExtractButton = [&]() {
		// Find the item by its ImGui ID so unrelated panels and prior UI layout do
		// not turn a guessed coordinate into a different authoring action.
		for (float y = 20.0f; y < 500.0f; y += 2.0f) {
			if (!draw(60.0f, y, false)) continue;
			draw(60.0f, y, true);
			draw(60.0f, y, false);
			return true;
		}
		return false;
	};
	REQUIRE(clickExtractButton());
	{
		bool extracted = false;
		editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
			extracted =
				store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3")) !=
				nullptr;
		});
		CHECK(extracted);
	}

	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *token =
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3"));
		REQUIRE(token != nullptr);
		CHECK(token->Color == colour);
		for (const engine::ecs::Entity frame : {first, second}) {
			const auto *background = store.Get<engine::gui::Background>(frame);
			const auto *direct = store.Get<engine::gui::StyleDirect>(frame);
			REQUIRE(background != nullptr);
			REQUIRE(direct != nullptr);
			CHECK(background->Color == engine::gui::Background{}.Color);
			CHECK_FALSE(direct->Has(engine::gui::StyleDirectProperty::BackgroundColor));
			engine::gui::StyleSet resolved;
			REQUIRE(
				engine::gui::ResolveStyle(
					store.Get<engine::gui::UITheme>(theme)->Tokens,
					{},
					{},
					{},
					engine::gui::StyleState::None,
					resolved
				)
			);
			CHECK(resolved.Find(engine::core::Name("BackgroundColor3"))->Color == colour);
		}
	});
	REQUIRE(editor.Commands->Undoable().size() > beforeExtraction);
	REQUIRE(editor.Commands->Undo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3")) ==
			nullptr
		);
		for (const engine::ecs::Entity frame : {first, second}) {
			CHECK(store.Get<engine::gui::Background>(frame)->Color == colour);
			CHECK(store.Get<engine::gui::StyleDirect>(frame)->Has(
				engine::gui::StyleDirectProperty::BackgroundColor
			));
		}
	});
	REQUIRE(editor.Commands->Redo());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3")) !=
			nullptr
		);
		for (const engine::ecs::Entity frame : {first, second})
			CHECK_FALSE(store.Get<engine::gui::StyleDirect>(frame)->Has(
				engine::gui::StyleDirectProperty::BackgroundColor
			));
	});
	REQUIRE(editor.Commands->Undo());
	engine::ecs::Entity other;
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		other = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "Other");
		auto *otherBinding = store.GetMutable<engine::gui::ThemeBinding>(other);
		REQUIRE(otherBinding != nullptr);
		otherBinding->Theme = theme;
	});
	REQUIRE(clickExtractButton());
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		CHECK(
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3")) ==
			nullptr
		);
		for (const engine::ecs::Entity frame : {first, second})
			CHECK(store.Get<engine::gui::StyleDirect>(frame)->Has(
				engine::gui::StyleDirectProperty::BackgroundColor
			));
	});
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		auto *otherBinding = store.GetMutable<engine::gui::ThemeBinding>(other);
		REQUIRE(otherBinding != nullptr);
		otherBinding->Theme = engine::ecs::NULL_ENTITY;
		const auto *storedValue = store.Get<engine::gui::UITheme>(theme);
		REQUIRE(storedValue != nullptr);
		auto value = *storedValue;
		REQUIRE(value.Tokens.Set(
			{engine::core::Name("BackgroundColor3"), engine::gui::StyleValue::FromColor({0.9f, 0.1f, 0.2f})}
		));
		store.Set(theme, value);
	});
	const size_t beforeConflictingExtraction = editor.Commands->Undoable().size();
	REQUIRE(clickExtractButton());
	CHECK(editor.Commands->Undoable().size() == beforeConflictingExtraction);
	editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
		const auto *token =
			store.Get<engine::gui::UITheme>(theme)->Tokens.Find(engine::core::Name("BackgroundColor3"));
		REQUIRE(token != nullptr);
		CHECK(token->Color == engine::core::Color3{0.9f, 0.1f, 0.2f});
		for (const engine::ecs::Entity frame : {first, second}) {
			CHECK(store.Get<engine::gui::Background>(frame)->Color == colour);
			CHECK(store.Get<engine::gui::StyleDirect>(frame)->Has(
				engine::gui::StyleDirectProperty::BackgroundColor
			));
		}
	});
}
