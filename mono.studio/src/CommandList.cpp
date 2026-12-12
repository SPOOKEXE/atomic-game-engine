#include <algorithm>
#include <cctype>
#include <studio/CommandList.hpp>
#include <studio/Widgets.hpp>
#include <utility>

namespace studio {

	namespace {
		char CommandLower(char c) {
			return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}

		bool SameCommand(const EditorCommand &left, const EditorCommand &right) {
			const bool sameAction = left.Bound != Action::Count && left.Bound == right.Bound;
			const bool sameFlag = left.Flag != nullptr && left.Flag == right.Flag;
			return left.Id == right.Id || sameAction || sameFlag;
		}

		// Where `recent` lists an id, or past its end when it does not.
		size_t RecentRank(std::span<const std::string> recent, std::string_view id) {
			const auto found = std::find(recent.begin(), recent.end(), id);
			return static_cast<size_t>(found - recent.begin());
		}
	}

	EditorCommand
	FlagCommand(std::string id, std::string category, std::string name, std::string description, bool *flag) {
		EditorCommand command;
		command.Id = std::move(id);
		command.Category = std::move(category);
		command.Name = std::move(name);
		command.Description = std::move(description);
		command.Flag = flag;
		return command;
	}

	std::string CommandId(std::string_view group, std::string_view label) {
		const auto slug = [](std::string_view text) {
			std::string out;
			for (const char c : text) {
				if (std::isalnum(static_cast<unsigned char>(c))) {
					out += CommandLower(c);
				} else if (!out.empty() && out.back() != '_') {
					out += '_';
				}
			}
			while (!out.empty() && out.back() == '_') {
				out.pop_back();
			}
			return out;
		};
		return slug(group) + "." + slug(label);
	}

	std::string CommandCategory(std::string_view id) {
		std::string category(id.substr(0, id.find('.')));
		if (!category.empty()) {
			category.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(category.front())));
		}
		return category;
	}

	void AddCommand(std::vector<EditorCommand> &list, EditorCommand command) {
		for (EditorCommand &existing : list) {
			if (!SameCommand(existing, command)) {
				continue;
			}
			if (!IsToggle(existing)) {
				existing.Flag = command.Flag;
				existing.Checked = std::move(command.Checked);
			}
			if (existing.Poll == nullptr) {
				existing.Poll = std::move(command.Poll);
			}
			return;
		}
		list.push_back(std::move(command));
	}

	bool IsToggle(const EditorCommand &command) {
		return command.Flag != nullptr || command.Checked != nullptr;
	}

	bool IsChecked(const EditorCommand &command) {
		if (command.Flag != nullptr) {
			return *command.Flag;
		}
		return command.Checked != nullptr && command.Checked();
	}

	Availability CommandAvailability(const EditorCommand &command, const OperatorTable &operators) {
		if (command.Bound != Action::Count) {
			return operators.Available(command.Bound);
		}
		if (command.Poll != nullptr) {
			return command.Poll();
		}
		if (command.Flag == nullptr && command.Run == nullptr) {
			return Availability::No("this command does nothing");
		}
		return Availability::Yes();
	}

	bool RunCommand(const EditorCommand &command, const OperatorTable &operators) {
		if (command.Bound != Action::Count) {
			return operators.Run(command.Bound);
		}
		if (!CommandAvailability(command, operators).Ready) {
			return false;
		}
		if (command.Run != nullptr) {
			command.Run();
		} else {
			*command.Flag = !*command.Flag;
		}
		return true;
	}

	std::string CommandLabel(const EditorCommand &command) {
		return command.Category.empty() ? command.Name : command.Category + ": " + command.Name;
	}

	std::vector<size_t> FuzzyPositions(std::string_view query, std::string_view text) {
		std::vector<size_t> positions;
		size_t at = 0;
		for (size_t index = 0; index < text.size() && at < query.size(); index++) {
			if (CommandLower(text[index]) == CommandLower(query[at])) {
				positions.push_back(index);
				at++;
			}
		}
		if (at != query.size()) {
			positions.clear();
		}
		return positions;
	}

	void RememberCommand(std::vector<std::string> &recent, std::string_view id) {
		std::erase(recent, id);
		recent.insert(recent.begin(), std::string(id));
		if (recent.size() > RECENT_COMMANDS) {
			recent.resize(RECENT_COMMANDS);
		}
	}

	std::vector<CommandMatch> RankCommands(
		std::span<const EditorCommand> commands, std::string_view query, std::span<const std::string> recent
	) {
		struct Scored {
			int Score = 0;
			size_t Recent = 0;
			CommandMatch Match;
		};
		std::vector<Scored> scored;
		scored.reserve(commands.size());

		for (size_t index = 0; index < commands.size(); index++) {
			const EditorCommand &command = commands[index];
			const std::string label = CommandLabel(command);

			int labelScore = 0;
			int nameScore = 0;
			const bool labelHit = FuzzyMatch(query, label, labelScore);
			const bool nameHit = FuzzyMatch(query, command.Name, nameScore);
			if (!labelHit && !nameHit) {
				continue;
			}

			Scored row;
			row.Recent = RecentRank(recent, command.Id);
			row.Match.Index = index;

			// Highlighted where it scored best. The name sits at the end of the
			// label, so its offsets shift by the prefix.
			if (nameHit && (!labelHit || nameScore >= labelScore)) {
				row.Score = nameScore;
				const size_t offset = label.size() - command.Name.size();
				for (const size_t position : FuzzyPositions(query, command.Name)) {
					row.Match.Highlight.push_back(position + offset);
				}
			} else {
				row.Score = labelScore;
				row.Match.Highlight = FuzzyPositions(query, label);
			}
			scored.push_back(std::move(row));
		}

		// Stable, so equal rows keep list order: file, running, editing, then
		// panels, which is the order somebody scans a command list in. An empty
		// query scores every row zero, which leaves recency alone to sort by.
		std::stable_sort(scored.begin(), scored.end(), [](const Scored &left, const Scored &right) {
			if (left.Score != right.Score) {
				return left.Score > right.Score;
			}
			return left.Recent < right.Recent;
		});

		std::vector<CommandMatch> found;
		found.reserve(scored.size());
		for (Scored &row : scored) {
			found.push_back(std::move(row.Match));
		}
		return found;
	}
}
