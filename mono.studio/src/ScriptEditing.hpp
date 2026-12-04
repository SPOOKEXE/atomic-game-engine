#pragma once

// Text operations behind the script editor's keyboard commands. Plain string
// work with no imgui, so each one is tested on its own and the panel only
// decides when to call them.

#include <cstddef>
#include <string>
#include <string_view>

namespace studio {
	// A byte range in a script's text.
	struct TextSpan {
		size_t Start = std::string::npos;
		size_t End = std::string::npos;

		bool Found() const {
			return Start != std::string::npos;
		}
	};

	// The next match of `needle` at or after `from`, or the last one before
	// `from` when searching backwards. Wraps around the end of the text.
	//
	// @param from      Searching forwards: where to start. Backwards: the
	//        match must start before this.
	// @param matchCase Whether letters must match in case.
	TextSpan
	FindInText(std::string_view text, std::string_view needle, size_t from, bool forward, bool matchCase);

	// How many times `needle` occurs, without overlaps.
	size_t CountInText(std::string_view text, std::string_view needle, bool matchCase);

	// `text` with every match of `needle` replaced, scanning left to right so a
	// replacement containing the needle is never matched again.
	std::string ReplaceAllInText(
		std::string_view text, std::string_view needle, std::string_view replacement, bool matchCase
	);

	// A 1-based line and column for a byte offset, clamped to the text.
	struct LineColumn {
		int Line = 1;
		int Column = 1;
	};
	LineColumn LineColumnOf(std::string_view text, size_t offset);

	// The byte offset where 1-based `line` starts, clamped to the text.
	size_t LineStartOf(std::string_view text, int line);

	// How many lines the text has. An empty text has one.
	int LineCountOf(std::string_view text);

	// The result of an edit applied to a selection.
	struct LineEdit {
		std::string Text;
		size_t SelectionStart = 0;
		size_t SelectionEnd = 0;
	};

	// Comments out every line the selection touches with `marker`, or removes
	// the marker when every non-blank line already has one. The marker goes at
	// the shallowest indentation, so a block keeps its shape.
	//
	// @param marker `--` for Luau, `//` for JavaScript and GLSL.
	LineEdit ToggleLineComment(std::string_view text, size_t start, size_t end, std::string_view marker);

	// The indentation a new line should start with when Enter is pressed at
	// `caret`: the current line's leading whitespace, plus one tab after a line
	// that opens a block.
	//
	// @param luau Whether `then`, `do`, `function` and `repeat` open blocks, as
	//        well as the brackets every language shares.
	std::string IndentForNewLine(std::string_view text, size_t caret, bool luau);

	// The indentation to remove when the caret has just finished a word that
	// closes a block (`end`, `else`, `elseif`, `until`, or `}`) alone on its
	// line, so it lines up with the line that opened the block. Empty when the
	// line should stay where it is.
	TextSpan DedentForClosingWord(std::string_view text, size_t caret, bool luau);
}
