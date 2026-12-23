// The network lab, at a size a test run can afford.
//
// `just network-lab` runs the whole matrix. This runs each scenario on one
// network, twice, so a change that breaks what a scenario holds, or that makes a
// run depend on something other than its seed, is met here first.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <nlohmann/json.hpp>
#include <string>
#include <unified/NetworkLab.hpp>

TEST_SUITE_ID("unified.networklab")
TEST_DEPENDS("engine.replication.reproduction")
TEST_DEPENDS("client.replicated")
TEST_DEPENDS("tools.loadtest.session")
TEST_DEPENDS("unified.harness")

namespace {
	unified::LabResult Run(const char *scenario, const char *network, uint32_t clients = 12) {
		unified::LabSettings settings;
		settings.Scenarios = {scenario};
		settings.Clients = clients;
		if (network != nullptr) {
			std::string error;
			const auto profile = engine::net::ParseProfileSpec(network, {}, error);
			INFO(error);
			REQUIRE(profile);
			settings.Profiles = {*profile};
		}
		const auto results = unified::RunLab(settings);
		REQUIRE(results.size() == 1);
		return results.front();
	}

	void Passes(const unified::LabResult &result) {
		INFO(result.Scenario << " on " << result.Profile);
		for (const unified::LabNumber &number : result.Numbers)
			UNSCOPED_INFO(number.Name << " " << number.Value);
		for (const std::string &failure : result.Failures)
			FAIL_CHECK(failure);
	}
}

TEST_CASE("a predicted walk on a poor network ends where the server put it", "[unified][lab]") {
	Passes(Run("prediction", "poor"));
}

TEST_CASE("a client on a poor network steers by moves and places as old as the link", "[unified][lab]") {
	Passes(Run("steering", "poor"));
}

TEST_CASE("a world too big for its link stays current and ends equal", "[unified][lab]") {
	Passes(Run("congestion", "congested"));
}

TEST_CASE("the ground is there before the body on a mobile network", "[unified][lab]") {
	Passes(Run("streaming", "mobile"));
}

TEST_CASE("an interruption costs what its length says and no more", "[unified][lab]") {
	Passes(Run("interruption", "broadband"));
}

TEST_CASE("an event on a poor network is heard after the part it names", "[unified][lab]") {
	const unified::LabResult events = Run("events", "poor");
	Passes(events);
	// Without the rule some come too early here, or this case would show nothing.
	const auto early = std::ranges::find(events.Numbers, "early_without_the_rule", &unified::LabNumber::Name);
	REQUIRE(early != events.Numbers.end());
	CHECK(early->Value > 0.0);
}

TEST_CASE("a small crowd on every preset at once plays together", "[unified][lab]") {
	const unified::LabResult crowd = Run("crowd", nullptr);
	Passes(crowd);

	unified::LabSettings settings;
	const std::string report = unified::LabReport(settings, {&crowd, 1});
	const auto read = nlohmann::json::parse(report);
	CHECK(read["runs"] == 1);
	CHECK(read["failed"] == (crowd.Passed() ? 0 : 1));
	CHECK(read["results"][0]["network"] == "mixed");
	CHECK(read["results"][0]["numbers"]["clients"] == 12);
}

TEST_CASE("the lab reports a scenario that cannot hold and one it does not know", "[unified][lab]") {
	// Everything lost, both ways: nobody can join, and the lab has to say so.
	const unified::LabResult dead = Run("congestion", "off,loss-percent=100");
	CHECK_FALSE(dead.Passed());

	unified::LabSettings settings;
	settings.Scenarios = {"no-such-scenario"};
	CHECK(unified::RunLab(settings).empty());
}
