#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <linecount/Report.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.linecount.report")

using linecount::FileCounts;
using linecount::Markdown;
using linecount::ReportOptions;

namespace {

	bool Contains(const std::string &haystack, const std::string &needle) {
		return haystack.find(needle) != std::string::npos;
	}

	// The row order is the claim, so a test about ordering has to be able to
	// ask which of two things came first rather than whether both are present.
	bool Before(const std::string &text, const std::string &first, const std::string &second) {
		const size_t left = text.find(first);
		const size_t right = text.find(second);
		return left != std::string::npos && right != std::string::npos && left < right;
	}

	FileCounts Make(std::string path, size_t code, size_t comment, size_t empty) {
		return {std::move(path), {empty, comment, code}};
	}
}

TEST_CASE("nothing found is said, not implied", "[linecount]") {
	// An empty table renders as a heading with a rule under it and reads like a
	// tree with no code in it. A sentence is the difference between "counted
	// nothing" and "found nothing to count".
	const std::string report = Markdown({});

	REQUIRE(Contains(report, "No C or C++ sources were found."));
	REQUIRE(!Contains(report, "## By directory"));
}

TEST_CASE("the summary and the directory total agree on kinds and shares", "[linecount]") {
	const std::string one = Markdown({Make("a/b/One.cpp", 50, 30, 20)});
	CHECK(Contains(one, "| Code | 50 | 50.0% |"));
	CHECK(Contains(one, "| Comment | 30 | 30.0% |"));
	CHECK(Contains(one, "| Empty | 20 | 20.0% |"));
	CHECK(Contains(one, "| **Total** | **100** | |"));

	const std::string two = Markdown({Make("a/One.cpp", 10, 5, 5), Make("b/Two.cpp", 20, 10, 10)});
	CHECK(Contains(two, "2 files, 60 lines."));
	CHECK(Contains(two, "| **Total** | 2 | 30 | 15 | 15 | 60 | 100.0% |"));
}

TEST_CASE("a thousand is grouped, and a hundred is not", "[linecount]") {
	// Off-by-one in the grouping is the sort of thing that renders and looks
	// deliberate. These are the boundaries it goes wrong at.
	REQUIRE(Contains(Markdown({Make("One.cpp", 1, 0, 0)}), "| Code | 1 |"));
	REQUIRE(Contains(Markdown({Make("One.cpp", 123, 0, 0)}), "| Code | 123 |"));
	REQUIRE(Contains(Markdown({Make("One.cpp", 1234, 0, 0)}), "| Code | 1,234 |"));
	REQUIRE(Contains(Markdown({Make("One.cpp", 12345, 0, 0)}), "| Code | 12,345 |"));
	REQUIRE(Contains(Markdown({Make("One.cpp", 1234567, 0, 0)}), "| Code | 1,234,567 |"));
}

TEST_CASE("a file with no lines takes no share", "[linecount]") {
	// Zero divided by zero is where a percentage column becomes `nan%` or,
	// worse, `0.0%` - which reads as a real measurement of a real total.
	const std::string report = Markdown({Make("Empty.cpp", 0, 0, 0)});

	REQUIRE(Contains(report, "| Code | 0 | - |"));
	REQUIRE(!Contains(report, "nan"));
}

TEST_CASE("directories group at the requested depth", "[linecount]") {
	const std::vector<FileCounts> files = {
		Make("mono.engine/render/src/Renderer.cpp", 10, 0, 0),
		Make("mono.engine/render/include/engine/render/Renderer.hpp", 5, 0, 0),
		Make("mono.engine/render/tests/Renderer.cpp", 7, 0, 0),
		Make("mono.engine/core/src/Name.cpp", 3, 0, 0),
	};

	// Two rows at depth two: the module is the unit somebody asks about, and
	// src/ against include/ within one module is a different question.
	ReportOptions modules;
	modules.GroupDepth = 2;
	const std::string byModule = Markdown(files, modules);
	CHECK(Contains(byModule, "| `mono.engine/render` | 3 | 22 |"));
	CHECK(Contains(byModule, "| `mono.engine/core` | 1 | 3 |"));

	ReportOptions deeper;
	deeper.GroupDepth = 3;
	const std::string byFolder = Markdown(files, deeper);
	CHECK(Contains(byFolder, "| `mono.engine/render/src` | 1 | 10 |"));
	CHECK(Contains(byFolder, "| `mono.engine/render/tests` | 1 | 7 |"));

	// A file shallower than the depth is grouped by its own directory, not by
	// a prefix of its filename, which is what a naive segment count produces.
	const std::string shallow = Markdown({Make("src/Main.cpp", 7, 0, 0), Make("Main.cpp", 3, 0, 0)});
	CHECK(Contains(shallow, "| `src` | 1 | 7 |"));
	CHECK(Contains(shallow, "| `.` | 1 | 3 |"));
}

// A report that reorders itself between two runs over the same tree cannot be
// diffed, which is most of what a checked-in one is for.
TEST_CASE("rows are biggest first and independent of input order", "[linecount]") {
	CHECK(Before(
		Markdown({Make("a/small/One.cpp", 1, 0, 0), Make("a/big/Two.cpp", 100, 0, 0)}), "`a/big`", "`a/small`"
	));

	const std::vector<FileCounts> forwards = {
		Make("a/One.cpp", 10, 1, 1),
		Make("b/Two.cpp", 10, 2, 2),
		Make("c/Three.cpp", 10, 3, 3),
	};
	const std::vector<FileCounts> backwards = {
		Make("c/Three.cpp", 10, 3, 3),
		Make("b/Two.cpp", 10, 2, 2),
		Make("a/One.cpp", 10, 1, 1),
	};
	CHECK(Markdown(forwards) == Markdown(backwards));
}

TEST_CASE("the per-file table is opt-in", "[linecount]") {
	const std::vector<FileCounts> files = {Make("a/b/One.cpp", 10, 5, 5)};

	REQUIRE(!Contains(Markdown(files), "## By file"));

	ReportOptions options;
	options.IncludeFiles = true;
	const std::string report = Markdown(files, options);

	REQUIRE(Contains(report, "## By file"));
	REQUIRE(Contains(report, "| `a/b/One.cpp` | 10 | 5 | 5 | 20 |"));
}
