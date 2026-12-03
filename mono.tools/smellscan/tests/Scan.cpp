#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <smellscan/Scan.hpp>
#include <string>

TEST_SUITE_ID("tools.smellscan.scan")

using smellscan::Rule;
using smellscan::Scan;

TEST_CASE("a run of string comparisons on one variable is a chain", "[smellscan]") {
	std::string source = "int Index(std::string_view name) {\n";
	for (const char *word : {"A", "B", "C", "D", "E", "F"}) {
		source += std::string("\tif (name == \"") + word + "\") return 1;\n";
	}
	source += "\treturn 0;\n}\n";

	const auto findings = Scan(source);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Kind == Rule::CompareChain);
	CHECK(findings[0].Subject == "name");
	CHECK(findings[0].Count == 6);
	CHECK(findings[0].Line == 2);
}

TEST_CASE(
	"comparisons under the threshold, in comments or on other variables are not a chain", "[smellscan]"
) {
	const std::string source = "// name == \"A\" name == \"B\" name == \"C\"\n"
							   "/* name == \"D\" name == \"E\" name == \"F\" */\n"
							   "bool a = name == \"G\" || other == \"H\" || '\"' == c;\n";
	CHECK(Scan(source).empty());
}

TEST_CASE("integer case labels are a magic switch and enumerators are not", "[smellscan]") {
	const std::string magic = "switch (magic) {\ncase 0: break;\ncase 1: break;\ncase 2: break;\n}\n";
	const auto findings = Scan(magic);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Kind == Rule::MagicSwitch);
	CHECK(findings[0].Count == 3);

	const std::string named =
		"switch (kind) {\ncase Kind::A: break;\ncase Kind::B: break;\ncase Kind::C: break;\n}\n";
	CHECK(Scan(named).empty());
}

TEST_CASE("a nested switch counts its own labels", "[smellscan]") {
	const std::string source = "switch (a) {\ncase 0: { switch (b) { case 1: case 2: break; } } break;\n"
							   "case 3: break;\n}\n";
	// Two integer labels each, neither past the default threshold of three.
	CHECK(Scan(source).empty());
}

TEST_CASE("integer QuickJS magic arguments are reported once per file", "[smellscan]") {
	const std::string source = "JS_CFUNC_MAGIC_DEF(\"A\", 0, Member, 0),\n"
							   "JS_CFUNC_MAGIC_DEF(\"B\", 1, Member, 1),\n"
							   "JS_CGETSET_MAGIC_DEF(\"C\", Get, nullptr, 2),\n"
							   "JS_CFUNC_MAGIC_DEF(\"D\", 0, Member, METHOD_D),\n";
	const auto findings = Scan(source);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Kind == Rule::MagicDef);
	CHECK(findings[0].Count == 3);
	CHECK(findings[0].Line == 1);
}

TEST_CASE("short lookups in neighbouring functions are not summed into one chain", "[smellscan]") {
	std::string source;
	for (const char *function : {"XIndex", "YIndex"}) {
		source += std::string("int ") + function + "(std::string_view field) const {\n";
		for (const char *word : {"A", "B", "C", "D"}) {
			source += std::string("\tif (field == \"") + word + "\") { return 1; }\n";
		}
		source += "\treturn 0;\n}\n";
	}
	// Four per function, under the threshold of six, though eight in a row.
	CHECK(Scan(source).empty());
}
