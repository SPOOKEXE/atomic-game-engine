#include <algorithm>
#include <cachemiss/Dump.hpp>
#include <cctype>
#include <set>
#include <sstream>

namespace cachemiss {

	namespace {

		bool IsHash(std::string_view line) {
			if (line.size() < 32) {
				return false;
			}
			return std::all_of(line.begin(), line.end(), [](unsigned char c) {
				return std::isxdigit(c) != 0;
			});
		}

		std::string Section(std::string_view marker) {
			std::string name(marker.substr(4, marker.size() - 8));
			const size_t space = name.find(' ');
			if (space != std::string::npos) {
				name.resize(space);
			}
			std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			return name;
		}

		std::string Clip(const std::string &value) {
			std::string flat = value;
			std::replace(flat.begin(), flat.end(), '\n', ' ');
			return flat.size() > 60 ? flat.substr(0, 57) + "..." : flat;
		}

	}

	std::vector<Entry> ParseInputText(std::string_view text) {
		std::vector<Entry> entries;
		std::string section;
		std::vector<std::string> body;

		// ccache writes a hashed path with no separator before the next label,
		// so a body that ends in a non-hash line after its hash is that path, and
		// it names the entry that follows.
		auto finish = [&](std::string &carried) {
			if (entries.empty()) {
				return;
			}
			if (body.size() > 1 && IsHash(body.front()) && !IsHash(body.back())) {
				carried = body.back();
				body.pop_back();
			}
			std::string value;
			for (size_t i = 0; i < body.size(); ++i) {
				value += (i ? "\n" : "") + body[i];
			}
			entries.back().Value = value;
			body.clear();
		};

		std::string carried;
		size_t start = 0;
		while (start <= text.size()) {
			size_t end = text.find('\n', start);
			if (end == std::string_view::npos) {
				end = text.size();
			}
			const std::string_view line = text.substr(start, end - start);
			start = end + 1;

			if (line.starts_with("=== ") && line.ends_with(" ===")) {
				finish(carried);
				section = Section(line);
			} else if (line.starts_with("### ")) {
				finish(carried);
				Entry entry;
				entry.Label = (section.empty() ? "" : section + "/") + std::string(line.substr(4));
				entry.Subject = std::move(carried);
				carried.clear();
				entries.push_back(std::move(entry));
			} else if (!line.empty() && !entries.empty()) {
				body.emplace_back(line);
			}
			if (end == text.size()) {
				break;
			}
		}
		finish(carried);
		return entries;
	}

	std::vector<Change> Compare(const std::vector<Entry> &older, const std::vector<Entry> &newer) {
		std::map<std::string, std::vector<const Entry *>> before;
		std::map<std::string, std::vector<const Entry *>> after;
		for (const Entry &entry : older) {
			before[entry.Label].push_back(&entry);
		}
		for (const Entry &entry : newer) {
			after[entry.Label].push_back(&entry);
		}

		std::set<std::string> labels;
		for (const auto &[label, list] : before) {
			labels.insert(label);
		}
		for (const auto &[label, list] : after) {
			labels.insert(label);
		}

		std::vector<Change> changes;
		for (const std::string &label : labels) {
			const auto &a = before[label];
			const auto &b = after[label];
			if (a.size() != b.size()) {
				changes.push_back(
					{label,
					 0,
					 "",
					 std::to_string(a.size()) + " entries",
					 std::to_string(b.size()) + " entries"}
				);
				continue;
			}
			for (size_t i = 0; i < a.size(); ++i) {
				if (a[i]->Value != b[i]->Value) {
					const std::string &subject = b[i]->Subject.empty() ? a[i]->Subject : b[i]->Subject;
					changes.push_back({label, i, subject, a[i]->Value, b[i]->Value});
				}
			}
		}
		return changes;
	}

	void NameIncludes(std::vector<Entry> &entries, const std::vector<std::string> &prerequisites) {
		std::vector<Entry *> includes;
		for (Entry &entry : entries) {
			if (entry.Label.ends_with("/include") || entry.Label == "include") {
				includes.push_back(&entry);
			}
		}
		// The first prerequisite is the source, which is hashed on its own.
		if (prerequisites.empty() || includes.size() != prerequisites.size() - 1) {
			return;
		}
		for (size_t i = 0; i < includes.size(); ++i) {
			if (includes[i]->Subject.empty()) {
				includes[i]->Subject = prerequisites[i + 1];
			}
		}
	}

	std::vector<std::string> ReadDepfile(std::string_view text) {
		std::vector<std::string> words;
		std::string word;
		bool targetDone = false;
		for (size_t i = 0; i < text.size(); ++i) {
			const char c = text[i];
			if (c == '\\' && i + 1 < text.size()) {
				const char next = text[i + 1];
				if (next == '\n') {
					++i;
					continue;
				}
				if (next == ' ') {
					word += ' ';
					++i;
					continue;
				}
			}
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
				if (!word.empty()) {
					if (!targetDone && word.ends_with(':')) {
						targetDone = true;
					} else if (targetDone) {
						words.push_back(word);
					}
					word.clear();
				}
				// A second rule (`-MP` phony targets) ends the first one's list.
				if (c == '\n' && targetDone && !words.empty() && i + 1 < text.size() && text[i + 1] != ' ') {
					break;
				}
				continue;
			}
			word += c;
		}
		if (!word.empty() && targetDone && !word.ends_with(':')) {
			words.push_back(word);
		}
		return words;
	}

	bool SplitDumpName(std::string_view name, std::string &object, std::string &stamp) {
		constexpr std::string_view SUFFIX = ".ccache-input-text";
		if (!name.ends_with(SUFFIX)) {
			return false;
		}
		name.remove_suffix(SUFFIX.size());
		const size_t dot = name.rfind('.');
		if (dot == std::string_view::npos || dot == 0) {
			return false;
		}
		const std::string_view tail = name.substr(dot + 1);
		// 20261204_153500_546579
		if (tail.size() < 15 || tail[8] != '_' || !std::all_of(tail.begin(), tail.end(), [](unsigned char c) {
				return std::isdigit(c) || c == '_';
			})) {
			return false;
		}
		object = std::string(name.substr(0, dot));
		stamp = std::string(tail);
		return true;
	}

	std::string Cause(const Change &change) {
		const std::string &label = change.Label;
		if (change.Before.ends_with(" entries")) {
			return label + " count " + change.Before + " -> " + change.After;
		}
		if (label.ends_with("pch_hash")) {
			return label + " (precompiled header bytes differ)";
		}
		if (label.ends_with("include")) {
			return label + " " +
				   (change.Subject.empty() ? "#" + std::to_string(change.Index) : change.Subject);
		}
		if (label.ends_with("/arg") || label.ends_with("/object file") || label.ends_with("/cc_mtime") ||
			label.ends_with("/path exists")) {
			return label + " " + Clip(change.Before) + " -> " + Clip(change.After);
		}
		return label;
	}

	void Report::Add(const std::string &object, const std::vector<Change> &changes) {
		++m_Pairs;
		if (changes.empty()) {
			++m_Stable;
			return;
		}
		std::set<std::string> seen;
		for (const Change &change : changes) {
			const std::string cause = Cause(change);
			if (!seen.insert(cause).second) {
				continue;
			}
			Tally &tally = m_Causes[cause];
			++tally.Objects;
			if (tally.Examples.size() < m_Examples) {
				tally.Examples.push_back(object);
			}
		}
	}

	std::string Report::Text() const {
		std::vector<std::pair<std::string, const Tally *>> ranked;
		for (const auto &[cause, tally] : m_Causes) {
			ranked.emplace_back(cause, &tally);
		}
		std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
			return a.second->Objects > b.second->Objects;
		});

		std::ostringstream out;
		out << m_Pairs << " compile pair(s), " << m_Stable << " with identical inputs, "
			<< (m_Pairs - m_Stable) << " with a changed key\n";
		for (const auto &[cause, tally] : ranked) {
			out << "\n" << tally->Objects << "  " << cause << "\n";
			for (const std::string &example : tally->Examples) {
				out << "     " << example << "\n";
			}
		}
		return out.str();
	}

}
