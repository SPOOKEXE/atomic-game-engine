#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.inputactions.evaluate")
TEST_DEPENDS("engine.inputactions.map")

using namespace engine;
using namespace engine::inputactions;
using Catch::Approx;
using scene::KeyCode;

namespace {
	constexpr double TICK = 1.0 / 60.0;

	// A host with rows only, stepped by hand.
	struct Bench {
		InputActions Actions;
		scene::InputState Input;
		scene::ControllerState Pads;
		uint64_t Read = 0;
		double Elapsed = 0.0;

		explicit Bench(std::string_view rows = {}, std::string_view contexts = {}) {
			if (rows.empty()) return;
			std::string source = R"({"version": 1, "name": "Test", )";
			if (!contexts.empty()) source += R"("contexts": [)" + std::string(contexts) + "], ";
			source += R"("actions": [)" + std::string(rows) + "]}";
			std::vector<MapIssue> issues;
			auto map = ParseMap(source, issues);
			for (const MapIssue &issue : issues)
				UNSCOPED_INFO(issue.Where << ": " << issue.Message);
			REQUIRE(map.has_value());
			REQUIRE(Actions.SetLayer("test", 0, std::move(*map), issues));
			Tick();
			Read = Actions.Transitions().Written;
		}

		void Feed() {
			HostInput host;
			host.Input = &Input;
			host.Controllers = &Pads;
			host.RowMotion = true;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
			Input.MouseDelta = {};
			Input.WheelDelta = 0.0f;
		}
		void Tick(int count = 1) {
			for (int tick = 0; tick < count; tick++) {
				Elapsed += TICK;
				Actions.AdvanceTick(Elapsed);
			}
		}
		void Key(KeyCode key, bool down) {
			Input.Down.Set(key, down);
			Feed();
		}
		void Tap(KeyCode key) {
			Key(key, true);
			Key(key, false);
		}
		ActionReading Of(std::string_view name, uint8_t slot = 0) const {
			return Actions.Read(slot, core::Name(name));
		}
		bool On(std::string_view name) const {
			return Of(name).Value.AsBoolean();
		}

		// The transitions of a test's own actions since the last call,
		// "Fire:Started Fire:Performed", without the changes unless asked.
		std::string Heard(bool changes = false) {
			std::string heard;
			const auto &ring = Actions.Transitions();
			for (; Read < ring.Written; Read++) {
				const ActionTransition &row = ring.At(Read);
				if (row.Kind == TransitionKind::Changed && !changes) continue;
				if (DefaultMap().FindAction(row.Action.Text()) != nullptr) continue;
				if (!heard.empty()) heard += ' ';
				heard += std::string(row.Action.Text()) + ":" + std::string(Describe(row.Kind));
			}
			return heard;
		}
	};

	std::string Rule(std::string_view interaction) {
		return R"({"name": "A", "bindings": [{"control": "keyboard/a", "interaction": )" +
			   std::string(interaction) + "}]}";
	}
}

TEST_CASE("the default map answers as the engine's own controls did", "[inputactions]") {
	Bench bench;
	bench.Key(KeyCode::W, true);
	bench.Tick();
	CHECK(bench.Of("Move").Value.AsVector2() == core::Vector2{0.0f, 1.0f});
	CHECK(bench.Of("Move").Binding == "Keys");
	bench.Key(KeyCode::D, true);
	bench.Tick();
	CHECK(bench.Of("Move").Value.Magnitude() == Approx(1.0f));
	CHECK(bench.Of("Move").Value.AsVector2().X == Approx(0.70710678f));
	bench.Key(KeyCode::S, true);
	bench.Key(KeyCode::A, true);
	bench.Tick();
	CHECK(bench.Of("Move").Value.Magnitude() == 0.0f);
	bench.Input = {};
	bench.Key(KeyCode::Space, true);
	bench.Tick();
	CHECK(bench.On("Jump"));
	CHECK(bench.Of("Move").Phase == ActionPhase::Waiting);
	bench.Key(KeyCode::Space, false);

	// A mapped pad. Its row counts down as positive.
	scene::ControllerSlot &pad = bench.Pads.Slots[2];
	pad.Connected = pad.Mapped = true;
	pad.Axes[0] = 0.15f;
	pad.Buttons = 1;
	bench.Feed();
	bench.Tick();
	CHECK(bench.On("Jump"));
	CHECK(bench.Of("Move").Value.Magnitude() == 0.0f);
	pad.Axes[1] = -0.8f;
	pad.Axes[0] = 0.0f;
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Move").Value.AsVector2() == core::Vector2{0.0f, 0.8f});
	// Unplugged while held.
	pad = {};
	bench.Feed();
	bench.Tick();
	CHECK_FALSE(bench.On("Jump"));
	CHECK(bench.Of("Move").Value.Magnitude() == 0.0f);

	// An unmapped one is a joystick, whose first controls do the same.
	pad.Connected = true;
	pad.Axes[1] = 1.0f;
	pad.Buttons = 1;
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Move").Value.AsVector2() == core::Vector2{0.0f, -1.0f});
	CHECK(PathOf(bench.Of("Move").Control) == "joystick/axis/1");
	CHECK(bench.On("Jump"));
}

TEST_CASE("taps between ticks, repeats within one and pulses are counted and ordered", "[inputactions]") {
	Bench bench(R"({"name": "A", "bindings": ["keyboard/a"]}, {"name": "B", "bindings": ["keyboard/b"]})");
	bench.Tap(KeyCode::A);
	bench.Tick();
	CHECK(bench.On("A"));
	CHECK(bench.Of("A").Performed == 1);
	CHECK(bench.Of("A").Completed == 1);
	CHECK(bench.Heard(true) == "A:Started A:Performed A:Completed A:Changed");
	bench.Tick();
	CHECK_FALSE(bench.On("A"));
	CHECK(bench.Heard(true) == "A:Changed");
	bench.Tick(3);
	CHECK(bench.Heard(true).empty());

	bench.Tap(KeyCode::A);
	bench.Tap(KeyCode::B);
	bench.Key(KeyCode::A, true);
	bench.Tick();
	CHECK(bench.Of("A").Performed == 2);
	CHECK(
		bench.Heard() ==
		"A:Started A:Performed A:Completed B:Started B:Performed B:Completed A:Started A:Performed"
	);
	bench.Tick();
	CHECK(bench.On("A"));
	CHECK(bench.Of("A").Performed == 0);

	// Far more than anybody presses in a tick saturates rather than wraps.
	for (int press = 0; press < 100; press++)
		bench.Tap(KeyCode::B);
	bench.Tick();
	CHECK(bench.Of("B").Performed == MAXIMUM_TICK_COUNT);
}

TEST_CASE("every interaction keeps its deadlines in ticks", "[inputactions]") {
	SECTION("Release") {
		Bench bench(Rule(R"("Release")"));
		bench.Key(KeyCode::A, true);
		bench.Tick(5);
		CHECK_FALSE(bench.On("A"));
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Heard() == "A:Started A:Performed A:Completed");
	}
	SECTION("Hold") {
		Bench bench(Rule(R"({"type": "Hold", "ticks": 10})"));
		bench.Key(KeyCode::A, true);
		bench.Tick(10);
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Of("A").Phase == ActionPhase::Started);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Heard() == "A:Started A:Performed A:Completed");
		bench.Key(KeyCode::A, true);
		bench.Tick(5);
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK(bench.Heard() == "A:Started A:Cancelled");
	}
	SECTION("Tap") {
		Bench bench(Rule(R"({"type": "Tap", "ticks": 10})"));
		bench.Key(KeyCode::A, true);
		bench.Tick(10);
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		CHECK(bench.Heard() == "A:Started A:Performed A:Completed");
		bench.Key(KeyCode::A, true);
		bench.Tick(12);
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Heard() == "A:Started A:Cancelled");
	}
	SECTION("SlowPress") {
		Bench bench(Rule(R"({"type": "SlowPress", "ticks": 10})"));
		bench.Key(KeyCode::A, true);
		bench.Tick(12);
		// However long it is held, it says so when it is let go.
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Of("A").Phase == ActionPhase::Started);
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Heard() == "A:Started A:Performed A:Completed");
		// As long as a tap of the same ticks may take is a tap.
		bench.Key(KeyCode::A, true);
		bench.Tick(10);
		bench.Key(KeyCode::A, false);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		CHECK(bench.Heard() == "A:Started A:Cancelled");
	}
	SECTION("MultiTap") {
		Bench bench(Rule(R"({"type": "MultiTap", "ticks": 10, "count": 2})"));
		bench.Tap(KeyCode::A);
		bench.Tick(10);
		CHECK_FALSE(bench.On("A"));
		bench.Tap(KeyCode::A);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		// Too far apart is two first taps.
		bench.Tap(KeyCode::A);
		bench.Tick(13);
		bench.Tap(KeyCode::A);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		bench.Tick(20);
		CHECK(
			bench.Heard() == "A:Started A:Performed A:Completed A:Started A:Cancelled A:Started A:Cancelled"
		);
	}
	SECTION("Repeat") {
		Bench bench(Rule(R"({"type": "Repeat", "ticks": 10, "interval": 3})"));
		bench.Key(KeyCode::A, true);
		int fired = 0;
		for (int tick = 0; tick < 20; tick++) {
			bench.Tick();
			fired += bench.Of("A").Performed;
		}
		// At once, then on ticks 10, 13, 16 and 19 after it.
		CHECK(fired == 5);
		bench.Key(KeyCode::A, false);
		bench.Tick(20);
		CHECK_FALSE(bench.On("A"));
	}
	SECTION("Sequence") {
		Bench bench(
			R"({"name": "A", "bindings": [{"sequence": ["keyboard/a", "keyboard/b", "keyboard/a"], "stepTicks": 10}]})"
		);
		bench.Tap(KeyCode::A);
		bench.Tick(3);
		bench.Tap(KeyCode::B);
		bench.Tick(3);
		bench.Tap(KeyCode::A);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		// All in one tick is still an order.
		bench.Tap(KeyCode::A);
		bench.Tap(KeyCode::B);
		bench.Tap(KeyCode::A);
		bench.Tick();
		CHECK(bench.On("A"));
		bench.Tick();
		// A step out of turn, and a step too late.
		for (const KeyCode key : {KeyCode::A, KeyCode::A, KeyCode::A})
			bench.Tap(key);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
		bench.Tick(20);
		bench.Tap(KeyCode::A);
		bench.Tick(12);
		bench.Tap(KeyCode::B);
		bench.Tap(KeyCode::A);
		bench.Tick();
		CHECK_FALSE(bench.On("A"));
	}
}

TEST_CASE("chords, opposing keys, processors and aggregation", "[inputactions]") {
	Bench bench(R"(
		{"name": "Save", "bindings": [{"control": "keyboard/s", "modifiers": ["keyboard/leftcontrol"]}]},
		{"name": "Plain", "bindings": [{"control": "keyboard/s", "exact": true}]},
		{"name": "Side", "type": "Scalar", "bindings": [
			{"positive": "keyboard/d", "negative": "keyboard/a", "opposing": "Latest"}]},
		{"name": "Curved", "type": "Scalar", "bindings": [{"control": "gamepad/trigger/left", "processors": [
			{"type": "Deadzone", "min": 0.2, "max": 0.8}, {"type": "Curve", "points": [[0, 0], [0.5, 0.1], [1, 1]]},
			{"type": "Scale", "factor": 10}, {"type": "Clamp", "min": 0, "max": 5}]}]},
		{"name": "Pull", "bindings": [{"control": "gamepad/trigger/right",
			"processors": [{"type": "Threshold", "press": 0.7, "release": 0.3}]}]},
		{"name": "Fast", "bindings": [{"action": "Curved", "processors": [{"type": "Threshold", "press": 4}]}]},
		{"name": "Newest", "type": "Scalar", "aggregation": "Latest", "bindings": [
			{"control": "keyboard/one", "id": "small"},
			{"positive": "keyboard/two", "id": "big"}]}
	)");
	bench.Key(KeyCode::S, true);
	bench.Tick();
	CHECK(bench.On("Plain"));
	CHECK_FALSE(bench.On("Save"));
	bench.Key(KeyCode::LeftControl, true);
	bench.Tick();
	CHECK_FALSE(bench.On("Plain"));
	CHECK(bench.On("Save"));
	bench.Input.Down = {};

	bench.Key(KeyCode::A, true);
	bench.Key(KeyCode::D, true);
	bench.Tick();
	CHECK(bench.Of("Side").Value.AsScalar() == 1.0f);
	bench.Key(KeyCode::A, false);
	bench.Key(KeyCode::A, true);
	bench.Tick();
	CHECK(bench.Of("Side").Value.AsScalar() == -1.0f);

	scene::ControllerSlot &pad = bench.Pads.Slots[0];
	pad.Connected = pad.Mapped = true;
	const auto trigger = [&](size_t axis, float value) {
		pad.Axes[axis] = value;
		bench.Feed();
		bench.Tick();
	};
	trigger(4, 0.1f);
	CHECK(bench.Of("Curved").Value.AsScalar() == 0.0f);
	trigger(4, 0.5f);
	CHECK(bench.Of("Curved").Value.AsScalar() == Approx(1.0f));
	CHECK_FALSE(bench.On("Fast"));
	trigger(4, 1.0f);
	CHECK(bench.Of("Curved").Value.AsScalar() == 5.0f);
	CHECK(bench.On("Fast"));
	trigger(5, 0.6f);
	CHECK_FALSE(bench.On("Pull"));
	trigger(5, 0.8f);
	CHECK(bench.On("Pull"));
	trigger(5, 0.4f);
	CHECK(bench.On("Pull"));
	trigger(5, 0.2f);
	CHECK_FALSE(bench.On("Pull"));

	bench.Key(KeyCode::Two, true);
	bench.Key(KeyCode::One, true);
	bench.Tick();
	CHECK(bench.Of("Newest").Binding == "small");
	bench.Key(KeyCode::Two, false);
	bench.Key(KeyCode::Two, true);
	bench.Tick();
	CHECK(bench.Of("Newest").Binding == "big");
}

TEST_CASE("contexts order, take and give back controls at a barrier", "[inputactions]") {
	Bench bench(
		R"({"name": "Use", "bindings": ["keyboard/e"]},
		   {"name": "Walk", "type": "Scalar", "bindings": [{"positive": "keyboard/w"}]},
		   {"name": "Pick", "contexts": ["Menu"], "bindings": ["keyboard/e"]},
		   {"name": "Look", "contexts": ["Watch"], "consume": "Never", "bindings": ["keyboard/e"]},
		   {"name": "Charge", "contexts": ["Slow"], "consume": "Performed",
			"bindings": [{"control": "keyboard/e", "interaction": {"type": "Hold", "ticks": 5}}]})",
		R"({"name": "Gameplay", "active": true}, {"name": "Menu", "priority": 10},
		   {"name": "Watch", "priority": 5}, {"name": "Slow", "priority": 6},
		   {"name": "Stop", "priority": 90, "modal": true})"
	);
	bench.Key(KeyCode::E, true);
	bench.Key(KeyCode::W, true);
	bench.Tick();
	CHECK(bench.On("Use"));

	const uint64_t menu = bench.Actions.PushContext(0, "Menu", {}, 7, "Inventory");
	REQUIRE(menu != 0);
	// Not before the barrier.
	CHECK(bench.On("Use"));
	bench.Tick();
	// The key that opened the menu does not also press its button.
	CHECK_FALSE(bench.On("Pick"));
	CHECK(bench.On("Use"));
	bench.Key(KeyCode::E, false);
	bench.Tick();
	bench.Key(KeyCode::E, true);
	bench.Tick();
	CHECK(bench.On("Pick"));
	CHECK_FALSE(bench.On("Use"));
	CHECK(bench.Of("Walk").Value.AsScalar() == 1.0f);
	(void)bench.Heard();
	CHECK(bench.Actions.PopContext(menu));
	CHECK_FALSE(bench.Actions.PopContext(menu));
	bench.Tick();
	CHECK(bench.Heard() == "Pick:Cancelled");
	CHECK_FALSE(bench.On("Use"));
	bench.Key(KeyCode::E, false);
	bench.Tick();
	bench.Key(KeyCode::E, true);
	bench.Tick();
	CHECK(bench.On("Use"));
	bench.Key(KeyCode::E, false);

	// A context that takes nothing leaves the control below.
	CHECK(bench.Actions.EnableContext(0, "Watch", true));
	bench.Tick();
	bench.Key(KeyCode::E, true);
	bench.Tick();
	CHECK(bench.On("Look"));
	CHECK(bench.On("Use"));
	bench.Key(KeyCode::E, false);
	CHECK(bench.Actions.EnableContext(0, "Watch", false));

	// One that takes it only once it performs lets the press through first.
	const uint64_t slow = bench.Actions.PushContext(0, "Slow");
	bench.Tick();
	(void)bench.Heard();
	bench.Key(KeyCode::E, true);
	bench.Tick();
	CHECK(bench.On("Use"));
	bench.Tick(6);
	CHECK(bench.On("Charge"));
	CHECK_FALSE(bench.On("Use"));
	bench.Key(KeyCode::E, false);
	bench.Tick();
	CHECK(bench.Actions.PopContext(slow));

	// Modal: nothing below, held or not.
	const uint64_t stop = bench.Actions.PushContext(0, "Stop", {}, 9);
	bench.Tick();
	CHECK(bench.Of("Walk").Value.AsScalar() == 0.0f);
	CHECK(bench.Actions.Slot(0)->Live.size() == 1);
	bench.Actions.ReleaseOwner(9);
	bench.Tick();
	CHECK(bench.Of("Walk").Value.AsScalar() == 1.0f);
	CHECK_FALSE(bench.Actions.PopContext(stop));
	CHECK(bench.Actions.Counters().Released == 1);

	// Equal priority: the newest push first. Unknown names and a full stack give
	// no token.
	CHECK(bench.Actions.PushContext(0, "Nowhere") == 0);
	CHECK(bench.Actions.PushContext(3, "Menu") == 0);
	size_t pushed = 0;
	while (bench.Actions.PushContext(0, "Watch") != 0)
		pushed++;
	CHECK(pushed == MAXIMUM_PUSHED_CONTEXTS);
	bench.Tick();
	CHECK(bench.Actions.Slot(0)->Live[0].Token > bench.Actions.Slot(0)->Live[1].Token);
}

TEST_CASE("focus, typing, the interface and a full queue let go of everything", "[inputactions]") {
	Bench bench(
		R"({"name": "A", "bindings": ["keyboard/a"]},
		   {"name": "Shoot", "bindings": ["mouse/button/primary"]},
		   {"name": "Always", "bindings": [{"control": "mouse/button/primary", "whileProcessed": true}]},
		   {"name": "Tapped", "bindings": [{"control": "keyboard/a", "interaction": "Release"}]},
		   {"name": "Notch", "type": "Scalar", "bindings": ["mouse/wheel/y"]})"
	);
	bench.Key(KeyCode::A, true);
	bench.Tick();
	(void)bench.Heard();
	bench.Input.Focused = false;
	bench.Input.Down = {};
	bench.Feed();
	bench.Tick();
	CHECK_FALSE(bench.On("A"));
	// Lost, not let go: the release action stays quiet.
	CHECK(bench.Heard() == "A:Cancelled Tapped:Cancelled");
	bench.Input.Focused = true;
	bench.Feed();
	bench.Tick();
	CHECK_FALSE(bench.On("A"));

	const auto feed = [&](bool onButton) {
		HostInput host;
		host.Input = &bench.Input;
		host.Controllers = &bench.Pads;
		host.RowMotion = true;
		host.InterfaceTakes = [onButton](const core::Vector2 &) { return onButton; };
		bench.Actions.Feed(host);
	};
	bench.Input.Buttons = 1;
	bench.Input.WheelDelta = 1.0f;
	feed(true);
	bench.Tick();
	CHECK_FALSE(bench.On("Shoot"));
	CHECK(bench.On("Always"));
	CHECK(bench.Of("Notch").Value.AsScalar() == 0.0f);
	bench.Input.WheelDelta = 0.0f;
	// Dragging off the button does not start shooting.
	feed(false);
	bench.Tick();
	CHECK_FALSE(bench.On("Shoot"));
	bench.Input.Buttons = 0;
	feed(false);
	bench.Input.Buttons = 1;
	bench.Input.WheelDelta = 2.0f;
	feed(false);
	bench.Tick();
	CHECK(bench.On("Shoot"));
	CHECK(bench.Of("Notch").Value.AsScalar() == 2.0f);
	bench.Input = {};
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Notch").Value.AsScalar() == 0.0f);

	// No tick for a very long time.
	bench.Key(KeyCode::A, true);
	for (size_t press = 0; press < EVENT_CAPACITY; press++)
		bench.Key(KeyCode::B, press % 2 == 0);
	CHECK(bench.Actions.Counters().Overflows > 0);
	bench.Tick();
	CHECK_FALSE(bench.On("A"));
	bench.Input = {};
	bench.Feed();
	bench.Tick();
	bench.Key(KeyCode::A, true);
	bench.Tick();
	CHECK(bench.On("A"));
}

TEST_CASE("one timed fixture gives one set of tick samples at every frame rate", "[inputactions]") {
	// Presses, motion and stick movement at fixed times, some closer together than
	// a tick.
	struct Act {
		double At;
		ControlId Control;
		PhysicalEventKind Kind;
		ActionValue Value;
		uint8_t Device;
	};
	const ControlId a = FindControl("keyboard/a");
	const ControlId b = FindControl("keyboard/b");
	const ControlId motion = FindControl("mouse/delta");
	std::vector<Act> script;
	for (int step = 0; step < 90; step++) {
		const double at = 0.013 + step * 0.0217;
		script.push_back({at, a, PhysicalEventKind::Press, ActionValue::Of(true), KEYBOARD_DEVICE});
		script.push_back(
			{at + 0.004, a, PhysicalEventKind::Release, ActionValue::Of(false), KEYBOARD_DEVICE}
		);
		script.push_back(
			{at + 0.006,
			 motion,
			 PhysicalEventKind::Motion,
			 ActionValue::Of(core::Vector2{1.0f, 0.5f}),
			 MOUSE_DEVICE}
		);
		if (step % 7 == 0)
			script.push_back(
				{at + 0.007, b, PhysicalEventKind::Press, ActionValue::Of(true), KEYBOARD_DEVICE}
			);
		if (step % 7 == 4)
			script.push_back(
				{at + 0.008, b, PhysicalEventKind::Release, ActionValue::Of(false), KEYBOARD_DEVICE}
			);
	}

	const auto run = [&](const std::function<double(int)> &frameTime) {
		Bench bench(
			R"({"name": "A", "bindings": ["keyboard/a"]},
			   {"name": "Double", "bindings": [{"control": "keyboard/a", "interaction": {"type": "MultiTap", "ticks": 6}}]},
			   {"name": "Long", "bindings": [{"control": "keyboard/b", "interaction": {"type": "Hold", "ticks": 5}}]},
			   {"name": "Late", "bindings": [{"control": "keyboard/b", "modifiers": ["keyboard/a"]}]},
			   {"name": "Turn", "type": "Vector2", "bindings": ["mouse/delta"]})"
		);
		// A is up again before B goes down, which this person's settings allow for.
		InputProfile early;
		early.Access.ChordSeconds = 0.05f;
		REQUIRE(bench.Actions.SetProfile(0, early));
		bench.Tick();
		const DeviceRegistry devices;
		const double start = bench.Elapsed;
		std::string samples;
		bool late = false;
		size_t next = 0;
		double now = 0.0;
		double accumulated = 0.0;
		constexpr uint64_t EPOCH = 5'000'000'000ull;
		bench.Actions.SetTracing(true);
		// The first write only sets the clock.
		HostInput host;
		host.Sources[0].Devices = &devices;
		host.Nanoseconds = EPOCH;
		host.PresentSeconds = start;
		bench.Actions.Feed(host);
		for (int frame = 0; now < 2.2; frame++) {
			const double before = now;
			now += frameTime(frame);
			std::vector<PhysicalEvent> events;
			for (; next < script.size() && script[next].At <= now; next++) {
				PhysicalEvent event;
				event.Nanoseconds = EPOCH + static_cast<uint64_t>(script[next].At * 1e9);
				event.Device = devices.At(script[next].Device).Handle;
				event.Control = script[next].Control;
				event.Kind = script[next].Kind;
				event.Value = script[next].Value;
				events.push_back(event);
			}
			host.Sources[0].Events = events;
			host.Nanoseconds = EPOCH + static_cast<uint64_t>(now * 1e9);
			host.PresentSeconds = start + before;
			bench.Actions.Feed(host);
			accumulated += now - before;
			while (accumulated + 1e-9 >= TICK) {
				accumulated -= TICK;
				bench.Tick();
				samples += std::to_string(bench.Actions.Tick()) + ":";
				late = late || bench.On("Late");
				for (const char *name : {"A", "Double", "Long", "Late"})
					samples +=
						std::to_string(bench.Of(name).Performed) + std::to_string(bench.On(name)) + " ";
				samples += std::to_string(bench.Of("Turn").Value.AsVector2().X) + "\n";
			}
		}
		// Whatever the frame rate, an event is in the first tick that ends after it.
		const auto &trace = bench.Actions.Trace();
		const size_t traced = std::min<size_t>(trace.size(), bench.Actions.TraceWritten());
		CHECK(traced > 50);
		for (size_t row = 0; row < traced; row++) {
			INFO(
				"row " << row << " " << PathOf(trace[row].Event.Control) << " kind "
					   << static_cast<int>(trace[row].Event.Kind)
			);
			CHECK(trace[row].WaitedSeconds > -1e-4);
			CHECK(trace[row].WaitedSeconds < TICK + 1e-4);
		}
		CHECK(late);
		// The spread is of those same waits, and a frame is all an event waits before a
		// tick could take it, or a tick when frames are shorter.
		const TracedWaits waits = bench.Actions.TraceWaits();
		CHECK(waits.ToTickEnd.Events == traced);
		CHECK(waits.ToTick.Events == traced);
		CHECK(waits.ToTickEnd.Worst < TICK + 1e-4);
		CHECK(waits.ToTick.Worst < 0.031 + TICK + 1e-4);
		const auto check = [&](const WaitSpread &spread, double TracedEvent::*wait) {
			CHECK(spread.P50 > 0.0);
			CHECK(spread.P50 <= spread.P95);
			CHECK(spread.P95 <= spread.P99);
			CHECK(spread.P99 <= spread.Worst);
			const auto within = [&](double limit) {
				const auto count = std::ranges::count_if(trace, [&](const TracedEvent &event) {
					return event.*wait >= 0.0 && event.*wait <= limit;
				});
				return static_cast<double>(count) / static_cast<double>(traced);
			};
			CHECK(within(spread.P95) >= 0.95);
			CHECK(within(spread.P50) >= 0.5);
			CHECK(within(spread.P50 * 0.999) < 0.51);
		};
		check(waits.ToTick, &TracedEvent::ReachedSeconds);
		check(waits.ToTickEnd, &TracedEvent::WaitedSeconds);
		// What every rate has reached.
		return samples.substr(0, samples.find("\n125:"));
	};
	const std::string sixty = run([](int) { return 1.0 / 60.0; });
	CHECK(sixty.size() > 1000);
	CHECK(run([](int) { return 1.0 / 30.0; }) == sixty);
	CHECK(run([](int) { return 1.0 / 144.0; }) == sixty);
	CHECK(run([](int) { return 1.0 / 1000.0; }) == sixty);
	CHECK(run([](int frame) { return frame % 3 == 0 ? 0.031 : 0.0043; }) == sixty);
}

TEST_CASE("swapped sticks show and rebind as the stick a person holds", "[inputactions]") {
	Bench bench(
		R"({"name": "Go", "type": "Vector2", "bindings": [{"id": "Stick", "control": "gamepad/stick/left"}]},
		   {"name": "Turn", "type": "Vector2", "bindings": [{"id": "Stick", "control": "gamepad/stick/right"}]},
		   {"name": "Aim", "type": "Vector2", "bindings": [{"id": "Stick", "control": "mouse/delta"}]})"
	);
	InputActions &actions = bench.Actions;
	const auto shown = [&](std::string_view action) {
		return actions.MapOf(0).FindAction(action)->Bindings[0].Controls[0];
	};
	InputProfile profile;
	profile.Access.SwapSticks = true;
	REQUIRE(actions.SetProfile(0, profile));
	CHECK(shown("Go") == "gamepad/stick/right");
	CHECK(shown("Turn") == "gamepad/stick/left");
	CHECK(shown("Aim") == "mouse/delta");

	// Asked for by its own name, and it is that stick that plays it.
	std::string reason;
	REQUIRE(actions.SetBinding(0, {"Aim", "Stick", {"Gamepad/Stick/Left"}, {}}, reason));
	CHECK(shown("Aim") == "gamepad/stick/left");
	bench.Pads.Slots[0].Connected = bench.Pads.Slots[0].Mapped = true;
	bench.Pads.Slots[0].Axes[0] = 1.0f;
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Aim").Value.AsVector2().X > 0.9f);
	CHECK(bench.Of("Go").Value.Magnitude() == 0.0f);

	// Without the swap the saved binding is the author's kind of path again.
	profile = actions.Slot(0)->Profile;
	profile.Access.SwapSticks = false;
	REQUIRE(actions.SetProfile(0, profile));
	CHECK(shown("Aim") == "gamepad/stick/right");
	CHECK(shown("Go") == "gamepad/stick/left");
}

TEST_CASE("the frame view has the newest levels and each frame's motion once", "[inputactions]") {
	Bench bench(
		R"({"name": "Go", "type": "Vector2", "bindings": [{"up": "keyboard/w"}]},
		   {"name": "Tap", "bindings": ["keyboard/a"]},
		   {"name": "Turn", "type": "Vector2", "bindings": ["mouse/delta"]},
		   {"name": "Long", "bindings": [{"control": "keyboard/b", "interaction": {"type": "Hold", "ticks": 3}}]})"
	);
	bench.Key(KeyCode::W, true);
	bench.Input.MouseDelta = {3.0f, 4.0f};
	bench.Feed();
	bench.Tap(KeyCode::A);
	bench.Actions.AdvanceFrame();
	// No tick has run, and the frame already knows.
	CHECK(bench.Of("Go").Value.AsVector2().Y == 1.0f);
	CHECK(bench.On("Tap"));
	CHECK(bench.Of("Turn").Value.AsVector2() == core::Vector2{3.0f, 4.0f});
	CHECK_FALSE(bench.Actions.ReadTick(0, core::Name("Go")).Value.AsVector2().Y == 1.0f);
	bench.Actions.AdvanceFrame();
	CHECK_FALSE(bench.On("Tap"));
	CHECK(bench.Of("Turn").Value.Magnitude() == 0.0f);
	// The tick gets its own whole share.
	bench.Tick();
	CHECK(bench.On("Tap"));
	CHECK(bench.Of("Turn").Value.AsVector2() == core::Vector2{3.0f, 4.0f});
	bench.Actions.AdvanceFrame(core::Vector2{8.0f, 0.0f});
	CHECK(bench.Of("Turn").Value.AsVector2().X == 8.0f);
	// Timed state comes from the ticks.
	bench.Key(KeyCode::B, true);
	bench.Tick(4);
	bench.Actions.AdvanceFrame();
	CHECK(bench.On("Long"));
	bench.Key(KeyCode::B, false);
	bench.Actions.AdvanceFrame();
	CHECK_FALSE(bench.On("Long"));
}

TEST_CASE("virtual controls drive actions and never outlive their source", "[inputactions]") {
	Bench bench(
		R"({"name": "Lean", "type": "Vector2", "bindings": ["virtual/Pad/One/Stick"]},
		   {"name": "Go", "bindings": ["virtual/Pad/One/Button"]},
		   {"name": "Hand", "type": "Pose", "bindings": ["virtual/Pad/One/Grip"]})"
	);
	InputActions &actions = bench.Actions;
	const SourceDescription description{
		"Pad",
		"One",
		{{"Stick", ValueKind::Vector2}, {"Button", ValueKind::Boolean}, {"Grip", ValueKind::Pose}}
	};
	const DeviceHandle pad = actions.OpenSource(description, 42);
	REQUIRE(pad.IsValid());
	CHECK(actions.Devices().Find(pad)->Kind == DeviceKind::Virtual);
	CHECK_FALSE(actions.OpenSource(description).IsValid());
	CHECK(actions.FieldOf(pad, "Button") == 1);
	CHECK_FALSE(actions.FieldOf(pad, "Nothing").has_value());

	CHECK(actions.Publish(pad, 0, ActionValue::Of(core::Vector2{0.25f, 0.5f})));
	CHECK(actions.Publish(pad, 1, ActionValue::Of(true)));
	CHECK(actions.Publish(pad, 1, ActionValue::Of(false)));
	core::CFrame grip;
	grip.Position = {1.0f, 2.0f, 3.0f};
	CHECK(actions.Publish(pad, 2, ActionValue::Of(grip)));
	bench.Tick();
	CHECK(bench.Of("Lean").Value.AsVector2() == core::Vector2{0.25f, 0.5f});
	CHECK(bench.On("Go"));
	CHECK(bench.Of("Go").Performed == 1);
	CHECK(bench.Of("Hand").Value.Frame.Position.Y == 2.0f);
	// Tracking lost is a value, and an inactive one.
	CHECK(actions.Publish(pad, 2, ActionValue::Neutral(ValueKind::Pose)));
	bench.Tick();
	CHECK(bench.Of("Hand").Phase == ActionPhase::Waiting);

	// A stick that comes back to its centre was let go.
	(void)bench.Heard();
	CHECK(actions.Publish(pad, 0, ActionValue::Of(core::Vector2{})));
	bench.Tick();
	CHECK(bench.Heard() == "Lean:Completed");

	// It is said once, as a loss and not as something the player did, however
	// often a source repeats it, and the pose comes back when the source does.
	(void)bench.Heard();
	CHECK(actions.Publish(pad, 2, ActionValue::Of(grip)));
	bench.Tick();
	CHECK(bench.Heard() == "Hand:Started Hand:Performed");
	for (int again = 0; again < 3; again++) {
		CHECK(actions.Publish(pad, 2, ActionValue::Neutral(ValueKind::Pose)));
		bench.Tick();
		CHECK(bench.Heard() == (again == 0 ? "Hand:Cancelled" : ""));
	}
	CHECK(actions.CancelSource(pad));
	bench.Tick(2);
	CHECK(bench.Heard().empty());
	CHECK(actions.Publish(pad, 2, ActionValue::Of(grip)));
	bench.Tick();
	CHECK(bench.Of("Hand").Phase == ActionPhase::Performed);
	(void)bench.Heard();

	CHECK_FALSE(actions.Publish(pad, 0, ActionValue::Of(true)));
	CHECK_FALSE(actions.Publish(pad, 3, ActionValue::Of(true)));
	CHECK_FALSE(
		actions.Publish(pad, 0, ActionValue::Of(core::Vector2{std::numeric_limits<float>::quiet_NaN(), 0.0f}))
	);
	CHECK(actions.Counters().Refused == 3);

	CHECK(actions.Publish(pad, 1, ActionValue::Of(true)));
	bench.Tick();
	(void)bench.Heard();
	CHECK(actions.CancelSource(pad));
	bench.Tick();
	CHECK(bench.Heard() == "Go:Cancelled Hand:Cancelled");
	CHECK(actions.Publish(pad, 1, ActionValue::Of(true)));
	bench.Tick();
	CHECK(bench.On("Go"));
	actions.ReleaseOwner(42);
	bench.Tick();
	CHECK_FALSE(bench.On("Go"));
	CHECK_FALSE(actions.Publish(pad, 1, ActionValue::Of(true)));

	// The place is used again and the old handle still names nothing.
	const DeviceHandle second = actions.OpenSource(description);
	CHECK(second.Index == pad.Index);
	CHECK_FALSE(second == pad);
	CHECK_FALSE(actions.CloseSource(pad));
	CHECK(actions.CloseSource(second));

	SourceDescription wide{"Wide", "One", {}};
	CHECK_FALSE(actions.OpenSource(wide).IsValid());
	for (size_t field = 0; field <= MAXIMUM_SOURCE_FIELDS; field++)
		wide.Fields.push_back({"F" + std::to_string(field)});
	CHECK_FALSE(actions.OpenSource(wide).IsValid());
	wide.Fields.pop_back();
	CHECK(actions.OpenSource(wide).IsValid());
	size_t opened = 1;
	for (;; opened++)
		if (!actions.OpenSource({"Many", std::to_string(opened), {{"F"}}}).IsValid()) break;
	CHECK(opened == MAXIMUM_DEVICES - FIRST_FREE_DEVICE);
	CHECK(actions.Counters().OverLimit == 1);
	bench.Tick();
}

TEST_CASE("two pads drive two players and never each other", "[inputactions]") {
	Bench bench;
	InputActions &actions = bench.Actions;
	const auto pad = [&](size_t index) -> scene::ControllerSlot & { return bench.Pads.Slots[index]; };
	pad(0).Connected = pad(0).Mapped = true;
	bench.Feed();
	bench.Tick();
	// Alone, every device is the one player's.
	CHECK(actions.Devices().At(FIRST_PAD_DEVICE).Slot == 0);

	REQUIRE(actions.ActivateSlot(1));
	CHECK_FALSE(actions.ActivateSlot(1));
	CHECK_FALSE(actions.ActivateSlot(MAXIMUM_SLOTS));
	pad(1).Connected = pad(1).Mapped = true;
	bench.Feed();
	bench.Tick();
	const DeviceHandle second = actions.Devices().At(FIRST_PAD_DEVICE + 1).Handle;
	CHECK(actions.Devices().Find(second)->Slot == NO_SLOT);
	uint64_t noticed = actions.Notices().Written;

	// Its first press asks to join and does nothing else, even once it has.
	pad(1).Buttons = 1;
	bench.Feed();
	bench.Tick();
	REQUIRE(actions.Notices().Written == noticed + 1);
	CHECK(actions.Notices().At(noticed).Change == DeviceChange::Activated);
	CHECK(actions.Notices().At(noticed).Device == second);
	CHECK(actions.AssignDevice(second, 1));
	bench.Tick();
	CHECK_FALSE(bench.Of("Jump", 1).Value.AsBoolean());
	CHECK_FALSE(bench.Of("Jump", 0).Value.AsBoolean());
	pad(1).Buttons = 0;
	bench.Feed();
	pad(1).Buttons = 1;
	pad(1).Axes[1] = -1.0f;
	pad(0).Axes[0] = 1.0f;
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Jump", 1).Value.AsBoolean());
	CHECK_FALSE(bench.Of("Jump", 0).Value.AsBoolean());
	CHECK(bench.Of("Move", 0).Value.AsVector2() == core::Vector2{1.0f, 0.0f});
	CHECK(bench.Of("Move", 1).Value.AsVector2() == core::Vector2{0.0f, 1.0f});

	// Contexts and profiles are each player's own.
	InputProfile profile;
	profile.Set({"Jump", "Button", {"gamepad/button/east"}, {}});
	CHECK(actions.SetProfile(1, profile));
	bench.Tick();
	CHECK_FALSE(bench.Of("Jump", 1).Value.AsBoolean());
	CHECK(actions.EnableContext(0, "Gameplay", false));
	bench.Tick();
	CHECK(bench.Of("Move", 0).Value.Magnitude() == 0.0f);
	CHECK(bench.Of("Move", 1).Value.Magnitude() == 1.0f);
	CHECK(actions.EnableContext(0, "Gameplay", true));

	// Unplugging one neutralizes one, and it comes back to its player.
	const scene::ControllerSlot held = pad(1);
	pad(1) = {};
	bench.Feed();
	bench.Tick();
	CHECK(bench.Of("Move", 0).Value.Magnitude() == 1.0f);
	CHECK(bench.Of("Move", 1).Value.Magnitude() == 0.0f);
	pad(1) = held;
	bench.Feed();
	bench.Tick();
	const DeviceRecord &back = actions.Devices().At(FIRST_PAD_DEVICE + 1);
	CHECK(back.Slot == 1);
	CHECK_FALSE(back.Handle == second);
	CHECK_FALSE(actions.AssignDevice(second, 0));

	CHECK_FALSE(actions.DeactivateSlot(0));
	CHECK(actions.DeactivateSlot(1));
	CHECK(actions.Devices().At(FIRST_PAD_DEVICE + 1).Slot == NO_SLOT);
	bench.Tick();
	CHECK_FALSE(actions.Read(1, core::Name("Move")).Known);
}

TEST_CASE("a map change keeps what it did not touch", "[inputactions]") {
	Bench bench(
		R"({"name": "Walk", "bindings": ["keyboard/w"]}, {"name": "Run", "bindings": ["keyboard/r"]})"
	);
	bench.Key(KeyCode::W, true);
	bench.Key(KeyCode::R, true);
	bench.Tick();
	(void)bench.Heard();
	std::vector<MapIssue> issues;
	auto over = ParseMap(
		R"({"version": 1, "actions": [{"name": "Run", "bindings": ["keyboard/r", "keyboard/t"]},
			{"name": "Extra", "bindings": ["keyboard/w"]}]})",
		issues
	);
	const uint32_t revision = bench.Actions.MapRevision();
	REQUIRE(bench.Actions.SetLayer("script", 10, *over, issues));
	CHECK(bench.Actions.MapRevision() == revision + 1);
	REQUIRE(bench.Actions.SetLayer("script", 10, *over, issues));
	CHECK(bench.Actions.MapRevision() == revision + 1);
	bench.Tick();
	CHECK(bench.On("Walk"));
	// The changed one and the new one want a fresh press.
	CHECK_FALSE(bench.On("Run"));
	CHECK_FALSE(bench.On("Extra"));
	CHECK(bench.Heard() == "Run:Cancelled");
	bench.Key(KeyCode::R, false);
	bench.Key(KeyCode::R, true);
	bench.Tick();
	CHECK(bench.On("Run"));

	// Layers that do not fit together are refused and the old ones stay.
	auto bad = *over;
	bad.Actions[0].Contexts = {"Nowhere"};
	CHECK_FALSE(bench.Actions.SetLayer("bad", 11, bad, issues));
	CHECK(bench.Actions.Layer("bad") == nullptr);
	CHECK(bench.Actions.RemoveLayer("script"));
	CHECK_FALSE(bench.Actions.RemoveLayer("script"));
	bench.Tick();
	CHECK_FALSE(bench.Of("Extra").Known);
	size_t layers = 1;
	for (;; layers++)
		if (!bench.Actions.SetLayer(std::to_string(layers), 20, {}, issues)) break;
	CHECK(layers == MAXIMUM_LAYERS - 1);
}

TEST_CASE("rebinding captures one press, settles conflicts and never plays it", "[inputactions]") {
	Bench bench(
		R"({"name": "Use", "bindings": [{"id": "Key", "control": "keyboard/e"}, {"id": "Pad", "control": "gamepad/button/west"}]},
		   {"name": "Open", "bindings": [{"id": "Key", "control": "keyboard/u"}]},
		   {"name": "Fixed", "rebindable": false, "bindings": [{"id": "Key", "control": "keyboard/p"}]},
		   {"name": "Go", "type": "Vector2", "bindings": [
				{"id": "Keys", "up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
				{"id": "Stick", "control": "gamepad/stick/left"}]})"
	);
	InputActions &actions = bench.Actions;
	const RebindSession &session = actions.Slot(0)->Rebind;
	std::string reason;
	CHECK_FALSE(actions.BeginRebind(0, "Nothing", "", {}, reason));
	CHECK_FALSE(actions.BeginRebind(0, "Fixed", "", {}, reason));
	CHECK_FALSE(actions.BeginRebind(0, "Use", "Nothing", {}, reason));
	CHECK_FALSE(actions.BeginRebind(0, "Use", "Key", {.Part = 1}, reason));

	// A chord, and nothing plays meanwhile.
	bench.Key(KeyCode::U, true);
	bench.Tick();
	(void)bench.Heard();
	REQUIRE(actions.BeginRebind(0, "Use", "Key", {}, reason));
	CHECK(bench.Heard() == "Open:Cancelled");
	bench.Key(KeyCode::LeftControl, true);
	bench.Tick();
	CHECK(session.Phase == RebindPhase::Capturing);
	bench.Key(KeyCode::K, true);
	bench.Tick();
	CHECK(session.Phase == RebindPhase::Committed);
	bench.Tick(3);
	CHECK_FALSE(bench.On("Use"));
	CHECK(bench.Heard().empty());
	bench.Input.Down = {};
	bench.Feed();
	bench.Tick();
	bench.Key(KeyCode::K, true);
	bench.Tick();
	CHECK_FALSE(bench.On("Use"));
	bench.Input.Down = {};
	bench.Key(KeyCode::LeftControl, true);
	bench.Key(KeyCode::K, true);
	bench.Tick();
	CHECK(bench.On("Use"));
	bench.Input.Down = {};
	bench.Feed();
	bench.Tick();

	// A conflict waits for a decision. Swapping gives the other this one's old
	// control.
	const auto capture = [&](std::string_view action, std::string_view binding, KeyCode key) {
		REQUIRE(actions.BeginRebind(0, action, binding, {}, reason));
		bench.Tap(key);
		bench.Tick();
	};
	capture("Use", "Key", KeyCode::U);
	REQUIRE(session.Phase == RebindPhase::Conflicted);
	REQUIRE(session.Conflicts.size() == 1);
	CHECK(session.Conflicts[0].OtherAction == "Open");
	CHECK(actions.ResolveRebind(0, ConflictPolicy::Swap));
	CHECK(actions.Slot(0)->Profile.Find("Use", "Key")->Controls[0] == "keyboard/u");
	CHECK(actions.Slot(0)->Profile.Find("Open", "Key")->Controls[0] == "keyboard/k");
	CHECK_FALSE(actions.ResolveRebind(0, ConflictPolicy::Swap));

	capture("Open", "Key", KeyCode::U);
	CHECK(actions.ResolveRebind(0, ConflictPolicy::Replace));
	bench.Tick();
	bench.Key(KeyCode::U, true);
	bench.Tick();
	CHECK(bench.On("Open"));
	CHECK_FALSE(bench.On("Use"));
	bench.Key(KeyCode::U, false);
	capture("Use", "Key", KeyCode::U);
	CHECK(actions.ResolveRebind(0, ConflictPolicy::KeepBoth));
	bench.Tick();
	bench.Key(KeyCode::U, true);
	bench.Tick();
	CHECK(bench.On("Open"));
	CHECK(bench.On("Use"));
	bench.Key(KeyCode::U, false);

	// Escape, a modifier alone, a timeout, and a control that cannot fit.
	capture("Use", "Key", KeyCode::Escape);
	CHECK(session.Phase == RebindPhase::Cancelled);
	capture("Use", "Key", KeyCode::RightAlt);
	CHECK(session.Phase == RebindPhase::Committed);
	CHECK(actions.Slot(0)->Profile.Find("Use", "Key")->Controls[0] == "keyboard/rightalt");
	REQUIRE(actions.BeginRebind(0, "Use", "Key", {.TimeoutTicks = 5}, reason));
	bench.Tick(6);
	CHECK(session.Phase == RebindPhase::TimedOut);
	REQUIRE(actions.BeginRebind(0, "Use", "Key", {}, reason));
	CHECK(actions.CancelRebind(0));
	CHECK_FALSE(actions.CancelRebind(0));

	scene::ControllerSlot &pad = bench.Pads.Slots[0];
	pad.Connected = pad.Mapped = true;
	bench.Feed();
	REQUIRE(actions.BeginRebind(0, "Go", "Stick", {}, reason));
	bench.Tap(KeyCode::Q);
	pad.Buttons = 1;
	pad.Axes[2] = 0.4f;
	bench.Feed();
	bench.Tick();
	CHECK(session.Phase == RebindPhase::Capturing);
	pad.Axes[2] = 1.0f;
	bench.Feed();
	bench.Tick();
	// The camera's stick, which the default map reads.
	REQUIRE(session.Phase == RebindPhase::Conflicted);
	CHECK(session.Conflicts[0].OtherAction == "Look");
	CHECK(actions.ResolveRebind(0, ConflictPolicy::KeepBoth));
	CHECK(actions.Slot(0)->Profile.Find("Go", "Stick")->Controls[0] == "gamepad/stick/right");
	// One direction of a composite, leaving the others.
	REQUIRE(actions.BeginRebind(0, "Go", "Keys", {.Part = 2}, reason));
	bench.Tap(KeyCode::Q);
	bench.Tick();
	CHECK(
		actions.Slot(0)->Profile.Find("Go", "Keys")->Controls ==
		std::vector<std::string>{"keyboard/w", "keyboard/s", "keyboard/q", "keyboard/d"}
	);
	CHECK_FALSE(actions.SetBinding(0, {"Go", "Stick", {"keyboard/a"}, {}}, reason));
	CHECK(actions.SetBinding(0, {"Use", "Key", {"KEYBOARD/F"}, {}}, reason));
	CHECK(actions.Slot(0)->Profile.Find("Use", "Key")->Controls[0] == "keyboard/f");
}

TEST_CASE("toggling is honoured where the author allowed it", "[inputactions]") {
	Bench bench(
		R"({"name": "Crouch", "toggleable": true, "bindings": ["keyboard/c"]},
		   {"name": "Shoot", "bindings": ["keyboard/f"]})"
	);
	InputProfile profile;
	profile.Access.Toggles = {"Crouch", "Shoot"};
	CHECK(bench.Actions.SetProfile(0, profile));
	bench.Tick();
	(void)bench.Heard();
	bench.Tap(KeyCode::C);
	bench.Tap(KeyCode::F);
	bench.Tick(4);
	CHECK(bench.On("Crouch"));
	CHECK_FALSE(bench.On("Shoot"));
	bench.Actions.AdvanceFrame();
	CHECK(bench.On("Crouch"));
	bench.Tick();
	bench.Tap(KeyCode::C);
	bench.Tick(2);
	CHECK_FALSE(bench.On("Crouch"));
	CHECK(
		bench.Heard() ==
		"Crouch:Started Crouch:Performed Shoot:Started Shoot:Performed Shoot:Completed Crouch:Completed"
	);
	// Losing the context turns it off rather than leaving it on for ever.
	bench.Tap(KeyCode::C);
	bench.Tick();
	CHECK(bench.Actions.EnableContext(0, "Gameplay", false));
	bench.Tick();
	CHECK(bench.Actions.EnableContext(0, "Gameplay", true));
	bench.Tick();
	CHECK_FALSE(bench.On("Crouch"));
}

TEST_CASE("each player's own chord settings decide when a modifier counts", "[inputactions]") {
	// The same map and the same presses for two pads.
	Bench bench(
		R"({"name": "Special", "bindings": [{"control": "gamepad/button/east", "modifiers": ["gamepad/button/leftshoulder"]}]},
		   {"name": "Slow", "bindings": [{"control": "gamepad/button/north", "modifiers": ["gamepad/trigger/left"],
										  "interaction": {"type": "Hold", "ticks": 30}}]},
		   {"name": "Block", "bindings": ["gamepad/button/leftshoulder"]})"
	);
	InputActions &actions = bench.Actions;
	const auto rows = [&](const std::function<void(scene::ControllerSlot &)> &change) {
		for (size_t index = 0; index < 2; index++)
			change(bench.Pads.Slots[index]);
		bench.Feed();
	};
	const auto bit = [](scene::ControllerButton button) { return 1u << static_cast<uint32_t>(button); };
	const uint32_t east = bit(scene::ControllerButton::B);
	const uint32_t north = bit(scene::ControllerButton::Y);
	const uint32_t shoulder = bit(scene::ControllerButton::LeftShoulder);
	const auto press = [&](uint32_t buttons, bool down) {
		rows([&](scene::ControllerSlot &pad) {
			pad.Buttons =
				static_cast<decltype(pad.Buttons)>(down ? pad.Buttons | buttons : pad.Buttons & ~buttons);
		});
	};
	const auto on = [&](std::string_view name) {
		return std::pair(bench.Of(name, 0).Value.AsBoolean(), bench.Of(name, 1).Value.AsBoolean());
	};
	REQUIRE(actions.ActivateSlot(1));
	rows([](scene::ControllerSlot &pad) { pad.Connected = pad.Mapped = true; });
	REQUIRE(actions.AssignDevice(actions.Devices().At(FIRST_PAD_DEVICE).Handle, 0));
	REQUIRE(actions.AssignDevice(actions.Devices().At(FIRST_PAD_DEVICE + 1).Handle, 1));
	bench.Tick();
	const auto tap = [&](uint32_t buttons) {
		press(buttons, true);
		bench.Tick(2);
		press(buttons, false);
		bench.Tick();
	};
	using Both = std::pair<bool, bool>;

	SECTION("a tapped modifier stays for one chord") {
		InputProfile sticky;
		sticky.Access.StickyModifiers = true;
		REQUIRE(actions.SetProfile(1, sticky));
		bench.Tick();
		tap(shoulder);
		// A frame shows the tap itself, once.
		actions.AdvanceFrame();
		bench.Tick(200);
		CHECK(on("Block") == Both{false, false});
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, true});
		actions.AdvanceFrame();
		CHECK(on("Special") == Both{false, true});
		bench.Tick(60);
		CHECK(on("Special") == Both{false, true});
		press(east, false);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
		press(east, false);

		// A second tap takes it back, and a chord pressed the usual way leaves none.
		tap(shoulder);
		tap(shoulder);
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
		press(east, false);
		press(shoulder, true);
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{true, true});
		press(east, false);
		press(shoulder, false);
		bench.Tick();
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
		press(east, false);

		// Losing the device or the focus lets go of it too.
		tap(shoulder);
		bench.Input.Focused = false;
		bench.Feed();
		bench.Input.Focused = true;
		bench.Feed();
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
	}
	SECTION("a modifier let go early counts for its time and for the whole chord") {
		InputProfile early;
		early.Access.ChordSeconds = 0.2f;
		REQUIRE(actions.SetProfile(0, early));
		bench.Tick();
		// Twelve ticks are 0.2 s. The tick after them is late.
		for (const int wait : {11, 12}) {
			INFO("ticks " << wait);
			press(shoulder, true);
			bench.Tick();
			press(shoulder, false);
			bench.Tick(1 + wait);
			press(east, true);
			bench.Tick();
			CHECK(on("Special") == Both{wait < 12, false});
			bench.Tick(40);
			CHECK(on("Special") == Both{wait < 12, false});
			press(east, false);
			bench.Tick();
			CHECK(on("Special") == Both{false, false});
			press(east, true);
			bench.Tick();
			CHECK(on("Special") == Both{false, false});
			press(east, false);
			bench.Tick();
		}
		// A trigger is a modifier as well, and a hold as long as any other is reached.
		rows([](scene::ControllerSlot &pad) { pad.Axes[4] = 1.0f; });
		bench.Tick();
		rows([](scene::ControllerSlot &pad) { pad.Axes[4] = 0.0f; });
		bench.Tick(3);
		press(north, true);
		bench.Tick(29);
		CHECK(on("Slow") == Both{false, false});
		bench.Tick(5);
		CHECK(on("Slow") == Both{true, false});
		press(north, false);
		bench.Tick();

		// The context goes while the chord is on, and nothing of it is left over.
		press(shoulder, true);
		bench.Tick();
		press(shoulder, false);
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{true, false});
		REQUIRE(actions.EnableContext(0, "Gameplay", false));
		bench.Tick();
		press(east, false);
		REQUIRE(actions.EnableContext(0, "Gameplay", true));
		bench.Tick(2);
		press(east, true);
		bench.Tick();
		CHECK(on("Special") == Both{false, false});
	}
}

TEST_CASE("an exact binding hears a modifier that was let go early", "[inputactions]") {
	Bench bench(
		R"({"name": "Save", "bindings": [{"control": "keyboard/s", "modifiers": ["keyboard/leftcontrol"]}]},
		   {"name": "Back", "bindings": [{"control": "keyboard/s", "exact": true}]})"
	);
	InputProfile profile;
	profile.Access.ChordSeconds = 0.1f;
	REQUIRE(bench.Actions.SetProfile(0, profile));
	bench.Tick();
	(void)bench.Heard();
	bench.Tap(KeyCode::LeftControl);
	bench.Tick();
	bench.Key(KeyCode::S, true);
	// Past the time, the chord still has the key.
	bench.Tick(30);
	bench.Key(KeyCode::S, false);
	bench.Tick(2);
	CHECK(bench.Heard() == "Save:Started Save:Performed Save:Completed");
	bench.Tap(KeyCode::S);
	bench.Tick(2);
	CHECK(bench.Heard() == "Back:Started Back:Performed Back:Completed");
	// Nobody pressing anything, it has gone quiet again.
	bench.Tap(KeyCode::LeftControl);
	bench.Tick(20);
	const uint64_t passes = bench.Actions.Counters().Passes;
	bench.Tick(20);
	CHECK(bench.Actions.Counters().Passes == passes);
}

TEST_CASE("an authored context is a one-handed scheme each player may have", "[inputactions]") {
	// Another action holds the other keys, in a context that takes them first.
	Bench bench(
		R"({"name": "OneHandWalk", "type": "Vector2", "contexts": ["OneHanded"], "bindings": [
			   {"scheme": "OneHanded", "up": "keyboard/i", "down": "keyboard/k", "left": "keyboard/j", "right": "keyboard/l"}]},
		   {"name": "Walk", "type": "Vector2", "bindings": [
			   {"up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
			   {"action": "OneHandWalk"}]},
		   {"name": "Kick", "bindings": ["keyboard/k"]})",
		R"({"name": "Gameplay", "active": true}, {"name": "OneHanded", "priority": 5})"
	);
	bench.Key(KeyCode::K, true);
	bench.Tick();
	CHECK(bench.On("Kick"));
	CHECK(bench.Of("Walk").Value.Magnitude() == 0.0f);
	bench.Key(KeyCode::K, false);
	bench.Tick();
	REQUIRE(bench.Actions.EnableContext(0, "OneHanded", true));
	bench.Tick();
	bench.Key(KeyCode::K, true);
	bench.Tick();
	CHECK_FALSE(bench.On("Kick"));
	CHECK(bench.Of("Walk").Value.AsVector2() == core::Vector2{0.0f, -1.0f});
}

TEST_CASE("a quiet player costs no evaluation", "[inputactions]") {
	Bench bench;
	bench.Key(KeyCode::W, true);
	bench.Tick(3);
	const uint64_t passes = bench.Actions.Counters().Passes;
	bench.Feed();
	bench.Tick(100);
	CHECK(bench.Actions.Counters().Passes == passes);
	CHECK(bench.Of("Move").Value.AsVector2().Y == 1.0f);
	bench.Actions.SetTracing(true);
	bench.Key(KeyCode::W, false);
	bench.Tick();
	// The letter and its place on the board.
	CHECK(bench.Actions.TraceWritten() == 2);
	CHECK(bench.Actions.Trace()[0].Bound);
	CHECK_FALSE(bench.Actions.Trace()[1].Bound);
	bench.Actions.SetTracing(false);
	CHECK(bench.Actions.Trace().empty());
}

TEST_CASE("two sources of one write share a keyboard and neither lets go for the other", "[inputactions]") {
	Bench bench(
		R"({"name": "A", "bindings": ["keyboard/a"]}, {"name": "B", "bindings": ["keyboard/b"]},
		   {"name": "Charge", "bindings": [{"control": "keyboard/c", "interaction": "Release"}]},
		   {"name": "Shoot", "bindings": ["mouse/button/primary"]},
		   {"name": "Turn", "type": "Vector2", "bindings": ["mouse/delta"]})"
	);
	const DeviceRegistry person;
	const DeviceRegistry automation;
	std::array<std::vector<PhysicalEvent>, MAXIMUM_INPUT_SOURCES> events;
	std::array<uint64_t, MAXIMUM_INPUT_SOURCES> sequence{};
	const auto says = [&](size_t source, KeyCode key, PhysicalEventKind kind) {
		PhysicalEvent event;
		event.Sequence = ++sequence[source];
		event.Device = person.At(KEYBOARD_DEVICE).Handle;
		event.Control = KeyControl(key);
		event.Kind = kind;
		event.Value = ActionValue::Of(kind == PhysicalEventKind::Press);
		events[source].push_back(event);
	};
	const auto write = [&](std::initializer_list<KeyCode> down) {
		bench.Input.Down = {};
		for (const KeyCode key : down)
			bench.Input.Down.Set(key, true);
		HostInput host;
		host.Input = &bench.Input;
		host.Controllers = &bench.Pads;
		host.Sources = {InputSource{&person, events[0]}, InputSource{&automation, events[1]}};
		host.PresentSeconds = bench.Elapsed;
		bench.Actions.Feed(host);
		// A frame may be written twice, and the second time says nothing new.
		bench.Actions.Feed(host);
		for (auto &list : events)
			list.clear();
		bench.Tick();
	};
	using enum PhysicalEventKind;

	// The numbers of the two overlap, and both are heard.
	for (int filler = 0; filler < 5; filler++) {
		says(0, KeyCode::Z, Press);
		says(0, KeyCode::Z, Release);
	}
	says(0, KeyCode::A, Press);
	says(1, KeyCode::B, Press);
	says(1, KeyCode::B, Release);
	write({KeyCode::A});
	CHECK(bench.Heard() == "A:Started A:Performed B:Started B:Performed B:Completed");

	// Automation presses what the person holds, and lets go of it.
	says(1, KeyCode::A, Press);
	write({KeyCode::A});
	says(1, KeyCode::A, Release);
	write({KeyCode::A});
	CHECK(bench.Heard().empty());
	CHECK(bench.On("A"));

	// The other way round, and the last one to let go completes it.
	says(1, KeyCode::A, Press);
	write({KeyCode::A});
	says(0, KeyCode::A, Release);
	write({KeyCode::A});
	CHECK(bench.Heard().empty());
	says(1, KeyCode::A, Release);
	write({});
	CHECK(bench.Heard() == "A:Completed");

	const auto stops = [&](size_t source, uint8_t device = KEYBOARD_DEVICE) {
		PhysicalEvent stop;
		stop.Sequence = ++sequence[source];
		stop.Device = person.At(device).Handle;
		stop.Kind = Cancel;
		events[source].push_back(stop);
	};
	// Either source stops while both hold A and it alone holds B and C. A stays on
	// with nothing said, and neither B nor the charge reads as let go.
	for (const size_t stopping : {size_t{0}, size_t{1}}) {
		CAPTURE(stopping);
		const size_t other = 1 - stopping;
		says(stopping, KeyCode::A, Press);
		says(stopping, KeyCode::B, Press);
		says(stopping, KeyCode::C, Press);
		says(other, KeyCode::A, Press);
		write({KeyCode::A, KeyCode::B, KeyCode::C});
		(void)bench.Heard();
		stops(stopping);
		write({KeyCode::A});
		CHECK(bench.Heard() == "B:Cancelled Charge:Cancelled");
		CHECK(bench.On("A"));
		bench.Tick(3);
		CHECK(bench.Heard().empty());
		// Now nobody else holds it.
		stops(other);
		write({});
		CHECK(bench.Heard() == "A:Cancelled");
		CHECK_FALSE(bench.On("Charge"));
		bench.Tick(3);
		CHECK(bench.Heard().empty());
	}

	// A cancel of one key leaves the source's others down, and says nothing of a key the
	// other source holds too.
	for (const size_t stopping : {size_t{0}, size_t{1}}) {
		CAPTURE(stopping);
		says(stopping, KeyCode::A, Press);
		says(stopping, KeyCode::B, Press);
		says(1 - stopping, KeyCode::A, Press);
		write({KeyCode::A, KeyCode::B});
		(void)bench.Heard();
		says(stopping, KeyCode::A, Cancel);
		write({KeyCode::A, KeyCode::B});
		CHECK(bench.Heard().empty());
		says(stopping, KeyCode::B, Cancel);
		write({KeyCode::A});
		CHECK(bench.Heard() == "B:Cancelled");
		says(1 - stopping, KeyCode::A, Cancel);
		write({});
		CHECK(bench.Heard() == "A:Cancelled");
	}

	// A normal release still is one.
	says(1, KeyCode::C, Press);
	write({KeyCode::C});
	says(1, KeyCode::C, Release);
	write({});
	// Letting go is what performs it, for one tick.
	bench.Tick();
	CHECK(bench.Heard() == "Charge:Started Charge:Performed Charge:Completed");

	// A press and a stop inside one write.
	says(1, KeyCode::B, Press);
	stops(1);
	write({});
	CHECK(bench.Heard() == "B:Started B:Performed B:Cancelled");

	// A mouse button goes the same way.
	PhysicalEvent button;
	button.Sequence = ++sequence[1];
	button.Device = person.At(MOUSE_DEVICE).Handle;
	button.Control = FindControl("mouse/button/primary");
	button.Kind = Press;
	button.Value = ActionValue::Of(true);
	events[1].push_back(button);
	bench.Input.Buttons = 1;
	write({});
	bench.Input.Buttons = 0;
	stops(1, MOUSE_DEVICE);
	write({});
	CHECK(bench.Heard() == "Shoot:Started Shoot:Performed Shoot:Cancelled");

	// A second tick of one frame reads the rows with no source named, and nobody has
	// left. A real write without the source means it has.
	says(0, KeyCode::A, Press);
	says(1, KeyCode::A, Press);
	says(1, KeyCode::C, Press);
	write({KeyCode::A, KeyCode::C});
	(void)bench.Heard();
	HostInput again;
	again.Input = &bench.Input;
	again.Controllers = &bench.Pads;
	again.PresentSeconds = bench.Elapsed;
	bench.Actions.Feed(again);
	bench.Tick();
	CHECK(bench.Heard().empty());
	says(1, KeyCode::A, Release);
	write({KeyCode::A, KeyCode::C});
	CHECK(bench.Heard().empty());
	bench.Input.Down.Set(KeyCode::C, false);
	again.Sources[0].Devices = &person;
	bench.Actions.Feed(again);
	bench.Tick();
	CHECK(bench.Heard() == "Charge:Cancelled");
	CHECK(bench.On("A"));

	// The window goes, and both let go once.
	says(1, KeyCode::B, Press);
	write({KeyCode::A, KeyCode::B});
	(void)bench.Heard();
	bench.Input.Focused = false;
	write({});
	CHECK(bench.Heard() == "A:Cancelled B:Cancelled");
	bench.Input.Focused = true;

	// Motion of both adds up.
	for (size_t source = 0; source < events.size(); source++) {
		PhysicalEvent motion;
		motion.Sequence = ++sequence[source];
		motion.Device = person.At(MOUSE_DEVICE).Handle;
		motion.Control = FindControl("mouse/delta");
		motion.Kind = Motion;
		motion.Value = ActionValue::Of(core::Vector2{2.0f, 1.0f});
		events[source].push_back(motion);
	}
	write({});
	CHECK(bench.Of("Turn").Value.AsVector2() == core::Vector2{4.0f, 2.0f});
}
