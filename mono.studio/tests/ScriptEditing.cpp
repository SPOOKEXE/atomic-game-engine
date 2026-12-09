#include "ScriptEditing.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("studio.script-editing")

TEST_CASE("script find, replace, comment and indent edits", "[studio][script-editing]") {
	SECTION("find walks matches both ways and wraps") {
		const std::string_view text = "Part part PART";
		auto match = studio::FindInText(text, "part", 0, true, false);
		CHECK((match.Start == 0 && match.End == 4));
		match = studio::FindInText(text, "part", 4, true, false);
		CHECK(match.Start == 5);
		match = studio::FindInText(text, "part", 14, true, false);
		CHECK(match.Start == 0);
		match = studio::FindInText(text, "part", 5, false, false);
		CHECK(match.Start == 0);
		match = studio::FindInText(text, "part", 0, false, false);
		CHECK(match.Start == 10);
		match = studio::FindInText(text, "part", 0, true, true);
		CHECK(match.Start == 5);
		CHECK_FALSE(studio::FindInText(text, "", 0, true, false).Found());
		CHECK_FALSE(studio::FindInText(text, "door", 0, true, false).Found());

		CHECK(studio::CountInText(text, "part", false) == 3);
		CHECK(studio::CountInText(text, "part", true) == 1);
		CHECK(studio::CountInText("aaaa", "aa", true) == 2);
	}

	SECTION("replace all never rematches its own replacement") {
		CHECK(studio::ReplaceAllInText("a b a", "a", "aa", true) == "aa b aa");
		CHECK(studio::ReplaceAllInText("Foo foo", "foo", "x", false) == "x x");
		CHECK(studio::ReplaceAllInText("Foo foo", "foo", "x", true) == "Foo x");
	}

	SECTION("lines and columns are 1-based and clamped") {
		const std::string_view text = "one\ntwo\n\nfour";
		CHECK(studio::LineCountOf(text) == 4);
		CHECK(studio::LineCountOf("") == 1);
		auto at = studio::LineColumnOf(text, 5);
		CHECK((at.Line == 2 && at.Column == 2));
		at = studio::LineColumnOf(text, 999);
		CHECK((at.Line == 4 && at.Column == 5));
		CHECK(studio::LineStartOf(text, 1) == 0);
		CHECK(studio::LineStartOf(text, 3) == 8);
		CHECK(studio::LineStartOf(text, 99) == 9);
	}

	SECTION("line comments toggle at the shallowest indentation") {
		const std::string text = "if x then\n\tfoo()\n\n\t\tbar()\nend";
		// Lines two to four, with the blank line left alone.
		const size_t start = text.find("\tfoo");
		const size_t end = text.find("end");
		const auto commented = studio::ToggleLineComment(text, start, end, "--");
		CHECK(commented.Text == "if x then\n\t-- foo()\n\n\t-- \tbar()\nend");
		CHECK(commented.SelectionStart == start);
		CHECK(commented.Text.substr(commented.SelectionEnd, 3) == "end");

		const auto restored =
			studio::ToggleLineComment(commented.Text, commented.SelectionStart, commented.SelectionEnd, "--");
		CHECK(restored.Text == text);

		// A caret alone comments its own line, in the language's marker.
		const auto one = studio::ToggleLineComment("let a = 1;", 3, 3, "//");
		CHECK(one.Text == "// let a = 1;");
		CHECK(one.SelectionStart == 6);
		CHECK(one.SelectionEnd == 6);

		// Mixed lines are commented rather than uncommented.
		CHECK(studio::ToggleLineComment("-- a\nb", 0, 6, "--").Text == "-- -- a\n-- b");
		// Nothing but blank lines is left alone.
		CHECK(studio::ToggleLineComment("\n  \n", 0, 4, "--").Text == "\n  \n");
	}

	SECTION("a closing word steps back out of its block") {
		std::string text = "if a then\n\tprint(1)\n\tend";
		auto span = studio::DedentForClosingWord(text, text.size(), true);
		REQUIRE(span.Found());
		CHECK((span.Start == text.size() - 4 && span.End == text.size() - 3));

		// Already lined up with the block it closes, or not alone on its line.
		CHECK_FALSE(
			studio::DedentForClosingWord("if a then\n\tif b then\n\t\tx()\n\tend\nend", 37, true).Found()
		);
		text = "\tprint(1)\n\tendpoint";
		CHECK_FALSE(studio::DedentForClosingWord(text, text.size(), true).Found());
		text = "function f()\n    x()\n    else";
		span = studio::DedentForClosingWord(text, text.size(), true);
		REQUIRE(span.Found());
		CHECK(span.End - span.Start == 4);
		text = "f(function()\n\tx()\n\t}";
		CHECK(studio::DedentForClosingWord(text, text.size(), false).Found());
		CHECK_FALSE(studio::DedentForClosingWord("a\n\tend", 6, false).Found());
	}

	SECTION("a new line keeps indentation and opens blocks") {
		CHECK(studio::IndentForNewLine("\tprint(1)", 9, true) == "\t");
		CHECK(studio::IndentForNewLine("if ready then", 13, true) == "\t");
		CHECK(studio::IndentForNewLine("\tfor i = 1, 3 do -- loop", 24, true) == "\t\t");
		CHECK(studio::IndentForNewLine("local function go(a, b)", 23, true) == "\t");
		CHECK(studio::IndentForNewLine("local f = function() end", 24, true) == "");
		CHECK(studio::IndentForNewLine("  const a = {", 13, false) == "  \t");
		CHECK(studio::IndentForNewLine("if (a) then", 11, false) == "");
		// Only what is before the caret counts.
		CHECK(studio::IndentForNewLine("\tif a then", 4, true) == "\t");
	}
}
