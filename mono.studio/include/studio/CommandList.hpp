#pragma once

// arch-waiver public-header: forward studio API. The palette, the keybind
// table and the control surface share this command list.

// Every command the palette lists and the Keybinds page can bind, as one list
// built from sources.
//
// **The palette and the keybind table read the same list**, so a command that
// can be found can be bound and the other way round. Sources append to it with
// `AddCommand`: the operator table (every `Action`), every panel and plugin
// dock widget toggle, and the viewport toggles. A source is a loop of a few
// lines over whatever it already keeps, never a second hand-written list.
//
// **One command, however many sources name it.** A panel with an `Action`
// (Statistics) is also in the panel list, and a menu row may name a flag a
// panel row already toggles. `AddCommand` merges by id, by `Action` and by
// flag, so the palette shows one row and the table holds one binding.
//
// Running and polling go through `OperatorTable` for action commands, so the
// palette, the menus and the keys give one answer to "may this run now".
//
// @tier L12 · client

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <studio/Operators.hpp>
#include <vector>

namespace studio {

	// One thing the palette can run and a key can be bound to.
	//
	// @since v0.26
	struct EditorCommand {
		// The keybind row id, stable on disk: `file.save`, `panel.explorer`.
		std::string Id;

		// Shown before the name in the palette: `File`, `Panel`, `View`.
		std::string Category;

		// What to call it in the palette and on the Keybinds page.
		std::string Name;

		// The Keybinds page's second column.
		std::string Description;

		// When set, polling and running go through the operator table.
		Action Bound = Action::Count;

		// A toggle's flag, flipped by running it. Also what merges two sources
		// that toggle the same thing.
		bool *Flag = nullptr;

		// A toggle with no flag to point at, such as the renderer's wireframe.
		std::function<bool()> Checked;

		// What running does when neither `Bound` nor `Flag` is set.
		std::function<void()> Run;

		// Whether it can run, for a command that is not an `Action`. Null is
		// always available.
		std::function<Availability()> Poll;
	};

	// A command that flips a flag.
	//
	// @param id          Stable id.
	// @param category    Palette prefix.
	// @param name        Display name.
	// @param description Keybinds page line.
	// @param flag        The flag. Must outlive the command.
	// @return The command.
	EditorCommand
	FlagCommand(std::string id, std::string category, std::string name, std::string description, bool *flag);

	// A stable id from a menu and a row label: `View`, `Ground Grid` gives
	// `view.ground_grid`. Lower case, with every run of other characters one
	// `_`, so it survives the keybind file's `id = chord` lines.
	//
	// @param group The menu or source name.
	// @param label The row label.
	// @return The id.
	std::string CommandId(std::string_view group, std::string_view label);

	// The palette prefix for an action id: `file.save` gives `File`.
	//
	// @param id A keybind id.
	// @return The capitalised text before the first dot.
	std::string CommandCategory(std::string_view id);

	// Appends a command, or merges it into one already listed.
	//
	// Two commands are one when they share an id, an `Action` or a flag. The
	// first listed wins; it takes the later one's flag, check or poll when it
	// had none, which is how the Statistics action learns its panel is open and
	// a panel toggle learns that its greyed menu row may not run.
	//
	// @param list    The list.
	// @param command The command.
	void AddCommand(std::vector<EditorCommand> &list, EditorCommand command);

	// Whether a command shows a check mark.
	//
	// @param command The command.
	// @return `true` for a flag or a checked command.
	bool IsToggle(const EditorCommand &command);

	// Whether a toggle is on.
	//
	// @param command The command.
	// @return Its state, `false` for a command that is not a toggle.
	bool IsChecked(const EditorCommand &command);

	// Whether a command can run now.
	//
	// @param command   The command.
	// @param operators The table an action command is polled through.
	// @return Its availability.
	Availability CommandAvailability(const EditorCommand &command, const OperatorTable &operators);

	// Runs a command if it can run.
	//
	// @param command   The command.
	// @param operators The table an action command runs through.
	// @return `true` when it ran.
	bool RunCommand(const EditorCommand &command, const OperatorTable &operators);

	// What the palette prints: `File: Save`.
	//
	// @param command The command.
	// @return The label.
	std::string CommandLabel(const EditorCommand &command);

	// Where a query's letters land in a text, with the same greedy walk as
	// `FuzzyMatch`, so the highlight is the match that was scored.
	//
	// @param query What was typed.
	// @param text  The text.
	// @return Byte offsets of each matched character, empty when it does not
	//         match.
	std::vector<size_t> FuzzyPositions(std::string_view query, std::string_view text);

	// Moves a command to the front of the recent list.
	//
	// @param recent The list, most recent first, at most `RECENT_COMMANDS`.
	// @param id     The command that ran.
	void RememberCommand(std::vector<std::string> &recent, std::string_view id);

	// How many recently run commands the palette remembers.
	inline constexpr size_t RECENT_COMMANDS = 8;

	// One palette row.
	//
	// @since v0.26
	struct CommandMatch {
		// Index into the list that was ranked.
		size_t Index = 0;

		// Byte offsets into `CommandLabel` to highlight.
		std::vector<size_t> Highlight;
	};

	// The commands matching a palette query, best first.
	//
	// **Ranked by `FuzzyMatch`** over both the name and the full label, so
	// `grid` and `view grid` both find View: Ground Grid. Ties keep the more
	// recently run first, then list order. An empty query lists recent commands
	// first and the rest in list order.
	//
	// Unavailable commands are **included**, so that the palette can show them
	// greyed with their reason. Filtering them out would answer "why can I not
	// find Delete" with silence.
	//
	// @param commands The list.
	// @param query    What was typed.
	// @param recent   Recently run ids, most recent first.
	// @return The rows.
	std::vector<CommandMatch> RankCommands(
		std::span<const EditorCommand> commands, std::string_view query, std::span<const std::string> recent
	);
}
