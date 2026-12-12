#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <docgen/Filter.hpp>
#include <string>

TEST_SUITE_ID("tools.docgen.filter")

using docgen::Promote;

namespace {

	size_t LineCount(std::string_view text) {
		return static_cast<size_t>(std::count(text.begin(), text.end(), '\n'));
	}

	bool Contains(std::string_view haystack, std::string_view needle) {
		return haystack.find(needle) != std::string_view::npos;
	}
}

// The invariant everything else rests on. Doxygen numbers its source listing
// from the filtered text and links to it by line, so a filter that adds or
// drops one line sends every link on the page off by one - a failure that looks
// like working documentation.
TEST_CASE("the line count never changes", "[docgen]") {
	const std::string source = "#pragma once\n"
							   "\n"
							   "// A thing.\n"
							   "//\n"
							   "// And why it is that way.\n"
							   "\n"
							   "#include <string>\n"
							   "\n"
							   "namespace engine {\n"
							   "\tclass Thing {};\n"
							   "}\n";

	REQUIRE(LineCount(Promote(source)) == LineCount(source));
}

TEST_CASE("a file's opening prose documents the file, and only prose does", "[docgen]") {
	// The blank line after `#pragma once` carries the `@file`, so the block
	// below stays contiguous and the count is untouched.
	CHECK(
		Promote(
			"#pragma once\n"
			"\n"
			"// A stable name, and a cheap handle for it.\n"
			"\n"
			"#include <string>\n"
		) == "#pragma once\n"
			 "/// @file\n"
			 "/// A stable name, and a cheap handle for it.\n"
			 "\n"
			 "#include <string>\n"
	);

	// No `#pragma once`, so there is no blank line above the block. The one
	// below it carries the command instead.
	CHECK(
		Promote(
			"// What this file is.\n"
			"\n"
			"#include <string>\n"
		) == "/// What this file is.\n"
			 "/// @file\n"
			 "#include <string>\n"
	);

	const std::string bare = "#pragma once\n"
							 "\n"
							 "#include <string>\n";
	CHECK(Promote(bare) == bare);
}

TEST_CASE("a comment owning its line is promoted, and a written marker is left alone", "[docgen]") {
	CHECK(Contains(
		Promote(
			"class Name {\n"
			"\t// Interns. Cheap to repeat.\n"
			"\texplicit Name(std::string_view text);\n"
			"};\n"
		),
		"\t/// Interns. Cheap to repeat.\n"
	));

	// An empty comment line survives as an empty doc line.
	CHECK(Contains(
		Promote(
			"// One.\n"
			"//\n"
			"// Two.\n"
			"struct Thing {};\n"
		),
		"/// One.\n///\n/// Two.\n"
	));

	const std::string marked = "/// Already Doxygen's.\n"
							   "//! Also already Doxygen's.\n"
							   "struct Thing {};\n";
	CHECK(Promote(marked) == marked);
}

// A trailing comment promoted to plain `///` would bind to the *next* member,
// so the documentation would appear against the wrong field and read as if it
// belonged there.
TEST_CASE("a comment after code documents what is to its left", "[docgen]") {
	const std::string source = "struct Camera {\n"
							   "\tfloat FieldOfViewRadians = 1.22f;  // 70 degrees\n"
							   "\tfloat NearPlane = 0.1f;\n"
							   "};\n";

	const std::string filtered = Promote(source);
	REQUIRE(Contains(filtered, "= 1.22f;  ///< 70 degrees\n"));
	REQUIRE_FALSE(Contains(filtered, "///  70 degrees"));
}

TEST_CASE("slashes inside strings and block comments are not a comment", "[docgen]") {
	const std::string strings = Promote(
		"const char *Url = \"https://example.com\";\n"
		"const char *Both = \"// not a comment\";  // but this one is\n"
		"const char Escaped = '\\\\';  // and so is this\n"
	);
	CHECK(Contains(strings, "\"https://example.com\";\n"));
	CHECK(Contains(strings, "\"// not a comment\";  ///< but this one is\n"));
	CHECK(Contains(strings, "'\\\\';  ///< and so is this\n"));

	// The shader tests hold GLSL in a raw string, and GLSL comments start with
	// two slashes like everybody else's.
	const std::string raw =
		R"CPP(constexpr const char *Fragment = R"(#version 450
// a GLSL comment, several lines into a raw string
void main() {}
)";
)CPP";
	const std::string rawFiltered = Promote(raw);
	CHECK(Contains(rawFiltered, "\n// a GLSL comment, several lines into a raw string\n"));
	CHECK(LineCount(rawFiltered) == LineCount(raw));

	const std::string block = Promote(
		"/* opened here\n"
		"   // still inside the block\n"
		"*/\n"
		"// out here it counts\n"
		"struct Thing {};\n"
	);
	CHECK(Contains(block, "   // still inside the block\n"));
	CHECK(Contains(block, "/// out here it counts\n"));

	// An inline block comment does not swallow the rest of the line.
	CHECK(
		Promote("actions.HandleEvent(Key(F5, /*repeat=*/true));  // held\n") ==
		"actions.HandleEvent(Key(F5, /*repeat=*/true));  ///< held\n"
	);
}

TEST_CASE("a path placeholder is escaped and other angle brackets are not", "[docgen]") {
	// Unescaped, Doxygen reads these as HTML tags and renders `/shaders//` -
	// the placeholder disappears and the page does not say it did.
	CHECK(Contains(
		Promote(
			"// <assets>/shaders/<module>/. A module stages its own SPIR-V.\n"
			"static std::filesystem::path Shaders(std::string_view module);\n"
		),
		"/// &lt;assets>/shaders/&lt;module>/."
	));

	const std::string filtered = Promote(
		"// Included as <engine/core/Name.hpp>, and true when a < b.\n"
		"// A std::map<K, V> is not a tag either.\n"
		"struct Thing {};\n"
	);
	CHECK(Contains(filtered, "<engine/core/Name.hpp>"));
	CHECK(Contains(filtered, "a < b"));
	CHECK(Contains(filtered, "std::map<K, V>"));
	CHECK_FALSE(Contains(filtered, "&lt;"));
}

TEST_CASE("line endings, a missing final newline and an empty file are kept", "[docgen]") {
	const std::string source = "#pragma once\r\n\r\n// A thing.\r\n\r\n#include <string>\r\n";
	const std::string filtered = Promote(source);
	CHECK(Contains(filtered, "/// @file\r\n"));
	CHECK(Contains(filtered, "/// A thing.\r\n"));
	CHECK(
		std::count(filtered.begin(), filtered.end(), '\r') == std::count(source.begin(), source.end(), '\r')
	);

	CHECK(Promote("// A thing.") == "/// A thing.");
	CHECK(Promote("").empty());
	CHECK(Promote("\n") == "\n");
}

TEST_CASE("a bold sentence's stop moves outside the emphasis", "[docgen]") {
	// **The whole bug, in one character.** `JAVADOC_AUTOBRIEF` ends the brief at
	// the first sentence stop and does not care that the stop is inside
	// emphasis - so `**Sentence.**` leaves the brief holding an unclosed `**`
	// and the detail holding its stranded partner.
	const std::string filtered = Promote("// **A failure here is a decision.** And then some.\n");
	CHECK(Contains(filtered, "**A failure here is a decision**."));
	CHECK_FALSE(Contains(filtered, "decision.**"));

	// An ellipsis moves whole rather than one stop at a time.
	CHECK(
		Contains(Promote("// **A trailing thought...** And more.\n"), "**A trailing thought**... And more.")
	);

	// A stop that is already outside is left alone.
	CHECK(
		Contains(Promote("// **Already correct**. And then some.\n"), "**Already correct**. And then some.")
	);
}

TEST_CASE("emphasis pairs only within one comment and outside code spans", "[docgen]") {
	// Bold across a newline is fine; what breaks the brief is the stop inside
	// it. Joining the lines would break the line count, which every source
	// link on the generated page depends on.
	const std::string spanning = "// **Twenty-eight and not thirty-two, which is worth pinning rather\n"
								 "// than leaving to the compiler.** The arithmetic settles it.\n"
								 "int Thing;\n";
	const std::string spanned = Promote(spanning);
	CHECK(Contains(spanned, "**Twenty-eight"));
	CHECK(Contains(spanned, "than leaving to the compiler**."));
	CHECK(LineCount(spanned) == LineCount(spanning));

	// Shuffling punctuation across a boundary that is not emphasis at all would
	// be a rewrite of prose nobody wrote.
	CHECK(Contains(Promote("// A **dangling marker with a stop.\n"), "**dangling marker with a stop."));

	// `` `a ** b` `` is a quoted expression, and pairing across it would make
	// the next real marker a closer.
	const std::string code = Promote("// Consider `a ** b` and `c ** d` in prose.\n");
	CHECK(Contains(code, "`a ** b`"));
	CHECK(Contains(code, "`c ** d`"));

	// Two blocks are two comments, and a marker in one closing a marker in the
	// other would bleed emphasis between them.
	const std::string blocks = "// A **first thing.\n"
							   "int One;\n"
							   "\n"
							   "// A **second thing.\n"
							   "int Two;\n";
	const std::string split = Promote(blocks);
	CHECK(Contains(split, "**first thing."));
	CHECK(Contains(split, "**second thing."));
	CHECK(LineCount(split) == LineCount(blocks));
}
