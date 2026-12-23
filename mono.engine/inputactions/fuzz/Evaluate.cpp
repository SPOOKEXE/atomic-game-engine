// Any order of devices, events, contexts, sources and ticks. Nothing may read
// out of range, hold a number that is not one, or stay down with nothing held.

#include <engine/inputactions/InputActions.hpp>

#include <bit>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>

using namespace engine;
using namespace engine::inputactions;

namespace {
	void Require(bool condition) {
		if (!condition) std::abort();
	}

	constexpr std::string_view MAP = R"({"version": 1, "name": "Fuzz",
		"contexts": [{"name": "Gameplay", "active": true}, {"name": "Menu", "priority": 10, "modal": true},
			{"name": "Drive", "priority": 5}],
		"actions": [
			{"name": "Tap", "bindings": [{"control": "keyboard/a", "interaction": {"type": "Tap", "ticks": 3}}]},
			{"name": "Twice", "bindings": [{"control": "keyboard/a", "interaction": {"type": "MultiTap", "ticks": 5}}]},
			{"name": "Hold", "contexts": ["Drive"], "bindings": [{"control": "keyboard/b", "interaction": {"type": "Hold", "ticks": 4}}]},
			{"name": "Back", "contexts": ["Menu"], "bindings": [{"control": "keyboard/b", "modifiers": ["keyboard/leftshift"]}, "gamepad/button/east"]},
			{"name": "Trick", "bindings": [{"sequence": ["keyboard/a", "keyboard/b", "keyboard/a"], "stepTicks": 20}]},
			{"name": "Steer", "type": "Scalar", "aggregation": "Sum", "bindings": [{"control": "virtual/Pad/One/Stick"}, "gamepad/trigger/left"]},
			{"name": "Dash", "bindings": [{"control": "keyboard/b", "modifiers": ["keyboard/a"]}, {"control": "gamepad/button/south", "modifiers": ["gamepad/trigger/left"], "exact": true}]},
			{"name": "Echo", "bindings": [{"action": "Tap"}]}]})";

	struct Reader {
		const uint8_t *Data;
		size_t Size;
		uint8_t Next() {
			if (Size == 0) return 0;
			Size--;
			return *Data++;
		}
		float Number() {
			uint32_t bits = 0;
			for (int byte = 0; byte < 4; byte++)
				bits = (bits << 8) | Next();
			return std::bit_cast<float>(bits);
		}
	};
}

extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv) {
	if (*argc == 3 && std::string_view((*argv)[1]) == "--write-seeds") {
		const std::filesystem::path directory = (*argv)[2];
		std::ofstream file(directory / "steps", std::ios::binary);
		for (int index = 0; index < 512; index++)
			file.put(static_cast<char>((index * 37) ^ (index >> 3)));
		Require(file.good());
		file.close();
		std::exit(0);
	}
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	Reader in{data, size};
	InputActions actions;
	std::vector<MapIssue> issues;
	auto map = ParseMap(MAP, issues);
	Require(map.has_value() && actions.SetLayer("fuzz", 0, *map, issues));
	DeviceRegistry devices;
	scene::InputState keys;
	scene::ControllerState pads;
	std::vector<PhysicalEvent> events;
	std::vector<PhysicalEvent> automated;
	std::vector<DeviceHandle> sources;
	std::vector<uint64_t> tokens;
	double elapsed = 0.0;
	uint64_t clock = 1;
	std::string reason;

	const auto feed = [&] {
		HostInput host;
		host.Input = &keys;
		host.Controllers = &pads;
		host.Sources[0].Devices = &devices;
		host.Sources[0].Events = events;
		// A second source that comes and goes.
		if (!automated.empty()) host.Sources[1] = {&devices, automated};
		host.Nanoseconds = clock;
		host.PresentSeconds = elapsed;
		actions.Feed(host);
		events.clear();
		automated.clear();
	};
	while (in.Size > 0) {
		const uint8_t step = in.Next();
		switch (step % 15) {
		case 0: {
			PhysicalEvent event;
			event.Device = {in.Next(), in.Next()};
			event.Control = ControlAt(in.Next() | (in.Next() << 8));
			event.Kind = static_cast<PhysicalEventKind>(in.Next() % 9);
			event.Nanoseconds = clock += in.Next();
			event.Value = ActionValue::Of(core::Vector2{in.Number(), in.Number()});
			std::vector<PhysicalEvent> &into = clock % 3 == 0 ? automated : events;
			if (into.size() < 64) into.push_back(event);
			break;
		}
		case 1:
			keys.Down.Set(static_cast<scene::KeyCode>(1 + in.Next() % 40), (in.Next() & 1) != 0);
			break;
		case 2:
			pads.Slots[in.Next() % scene::MAX_CONTROLLERS].Connected = (step & 16) != 0;
			break;
		case 3: {
			scene::ControllerSlot &slot = pads.Slots[in.Next() % scene::MAX_CONTROLLERS];
			slot.Mapped = (step & 16) != 0;
			slot.Buttons = in.Next();
			slot.Axes[in.Next() % 6] = in.Number();
			break;
		}
		case 4:
			feed();
			break;
		case 5:
			elapsed += 1.0 / 60.0;
			actions.AdvanceTick(elapsed);
			break;
		case 6:
			actions.AdvanceFrame();
			break;
		case 7: {
			SourceDescription source{
				.Definition = "Pad",
				.Instance = (step & 16) != 0 ? "One" : "Two",
				.Fields = {{"Stick", ValueKind::Scalar}, {"Go", ValueKind::Boolean}},
				.Slot = static_cast<uint8_t>(in.Next() % 9)
			};
			if (sources.size() < 64) sources.push_back(actions.OpenSource(source, in.Next()));
			break;
		}
		case 8:
			if (sources.empty()) break;
			(void)actions.Publish(
				sources[in.Next() % sources.size()], in.Next(), ActionValue::Of(in.Number()), clock
			);
			break;
		case 9:
			if (sources.empty()) break;
			if ((step & 16) != 0)
				(void)actions.CloseSource(sources[in.Next() % sources.size()]);
			else
				(void)actions.CancelSource(sources[in.Next() % sources.size()]);
			break;
		case 10:
			if (tokens.size() < 128)
				tokens.push_back(actions.PushContext(0, (step & 16) != 0 ? "Menu" : "Drive", {}, in.Next()));
			break;
		case 11:
			if (!tokens.empty()) (void)actions.PopContext(tokens[in.Next() % tokens.size()]);
			if ((step & 16) != 0) actions.ReleaseOwner(in.Next());
			break;
		case 12:
			if ((step & 16) != 0)
				(void)actions.ActivateSlot(in.Next());
			else
				(void)actions.DeactivateSlot(in.Next());
			(void)actions.AssignDevice(actions.Devices().At(in.Next() % MAXIMUM_DEVICES).Handle, in.Next());
			break;
		case 13: {
			InputProfile profile;
			profile.Access.StickyModifiers = (step & 16) != 0;
			profile.Access.ChordSeconds = in.Number();
			(void)actions.SetProfile(in.Next() % MAXIMUM_SLOTS, std::move(profile));
			break;
		}
		default:
			if ((step & 16) != 0)
				(void)actions.BeginRebind(0, "Tap", "", {.TimeoutTicks = in.Next()}, reason);
			else
				(void)actions.ResolveRebind(0, static_cast<ConflictPolicy>(in.Next() % 4));
			break;
		}
	}
	for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
		if (actions.Slot(slot) == nullptr) continue;
		for (const ActionDefinition &action : actions.Map().Actions)
			Require(actions.Read(slot, core::Name(action.Name)).Value.Finite());
	}

	// With everything let go, nothing stays on.
	keys = {};
	pads = {};
	events.clear();
	for (const DeviceHandle source : sources)
		(void)actions.CloseSource(source);
	(void)actions.CancelRebind(0);
	for (int tick = 0; tick < 4; tick++) {
		feed();
		elapsed += 1.0;
		actions.AdvanceTick(elapsed);
	}
	for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
		if (actions.Slot(slot) == nullptr) continue;
		for (const ActionDefinition &action : actions.Map().Actions)
			Require(actions.ReadTick(slot, core::Name(action.Name)).Phase != ActionPhase::Performed);
	}
	return 0;
}
