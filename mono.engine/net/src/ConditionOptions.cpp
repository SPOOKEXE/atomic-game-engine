#include <engine/core/Arguments.hpp>
#include <engine/core/Log.hpp>
#include <engine/net/ConditionOptions.hpp>

#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace engine::net {

	namespace {
		constexpr std::string_view PROFILE = "net-profile";
		constexpr std::string_view PROFILES = "net-profiles";
		constexpr std::string_view SEED = "net-seed";
	}

	void DeclareConditionOptions(core::Arguments &arguments) {
		std::string names;
		for (const NetworkProfile &profile : PresetProfiles())
			names += (names.empty() ? "" : ", ") + profile.Name;
		arguments.Value(
			PROFILE,
			"NAME[,KEY=VALUE]",
			"Simulate this network, such as mobile or mobile,latency-ms=120,down.loss-percent=5. Known: " +
				names + ". Not in a shipping build"
		);
		arguments.Value(PROFILES, "FILE", "More network profiles, by name");
		arguments.Value(SEED, "N", "Seed of the simulated network's losses and delays (default 1)");
	}

	bool ReadConditionOptions(
		const core::Arguments &arguments, NetworkSetup &into, std::string &error, bool allowed
	) {
		if (!allowed) {
			for (const std::string_view name : {PROFILE, PROFILES, SEED}) {
				if (!arguments.Has(name)) continue;
				error = "--" + std::string(name) +
						" needs a build with test hooks; this one cannot simulate a network";
				return false;
			}
			return true;
		}

		NetworkSetup read;
		if (const auto path = arguments.Get(PROFILES); path && !LoadProfiles(*path, read.Extra, error)) {
			error = "--net-profiles " + error;
			return false;
		}
		if (const auto spec = arguments.Get(PROFILE)) {
			std::optional<NetworkProfile> profile = ParseProfileSpec(*spec, read.Extra, error);
			if (!profile) {
				error = "--net-profile: " + error;
				return false;
			}
			read.Profile = std::move(*profile);
		}
		const int64_t seed = arguments.GetInteger(SEED, arguments.Has(SEED) ? int64_t{-1} : read.Seed);
		if (seed < 0 || seed > std::numeric_limits<uint32_t>::max()) {
			error = "--net-seed must be between 0 and 4294967295";
			return false;
		}
		read.Seed = static_cast<uint32_t>(seed);
		for (const std::string_view name : {PROFILE, PROFILES, SEED}) {
			if (const auto value = arguments.Get(name)) {
				read.Arguments.push_back("--" + std::string(name));
				read.Arguments.emplace_back(*value);
			}
		}
		into = std::move(read);
		return true;
	}

	std::unique_ptr<Transport>
	Condition(std::unique_ptr<Transport> beneath, const NetworkSetup &setup, LinkEnd end, uint32_t salt) {
		if (!core::TEST_HOOKS_COMPILED || beneath == nullptr) return beneath;
		if (setup.Profile.Active()) {
			ENGINE_INFO(
				"simulated network '{}' on socket {}, seed {}: up {}; down {}",
				setup.Profile.Name,
				salt,
				setup.Seed,
				Summarise(setup.Profile.Up),
				Summarise(setup.Profile.Down)
			);
		}
		return std::make_unique<LossyTransport>(
			std::move(beneath), SettingsFor(setup.Profile, end, setup.Seed ^ salt)
		);
	}

	LossyTransport *ConditionsOf(Transport *link) {
		return dynamic_cast<LossyTransport *>(link);
	}
}
