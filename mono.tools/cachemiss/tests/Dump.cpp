#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cachemiss/Dump.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.cachemiss.dump")

using namespace cachemiss;

namespace {

	// The shape ccache 4.x writes: a hashed path runs straight into the next
	// label's line, so the `.gch` path sits under the last `include`.
	std::string Dump(const std::string &pch, const std::string &header, const std::string &flag) {
		return "=== COMMON ===\n"
			   "### object file\n"
			   "o.o\n"
			   "=== DIRECT MODE ===\n"
			   "### arg\n" +
			   flag +
			   "\n"
			   "### inputfile\n"
			   "src/A.cpp\n"
			   "### include\n"
			   "1111111111111111111111111111111111111111\n"
			   "### include\n" +
			   header +
			   "\n"
			   "/build/pch.hxx.gch\n"
			   "### pch_hash\n" +
			   pch + "\n";
	}

	const std::string A = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	const std::string B = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";

}

TEST_CASE("labels carry their section and a hashed path names the next entry", "[cachemiss]") {
	const std::vector<Entry> entries = ParseInputText(Dump(A, A, "-O0"));

	REQUIRE(entries.size() == 6);
	REQUIRE(entries[0].Label == "common/object file");
	REQUIRE(entries[1].Label == "direct/arg");
	REQUIRE(entries[4].Value == A);
	REQUIRE(entries[5].Label == "direct/pch_hash");
	REQUIRE(entries[5].Subject == "/build/pch.hxx.gch");
}

TEST_CASE("identical dumps compare equal, so a hit pair reads as stable", "[cachemiss]") {
	const auto entries = ParseInputText(Dump(A, A, "-O0"));
	REQUIRE(Compare(entries, entries).empty());

	Report report;
	report.Add("o.o", {});
	REQUIRE(report.Pairs() == 1);
	REQUIRE(report.Stable() == 1);
}

// The bug this tool was written for: only the PCH bytes differ.
TEST_CASE("a changed precompiled header is named as the cause", "[cachemiss]") {
	const auto changes = Compare(ParseInputText(Dump(A, A, "-O0")), ParseInputText(Dump(B, A, "-O0")));

	REQUIRE(changes.size() == 1);
	REQUIRE(changes[0].Subject == "/build/pch.hxx.gch");
	REQUIRE(Cause(changes[0]) == "direct/pch_hash (precompiled header bytes differ)");
}

TEST_CASE("a changed flag keeps both values in its cause", "[cachemiss]") {
	const auto changes = Compare(ParseInputText(Dump(A, A, "-O0")), ParseInputText(Dump(A, A, "-O2")));

	REQUIRE(changes.size() == 1);
	REQUIRE(Cause(changes[0]) == "direct/arg -O0 -> -O2");
}

TEST_CASE("a changed header is named from the depfile, in depend-mode order", "[cachemiss]") {
	auto older = ParseInputText(Dump(A, A, "-O0"));
	auto newer = ParseInputText(Dump(A, B, "-O0"));
	const std::vector<std::string> prerequisites =
		ReadDepfile("o.o: src/A.cpp \\\n /usr/include/x.h gen/Version.hpp\n");
	NameIncludes(older, prerequisites);
	NameIncludes(newer, prerequisites);

	const auto changes = Compare(older, newer);
	REQUIRE(changes.size() == 1);
	REQUIRE(Cause(changes[0]) == "direct/include gen/Version.hpp");
}

TEST_CASE("a depfile whose count disagrees names nothing rather than the wrong header", "[cachemiss]") {
	auto entries = ParseInputText(Dump(A, A, "-O0"));
	NameIncludes(entries, ReadDepfile("o.o: src/A.cpp one.h\n"));
	REQUIRE(entries[3].Subject.empty());
}

TEST_CASE("depfiles keep escaped spaces and stop at -MP phony rules", "[cachemiss]") {
	const auto words = ReadDepfile("o.o: a.cpp my\\ dir/b.h \\\n  c.h\nmy\\ dir/b.h:\nc.h:\n");
	REQUIRE(words == std::vector<std::string>{"a.cpp", "my dir/b.h", "c.h"});
}

TEST_CASE("dump names split into object and stamp", "[cachemiss]") {
	std::string object;
	std::string stamp;
	REQUIRE(SplitDumpName("home/x/A.cpp.o.20261204_153500_546579.ccache-input-text", object, stamp));
	REQUIRE(object == "home/x/A.cpp.o");
	REQUIRE(stamp == "20261204_153500_546579");
	REQUIRE_FALSE(SplitDumpName("home/x/A.cpp.o.20261204_153500_546579.ccache-log", object, stamp));
	REQUIRE_FALSE(SplitDumpName("A.cpp.o.ccache-input-text", object, stamp));
}

TEST_CASE("the report ranks causes by objects hit and counts a cause once per object", "[cachemiss]") {
	Report report(1);
	const Change pch{"direct/pch_hash", 0, "", A, B};
	const Change flag{"direct/arg", 0, "", "-O0", "-O2"};
	report.Add("one.o", {pch, pch});
	report.Add("two.o", {pch, flag});

	const std::string text = report.Text();
	REQUIRE(text.find("2 compile pair(s), 0 with identical inputs, 2 with a changed key") == 0);
	REQUIRE(text.find("2  direct/pch_hash") < text.find("1  direct/arg"));
	REQUIRE(text.find("two.o") > text.find("1  direct/arg"));
}
