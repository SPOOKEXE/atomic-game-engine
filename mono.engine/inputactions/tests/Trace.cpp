// A player's trace as a file: what is kept, what is left out, and what a reader
// refuses.

#include "PadBench.hpp"

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Trace.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.inputactions.trace")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine;
using namespace engine::inputactions;

namespace {
	struct Recorder : PadBench {
		Recorder() {
			Tick(7);
			Actions.SetTracing(true);
		}
		void
		Say(const DeviceHandle &device,
			std::string_view control,
			PhysicalEventKind kind,
			const ActionValue &value = ActionValue::Of(false)) {
			Events.push_back(
				{0, ++Sequence, device, FindControl(control), kind, EventOrigin::Hardware, value}
			);
		}
		DeviceHandle Keyboard() const {
			return Adapter.At(KEYBOARD_DEVICE).Handle;
		}
		// @param typing Whether a text box has the keys.
		void Step(bool typing = false) {
			HostInput host;
			host.Input = &Input;
			host.Controllers = &Rows;
			host.Sources[0].Devices = &Adapter;
			host.Sources[0].Events = Events;
			host.PresentSeconds = Elapsed;
			host.Typing = typing;
			Actions.Feed(host);
			Events.clear();
			Tick();
		}
	};

	// "0 keyboard/w 1", a line a step.
	std::string Said(const InputTrace &trace) {
		std::string said;
		for (const TraceStep &step : trace.Steps) {
			const core::Vector2 at = step.Value.AsVector2();
			said += std::to_string(step.Tick) + " " + step.Control + " " + std::to_string(std::lround(at.X));
			if (step.Value.Kind == ValueKind::Vector2) said += "," + std::to_string(std::lround(at.Y));
			said += "\n";
		}
		return said;
	}

	bool Refused(std::string_view steps, std::string_view reason) {
		std::vector<MapIssue> issues;
		const auto read = ParseTrace(R"({"trace": 1, "steps": )" + std::string(steps) + "}", issues);
		INFO(steps);
		REQUIRE_FALSE(issues.empty());
		CHECK(issues.front().Message.find(reason) != std::string::npos);
		return !read.has_value();
	}
}

TEST_CASE("a trace keeps what the game heard, by control and tick", "[inputactions][trace]") {
	Recorder bench;
	const DeviceHandle mouse = bench.Adapter.At(MOUSE_DEVICE).Handle;
	const DeviceHandle pad = bench.Plug(0, 0);
	bench.Tick(3);
	// The press of this one was before the trace.
	bench.Say(bench.Keyboard(), "keyboard/q", PhysicalEventKind::Release);
	bench.Say(bench.Keyboard(), "keyboard/w", PhysicalEventKind::Press, ActionValue::Of(true));
	bench.Input.Down.Set(scene::KeyCode::W, true);
	bench.Step();
	bench.Tick(4);
	bench.Say(mouse, "mouse/delta", PhysicalEventKind::Motion, ActionValue::Of(core::Vector2{3.0f, -4.0f}));
	bench.Say(
		pad, "gamepad/stick/left", PhysicalEventKind::Value, ActionValue::Of(core::Vector2{1.0f, 0.0f})
	);
	bench.Rows.Slots[0].Axes[0] = 1.0f;
	bench.Step();

	// Somebody writes in a text box: their letters are nobody's business.
	bench.Input.Down.Set(scene::KeyCode::E, true);
	bench.Say(bench.Keyboard(), "keyboard/e", PhysicalEventKind::Press, ActionValue::Of(true));
	bench.Step(true);
	bench.Input.Down.Set(scene::KeyCode::E, false);
	bench.Say(bench.Keyboard(), "keyboard/e", PhysicalEventKind::Release);
	bench.Step(true);

	// The pad goes, then the window, and both let go of what they held.
	bench.Unplug(pad);
	bench.Step();
	bench.Input = {};
	bench.Input.Focused = false;
	bench.Step();

	const InputTrace trace = CaptureTrace(bench.Actions, 0);
	CHECK(
		Said(trace) == "0 keyboard/w 1\n"
					   "5 mouse/delta 3,-4\n"
					   "5 gamepad/stick/left 1,0\n"
					   "8 gamepad/stick/left 0,0\n"
					   "9 keyboard/w 0\n"
	);
	CHECK(trace.Map == SignatureOf(bench.Actions.Map()));
	CHECK(CaptureTrace(bench.Actions, 3).Steps.empty());

	const std::string text = WriteTrace(trace);
	CHECK(text.find("\n    [0,\"keyboard/w\",true],\n") != std::string::npos);
	std::vector<MapIssue> issues;
	const auto read = ParseTrace(text, issues);
	CHECK(issues.empty());
	REQUIRE(read.has_value());
	CHECK(*read == trace);
	CHECK(ParseTrace(WriteTrace({}), issues) == InputTrace{});
}

TEST_CASE("a trace that is not one is refused with the reason", "[inputactions][trace]") {
	std::vector<MapIssue> issues;
	CHECK_FALSE(ParseTrace(R"({"version": 1, "actions": []})", issues).has_value());
	CHECK(issues.front().Message == "is missing, so this is not a trace of input");
	issues.clear();
	CHECK_FALSE(ParseTrace(R"({"trace": 2, "steps": []})", issues).has_value());

	CHECK(Refused(R"([[0, "keyboard/w"]])", "must be a tick"));
	CHECK(Refused(R"([[-1, "keyboard/w", true]])", "must be a tick"));
	CHECK(Refused(R"([[5, "keyboard/w", true], [4, "keyboard/w", false]])", "before the last"));
	CHECK(Refused(R"([[36001, "keyboard/w", true]])", "past ten minutes"));
	CHECK(Refused(R"([[0, "keyboard/none", true]])", "names no control"));
	CHECK(Refused(R"([[0, "virtual/A/B/C", true]])", "names no control"));
	CHECK(Refused(R"([[0, "keyboard/w", 1]])", "cannot have"));
	CHECK(Refused(R"([[0, "gamepad/trigger/left", true]])", "cannot have"));
	CHECK(Refused(R"([[0, "mouse/delta", [1, 1e30]]])", "cannot have"));
	CHECK(Refused(R"([[0, "mouse/delta", [1]]])", "cannot have"));
	std::string many = "[";
	for (size_t row = 0; row <= MAXIMUM_TRACE_ROWS; row++)
		many += (row == 0 ? "" : ",") + std::string(R"([0,"keyboard/w",true])");
	CHECK(Refused(many + "]", "at most"));
}
