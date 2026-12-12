#include "ScriptEditing.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace studio {
	namespace {
		bool SameLetter(const char left, const char right, const bool matchCase) {
			if (matchCase) return left == right;
			return std::tolower(static_cast<unsigned char>(left)) ==
				   std::tolower(static_cast<unsigned char>(right));
		}

		size_t FindFrom(
			const std::string_view text, const std::string_view needle, size_t from, const bool matchCase
		) {
			if (needle.empty() || needle.size() > text.size()) return std::string::npos;
			if (matchCase) return text.find(needle, from);
			for (; from + needle.size() <= text.size(); from++) {
				bool equal = true;
				for (size_t index = 0; index < needle.size() && equal; index++) {
					equal = SameLetter(text[from + index], needle[index], false);
				}
				if (equal) return from;
			}
			return std::string::npos;
		}

		bool IsBlank(const std::string_view line) {
			return std::all_of(line.begin(), line.end(), [](const char c) {
				return c == ' ' || c == '\t' || c == '\r';
			});
		}

		size_t IndentOf(const std::string_view line) {
			size_t at = 0;
			while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
				at++;
			return at;
		}

		// The last word of a line, ignoring trailing whitespace and comments.
		std::string_view LastWord(std::string_view line) {
			if (const size_t comment = line.find("--"); comment != std::string_view::npos)
				line = line.substr(0, comment);
			while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
				line.remove_suffix(1);
			size_t start = line.size();
			while (start > 0 &&
				   (std::isalnum(static_cast<unsigned char>(line[start - 1])) || line[start - 1] == '_'))
				start--;
			return line.substr(start);
		}
	}

	TextSpan FindInText(
		const std::string_view text,
		const std::string_view needle,
		size_t from,
		const bool forward,
		const bool matchCase
	) {
		if (needle.empty()) return {};
		from = std::min(from, text.size());
		if (forward) {
			size_t found = FindFrom(text, needle, from, matchCase);
			if (found == std::string::npos) found = FindFrom(text, needle, 0, matchCase);
			if (found == std::string::npos) return {};
			return {found, found + needle.size()};
		}
		size_t last = std::string::npos;
		size_t lastAny = std::string::npos;
		for (size_t at = FindFrom(text, needle, 0, matchCase); at != std::string::npos;
			 at = FindFrom(text, needle, at + 1, matchCase)) {
			if (at < from) last = at;
			lastAny = at;
		}
		const size_t found = last != std::string::npos ? last : lastAny;
		if (found == std::string::npos) return {};
		return {found, found + needle.size()};
	}

	size_t CountInText(const std::string_view text, const std::string_view needle, const bool matchCase) {
		size_t count = 0;
		for (size_t at = FindFrom(text, needle, 0, matchCase); at != std::string::npos;
			 at = FindFrom(text, needle, at + needle.size(), matchCase)) {
			count++;
		}
		return count;
	}

	std::string ReplaceAllInText(
		const std::string_view text,
		const std::string_view needle,
		const std::string_view replacement,
		const bool matchCase
	) {
		std::string rebuilt;
		rebuilt.reserve(text.size());
		size_t at = 0;
		for (size_t found = FindFrom(text, needle, at, matchCase); found != std::string::npos;
			 found = FindFrom(text, needle, at, matchCase)) {
			rebuilt.append(text.substr(at, found - at));
			rebuilt.append(replacement);
			at = found + needle.size();
		}
		rebuilt.append(text.substr(std::min(at, text.size())));
		return rebuilt;
	}

	LineColumn LineColumnOf(const std::string_view text, size_t offset) {
		offset = std::min(offset, text.size());
		const std::string_view before = text.substr(0, offset);
		const size_t lineStart = before.rfind('\n');
		LineColumn result;
		result.Line = 1 + static_cast<int>(std::count(before.begin(), before.end(), '\n'));
		result.Column =
			1 + static_cast<int>(offset - (lineStart == std::string_view::npos ? 0 : lineStart + 1));
		return result;
	}

	size_t LineStartOf(const std::string_view text, const int line) {
		size_t at = 0;
		for (int current = 1; current < line; current++) {
			const size_t next = text.find('\n', at);
			if (next == std::string_view::npos) break;
			at = next + 1;
		}
		return at;
	}

	int LineCountOf(const std::string_view text) {
		return 1 + static_cast<int>(std::count(text.begin(), text.end(), '\n'));
	}

	LineEdit
	ToggleLineComment(const std::string_view text, size_t start, size_t end, const std::string_view marker) {
		start = std::min(start, text.size());
		end = std::min(end, text.size());
		if (end < start) std::swap(start, end);

		// A selection ending at the very start of a line does not include it,
		// which is what selecting whole lines with Shift+Down gives.
		const size_t previous = start == 0 ? std::string_view::npos : text.rfind('\n', start - 1);
		const size_t firstLine = previous == std::string_view::npos ? 0 : previous + 1;
		size_t lastEnd = end;
		if (end > start && end > 0 && text[end - 1] == '\n') lastEnd = end - 1;
		size_t blockEnd = text.find('\n', lastEnd);
		if (blockEnd == std::string_view::npos) blockEnd = text.size();

		std::vector<std::string_view> lines;
		for (size_t at = firstLine;;) {
			const size_t next = text.find('\n', at);
			const size_t stop = next == std::string_view::npos || next > blockEnd ? blockEnd : next;
			lines.push_back(text.substr(at, stop - at));
			if (stop >= blockEnd) break;
			at = stop + 1;
		}

		bool allCommented = true;
		size_t indent = std::string::npos;
		for (const std::string_view line : lines) {
			if (IsBlank(line)) continue;
			indent = std::min(indent, IndentOf(line));
			if (line.substr(IndentOf(line)).substr(0, marker.size()) != marker) allCommented = false;
		}
		if (indent == std::string::npos) {
			return {std::string(text), start, end};
		}

		std::string block;
		ptrdiff_t firstShift = 0;
		ptrdiff_t totalShift = 0;
		for (size_t index = 0; index < lines.size(); index++) {
			const std::string_view line = lines[index];
			if (index > 0) block.push_back('\n');
			ptrdiff_t shift = 0;
			if (IsBlank(line)) {
				block.append(line);
			} else if (allCommented) {
				const size_t at = IndentOf(line);
				size_t remove = marker.size();
				if (at + remove < line.size() && line[at + remove] == ' ') remove++;
				block.append(line.substr(0, at));
				block.append(line.substr(at + remove));
				shift = -static_cast<ptrdiff_t>(remove);
			} else {
				block.append(line.substr(0, indent));
				block.append(marker);
				block.push_back(' ');
				block.append(line.substr(indent));
				shift = static_cast<ptrdiff_t>(marker.size() + 1);
			}
			if (index == 0) firstShift = shift;
			totalShift += shift;
		}

		LineEdit result;
		result.Text.reserve(text.size() + block.size());
		result.Text.append(text.substr(0, firstLine));
		result.Text.append(block);
		result.Text.append(text.substr(blockEnd));

		// The selection keeps covering the same code. Its start moves only when
		// it sits after the point where the first line gained or lost the
		// marker; its end moves with the whole block.
		const size_t firstPoint = firstLine + (allCommented ? IndentOf(lines.front()) : indent);
		const auto shifted = [&](const size_t offset, const ptrdiff_t shift) {
			if (offset <= firstPoint) return offset;
			const ptrdiff_t moved = static_cast<ptrdiff_t>(offset) + shift;
			return static_cast<size_t>(std::max<ptrdiff_t>(moved, static_cast<ptrdiff_t>(firstPoint)));
		};
		result.SelectionStart = shifted(start, firstShift);
		result.SelectionEnd = start == end ? result.SelectionStart : shifted(end, totalShift);
		return result;
	}

	TextSpan DedentForClosingWord(const std::string_view text, size_t caret, const bool luau) {
		caret = std::min(caret, text.size());
		const size_t found = caret == 0 ? std::string_view::npos : text.rfind('\n', caret - 1);
		const size_t lineStart = found == std::string_view::npos ? 0 : found + 1;
		const size_t lineEnd = std::min(text.find('\n', caret), text.size());
		if (caret != lineEnd) return {};
		const std::string_view line = text.substr(lineStart, lineEnd - lineStart);
		const size_t indent = IndentOf(line);
		if (indent == 0) return {};
		const std::string_view word = line.substr(indent);
		const bool closes =
			word == "}" || (luau && (word == "end" || word == "else" || word == "elseif" || word == "until"));
		if (!closes) return {};

		// The nearest line above with code on it. A closing word already one
		// level out from it is where it belongs.
		size_t above = lineStart;
		std::string_view previous;
		while (above > 0) {
			const size_t end = above - 1;
			const size_t begin = end == 0 ? 0
										  : (text.rfind('\n', end - 1) == std::string_view::npos
												 ? 0
												 : text.rfind('\n', end - 1) + 1);
			previous = text.substr(begin, end - begin);
			above = begin;
			if (!IsBlank(previous)) break;
			previous = {};
		}
		if (previous.empty() || IndentOf(previous) < indent) return {};

		// One level: a tab, or up to four spaces.
		size_t remove = 1;
		if (line[indent - 1] == ' ') {
			remove = 0;
			while (remove < 4 && remove < indent && line[indent - 1 - remove] == ' ')
				remove++;
		}
		return {lineStart + indent - remove, lineStart + indent};
	}

	std::string IndentForNewLine(const std::string_view text, size_t caret, const bool luau) {
		caret = std::min(caret, text.size());
		const size_t found = caret == 0 ? std::string_view::npos : text.rfind('\n', caret - 1);
		const size_t lineStart = found == std::string_view::npos ? 0 : found + 1;
		const std::string_view line = text.substr(lineStart, caret - lineStart);
		std::string indent(line.substr(0, IndentOf(line)));

		std::string_view trimmed = line;
		while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
			trimmed.remove_suffix(1);
		const bool bracket =
			!trimmed.empty() && (trimmed.back() == '{' || trimmed.back() == '(' || trimmed.back() == '[');
		bool block = bracket;
		if (luau && !block) {
			const std::string_view word = LastWord(line);
			block = word == "then" || word == "do" || word == "repeat" || word == "else";
			// `function(...)` and `function name(...)` end in a bracket, not a word.
			if (!block && !trimmed.empty() && trimmed.back() == ')') {
				const size_t open = trimmed.find("function");
				block = open != std::string_view::npos && trimmed.find("end", open) == std::string_view::npos;
			}
		}
		if (block) indent.push_back('\t');
		return indent;
	}
}
