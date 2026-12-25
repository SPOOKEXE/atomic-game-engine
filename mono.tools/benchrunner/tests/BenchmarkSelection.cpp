#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <testrunner/Process.hpp>
#include <vector>

TEST_SUITE_ID("tools.benchrunner.selection")

namespace {

	testrunner::ProcessResult RunFixture(std::vector<std::string> arguments = {}) {
		arguments.insert(arguments.begin(), BENCH_SELECTION_FIXTURE_PATH);
		arguments.insert(arguments.begin() + 1, {"--samples", "1", "--warmup-samples", "0"});
		return testrunner::Run(arguments);
	}

	void RequireNoBenchmarkRan(const testrunner::ProcessResult &result) {
		CHECK(result.Started);
		CHECK(result.ExitCode == 2);
		CHECK(result.Output.find("BODY_") == std::string::npos);
		CHECK(result.Output.find("# mono bench report") == std::string::npos);
	}
}

TEST_CASE("benchmark selection keeps default and suite-only runs", "[benchrunner]") {
	const auto all = RunFixture();
	REQUIRE(all.Started);
	REQUIRE(all.ExitCode == 0);
	CHECK(all.Output.find("BODY_ALPHA_SHARED") != std::string::npos);
	CHECK(all.Output.find("BODY_BETA_SHARED") != std::string::npos);
	CHECK(all.Output.find("BODY_ALPHA_EXTENDED") != std::string::npos);

	const auto suite = RunFixture({"--suite", "fixture.beta"});
	REQUIRE(suite.Started);
	REQUIRE(suite.ExitCode == 0);
	CHECK(suite.Output.find("BODY_BETA_SHARED") != std::string::npos);
	CHECK(suite.Output.find("BODY_ALPHA_SHARED") == std::string::npos);
	CHECK(suite.Output.find("BODY_ALPHA_EXTENDED") == std::string::npos);
}

TEST_CASE("benchmark name selection is exact and may match across suites", "[benchrunner]") {
	const auto shared = RunFixture({"--benchmark", "shared"});
	REQUIRE(shared.Started);
	REQUIRE(shared.ExitCode == 0);
	CHECK(shared.Output.find("BODY_ALPHA_SHARED") != std::string::npos);
	CHECK(shared.Output.find("BODY_BETA_SHARED") != std::string::npos);
	CHECK(shared.Output.find("BODY_ALPHA_EXTENDED") == std::string::npos);

	const auto intersection = RunFixture({"--suite", "fixture.beta", "--benchmark", "shared"});
	REQUIRE(intersection.Started);
	REQUIRE(intersection.ExitCode == 0);
	CHECK(intersection.Output.find("BODY_BETA_SHARED") != std::string::npos);
	CHECK(intersection.Output.find("BODY_ALPHA_SHARED") == std::string::npos);

	const auto extended = RunFixture({"--benchmark", "shared extended"});
	REQUIRE(extended.Started);
	REQUIRE(extended.ExitCode == 0);
	CHECK(extended.Output.find("BODY_ALPHA_EXTENDED") != std::string::npos);
	CHECK(extended.Output.find("BODY_ALPHA_SHARED") == std::string::npos);
}

TEST_CASE("invalid and unmatched benchmark selections fail before running", "[benchrunner]") {
	RequireNoBenchmarkRan(RunFixture({"--benchmark"}));
	RequireNoBenchmarkRan(RunFixture({"--benchmark", ""}));
	RequireNoBenchmarkRan(RunFixture({"--benchmark", "absent"}));
	RequireNoBenchmarkRan(RunFixture({"--benchmark", "share"}));
	RequireNoBenchmarkRan(RunFixture({"--suite", "fixture.beta", "--benchmark", "shared extended"}));
}

TEST_CASE("an option or suite that is not known runs nothing and says what is", "[benchrunner]") {
	for (const std::vector<std::string> &arguments : std::vector<std::vector<std::string>>{
			 {"--lists"},
			 {"--suite=fixture.beta"},
			 {"fixture.beta"},
			 {"--suite", "fixture.beta", "--uncapped"},
			 {"--list", "--what"},
			 {""}
		 }) {
		const auto result = RunFixture(arguments);
		INFO(arguments.back());
		RequireNoBenchmarkRan(result);
		CHECK(result.Output.find("--benchmark NAME") != std::string::npos);
	}
	for (const std::string suite : {"", "fixture", "fixture.bet", "fixture.gamma"}) {
		INFO(suite);
		const auto result = RunFixture({"--suite", suite});
		RequireNoBenchmarkRan(result);
		CHECK(result.Output.find("fixture.alpha") != std::string::npos);
		CHECK(result.Output.find("fixture.beta") != std::string::npos);
	}
	RequireNoBenchmarkRan(RunFixture({"--suite"}));
	RequireNoBenchmarkRan(RunFixture({"--samples"}));
	RequireNoBenchmarkRan(RunFixture({"--samples", "many"}));
	RequireNoBenchmarkRan(RunFixture({"--samples", "-1"}));
	RequireNoBenchmarkRan(RunFixture({"--warmup-samples", "2x"}));
}

TEST_CASE("listing names the selected benchmarks and runs none", "[benchrunner]") {
	const auto all = RunFixture({"--list"});
	CHECK(all.ExitCode == 0);
	CHECK(all.Output.find("BODY_") == std::string::npos);
	CHECK(all.Output.find("fixture.alpha\tshared extended\n") != std::string::npos);
	CHECK(all.Output.find("fixture.beta\tshared\n") != std::string::npos);
	const auto beta = RunFixture({"--list", "--suite", "fixture.beta"});
	CHECK(beta.ExitCode == 0);
	CHECK(beta.Output == "fixture.beta\tshared\n");
}
