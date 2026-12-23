#include <engine/core/Chars.hpp>
#include <engine/core/Random.hpp>
#include <engine/net/Conditions.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <utility>

namespace engine::net {

	namespace {
		// One salt per decision, so one datagram's loss, burst, duplicate,
		// reorder and jitter are independent under one seed. Loss has none:
		// a seed a suite wrote down before the others existed still loses the
		// same datagrams.
		constexpr uint32_t DUPLICATE_SALT = 0x6A09E667u;
		constexpr uint32_t REORDER_SALT = 0xBB67AE85u;
		constexpr uint32_t JITTER_SALT = 0x3C6EF372u;
		constexpr uint32_t BURST_SALT = 0xA54FF53Au;
		constexpr uint32_t DUPLICATE_JITTER_SALT = 0x510E527Fu;

		constexpr double BITS_PER_KILOBIT = 1000.0;
		constexpr size_t MAXIMUM_LINE_BYTES = 256;
		constexpr size_t MAXIMUM_SPEC_BYTES = 1024;

		constexpr std::array<ConditionField, 12> FIELDS{{
			{"latency-ms",
			 "One-way delay",
			 10'000.0,
			 [](const DirectionConditions &it) { return it.LatencySeconds * 1000.0; },
			 [](DirectionConditions &it, double value) { it.LatencySeconds = value / 1000.0; }},
			{"jitter-ms",
			 "Extra delay per datagram, from zero to this",
			 10'000.0,
			 [](const DirectionConditions &it) { return it.JitterSeconds * 1000.0; },
			 [](DirectionConditions &it, double value) { it.JitterSeconds = value / 1000.0; }},
			{"loss-percent",
			 "Datagrams lost one by one",
			 100.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.LossChance) * 100.0; },
			 [](DirectionConditions &it, double value) {
				 it.LossChance = static_cast<float>(value / 100.0);
			 }},
			{"burst-percent",
			 "Datagrams that start a burst of loss",
			 100.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.BurstChance) * 100.0; },
			 [](DirectionConditions &it, double value) {
				 it.BurstChance = static_cast<float>(value / 100.0);
			 }},
			{"burst-datagrams",
			 "Average length of a burst",
			 10'000.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.BurstDatagrams); },
			 [](DirectionConditions &it, double value) { it.BurstDatagrams = static_cast<float>(value); }},
			{"duplicate-percent",
			 "Datagrams that arrive twice",
			 100.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.DuplicateChance) * 100.0; },
			 [](DirectionConditions &it, double value) {
				 it.DuplicateChance = static_cast<float>(value / 100.0);
			 }},
			{"reorder-percent",
			 "Datagrams the next one overtakes",
			 100.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.ReorderChance) * 100.0; },
			 [](DirectionConditions &it, double value) {
				 it.ReorderChance = static_cast<float>(value / 100.0);
			 }},
			{"rate-kbps",
			 "What the link carries, zero for no limit",
			 10'000'000.0,
			 [](const DirectionConditions &it) { return it.BytesPerSecond * 8.0 / BITS_PER_KILOBIT; },
			 [](DirectionConditions &it, double value) {
				 it.BytesPerSecond = value * BITS_PER_KILOBIT / 8.0;
			 }},
			{"queue-kib",
			 "What may wait for a limited link",
			 16.0 * 1024.0,
			 [](const DirectionConditions &it) { return static_cast<double>(it.QueueBytes) / 1024.0; },
			 [](DirectionConditions &it, double value) {
				 it.QueueBytes = static_cast<uint32_t>(value * 1024.0);
			 }},
			{"interrupt-at-seconds",
			 "When the link first goes dead",
			 86'400.0,
			 [](const DirectionConditions &it) { return it.InterruptAtSeconds; },
			 [](DirectionConditions &it, double value) { it.InterruptAtSeconds = value; }},
			{"interrupt-for-seconds",
			 "How long it stays dead",
			 3'600.0,
			 [](const DirectionConditions &it) { return it.InterruptForSeconds; },
			 [](DirectionConditions &it, double value) { it.InterruptForSeconds = value; }},
			{"interrupt-every-seconds",
			 "How often it goes dead again, zero for once",
			 86'400.0,
			 [](const DirectionConditions &it) { return it.InterruptEverySeconds; },
			 [](DirectionConditions &it, double value) { it.InterruptEverySeconds = value; }},
		}};

		std::string_view Trimmed(std::string_view text) {
			constexpr std::string_view BLANK = " \t\r";
			const size_t first = text.find_first_not_of(BLANK);
			if (first == std::string_view::npos) return {};
			return text.substr(first, text.find_last_not_of(BLANK) - first + 1);
		}

		bool ValidName(std::string_view name) {
			return !name.empty() && name.size() <= MAXIMUM_PROFILE_NAME &&
				   std::ranges::all_of(name, [](char character) {
					   return (character >= 'a' && character <= 'z') ||
							  (character >= '0' && character <= '9') || character == '-';
				   });
		}

		const NetworkProfile *Find(std::span<const NetworkProfile> among, std::string_view name) {
			const auto found = std::ranges::find(among, name, &NetworkProfile::Name);
			return found == among.end() ? nullptr : &*found;
		}

		const NetworkProfile *Known(std::span<const NetworkProfile> extra, std::string_view name) {
			const NetworkProfile *found = Find(extra, name);
			return found != nullptr ? found : Find(PresetProfiles(), name);
		}

		// Applies one `key = value`, to one direction or to both.
		bool
		Assign(NetworkProfile &profile, std::string_view key, std::string_view text, std::string &error) {
			const std::string_view whole = key;
			bool up = true;
			bool down = true;
			if (key.starts_with("up.")) {
				down = false;
				key.remove_prefix(3);
			} else if (key.starts_with("down.")) {
				up = false;
				key.remove_prefix(5);
			}
			const auto field = std::ranges::find(FIELDS, key, &ConditionField::Key);
			if (field == FIELDS.end()) {
				error = "'" + std::string(whole) + "' is not a network condition";
				return false;
			}
			double value = 0.0;
			const auto read = core::FromChars(text.data(), text.data() + text.size(), value);
			if (text.empty() || read.ec != std::errc{} || read.ptr != text.data() + text.size() ||
				!std::isfinite(value) || value < 0.0 || value > field->Maximum) {
				char range[64];
				std::snprintf(range, sizeof(range), "' takes a number from 0 to %.0f", field->Maximum);
				error = "'" + std::string(whole) + range;
				return false;
			}
			if (up) field->Write(profile.Up, value);
			if (down) field->Write(profile.Down, value);
			return true;
		}

		// The shortest text that reads back as the same number to six figures.
		std::string Number(double value) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.6g", value);
			return text;
		}

		// A preset with the same numbers in both directions.
		NetworkProfile Both(std::string name, const DirectionConditions &conditions) {
			return {std::move(name), conditions, conditions};
		}

		std::vector<NetworkProfile> BuildPresets() {
			std::vector<NetworkProfile> presets;
			presets.push_back({});
			presets.push_back(Both("broadband", {.LatencySeconds = 0.010, .JitterSeconds = 0.002}));
			presets.push_back(Both(
				"wifi",
				{.LatencySeconds = 0.020,
				 .JitterSeconds = 0.015,
				 .LossChance = 0.005f,
				 .BurstChance = 0.002f,
				 .BurstDatagrams = 5.0f}
			));

			NetworkProfile mobile = Both(
				"mobile",
				{.LatencySeconds = 0.050,
				 .JitterSeconds = 0.030,
				 .LossChance = 0.01f,
				 .ReorderChance = 0.01f,
				 .BytesPerSecond = 1'250'000.0}
			);
			mobile.Up.BytesPerSecond = 375'000.0;
			presets.push_back(std::move(mobile));

			NetworkProfile poor = Both(
				"poor",
				{.LatencySeconds = 0.100,
				 .JitterSeconds = 0.040,
				 .LossChance = 0.05f,
				 .DuplicateChance = 0.01f,
				 .ReorderChance = 0.02f,
				 .BytesPerSecond = 250'000.0}
			);
			poor.Up.BytesPerSecond = 62'500.0;
			presets.push_back(std::move(poor));

			// Everything on one narrow link with a deep queue: delay that grows
			// with what is sent, which is what congestion control is for.
			presets.push_back(Both(
				"congested", {.LatencySeconds = 0.030, .BytesPerSecond = 64'000.0, .QueueBytes = 48 * 1024}
			));
			presets.push_back(
				Both("satellite", {.LatencySeconds = 0.300, .JitterSeconds = 0.020, .LossChance = 0.01f})
			);
			// The far end of what the engine is asked to survive.
			presets.push_back(Both(
				"extreme",
				{.LatencySeconds = 0.250,
				 .JitterSeconds = 0.100,
				 .LossChance = 0.20f,
				 .BurstChance = 0.02f,
				 .BurstDatagrams = 5.0f,
				 .DuplicateChance = 0.02f,
				 .ReorderChance = 0.05f}
			));
			// Dead for three seconds in every twenty. Shorter than the idle
			// timeout, so a session should live through it.
			presets.push_back(Both(
				"dropouts",
				{.LatencySeconds = 0.040,
				 .JitterSeconds = 0.010,
				 .InterruptAtSeconds = 5.0,
				 .InterruptForSeconds = 3.0,
				 .InterruptEverySeconds = 20.0}
			));
			return presets;
		}
	}

	bool DirectionConditions::Active() const {
		return LatencySeconds > 0.0 || JitterSeconds > 0.0 || LossChance > 0.0f ||
			   (BurstChance > 0.0f && BurstDatagrams > 0.0f) || DuplicateChance > 0.0f ||
			   ReorderChance > 0.0f || BytesPerSecond > 0.0 || InterruptForSeconds > 0.0;
	}

	double DirectionConditions::LongestWaitSeconds() const {
		return (BytesPerSecond > 0.0 ? QueueBytes / BytesPerSecond : 0.0) + LatencySeconds + JitterSeconds;
	}

	bool DirectionConditions::Interrupted(double openSeconds) const {
		if (InterruptForSeconds <= 0.0 || openSeconds < InterruptAtSeconds) return false;
		const double since = openSeconds - InterruptAtSeconds;
		return (InterruptEverySeconds > 0.0 ? std::fmod(since, InterruptEverySeconds) : since) <
			   InterruptForSeconds;
	}

	std::span<const ConditionField> ConditionFields() {
		return FIELDS;
	}

	std::span<const NetworkProfile> PresetProfiles() {
		static const std::vector<NetworkProfile> presets = BuildPresets();
		return presets;
	}

	bool ParseProfiles(std::string_view text, std::vector<NetworkProfile> &into, std::string &error) {
		if (text.size() > MAXIMUM_PROFILE_FILE_BYTES) {
			error = "a network profile file may not be over 64 KiB";
			return false;
		}

		std::vector<NetworkProfile> read = into;
		bool inside = false;
		// Whether the open profile has set anything yet. `base` must come first,
		// because it replaces everything.
		bool touched = false;
		size_t line = 0;
		const auto refuse = [&error, &line](std::string why) {
			error = "line " + std::to_string(line) + ": " + std::move(why);
			return false;
		};

		while (!text.empty()) {
			line++;
			const size_t end = text.find('\n');
			std::string_view row = text.substr(0, end);
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			if (row.size() > MAXIMUM_LINE_BYTES) return refuse("the line is too long");
			row = Trimmed(row.substr(0, row.find_first_of("#;")));
			if (row.empty()) continue;

			if (row.front() == '[') {
				if (row.back() != ']') return refuse("a profile is named as [name]");
				const std::string_view name = Trimmed(row.substr(1, row.size() - 2));
				if (!ValidName(name)) {
					return refuse("a profile name is 1 to 32 of a-z, 0-9 and '-'");
				}
				if (Known(read, name) != nullptr) {
					return refuse("there is already a profile '" + std::string(name) + "'");
				}
				if (read.size() >= MAXIMUM_PROFILES) return refuse("there are too many profiles");
				read.push_back({.Name = std::string(name), .Up = {}, .Down = {}});
				inside = true;
				touched = false;
				continue;
			}

			const size_t equals = row.find('=');
			if (equals == std::string_view::npos) return refuse("expected key = value");
			if (!inside) return refuse("a value needs a [name] above it");
			const std::string_view key = Trimmed(row.substr(0, equals));
			const std::string_view value = Trimmed(row.substr(equals + 1));
			NetworkProfile &open = read.back();

			if (key == "base") {
				if (touched) return refuse("'base' comes first in a profile");
				const NetworkProfile *base = Known(std::span(read).first(read.size() - 1), value);
				if (base == nullptr) {
					return refuse("there is no profile '" + std::string(value) + "' to start from");
				}
				open.Up = base->Up;
				open.Down = base->Down;
			} else {
				std::string why;
				if (!Assign(open, key, value, why)) return refuse(std::move(why));
			}
			touched = true;
		}

		into = std::move(read);
		return true;
	}

	bool
	LoadProfiles(const std::filesystem::path &path, std::vector<NetworkProfile> &into, std::string &error) {
		std::ifstream file(path, std::ios::binary);
		if (!file) {
			error = "'" + path.string() + "' could not be opened";
			return false;
		}
		// One byte over the limit is read, so an oversized file is told apart
		// from one that is exactly full.
		std::string text(MAXIMUM_PROFILE_FILE_BYTES + 1, '\0');
		file.read(text.data(), static_cast<std::streamsize>(text.size()));
		text.resize(static_cast<size_t>(file.gcount()));
		if (!ParseProfiles(text, into, error)) {
			error = "'" + path.string() + "' " + error;
			return false;
		}
		return true;
	}

	std::optional<NetworkProfile>
	ParseProfileSpec(std::string_view spec, std::span<const NetworkProfile> extra, std::string &error) {
		if (spec.size() > MAXIMUM_SPEC_BYTES) {
			error = "a network profile may not be over 1024 characters";
			return std::nullopt;
		}
		size_t comma = spec.find(',');
		const std::string_view name = Trimmed(spec.substr(0, comma));
		const NetworkProfile *known = Known(extra, name);
		if (known == nullptr) {
			error = "there is no network profile '" + std::string(name) + "'. Known:";
			for (const NetworkProfile &profile : extra)
				error += " " + profile.Name;
			for (const NetworkProfile &profile : PresetProfiles())
				error += " " + profile.Name;
			return std::nullopt;
		}

		NetworkProfile profile = *known;
		while (comma != std::string_view::npos) {
			spec.remove_prefix(comma + 1);
			comma = spec.find(',');
			const std::string_view change = spec.substr(0, comma);
			const size_t equals = change.find('=');
			if (equals == std::string_view::npos) {
				error = "'" + std::string(Trimmed(change)) + "' is not key=value";
				return std::nullopt;
			}
			if (!Assign(
					profile, Trimmed(change.substr(0, equals)), Trimmed(change.substr(equals + 1)), error
				)) {
				return std::nullopt;
			}
		}
		// A changed preset is not that preset, and a report must not say it was.
		if (!(profile.Up == known->Up && profile.Down == known->Down)) profile.Name += "*";
		return profile;
	}

	std::string WriteProfile(const NetworkProfile &profile) {
		static const DirectionConditions UNTOUCHED;
		std::string text = "[" + profile.Name + "]\n";
		for (const ConditionField &field : FIELDS) {
			const double up = field.Read(profile.Up);
			const double down = field.Read(profile.Down);
			const double untouched = field.Read(UNTOUCHED);
			const std::string key(field.Key);
			if (up == down) {
				if (up != untouched) text += key + " = " + Number(up) + "\n";
				continue;
			}
			if (up != untouched) text += "up." + key + " = " + Number(up) + "\n";
			if (down != untouched) text += "down." + key + " = " + Number(down) + "\n";
		}
		return text;
	}

	std::string Summarise(const DirectionConditions &conditions) {
		if (!conditions.Active()) return "nothing";
		static const DirectionConditions UNTOUCHED;
		std::string text;
		for (const ConditionField &field : FIELDS) {
			const double value = field.Read(conditions);
			if (value == field.Read(UNTOUCHED)) continue;
			if (!text.empty()) text += ", ";
			text += std::string(field.Key) + " " + Number(value);
		}
		return text;
	}

	LinkConditioner::LinkConditioner(const DirectionConditions &conditions, uint32_t seed)
		: Settings(conditions), Seed(seed) {}

	bool LinkConditioner::Chance(float chance, uint32_t salt) const {
		return chance > 0.0f && core::Random::Float(static_cast<uint32_t>(Number), Seed ^ salt) < chance;
	}

	void LinkConditioner::SetConditions(const DirectionConditions &conditions, double nowSeconds) {
		// What waits is bytes, not a time: a very low rate can owe hours, and a
		// faster link does not inherit them.
		const double queued = QueuedBytes(nowSeconds);
		Settings = conditions;
		ClearAt = nowSeconds + (Settings.BytesPerSecond > 0.0 ? queued / Settings.BytesPerSecond : 0.0);
		// An interruption is counted from here, so asking for one now is not
		// answered by one that would have been over long ago.
		OpenedAt.reset();
		if (Settings.BurstChance <= 0.0f || Settings.BurstDatagrams <= 0.0f) InBurst = false;
	}

	double LinkConditioner::QueuedBytes(double nowSeconds) const {
		return Settings.BytesPerSecond > 0.0 ? std::max(ClearAt - nowSeconds, 0.0) * Settings.BytesPerSecond
											 : 0.0;
	}

	DatagramFate LinkConditioner::Offer(size_t bytes, double nowSeconds) {
		if (!OpenedAt) OpenedAt = nowSeconds;
		DatagramFate fate;

		// Every draw is made for every datagram, before anything that depends on
		// the time. The nth decision is then the same whether or not the queue
		// or an interruption took datagrams before it.
		if (InBurst) {
			InBurst = !Chance(1.0f / std::max(Settings.BurstDatagrams, 1.0f), BURST_SALT);
		} else {
			InBurst = Settings.BurstDatagrams > 0.0f && Chance(Settings.BurstChance, BURST_SALT);
		}
		const bool chance = Chance(Settings.LossChance, 0);
		fate.Duplicate = Chance(Settings.DuplicateChance, DUPLICATE_SALT);
		fate.Reorder = Chance(Settings.ReorderChance, REORDER_SALT);
		const auto jitter = [this](uint32_t salt) {
			return Settings.JitterSeconds > 0.0
					   ? Settings.JitterSeconds * static_cast<double>(core::Random::Float(
													  static_cast<uint32_t>(Number), Seed ^ salt
												  ))
					   : 0.0;
		};
		fate.DelaySeconds = Settings.LatencySeconds + jitter(JITTER_SALT);
		fate.DuplicateDelaySeconds = Settings.LatencySeconds + jitter(DUPLICATE_JITTER_SALT);
		Number++;

		if (Settings.Interrupted(nowSeconds - *OpenedAt)) {
			fate.Lost = LossCause::Interrupted;
			return fate;
		}
		if (Settings.BytesPerSecond > 0.0) {
			const double waiting = QueuedBytes(nowSeconds);
			if (waiting > 0.0 && waiting + static_cast<double>(bytes) > Settings.QueueBytes) {
				fate.Lost = LossCause::Queue;
				return fate;
			}
			// A datagram lost further on has still used the link.
			ClearAt = std::max(ClearAt, nowSeconds) + static_cast<double>(bytes) / Settings.BytesPerSecond;
			fate.DelaySeconds += ClearAt - nowSeconds;
			fate.DuplicateDelaySeconds += ClearAt - nowSeconds;
		}
		if (InBurst) {
			fate.Lost = LossCause::Burst;
		} else if (chance) {
			fate.Lost = LossCause::Chance;
		}
		return fate;
	}
}
