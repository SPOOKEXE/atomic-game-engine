// The command list the palette, the keybind table and the control surface
// share: how sources merge, how a query ranks and highlights, and how a
// command runs.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <studio/CommandList.hpp>
#include <vector>

TEST_SUITE_ID("studio.commandlist")

using studio::Action;
using studio::Availability;
using studio::EditorCommand;
using studio::OperatorTable;

namespace {
	EditorCommand ActionCommand(std::string id, std::string name, Action bound) {
		EditorCommand command;
		command.Id = std::move(id);
		command.Category = studio::CommandCategory(command.Id);
		command.Name = std::move(name);
		command.Bound = bound;
		return command;
	}

	std::vector<std::string> Names(
		const std::vector<EditorCommand> &list,
		std::string_view query,
		const std::vector<std::string> &recent = {}
	) {
		std::vector<std::string> names;
		for (const studio::CommandMatch &match : studio::RankCommands(list, query, recent)) {
			names.push_back(list[match.Index].Name);
		}
		return names;
	}
}

TEST_CASE("ids and categories come from the source's own names", "[studio][commandlist]") {
	CHECK(studio::CommandId("View", "Ground Grid") == "view.ground_grid");
	CHECK(studio::CommandId("Windows", "Control (MCP)") == "windows.control_mcp");
	CHECK(studio::CommandId("com.example", "dock widget") == "com_example.dock_widget");
	CHECK(studio::CommandCategory("file.save") == "File");
	CHECK(studio::CommandCategory("panel.explorer") == "Panel");
}

TEST_CASE("a command named by two sources is listed once", "[studio][commandlist]") {
	bool statistics = false;
	bool explorer = false;

	std::vector<EditorCommand> list;
	studio::AddCommand(list, ActionCommand("panel.statistics", "Statistics", Action::ShowStatistics));

	// The panel list names the same id: the action keeps its place and learns
	// its panel's open flag, so the palette can tick it.
	studio::AddCommand(
		list, studio::FlagCommand("panel.statistics", "Panel", "Toggle Statistics", "", &statistics)
	);
	REQUIRE(list.size() == 1);
	CHECK(list[0].Bound == Action::ShowStatistics);
	CHECK(studio::IsToggle(list[0]));
	statistics = true;
	CHECK(studio::IsChecked(list[0]));

	// A menu row toggling the same flag under another id merges by the flag.
	studio::AddCommand(
		list, studio::FlagCommand("panel.explorer", "Panel", "Toggle Explorer", "", &explorer)
	);
	studio::AddCommand(list, studio::FlagCommand("windows.explorer", "Windows", "Explorer", "", &explorer));
	CHECK(list.size() == 2);

	// And an action listed twice is one row.
	studio::AddCommand(list, ActionCommand("edit.save_again", "Save", Action::ShowStatistics));
	CHECK(list.size() == 2);
}

TEST_CASE("the palette ranks by fuzzy match and highlights what matched", "[studio][commandlist]") {
	bool grid = false;
	std::vector<EditorCommand> list;
	studio::AddCommand(list, ActionCommand("file.new", "New Game", Action::NewGame));
	studio::AddCommand(list, ActionCommand("file.saveas", "Save As", Action::SaveAs));
	studio::AddCommand(list, ActionCommand("file.save", "Save", Action::Save));
	studio::AddCommand(list, studio::FlagCommand("view.ground_grid", "View", "Ground Grid", "", &grid));

	// An exact name outranks one that merely contains it, the rule
	// `FuzzyMatch` already establishes.
	CHECK(Names(list, "save") == std::vector<std::string>{"Save", "Save As"});

	// The category is searchable too.
	CHECK(Names(list, "view grid") == std::vector<std::string>{"Ground Grid"});

	// Highlight offsets index the label the palette prints, `View: Ground Grid`.
	const auto found = studio::RankCommands(list, "grid", {});
	REQUIRE(found.size() == 1);
	const std::string label = studio::CommandLabel(list[found[0].Index]);
	CHECK(label == "View: Ground Grid");
	std::string lit;
	for (const size_t at : found[0].Highlight) {
		lit += label[at];
	}
	CHECK(lit == "Grid");

	CHECK(studio::FuzzyPositions("sa", "Save As") == std::vector<size_t>{0, 1});
	CHECK(studio::FuzzyPositions("zz", "Save As").empty());
}

TEST_CASE("recently run commands come first", "[studio][commandlist]") {
	std::vector<EditorCommand> list;
	studio::AddCommand(list, ActionCommand("file.new", "New Game", Action::NewGame));
	studio::AddCommand(list, ActionCommand("file.open", "Open Game", Action::OpenGame));
	studio::AddCommand(list, ActionCommand("file.save", "Save", Action::Save));

	std::vector<std::string> recent;
	studio::RememberCommand(recent, "file.open");
	studio::RememberCommand(recent, "file.save");
	studio::RememberCommand(recent, "file.open");
	CHECK(recent == std::vector<std::string>{"file.open", "file.save"});

	// An empty query: recent first, most recent first, then list order.
	CHECK(Names(list, "", recent) == std::vector<std::string>{"Open Game", "Save", "New Game"});

	// A query: score first, recency breaks a tie.
	CHECK(Names(list, "game", recent) == std::vector<std::string>{"Open Game", "New Game"});

	for (int index = 0; index < 20; index++) {
		studio::RememberCommand(recent, "command." + std::to_string(index));
	}
	CHECK(recent.size() == studio::RECENT_COMMANDS);
	CHECK(recent.front() == "command.19");
}

TEST_CASE("commands run through the operator table or flip their flag", "[studio][commandlist]") {
	OperatorTable operators;
	int deletes = 0;
	operators.Add(
		{Action::Delete,
		 "Delete",
		 "",
		 [] { return Availability::No("nothing is selected"); },
		 [&deletes] { deletes++; }}
	);

	// An unavailable command is still listed, greyed with its reason.
	std::vector<EditorCommand> list;
	studio::AddCommand(list, ActionCommand("edit.delete", "Delete", Action::Delete));
	REQUIRE(studio::RankCommands(list, "del", {}).size() == 1);
	const Availability state = studio::CommandAvailability(list[0], operators);
	CHECK_FALSE(state.Ready);
	CHECK(state.Reason == "nothing is selected");
	CHECK_FALSE(studio::RunCommand(list[0], operators));
	CHECK(deletes == 0);

	bool grid = false;
	const EditorCommand toggle = studio::FlagCommand("view.ground_grid", "View", "Ground Grid", "", &grid);
	CHECK(studio::RunCommand(toggle, operators));
	CHECK(grid);
	CHECK(studio::RunCommand(toggle, operators));
	CHECK_FALSE(grid);

	int calls = 0;
	EditorCommand call;
	call.Id = "file.export";
	call.Name = "Export...";
	call.Run = [&calls] { calls++; };
	call.Poll = [&calls] { return calls == 0 ? Availability::Yes() : Availability::No("already exporting"); };
	CHECK(studio::RunCommand(call, operators));
	CHECK_FALSE(studio::RunCommand(call, operators));
	CHECK(calls == 1);
	CHECK_FALSE(studio::IsToggle(call));

	// A command with nothing to do says so rather than appearing to run.
	EditorCommand empty;
	empty.Id = "view.nothing";
	CHECK_FALSE(studio::CommandAvailability(empty, operators).Ready);
}
