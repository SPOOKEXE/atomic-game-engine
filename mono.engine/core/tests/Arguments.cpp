#include <engine/core/Arguments.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.core.arguments")
TEST_TIER("fast")

using engine::core::Arguments;

namespace {
	// Parse takes argv as the OS hands it over, including argv[0].
	struct CommandLine {
		std::vector<std::string> Storage;
		std::vector<char *> Pointers;

		explicit CommandLine(std::initializer_list<const char *> words) {
			Storage.emplace_back("client");
			for (const char *word : words) {
				Storage.emplace_back(word);
			}
			for (auto &word : Storage) {
				Pointers.push_back(word.data());
			}
		}

		int Count() const {
			return static_cast<int>(Pointers.size());
		}
		char **Values() {
			return Pointers.data();
		}
	};

	Arguments Declared() {
		Arguments arguments("client", "Test harness");
		arguments.Flag("stats", "Open the panels");
		arguments.Value("frames", "N", "Exit after N frames");
		arguments.Value("scene", "PATH", "Scene to load");
		return arguments;
	}
}

TEST_CASE("flags, values in both spellings, single dashes and positionals parse", "[arguments]") {
	{
		auto arguments = Declared();
		CommandLine line{};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE_FALSE(arguments.Has("stats"));
	}

	{
		auto arguments = Declared();
		CommandLine line{"--stats"};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE(arguments.Has("stats"));
	}

	{
		SECTION("separated") {
			auto arguments = Declared();
			CommandLine line{"--frames", "120"};

			REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
			REQUIRE(arguments.GetInteger("frames", -1) == 120);
		}

		SECTION("joined") {
			auto arguments = Declared();
			CommandLine line{"--frames=120"};

			REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
			REQUIRE(arguments.GetInteger("frames", -1) == 120);
		}
	}

	{
		auto arguments = Declared();
		CommandLine line{"-stats"};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE(arguments.Has("stats"));
	}

	{
		auto arguments = Declared();
		CommandLine line{"--stats", "--", "--frames", "file.scene"};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE(arguments.Has("stats"));
		REQUIRE(arguments.Positional().size() == 2);
		REQUIRE(arguments.Positional()[0] == "--frames");
		REQUIRE_FALSE(arguments.Has("frames"));
	}

	{
		auto arguments = Declared();
		CommandLine line{"game.atomic"};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE(arguments.Positional().size() == 1);
		REQUIRE(arguments.Positional()[0] == "game.atomic");
	}
}

TEST_CASE(
	"unknown options and missing or misplaced values are errors, and a bad number falls back", "[arguments]"
) {
	{
		auto arguments = Declared();
		CommandLine line{"--stat"};

		const auto result = arguments.Parse(line.Count(), line.Values());
		REQUIRE_FALSE(result.Ok);
		REQUIRE(result.Error.find("--stat") != std::string::npos);
	}

	{
		auto arguments = Declared();
		CommandLine line{"--frames"};

		REQUIRE_FALSE(arguments.Parse(line.Count(), line.Values()).Ok);
	}

	{
		auto arguments = Declared();
		CommandLine line{"--frames", "--stats"};

		const auto result = arguments.Parse(line.Count(), line.Values());
		REQUIRE_FALSE(result.Ok);
		REQUIRE(result.Error.find("--stats") != std::string::npos);
	}

	{
		auto arguments = Declared();
		CommandLine line{"--stats=1"};

		REQUIRE_FALSE(arguments.Parse(line.Count(), line.Values()).Ok);
	}

	{
		auto arguments = Declared();
		CommandLine line{"--frames", "soon"};

		REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
		REQUIRE(arguments.GetInteger("frames", 60) == 60);
	}
}

TEST_CASE("help and version are declared without being asked for", "[arguments]") {
	{
		auto arguments = Declared();
		CommandLine line{"--help"};

		const auto result = arguments.Parse(line.Count(), line.Values());
		REQUIRE(result.Ok);
		REQUIRE(result.HelpRequested);

		// Generated from the declarations, so an option cannot exist and be
		// undocumented at the same time.
		const std::string help = arguments.Help();
		REQUIRE(help.find("--stats") != std::string::npos);
		REQUIRE(help.find("--frames N") != std::string::npos);
	}

	{
		auto arguments = Declared();
		CommandLine line{"--version"};

		const auto result = arguments.Parse(line.Count(), line.Values());
		REQUIRE(result.Ok);
		REQUIRE(result.VersionRequested);

		// The program's own name and then a number, because that first line is what
		// a bug report quotes and the name is what says which of the seventeen
		// programs wrote it. The number itself is not asserted: it comes from the
		// root VERSION file and a test that repeated it would have to be edited
		// every release to keep saying nothing.
		const std::string line_out = arguments.VersionLine();
		REQUIRE(line_out.rfind("client ", 0) == 0);
		REQUIRE(line_out.back() == '\n');
		REQUIRE(line_out.find_first_of("0123456789") != std::string::npos);
	}
}

TEST_CASE("describe carries what a form needs and escapes description text", "[arguments]") {
	{
		auto arguments = Declared();
		CommandLine line{"--describe"};

		const auto result = arguments.Parse(line.Count(), line.Values());
		REQUIRE(result.Ok);
		REQUIRE(result.DescribeRequested);

		const std::string json = arguments.Describe();

		// The two facts a launcher cannot get out of `Help()` without parsing its
		// column layout: whether an option takes a value, and what that value is
		// called. Everything else in this object is a convenience.
		REQUIRE(json.find(R"({"name":"stats","takesValue":false,"valueName":"")") != std::string::npos);
		REQUIRE(json.find(R"({"name":"frames","takesValue":true,"valueName":"N")") != std::string::npos);

		// Both surfaces are present even when the settings table is empty, so a
		// reader never has to distinguish "no settings" from "old program".
		REQUIRE(json.find(R"("settings":[)") != std::string::npos);
		REQUIRE(json.back() == '\n');
	}

	{
		Arguments arguments("client", "Test harness");
		arguments.Value("path", "PATH", R"(Use "quotes" and a \backslash)");

		const std::string json = arguments.Describe();

		// A description is prose somebody wrote, so it is the field that eventually
		// contains a quote. Emitting it raw produces JSON that parses into the
		// wrong shape rather than failing, which is the worse of the two outcomes.
		REQUIRE(json.find(R"(Use \"quotes\" and a \\backslash)") != std::string::npos);
	}
}

TEST_CASE("describe lists the choices of an option that has some", "[arguments]") {
	Arguments arguments("client", "Test harness");
	arguments.Value("demo", "NAME", "A demo");
	arguments.Value("game", "PATH", "A game");
	CHECK(arguments.Describe().find("choices") == std::string::npos);

	arguments.Choices("demo", {"Rings.luau", R"(a "b".luau)"});
	arguments.Choices("no-such-option", {"lost"});
	const std::string json = arguments.Describe();
	CHECK(
		json.find(R"("description":"A demo","choices":["Rings.luau","a \"b\".luau"]})") != std::string::npos
	);
	CHECK(json.find(R"("description":"A game"})") != std::string::npos);
	CHECK(json.find("lost") == std::string::npos);
}

TEST_CASE("argument declarations own temporary text used after registration", "[arguments]") {
	const std::string expectedProgram = "dynamic-" + std::string(64, 'p');
	const std::string expectedSummary = "Generated summary " + std::string(128, 's');
	const std::string expectedFlagDescription = "Generated flag description " + std::string(128, 'f');
	const std::string expectedValueDescription = "Generated value description " + std::string(128, 'v');
	auto arguments = [&] {
		std::string program = expectedProgram;
		std::string summary = expectedSummary;
		std::string flagName = "stats";
		std::string flagDescription = expectedFlagDescription;
		std::string valueName = "frames";
		std::string placeholder = "COUNT";
		std::string valueDescription = expectedValueDescription;
		Arguments declared(program, summary);
		declared.Flag(flagName, flagDescription);
		declared.Value(valueName, placeholder, valueDescription);
		// Overwrite while the buffers are live, then destroy them before reading declarations.
		for (std::string *text :
			 {&program, &summary, &flagName, &flagDescription, &valueName, &placeholder, &valueDescription}) {
			std::fill(text->begin(), text->end(), '!');
		}
		return declared;
	}();
	for (int index = 0; index < 32; index++) {
		arguments.Flag("extra-" + std::to_string(index), std::string(128, 'x'));
	}

	CommandLine line{"--stats", "--frames=17"};
	REQUIRE(arguments.Parse(line.Count(), line.Values()).Ok);
	CHECK(arguments.Has("stats"));
	CHECK(arguments.GetInteger("frames", -1) == 17);
	const std::string help = arguments.Help();
	CHECK(help.find(expectedProgram) != std::string::npos);
	CHECK(help.find(expectedSummary) != std::string::npos);
	CHECK(help.find(expectedFlagDescription) != std::string::npos);
	CHECK(help.find(expectedValueDescription) != std::string::npos);
	CHECK(help.find("--frames COUNT") != std::string::npos);
	const std::string json = arguments.Describe();
	CHECK(json.find(expectedProgram) != std::string::npos);
	CHECK(json.find(expectedSummary) != std::string::npos);
	CHECK(json.find(expectedFlagDescription) != std::string::npos);
	CHECK(json.find(expectedValueDescription) != std::string::npos);
}
