// Hostile action maps, canonical bytes, profiles, files of known devices and traces. Whatever is
// accepted must survive its own writer.

#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/KnownDevices.hpp>
#include <engine/inputactions/Trace.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>

using namespace engine::inputactions;

namespace {
	void Require(bool condition) {
		if (!condition) std::abort();
	}

	void
	WriteSeed(const std::filesystem::path &directory, const char *name, char kind, std::string_view body) {
		std::ofstream file(directory / name, std::ios::binary);
		file.put(kind);
		file.write(body.data(), static_cast<std::streamsize>(body.size()));
		file.close();
		Require(file.good());
	}

	void CheckMap(const MapDefinition &map) {
		std::vector<MapIssue> issues;
		const auto text = ParseMap(WriteMap(map), issues);
		Require(text.has_value() && *text == map);
		const auto bytes = EncodeMap(map);
		const auto decoded = DecodeMap(bytes);
		Require(decoded.has_value() && *decoded == map && EncodeMap(*decoded) == bytes);
		(void)FindConflicts(map);
		InputActions actions;
		if (actions.SetLayer("fuzz", 0, map, issues)) actions.AdvanceTick(1.0);
	}
}

extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv) {
	if (*argc == 3 && std::string_view((*argv)[1]) == "--write-seeds") {
		const std::filesystem::path directory = (*argv)[2];
		WriteSeed(directory, "default.json", 0, WriteMap(DefaultMap()));
		const auto bytes = EncodeMap(DefaultMap());
		WriteSeed(directory, "default.map", 1, {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
		InputProfile profile;
		profile.Overrides.push_back({"Jump", "Key", {"keyboard/j"}, {"keyboard/leftshift"}});
		profile.Access.Toggles = {"Fire"};
		profile.Access.SwapSticks = true;
		PadProfile &pad = *profile.EditPad("045e:0b13", "Pad");
		pad.Settings.StickDeadzone = 0.2f;
		pad.Overrides.push_back({"Jump", "Pad", {"gamepad/button/east"}, {}});
		WriteSeed(directory, "profile.json", 2, WriteProfile(profile));
		KnownDevices known;
		known.Calibrations.push_back({"045e:0b13", "Pad", {{"gamepad/stick/left/x", {-0.7f, 0.1f, 0.9f}}}});
		known.Seats = {{0x1234567890abcdefull, "045e:0b13", 1}, {0, "054c:0ce6", 2}};
		known.Salt = 0xfedcba0987654321ull;
		WriteSeed(directory, "devices.json", 3, WriteKnownDevices(known));
		MapDefinition join = DefaultMap();
		join.Join = {"Jump", 4, true};
		WriteSeed(directory, "join.json", 0, WriteMap(join));
		const auto joined = EncodeMap(join);
		WriteSeed(directory, "join.map", 1, {reinterpret_cast<const char *>(joined.data()), joined.size()});
		WriteSeed(directory, "touch.json", 0, R"({"version": 1, "name": "T", "touch": [
			{"name": "Fire", "action": "Jump", "label": "Fire", "anchor": [1, 1], "offset": [-160, -60],
			 "size": 70, "large": {"offset": [-280, -150], "size": 110}, "portrait": {"anchor": [0, 1]}},
			{"name": "Look", "type": "Stick", "action": "Turn", "area": [0.5, 0, 0.5, 1]},
			{"name": "Thumbstick", "hidden": true}]})");
		WriteSeed(directory, "trace.json", 4, R"({"trace": 1, "map": "0123456789abcdef", "steps": [
			[0, "keyboard/w", true], [3, "mouse/delta", [3, -4.5]], [4, "gamepad/trigger/left", 0.5],
			[9, "keyboard/w", false]]})");
		std::exit(0);
	}
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size == 0) return 0;
	const std::string_view text(reinterpret_cast<const char *>(data + 1), size - 1);
	std::vector<MapIssue> issues;
	switch (data[0] % 5) {
	case 0:
		if (const auto map = ParseMap(text, issues)) CheckMap(*map);
		break;
	case 1:
		if (const auto map = DecodeMap(std::as_bytes(std::span(text)))) CheckMap(*map);
		break;
	case 3:
		if (const auto known = ParseKnownDevices(text, issues)) {
			issues.clear();
			const auto again = ParseKnownDevices(WriteKnownDevices(*known), issues);
			Require(again.has_value() && *again == *known && issues.empty());
		}
		break;
	case 4:
		if (const auto trace = ParseTrace(text, issues)) {
			const auto again = ParseTrace(WriteTrace(*trace), issues);
			Require(again.has_value() && *again == *trace && issues.empty());
		}
		break;
	default:
		if (const auto profile = ParseProfile(text, issues)) {
			const auto again = ParseProfile(WriteProfile(*profile), issues);
			Require(again.has_value() && *again == *profile);
			std::vector<OrphanedOverride> orphans;
			const std::string model = profile->Pads.empty() ? std::string() : profile->Pads[0].Model;
			MapDefinition applied = ApplyProfile(DefaultMap(), profile->For(model), orphans);
			// Whatever a profile asks for, what plays is still a map, less the
			// bindings the person took away.
			for (ActionDefinition &action : applied.Actions) {
				std::erase_if(action.Bindings, [](const BindingDefinition &binding) {
					return std::ranges::all_of(binding.Controls, &std::string::empty);
				});
			}
			issues.clear();
			Require(NormalizeMap(applied, issues));
		}
		break;
	}
	return 0;
}
