#pragma once

// The network lab: whole games on bad networks, each with something it must
// still get right.
//
// A scenario stands a server and its clients up in one process, over loopback
// transports with a `net::LossyTransport` on each client, and turns one clock
// for all of them. **A run is a function of its settings**: `Digest` covers
// every value the clients held on every tick, and `RunLab` runs each scenario
// twice to check that it came out the same.
//
// What needs more than one process is not here. `scripts/load/network-lab.sh` drives
// the real server for a teleport and for a host that dies.
//
// @tier client · escapes to server

#include <engine/net/Conditions.hpp>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace unified {
	// How big a lab run is.
	//
	// @since v0.28
	struct LabSettings {
		uint32_t Seed = 1;

		// The clients of the `crowd` scenario.
		uint32_t Clients = 200;

		// Which scenarios and profiles to run. Empty is every one, and a profile
		// here is run by every scenario chosen instead of the scenario's own.
		//@{
		std::vector<std::string> Scenarios;
		std::vector<engine::net::NetworkProfile> Profiles;
		//@}

		// Run each one twice and compare.
		bool Repeat = true;
	};

	// One number a scenario measured. Every one is from the simulated clock.
	struct LabNumber {
		std::string Name;
		double Value = 0.0;
	};

	// What one scenario did on one network.
	//
	// @since v0.28
	struct LabResult {
		std::string Scenario;
		std::string Profile;
		std::vector<LabNumber> Numbers;
		// What did not hold. Empty is a pass.
		std::vector<std::string> Failures;
		double SimulatedSeconds = 0.0;
		uint64_t Digest = 0;

		bool Passed() const {
			return Failures.empty();
		}
	};

	// One scenario: what it proves, and the networks it proves it on.
	struct LabScenario {
		std::string_view Name;
		std::string_view Proves;
		std::span<const std::string_view> Profiles;
		void (*Run)(const LabSettings &, const engine::net::NetworkProfile &, LabResult &) = nullptr;
	};

	std::span<const LabScenario> LabScenarios();

	// Runs what the settings choose.
	//
	// @param settings What to run.
	// @param each     Told of every result as it lands. May be empty.
	// @return The results, in the order the scenarios are listed.
	std::vector<LabResult>
	RunLab(const LabSettings &settings, const std::function<void(const LabResult &)> &each = {});

	// The report as JSON. The same settings give the same bytes.
	std::string LabReport(const LabSettings &settings, std::span<const LabResult> results);
}
