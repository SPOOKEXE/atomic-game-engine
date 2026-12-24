// Every way to bind an action, pressed the way the panel's test presses it: through
// the world's automation, the emulated devices and the input write.

#include "InputActionTest.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/input/Automation.hpp>
#include <engine/input/Translate.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.input_action_test")
TEST_DEPENDS("engine.input.automation")
TEST_DEPENDS("engine.inputactions.world")

using namespace engine;
using namespace engine::inputactions;
using scene::AutomationRefusal;

namespace studio {
	struct InputActionsProbe {
		static void Show(Editor &editor, world::WorldId world, bool open) {
			editor.Active = world;
			editor.ShowInputActions = open;
		}
		static void Draw(Editor &editor) {
			editor.DrawInputActions();
		}
		static InputActionsPanel &Panel(Editor &editor) {
			return editor.State->InputActionMaps;
		}
	};
}

namespace {
	struct Played {
		ecs::Store World{"played"};
		ecs::Scheduler Systems;
		input::Translator Input;
		input::AutomationDriver Driver;

		Played() {
			gui::RegisterGuiClasses();
			RegisterInputActionClasses();
			(void)scene::InstallServices(World);
			World.SetResource(scene::InputState{});
			World.SetResource(scene::ControllerState{});
			World.SetResource(scene::TouchState{});
			InstallInputActions(World, Systems);
		}

		void Frame(AutomationRefusal blocked = AutomationRefusal::None) {
			Input.BeginFrame();
			Driver.Drive(
				World,
				{0, {800.0f, 600.0f}},
				Input.State().MousePosition,
				blocked,
				{
					[this](const SDL_Event &event) { (void)Input.HandleSyntheticEvent(event); },
					[this] { Input.CancelSyntheticInput(); },
				}
			);
			*World.ResourceMutable<scene::InputState>() = Input.State();
			*World.ResourceMutable<scene::ControllerState>() = Input.Controllers();
			HardwareInput hardware;
			hardware.Sources[0].Devices = &Input.Devices().Devices();
			hardware.Sources[0].Events = Input.Devices().Events();
			FeedInputActions(World, hardware);
			Systems.Tick(World, 1.0f / 60.0f);
		}

		// Whether an action was anything but neutral on some tick, and is again at the
		// end.
		bool Performs(std::string_view action, const studio::BindingTest &test) {
			REQUIRE(studio::QueueBindingTest(World, test) == AutomationRefusal::None);
			const auto active = [&] {
				return ActionsOf(World)->ReadTick(0, core::Name(action)).Value.Magnitude() > 0.0f;
			};
			bool performed = false;
			uint64_t left = test.Steps.back().Offset + 10;
			while (left-- > 0) {
				Frame();
				performed = performed || active();
			}
			CHECK(scene::EnsureAutomation(World).Held().empty());
			CHECK_FALSE(active());
			return performed;
		}
	};
}

TEST_CASE("a test of every kind of binding performs its action and lets go again", "[studio][input]") {
	Played played;
	played.Frame();
	const std::string source = R"({"version": 1, "name": "Tested", "actions": [
		{"name": "Hold", "bindings": [{"control": "keyboard/h", "interaction": {"type": "Hold", "ticks": 40}}]},
		{"name": "Slow", "bindings": [
			{"control": "keyboard/u", "interaction": {"type": "SlowPress", "ticks": 5}}]},
		{"name": "Tap", "bindings": [{"control": "keyboard/t", "interaction": {"type": "Tap", "ticks": 5}}]},
		{"name": "Twice", "bindings": [
			{"control": "keyboard/y", "interaction": {"type": "MultiTap", "ticks": 5, "count": 3}}]},
		{"name": "LetGo", "bindings": [{"control": "keyboard/r", "interaction": {"type": "Release"}}]},
		{"name": "Again", "bindings": [
			{"control": "keyboard/v", "interaction": {"type": "Repeat", "ticks": 10, "interval": 4}}]},
		{"name": "Save", "bindings": [
			{"control": "keyboard/k", "modifiers": ["keyboard/leftcontrol", "keyboard/leftshift"], "exact": true}]},
		{"name": "Code", "bindings": [{"sequence": ["keyboard/one", "keyboard/two", "keyboard/one"]}]},
		{"name": "Physical", "bindings": [{"control": "keyboard/scancode/p"}]},
		{"name": "Trigger", "type": "Scalar", "bindings": [{"control": "gamepad/trigger/left"}]},
		{"name": "None", "bindings": [
			{"control": "mouse/button/back"}, {"control": "joystick/button/9"}, {"control": "virtual/A/B/C"}]}
	]})";
	const ecs::Entity map = played.World.CreateInstance(ecs::Classes::Find(core::Name(MAP_CLASS)), "Tested");
	played.World.SetParent(map, played.World.FindFirstRoot("ReplicatedStorage"));
	REQUIRE(played.World.SetProperty(map, core::Name("Value"), &source, sizeof(source)));
	played.Frame();

	const MapDefinition rows = ActionsOf(played.World)->MapOf(0);
	REQUIRE(rows.FindAction("Code") != nullptr);
	size_t tested = 0;
	for (const ActionDefinition &action : rows.Actions) {
		const auto tests = studio::BindingTestsOf(rows, action.Name);
		for (const studio::BindingTest &test : tests) {
			INFO(action.Name << " " << test.Label);
			CHECK(played.Performs(action.Name, test));
			tested++;
		}
	}
	// The engine's own map and the rows above, less those nothing can press.
	CHECK(tested > 20);
	CHECK(studio::BindingTestsOf(rows, "None").empty());
	CHECK(studio::BindingTestsOf(rows, "Nobody").empty());
	const auto move = studio::BindingTestsOf(rows, "Move");
	REQUIRE_FALSE(move.empty());
	CHECK(move.front().Label.starts_with("Keys: "));

	// Nothing is pressed in a world that does not have the input.
	played.Frame(AutomationRefusal::NotFocused);
	CHECK(studio::QueueBindingTest(played.World, move.front()) == AutomationRefusal::NotFocused);
}

TEST_CASE("a saved trace plays the same again", "[studio][input]") {
	// What the actions of a world said since a tick: "12 Jump Performed".
	struct Listener {
		const InputActions &Actions;
		uint64_t Read = Actions.Transitions().Written;
		uint64_t Start = Actions.Tick();
		std::string Said{};

		void Listen() {
			const auto &ring = Actions.Transitions();
			for (; Read < ring.Written; Read++) {
				const ActionTransition &row = ring.At(Read);
				Said += std::to_string(row.Tick - Start) + " " + std::string(row.Action.Text()) + " " +
						std::string(Describe(row.Kind)) + "\n";
			}
		}
	};
	const auto key = [](std::string_view name, bool down) {
		scene::InputAutomationEvent event;
		event.Kind = scene::InputAutomationKind::Key;
		event.Code = name == "W" ? scene::KeyCode::W : scene::KeyCode::Space;
		event.State = down ? scene::InputAutomationState::Down : scene::InputAutomationState::Up;
		return event;
	};
	const auto stick = [](float x, float y) {
		scene::InputAutomationEvent event;
		event.Kind = scene::InputAutomationKind::GamepadAxis;
		event.Code = scene::KeyCode::Thumbstick1;
		event.X = x;
		event.Y = y;
		return event;
	};
	const auto turn = [](float x, float y) {
		scene::InputAutomationEvent event;
		event.Relative = true;
		event.X = x;
		event.Y = y;
		return event;
	};
	using Step = scene::AutomationState::Step;
	std::vector<Step> script{
		{0, key("W", true)},
		{4, key("Space", true)},
		{6, key("Space", false)},
		{30, key("W", false)},
		{40, stick(0.5f, -1.0f)},
		{60, stick(0.0f, 0.0f)}
	};
	// Longer than the world's queue holds at once.
	for (uint64_t tick = 0; tick < 200; tick++)
		script.push_back({70 + tick, turn(static_cast<float>(tick % 7) - 3.0f, 1.0f)});

	Played first;
	first.Frame();
	InputActions &recorded = *ActionsOf(first.World);
	recorded.SetTracing(true);
	Listener told{recorded};
	scene::EnsureAutomation(first.World).Queue("script", script, 1, first.World.Time().Tick, {});
	for (int frame = 0; frame < 290; frame++) {
		first.Frame();
		told.Listen();
	}
	const InputTrace trace = CaptureTrace(recorded, 0);
	CHECK(trace.Steps.size() > 200);
	CHECK(told.Said.find("Jump Performed") != std::string::npos);
	CHECK(told.Said.find("Move Changed") != std::string::npos);

	std::vector<MapIssue> issues;
	const auto read = ParseTrace(WriteTrace(trace), issues);
	REQUIRE(read.has_value());
	studio::TracePlayback playback = studio::PlaybackOf(*read);
	CHECK(playback.LeftOut == 0);
	Played second;
	second.Frame();
	Listener again{*ActionsOf(second.World)};
	for (int frame = 0; frame < 290; frame++) {
		REQUIRE(studio::FeedTrace(second.World, playback) == AutomationRefusal::None);
		CHECK(scene::EnsureAutomation(second.World).Waiting() <= scene::MAXIMUM_AUTOMATION_QUEUE / 2);
		second.Frame();
		again.Listen();
	}
	CHECK(playback.Next == playback.Steps.size());
	CHECK_FALSE(scene::EnsureAutomation(second.World).Active());
	CHECK(again.Said == told.Said);

	// A trace that ends with something held lets go of it, one that begins with a
	// release leaves that out, and what cannot be pressed is counted.
	const InputTrace odd{
		"",
		{{0, "keyboard/e", ActionValue::Of(false)},
		 {2, "keyboard/w", ActionValue::Of(true)},
		 {2, "keyboard/scancode/w", ActionValue::Of(true)},
		 {5, "pen/tip", ActionValue::Of(true)}}
	};
	const studio::TracePlayback short_ = studio::PlaybackOf(odd);
	CHECK(short_.Steps.size() == 2);
	CHECK(short_.Steps.back().Offset == 6);
	CHECK(short_.LeftOut == 1);

	// It ends with the world's input.
	studio::TracePlayback refused = short_;
	second.Frame(AutomationRefusal::NotFocused);
	CHECK(studio::FeedTrace(second.World, refused) == AutomationRefusal::NotFocused);
	CHECK(refused.Next == 0);
}

TEST_CASE("the panel shows the map and presses a binding in the played world", "[studio][input]") {
	panelpicture::Context context({1280.0f, 640.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<world::Universe>();
	scene::RegisterSceneComponents();
	gui::RegisterGuiClasses();
	RegisterInputActionClasses();
	const auto world = editor.Universe->Create({.Name = core::Name("studio.input-panel")});
	editor.Universe->Enter(world, [](ecs::Store &store) {
		(void)scene::InstallServices(store);
		const ecs::Entity map = store.CreateInstance(ecs::Classes::Find(core::Name(MAP_CLASS)), "Controls");
		store.SetParent(map, store.FindFirstRoot("ReplicatedStorage"));
		const std::string source = R"({"version": 1, "name": "Yard", "actions": [
			{"name": "Use", "category": "Yard", "bindings": [
				{"id": "Key", "control": "keyboard/e"}, {"id": "Button", "control": "gamepad/button/west"}]},
			{"name": "Honk", "category": "Yard", "bindings": [{"id": "Key", "control": "keyboard/space"}]}]})";
		REQUIRE(store.SetProperty(map, core::Name("Value"), &source, sizeof(source)));
		store.SetResource(scene::InputState{});
		ecs::Scheduler systems;
		InstallInputActions(store, systems);
		systems.Tick(store, 1.0f / 60.0f);
	});
	const auto draw = [&] { studio::InputActionsProbe::Draw(editor); };
	studio::InputActionsPanel &panel = studio::InputActionsProbe::Panel(editor);

	// A panel the dock table does not list opens floating and cannot be coloured.
	CHECK(std::ranges::any_of(studio::SkinnablePanels(), [](const char *panelName) {
		return std::string_view(panelName) == "Input Actions";
	}));

	// A closed panel reads nothing.
	studio::InputActionsProbe::Show(editor, world, false);
	panelpicture::Frame(draw);
	CHECK(panel.Rows.Actions.empty());

	studio::InputActionsProbe::Show(editor, world, true);
	panel.Action = "Use";
	for (int settle = 0; settle < 4; settle++)
		panelpicture::Frame(draw);
	REQUIRE(panel.Rows.Actions.size() == 2);
	CHECK_FALSE(panel.Conflicts.empty());
	panelpicture::SavePanelPicture("input-actions-map");

	panelpicture::Click(draw, panelpicture::TabAt("Touch"));
	panelpicture::Frame(draw);
	CHECK(panel.TouchPreset != 0);

	const auto hard = std::ranges::count(panel.Conflicts, true, &BindingConflict::Hard);
	const std::string tab = "Conflicts " + std::to_string(hard) + "###conflicts";
	panelpicture::Click(draw, panelpicture::TabAt(tab.c_str()));
	panelpicture::Frame(draw);
	CHECK(panel.ConflictCells.Contexts.front() == "Gameplay");
	panelpicture::SavePanelPicture("input-actions-conflicts");

	panelpicture::Click(draw, panelpicture::TabAt("Monitor"));
	panelpicture::Frame(draw);
	REQUIRE(panel.Actions.size() > 2);
	const ImGuiTable *table = panelpicture::TableOf(7);
	REQUIRE(table != nullptr);
	CHECK(panel.Actions.back().Name == "ZoomStep");
	// The last row's button, which is as small as its text.
	const ImVec2 button{
		table->Columns[6].WorkMinX + 8.0f, table->RowPosY2 - ImGui::GetTextLineHeight() * 0.5f - 2.0f
	};
	panelpicture::Frame(draw, button);
	panelpicture::Frame(draw, button);
	panelpicture::Frame(draw, button, true);
	panelpicture::Frame(draw, button);
	panelpicture::Frame(draw, button);
	const ImGuiWindow *popup = GImGui->OpenPopupStack.empty() ? nullptr : GImGui->OpenPopupStack[0].Window;
	REQUIRE(popup != nullptr);
	panelpicture::SavePanelPicture("input-actions-monitor");
	const ImVec2 row = popup->Rect().GetCenter();
	panelpicture::Frame(draw, row);
	panelpicture::Frame(draw, row, true);
	panelpicture::Frame(draw, row);
	REQUIRE(panel.Test.has_value());
	CHECK(panel.Test->Label.starts_with("Wheel: "));
	const size_t steps = panel.Test->Steps.size();

	// Nothing plays the world yet, so the test waits, and is taken once something does.
	panelpicture::Frame(draw);
	REQUIRE(panel.Test.has_value());
	const auto waiting = [&] {
		size_t count = 0;
		editor.Universe->Enter(world, [&](ecs::Store &store) {
			count = scene::EnsureAutomation(store).Waiting();
		});
		return count;
	};
	CHECK(waiting() == 0);
	editor.Universe->Enter(world, [](ecs::Store &store) {
		scene::EnsureAutomation(store).Host({800.0f, 600.0f}, AutomationRefusal::None);
	});
	panelpicture::Frame(draw);
	CHECK_FALSE(panel.Test.has_value());
	CHECK(waiting() == steps);

	// One that nobody takes is given up, with the reason.
	editor.Universe->Enter(world, [](ecs::Store &store) {
		scene::EnsureAutomation(store).Host({}, AutomationRefusal::NotFocused);
	});
	panel.Test = studio::BindingTest{"again", studio::TestStepsOf(panel.Rows.Actions[1].Bindings[0])};
	panel.TestWorld = world;
	panel.TestFrames = 2;
	for (int frame = 0; frame < 4; frame++)
		panelpicture::Frame(draw);
	CHECK_FALSE(panel.Test.has_value());
	CHECK(panel.Status == "not tested: NotFocused");
}
