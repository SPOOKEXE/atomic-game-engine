#include "InputActionMaps.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <studio/Commands.hpp>

TEST_SUITE_ID("studio.input_action_maps")
TEST_DEPENDS("engine.inputactions.map")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::inputactions;

namespace {
	struct InputJobs {
		InputJobs() {
			engine::parallel::Jobs::Start(1);
		}
		~InputJobs() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("an action map is created, edited, renamed and undone", "[studio][input]") {
	InputJobs jobs;
	engine::scene::RegisterSceneClasses();
	RegisterInputActionClasses();
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("studio.input")});
	universe.Enter(world, [](Store &store) { engine::scene::InstallServices(store); });
	studio::CommandLog commands(universe);
	std::vector<MapIssue> issues;
	Entity instance;

	const auto record = [&](const std::function<bool(Store &)> &body) {
		const auto recording = commands.TryBeginRecording("input");
		REQUIRE(recording.has_value());
		bool changed = false;
		universe.Enter(world, [&](Store &store) { changed = body(store); });
		REQUIRE(commands.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	};
	const auto edit = [&](const std::function<bool(MapDefinition &)> &change, bool replace = false) {
		return record([&](Store &store) {
			return studio::EditInputActionMap(
				store, world, instance, commands, "edit", change, issues, replace
			);
		});
	};
	const auto read = [&] {
		MapDefinition map;
		universe.Enter(world, [&](Store &store) {
			std::vector<MapIssue> found;
			CHECK(studio::ReadInputActionMap(store, instance, map, found));
		});
		return map;
	};

	REQUIRE(record([&](Store &store) {
		instance = studio::CreateInputActionMap(store, world, commands);
		return instance != engine::ecs::NULL_ENTITY;
	}));
	// The project's own name, so that its players' changes are kept under it.
	CHECK(read().Name == "studio.input");

	REQUIRE(edit([](MapDefinition &map) {
		map.Contexts.push_back({"Menu", 10, false, true});
		ActionDefinition &use = map.Actions.emplace_back();
		use.Name = "Use";
		use.Contexts = {"Menu"};
		use.Bindings.emplace_back().Controls = {"keyboard/e"};
		use.Bindings.emplace_back().Controls = {"gamepad/button/start"};
		map.Join = JoinDefinition{"Use", 4, false};
		TouchControlDefinition &button = map.Touch.emplace_back();
		button.Name = "UseButton";
		button.Action = "Use";
		ActionDefinition &again = map.Actions.emplace_back();
		again.Name = "UseAgain";
		BindingDefinition &from = again.Bindings.emplace_back();
		studio::ReshapeBinding(from, BindingShape::Action, "Use");
		return true;
	}));
	CHECK(read().FindAction("Use")->Bindings[0].Scheme == "KeyboardMouse");

	// A rename follows into everything that says the name, and saved bindings follow
	// the alias.
	REQUIRE(edit([](MapDefinition &map) {
		return studio::RenameAction(map, "Use", "Interact") && studio::RenameContext(map, "Menu", "Shop");
	}));
	MapDefinition map = read();
	REQUIRE(map.FindAction("Interact") != nullptr);
	CHECK(map.FindAction("Interact")->Aliases == std::vector<std::string>{"Use"});
	CHECK(map.FindAction("Interact")->Contexts == std::vector<std::string>{"Shop"});
	REQUIRE(map.Join.has_value());
	CHECK(map.Join->Action == "Interact");
	CHECK(map.Touch.at(0).Action == "Interact");
	CHECK(studio::JoinActions(map) == std::vector<std::string>{"Interact"});
	MapDefinition without = map;
	std::erase_if(without.Actions, [](const ActionDefinition &row) { return row.Name == "UseAgain"; });
	CHECK(studio::RemoveAction(without, "Interact"));
	CHECK_FALSE(without.Join.has_value());
	CHECK_FALSE(studio::RemoveAction(without, "Interact"));
	CHECK(map.FindAction("UseAgain")->Bindings[0].Controls[0] == "Interact");
	CHECK_FALSE(edit([](MapDefinition &rows) { return studio::RenameAction(rows, "Interact", "UseAgain"); }));
	CHECK_FALSE(edit([](MapDefinition &rows) { return studio::RenameAction(rows, "UseAgain", "Use"); }));
	CHECK_FALSE(edit([](MapDefinition &rows) { return studio::RenameContext(rows, "Shop", "a/b"); }));

	REQUIRE(commands.Undo());
	CHECK(read().FindAction("Use") != nullptr);
	REQUIRE(commands.Redo());
	CHECK(read() == map);

	// Taking the only context away leaves the action live in the default one.
	REQUIRE(edit([](MapDefinition &rows) { return studio::RemoveContext(rows, "Shop"); }));
	CHECK(read().FindAction("Interact")->Contexts == std::vector<std::string>{std::string(DEFAULT_CONTEXT)});

	// An edit that does not make a map changes nothing and says where it went wrong.
	const MapDefinition before = read();
	CHECK_FALSE(edit([](MapDefinition &rows) {
		rows.FindAction("Interact")->Bindings[0].Controls = {"keyboard/nosuchkey"};
		return true;
	}));
	REQUIRE_FALSE(issues.empty());
	CHECK(studio::ActionOfIssue(issues.front().Where) == "Interact");
	CHECK(read() == before);

	// A source somebody broke by hand is refused, and only a whole new map goes over it.
	universe.Enter(world, [&](Store &store) {
		std::string broken = "{";
		REQUIRE(store.SetProperty(instance, Name("Value"), &broken, sizeof(broken)));
		CHECK_FALSE(studio::ReadInputActionMap(store, instance, map, issues));
	});
	CHECK_FALSE(edit([](MapDefinition &) { return true; }));
	CHECK(edit(
		[&](MapDefinition &rows) {
			rows = before;
			return true;
		},
		true
	));
	CHECK(read() == before);

	// The class the Explorer inserts has no text, and is an empty map.
	universe.Enter(world, [&](Store &store) {
		std::string none;
		REQUIRE(store.SetProperty(instance, Name("Value"), &none, sizeof(none)));
	});
	CHECK(edit([](MapDefinition &rows) {
		rows.Actions.emplace_back().Name = "First";
		return true;
	}));
	CHECK(read().Actions.size() == 1);

	const std::filesystem::path file =
		std::filesystem::temp_directory_path() / ("map-" + std::to_string(std::random_device{}()) + ".json");
	std::string error;
	REQUIRE(studio::WriteInputActionFile(file, before, error));
	REQUIRE(studio::ReadInputActionFile(file, map, issues));
	CHECK(map == before);
	std::ofstream(file, std::ios::trunc) << "[]";
	CHECK_FALSE(studio::ReadInputActionFile(file, map, issues));
	std::filesystem::remove(file);
	CHECK_FALSE(studio::ReadInputActionFile(file, map, issues));
	CHECK_FALSE(studio::WriteInputActionFile(file / "nowhere", before, error));
}

TEST_CASE("a binding keeps its controls through a change of shape", "[studio][input]") {
	BindingDefinition binding;
	binding.Controls = {"keyboard/w"};
	binding.Scheme = "KeyboardMouse";
	studio::ReshapeBinding(binding, BindingShape::Composite2D);
	CHECK(binding.Controls == std::vector<std::string>{"keyboard/w", "", "", ""});
	studio::SetBindingControl(binding, 1, "gamepad/dpad/down");
	// The scheme is worked out again, and one of the author's own is kept.
	CHECK(binding.Scheme.empty());
	binding.Scheme = "Left hand";
	studio::SetBindingControl(binding, 9, "keyboard/a");
	studio::SetBindingControl(binding, 0, "keyboard/a");
	CHECK(binding.Scheme == "Left hand");
	studio::ReshapeBinding(binding, BindingShape::Action, "Jump");
	CHECK(binding.Controls == std::vector<std::string>{"Jump"});
	studio::ReshapeBinding(binding, BindingShape::Sequence);
	CHECK(binding.Controls == std::vector<std::string>{"keyboard/space"});
	CHECK(studio::FreeName("Action", [](std::string_view name) {
			  return name == "Action" || name == "Action2";
		  }) == "Action3");
}

TEST_CASE("conflicts are counted by context and scheme", "[studio][input]") {
	std::vector<MapIssue> issues;
	const auto map = ParseMap(
		R"({"version": 1, "name": "C",
		"contexts": [{"name": "Foot", "active": true}, {"name": "Car", "active": true}, {"name": "Menu"}],
		"actions": [
			{"name": "Jump", "contexts": ["Foot"], "bindings": ["keyboard/space", "gamepad/button/south"]},
			{"name": "Roll", "contexts": ["Foot", "Car"], "bindings": ["keyboard/space"]},
			{"name": "Brake", "contexts": ["Car"], "bindings": ["gamepad/button/south"]}]})",
		issues
	);
	REQUIRE(map.has_value());
	const std::vector<BindingConflict> conflicts = FindConflicts(*map);
	REQUIRE(conflicts.size() == 2);
	const studio::ConflictTable table = studio::ConflictTableOf(*map, conflicts);
	// The menu has none, so it has no row.
	REQUIRE(table.Contexts == std::vector<std::string>{"Car", "Foot"});
	REQUIRE(table.Schemes.size() == 2);
	const auto pad = static_cast<size_t>(std::ranges::find(table.Schemes, "Gamepad") - table.Schemes.begin());
	REQUIRE(pad < 2);
	const size_t keys = 1 - pad;
	// Both hear the space bar on foot. The pad's two never meet, so each context has it.
	CHECK(table.Cells[2 + keys].Hard == 1);
	CHECK(table.Cells[keys].Hard + table.Cells[keys].Soft == 0);
	CHECK(table.Cells[pad].Soft == 1);
	CHECK(table.Cells[2 + pad].Soft == 1);
	CHECK(table.CellsOf[0] == std::vector<size_t>{2 + keys});
	CHECK(table.CellsOf[1].size() == 2);
	CHECK(studio::ConflictTableOf(*map, {}).Cells.empty());
}

TEST_CASE("the monitor and the trace say what the players of a world do", "[studio][input]") {
	InputActions actions;
	engine::scene::InputState input;
	engine::scene::ControllerState pads;
	double elapsed = 0.0;
	const auto frame = [&] {
		HostInput host;
		host.Input = &input;
		host.Controllers = &pads;
		host.PresentSeconds = elapsed;
		host.RowMotion = true;
		actions.Feed(host);
		elapsed += 1.0 / 60.0;
		actions.AdvanceTick(elapsed);
	};
	actions.SetTracing(true);
	for (int count = 0; count < 5; count++)
		frame();
	// A quiet world gives the panel nothing to write.
	const uint64_t quiet = studio::MonitorVersion(actions, 0);
	frame();
	CHECK(studio::MonitorVersion(actions, 0) == quiet);

	input.Down.Set(engine::scene::KeyCode::Space, true);
	input.Down.Set(engine::scene::KeyCode::W, true);
	input.Down.Set(engine::scene::KeyCode::F3, true);
	frame();
	CHECK(studio::MonitorVersion(actions, 0) != quiet);
	const auto rows = studio::ActionMonitorRows(actions, 0);
	const auto row = [&](std::string_view name) {
		const auto found = std::ranges::find(rows, name, &studio::ActionMonitorRow::Name);
		REQUIRE(found != rows.end());
		return *found;
	};
	CHECK(row("Jump").Value == "on");
	CHECK(row("Jump").Phase == "Performed");
	CHECK(row("Jump").Control == "keyboard/space");
	CHECK(row("Jump").Binding == "Key");
	CHECK(row("Jump").Live);
	CHECK(row("Move").Value == "0.00, 1.00");
	CHECK(studio::ActionMonitorRows(actions, 5).empty());

	const auto trace = studio::TraceRows(actions, 100);
	const auto traced = [&](std::string_view control) {
		const auto found = std::ranges::find(trace, control, &studio::TraceRow::Control);
		REQUIRE(found != trace.end());
		return *found;
	};
	CHECK(traced("keyboard/space").Event == "press");
	CHECK(traced("keyboard/space").Route == "bound");
	CHECK(traced("keyboard/space").Player == "1");
	CHECK(traced("keyboard/f3").Route == "no binding");
	CHECK(studio::TraceRows(actions, 1).size() == 1);
	// These came from rows, which carry no time, so there is nothing to spread.
	const auto waits = studio::WaitRows(actions);
	CHECK(waits[0].Cells[0] == "0");
	CHECK(waits[1].Cells[4].empty());

	REQUIRE(actions.PushContext(0, DEFAULT_CONTEXT, 40, 7, "Shop") != 0);
	frame();
	const auto contexts = studio::ActiveContextRows(actions, 0);
	REQUIRE_FALSE(contexts.empty());
	CHECK(contexts.front() == "Gameplay  40  pushed by Shop");
	CHECK(std::ranges::any_of(studio::DeviceRows(actions), [](const std::string &device) {
		return device.starts_with("Keyboard") && device.find("player 1") != std::string::npos;
	}));
	CHECK(studio::CounterText(actions.Counters()).find("events") != std::string::npos);

	// What the player changed, for every device and for a pad that is not here.
	InputProfile profile;
	profile.Set({"Jump", "Key", {"keyboard/j"}, {}});
	profile.Set({"Gone", "Key", {}, {}});
	REQUIRE(profile.EditPad("045e:0b13", "Pad One") != nullptr);
	profile.Set({"Jump", "Pad", {"gamepad/button/east"}, {}}, "045e:0b13");
	REQUIRE(actions.SetProfile(0, profile));
	frame();
	const auto changed = studio::ChangedBindings(actions, 0);
	REQUIRE(changed.size() == 3);
	CHECK(changed[0].Controls == "J");
	CHECK(changed[0].Problem.empty());
	CHECK(changed[1].Controls == "unbound");
	CHECK(changed[1].Problem.find("Gone") != std::string::npos);
	CHECK(changed[2].Pad == "Pad One");
	CHECK(changed[2].Problem.empty());
	CHECK(studio::CounterText({}).empty());
	CHECK(studio::ShowValue(ActionValue::Neutral(ValueKind::Pose)) == "lost");
}
