#include "PadBench.hpp"

#include <engine/inputactions/KnownDevices.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.inputactions.padmodels")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine;
using namespace engine::inputactions;
using Catch::Approx;

namespace {
	constexpr auto MOTORS = static_cast<uint16_t>(DeviceCapability::Rumble);
	constexpr std::string_view FIRST = "045e:0b13";
	constexpr std::string_view SECOND = "054c:0ce6";

	void Play(PadBench &bench, std::string_view source) {
		std::vector<MapIssue> issues;
		auto map = ParseMap(source, issues);
		INFO((issues.empty() ? "" : issues[0].Where + " " + issues[0].Message));
		REQUIRE(map.has_value());
		REQUIRE(bench.Actions.SetLayer("game", 0, std::move(*map), issues));
		bench.Tick();
	}

	constexpr std::string_view QUEST = R"({"version": 1, "name": "Quest", "actions": [
		{"name": "Use", "bindings": [
			{"id": "Key", "scheme": "KeyboardMouse", "control": "keyboard/e"},
			{"id": "Pad", "scheme": "Gamepad", "control": "gamepad/button/west"}]},
		{"name": "Steer", "type": "Vector2", "bindings": [
			{"id": "Stick", "scheme": "Gamepad", "control": "gamepad/stick/left"}]},
		{"name": "Brake", "type": "Scalar", "bindings": [
			{"id": "Trigger", "scheme": "Gamepad", "control": "gamepad/trigger/left"}]}]})";

	bool Bind(PadBench &bench, std::string control, std::string_view model, std::string &reason) {
		return bench.Actions.SetBinding(0, {"Use", "Pad", {std::move(control)}, {}}, reason, model);
	}
}

TEST_CASE("what a person changes for one model of pad counts while they play with it", "[inputactions]") {
	PadBench bench;
	Play(bench, QUEST);
	const DeviceHandle first = bench.Plug(0, MOTORS, 0x045e, 0x0b13);
	const DeviceHandle second = bench.Plug(3, MOTORS, 0x054c, 0x0ce6);
	bench.Tick();
	InputActions &actions = bench.Actions;
	const auto uses = [&](DeviceHandle pad, const char *button) {
		bench.Press(pad, std::string("gamepad/button/") + button);
		return actions.ReadTick(0, core::Name("Use")).Performed;
	};
	const auto shown = [&] { return actions.MapOf(0).FindAction("Use")->Bindings[1].Controls[0]; };

	std::string reason;
	REQUIRE(Bind(bench, "gamepad/button/north", SECOND, reason));
	CHECK(actions.Slot(0)->Profile.PadOf(SECOND)->Name == "Pad 3");
	CHECK(uses(first, "west") == 1);
	CHECK(uses(first, "north") == 0);
	CHECK(shown() == "gamepad/button/west");
	// The very press that takes up the other pad already plays by its controls.
	CHECK(uses(second, "north") == 1);
	CHECK(shown() == "gamepad/button/north");
	CHECK(uses(second, "west") == 0);
	// The keyboard is no other pad.
	bench.Press(actions.Devices().At(KEYBOARD_DEVICE).Handle, "keyboard/e");
	CHECK(actions.ReadTick(0, core::Name("Use")).Performed == 1);
	CHECK(shown() == "gamepad/button/north");

	// A change for every pad leaves the one kept for a model.
	REQUIRE(Bind(bench, "gamepad/button/east", {}, reason));
	CHECK(uses(second, "north") == 1);
	CHECK(uses(second, "east") == 0);
	CHECK(uses(first, "east") == 1);
	CHECK(actions.MapFor(0, SECOND).FindAction("Use")->Bindings[1].Controls[0] == "gamepad/button/north");
	CHECK(actions.MapFor(0, {}).FindAction("Use")->Bindings[1].Controls[0] == "gamepad/button/east");

	// What cannot be kept for a model.
	CHECK_FALSE(Bind(bench, "keyboard/q", SECOND, reason));
	CHECK(reason.find("pad") != std::string::npos);
	CHECK_FALSE(Bind(bench, "gamepad/button/south", "not a model", reason));
	CHECK_FALSE(actions.SetBinding(0, {"Nothing", "Pad", {"gamepad/button/south"}, {}}, reason, SECOND));
	CHECK(actions.Slot(0)->Profile.Pads.size() == 1);

	// Captured for a model, only that model answers.
	InputActions::RebindOptions options;
	options.Model = FIRST;
	CHECK_FALSE(actions.BeginRebind(0, "Use", "Key", options, reason));
	REQUIRE(actions.BeginRebind(0, "Use", "Pad", options, reason));
	bench.Press(second, "gamepad/button/start");
	CHECK(actions.Slot(0)->Rebind.Phase == RebindPhase::Capturing);
	bench.Press(first, "gamepad/button/start");
	CHECK(actions.Slot(0)->Rebind.Phase == RebindPhase::Committed);
	CHECK(uses(first, "start") == 1);
	CHECK(uses(first, "east") == 0);
	CHECK(uses(second, "start") == 0);

	// Settings of a model, on the sticks and the motors.
	InputProfile profile = actions.Slot(0)->Profile;
	profile.Access.RumbleStrength = 0.5f;
	profile.EditPad(SECOND, {})->Settings.StickSensitivity = 0.5f;
	profile.EditPad(SECOND, {})->Settings.InvertStickY = true;
	profile.EditPad(SECOND, {})->Settings.RumbleStrength = 0.0f;
	CHECK(profile.Reset("Use", "Pad", FIRST));
	profile.Tidy();
	CHECK(profile.PadOf(FIRST) == nullptr);
	REQUIRE(actions.SetProfile(0, profile));
	const auto steer = [&] { return actions.ReadTick(0, core::Name("Steer")).Value.AsVector2(); };
	bench.Push(first, 1, -0.8f);
	CHECK(steer().Y == Approx(0.8f));
	// The key is held through the change of pad, and nothing about it changed.
	bench.Input.Down.Set(scene::KeyCode::Space, true);
	bench.Feed();
	bench.Tick();
	REQUIRE(actions.ReadTick(0, core::Name("Jump")).Value.AsBoolean());
	bench.Push(first, 1, 0.0f);
	bench.Push(second, 1, -0.8f);
	CHECK(steer().Y == Approx(-0.4f));
	CHECK(actions.ReadTick(0, core::Name("Jump")).Phase == ActionPhase::Performed);
	(void)actions.PlayRumble(0, {{1.0f}, 1.0f}, first);
	(void)actions.PlayRumble(0, {{1.0f}, 1.0f}, second);
	CHECK(bench.MotorsOf(0).Low == 0.5f);
	CHECK_FALSE(bench.MotorsOf(3).Any());
	CHECK(uses(first, "east") == 1);
}

TEST_CASE("a pad that does not read true is corrected once a person showed how it reads", "[inputactions]") {
	PadBench bench;
	Play(bench, QUEST);
	const DeviceHandle worn = bench.Plug(1, 0, 0x045e, 0x0b13);
	const DeviceHandle other = bench.Plug(2, 0, 0x054c, 0x0ce6);
	InputActions &actions = bench.Actions;
	const auto steer = [&] { return actions.ReadTick(0, core::Name("Steer")).Value.AsVector2(); };
	const auto brake = [&] { return actions.ReadTick(0, core::Name("Brake")).Value.AsScalar(); };

	// It rests to the right, stops short on the left, and its trigger never opens.
	bench.Push(worn, 0, 0.3f);
	bench.Push(worn, 4, 0.1f);
	CHECK(steer().X == Approx(0.3f));

	std::string reason;
	CHECK_FALSE(actions.BeginCalibration(actions.Devices().At(KEYBOARD_DEVICE).Handle, reason));
	CHECK_FALSE(actions.BeginCalibration({}, reason));
	REQUIRE(actions.BeginCalibration(worn, reason));
	CHECK(steer().X == 0.0f);
	bench.Push(worn, 0, 0.28f);
	bench.Push(worn, 0, 0.32f);
	bench.Tick(CalibrationSession::REST_TICKS);
	REQUIRE(actions.Calibrating() != nullptr);
	CHECK(actions.Calibrating()->Stage() == CalibrationSession::Phase::Moving);
	CHECK(actions.Calibrating()->AxisCount() == 6);
	for (const float level : {1.0f, -0.7f, 0.3f})
		bench.Push(worn, 0, level);
	for (const float level : {1.0f, -1.0f, 0.0f})
		bench.Push(worn, 1, level);
	for (const float level : {0.6f, 0.1f})
		bench.Push(worn, 4, level);
	CHECK(actions.Calibrating()->AxesMoved() == 3);
	CHECK(steer().X == 0.0f);
	const uint32_t revision = actions.CalibrationRevision();
	REQUIRE(actions.EndCalibration(true));
	CHECK(actions.CalibrationRevision() == revision + 1);
	REQUIRE(actions.Calibrations().size() == 1);
	// The up and down axis reads true, and the rest was never moved.
	CHECK(actions.Calibrations()[0].Model == FIRST);
	CHECK(actions.Calibrations()[0].Axes.size() == 2);

	bench.Tick();
	CHECK(steer().X == 0.0f);
	CHECK(brake() == 0.0f);
	bench.Push(worn, 0, 1.0f);
	CHECK(steer().X == Approx(1.0f));
	bench.Push(worn, 0, -0.7f);
	CHECK(steer().X == Approx(-1.0f));
	bench.Push(worn, 0, 0.3f);
	bench.Push(worn, 4, 0.6f);
	CHECK(brake() == Approx(1.0f));
	bench.Push(worn, 4, 0.1f);
	// Another model is left as it is.
	bench.Push(other, 0, 0.3f);
	CHECK(steer().X == Approx(0.3f));
	bench.Push(other, 0, 0.0f);

	// Given up, and unplugged halfway: what was known stays.
	REQUIRE(actions.BeginCalibration(worn, reason));
	CHECK(actions.EndCalibration(false));
	CHECK_FALSE(actions.EndCalibration(false));
	REQUIRE(actions.BeginCalibration(worn, reason));
	bench.Unplug(worn);
	CHECK(actions.Calibrating() == nullptr);
	CHECK(actions.Calibrations().size() == 1);
	bench.Press(other, "gamepad/button/west");
	CHECK(actions.ReadTick(0, core::Name("Use")).Performed == 1);

	// The next pad of the model reads true, so nothing is left to correct.
	const DeviceHandle fresh = bench.Plug(5, 0, 0x045e, 0x0b13);
	REQUIRE(actions.BeginCalibration(fresh, reason));
	bench.Tick(CalibrationSession::REST_TICKS + 1);
	for (const size_t axis : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{4}, size_t{5}}) {
		bench.Push(fresh, axis, 1.0f);
		if (axis < 4) bench.Push(fresh, axis, -1.0f);
		bench.Push(fresh, axis, 0.0f);
	}
	CHECK(actions.Calibrating()->AxesMoved() == 6);
	REQUIRE(actions.EndCalibration(true));
	CHECK(actions.Calibrations().empty());
}

TEST_CASE(
	"what is kept of a pad survives its file, and nonsense in one costs only itself", "[inputactions]"
) {
	std::vector<MapIssue> issues;
	const auto profile = ParseProfile(
		R"({"version": 1, "map": "Quest", "bindings": [], "pads": [
			{"model": "045e:0b13", "name": "Pad\u0007 One",
			 "settings": {"stickDeadzone": 5, "rumbleStrength": "loud", "swapSticks": false},
			 "bindings": [
				{"action": "Use", "binding": "Pad", "controls": ["gamepad/button/north"]},
				{"action": "Use", "binding": "Key", "controls": ["keyboard/q"]}]},
			{"model": "045e:0b13", "settings": {"swapSticks": true}},
			{"model": "../../etc", "settings": {"swapSticks": true}},
			{"model": "054c:0ce6"},
			7]})",
		issues
	);
	REQUIRE(profile.has_value());
	// The model twice, the one that is none, the keyboard's, the loud one and the seven.
	CHECK(issues.size() == 5);
	CHECK(std::ranges::none_of(issues, &MapIssue::Fatal));
	REQUIRE(profile->Pads.size() == 1);
	const PadProfile &pad = profile->Pads[0];
	CHECK(pad.Overrides.size() == 1);
	CHECK(pad.Settings.StickDeadzone == 0.9f);
	CHECK(pad.Settings.SwapSticks == false);
	CHECK_FALSE(pad.Settings.RumbleStrength.has_value());
	CHECK(pad.Name.find('\a') == std::string::npos);
	issues.clear();
	CHECK(ParseProfile(WriteProfile(*profile), issues) == profile);
	CHECK(issues.empty());

	const auto known = ParseKnownDevices(
		R"({"version": 1, "calibrations": [
			{"model": "045e:0b13", "name": "One", "axes": [
				{"control": "gamepad/stick/left/x", "low": -0.7, "rest": 0.3, "high": 1},
				{"control": "gamepad/trigger/left", "low": 0.1, "rest": 0.1, "high": 0.6},
				{"control": "gamepad/stick/left/y", "low": 0.3, "rest": 0.3, "high": 0.3},
				{"control": "gamepad/button/south", "low": 0, "rest": 0, "high": 1}]},
			{"model": "045e:0b13", "axes": [
				{"control": "joystick/axis/2", "low": -0.5, "rest": 0, "high": 0.5}]},
			{"model": "beef:cafe", "axes": []},
			[]]})",
		issues
	);
	REQUIRE(known.has_value());
	CHECK_FALSE(issues.empty());
	REQUIRE(known->Calibrations.size() == 1);
	CHECK(known->Calibrations[0].Axes.size() == 2);
	issues.clear();
	CHECK(ParseKnownDevices(WriteKnownDevices(*known), issues) == known);
	CHECK(issues.empty());
	for (const char *bad : {"", "[]", "{}", R"({"version": "1"})", "{\"version\": 1"})
		CHECK_FALSE(ParseKnownDevices(bad, issues).has_value());

	// By hand, past the parser.
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	std::vector<PadCalibration> odd{
		{"045e:0b13", {}, {{"gamepad/stick/left/x", {NONE, 0.0f, 1.0f}}}},
		{"", {}, {{"gamepad/stick/left/x", {-0.5f, 0.0f, 1.0f}}}},
	};
	InputActions actions;
	actions.SetCalibrations(odd);
	CHECK(actions.Calibrations().empty());
}
