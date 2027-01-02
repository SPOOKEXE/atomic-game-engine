// The network lab's command line. The scenarios are in `unified/NetworkLab.hpp`.
//
//   netlab                                 every scenario on its own networks
//   netlab --scenario streaming --net-profile poor,loss-percent=20
//   netlab --clients 500 --scenario crowd --report build/network-lab.json
//
// The exit code is 0 when everything held, 1 when something did not, and 2 for
// a command line that could not be read.

#include <engine/core/Arguments.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/net/ConditionOptions.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unified/NetworkLab.hpp>

int main(int argc, char **argv) {
	engine::core::Arguments arguments(
		"netlab", "Runs whole games on simulated bad networks and checks what must still hold"
	);
	arguments.Value("scenario", "NAME", "Run one scenario. Repeat for more; default every one");
	engine::net::DeclareConditionOptions(arguments);
	arguments.Value("clients", "N", "Clients in the crowd scenario (default 200, at most 2000)");
	arguments.Value("report", "PATH", "Also write the results as JSON here");
	arguments.Flag("once", "Do not run each scenario a second time to compare");
	arguments.Flag("list", "List the scenarios and exit");
	const auto parsed = arguments.Parse(argc, argv);
	if (!parsed.Ok) {
		std::fprintf(stderr, "%s\n\n%s", parsed.Error.c_str(), arguments.Help().c_str());
		return 2;
	}
	if (parsed.VersionRequested || parsed.HelpRequested || parsed.DescribeRequested) {
		const std::string text = parsed.VersionRequested ? arguments.VersionLine()
								 : parsed.HelpRequested	 ? arguments.Help()
														 : arguments.Describe();
		std::fputs(text.c_str(), stdout);
		return 0;
	}
	if (arguments.Has("list")) {
		for (const unified::LabScenario &scenario : unified::LabScenarios()) {
			std::printf(
				"%-14s %s\n%-14s on",
				std::string(scenario.Name).c_str(),
				std::string(scenario.Proves).c_str(),
				""
			);
			for (const std::string_view profile : scenario.Profiles)
				std::printf(" %s", std::string(profile).c_str());
			std::printf("\n");
		}
		return 0;
	}

	unified::LabSettings settings;
	engine::net::NetworkSetup network;
	std::string error;
	if (!engine::net::ReadConditionOptions(arguments, network, error, true)) {
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	settings.Seed = network.Seed;
	if (arguments.Has("net-profile")) settings.Profiles.push_back(network.Profile);
	for (const std::string_view name : arguments.GetAll("scenario"))
		settings.Scenarios.emplace_back(name);
	for (const std::string &name : settings.Scenarios) {
		if (std::ranges::any_of(unified::LabScenarios(), [&](const auto &known) {
				return known.Name == name;
			}))
			continue;
		std::fprintf(stderr, "no scenario called '%s'; --list names them\n", name.c_str());
		return 2;
	}
	const int64_t clients = arguments.GetInteger("clients", settings.Clients);
	if (clients < 1 || clients > 2000) {
		std::fprintf(stderr, "--clients takes 1 to 2000\n");
		return 2;
	}
	settings.Clients = static_cast<uint32_t>(clients);
	settings.Repeat = !arguments.Has("once");

	engine::core::Log::SetLevel(engine::core::LogLevel::Error);
	double last = engine::core::Clock::Seconds();
	size_t failed = 0;
	const auto results = unified::RunLab(settings, [&](const unified::LabResult &result) {
		const double now = engine::core::Clock::Seconds();
		std::printf(
			"%s  %-13s %-11s %6.1f s simulated in %5.1f s\n",
			result.Passed() ? "ok  " : "FAIL",
			result.Scenario.c_str(),
			result.Profile.c_str(),
			result.SimulatedSeconds,
			now - last
		);
		last = now;
		std::string line = "     ";
		for (const unified::LabNumber &number : result.Numbers) {
			char text[96];
			std::snprintf(text, sizeof(text), " %s=%.6g", number.Name.c_str(), number.Value);
			if (line.size() + std::string_view(text).size() > 110) {
				std::printf("%s\n", line.c_str());
				line = "     ";
			}
			line += text;
		}
		std::printf("%s\n", line.c_str());
		for (const std::string &failure : result.Failures)
			std::printf("      ! %s\n", failure.c_str());
		std::fflush(stdout);
		failed += result.Passed() ? 0 : 1;
	});
	std::printf("network lab: %zu of %zu passed\n", results.size() - failed, results.size());

	if (const std::string path(arguments.Get("report").value_or("")); !path.empty()) {
		std::error_code ignored;
		std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ignored);
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << unified::LabReport(settings, results);
		if (!file.flush()) {
			std::fprintf(stderr, "could not write %s\n", path.c_str());
			return 2;
		}
	}
	return failed == 0 && !results.empty() ? 0 : 1;
}
