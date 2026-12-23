#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.inputactions.rumble")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine;
using namespace engine::inputactions;
using Catch::Approx;

namespace {
	// A host with an adapter's pads, whose events are written by hand.
	struct Bench {
		InputActions Actions;
		scene::InputState Input;
		scene::ControllerState Rows;
		DeviceRegistry Adapter;
		std::vector<PhysicalEvent> Events;
		uint64_t Sequence = 0;
		double Elapsed = 0.0;

		DeviceHandle Plug(uint8_t pad, uint16_t motors) {
			DeviceRecord record;
			record.Kind = DeviceKind::Gamepad;
			record.Capabilities = motors;
			record.DisplayName = "Pad " + std::to_string(pad);
			const DeviceHandle handle =
				Adapter.ConnectAt(static_cast<uint8_t>(FIRST_PAD_DEVICE + pad), std::move(record));
			Rows.Slots[pad].Connected = Rows.Slots[pad].Mapped = true;
			Feed();
			return handle;
		}
		void Unplug(DeviceHandle handle) {
			(void)Adapter.Disconnect(handle);
			Rows.Slots[handle.Index - FIRST_PAD_DEVICE] = {};
			Feed();
		}
		void Press(DeviceHandle device, std::string_view control) {
			for (const auto kind : {PhysicalEventKind::Press, PhysicalEventKind::Release})
				Events.push_back(
					{0,
					 ++Sequence,
					 device,
					 FindControl(control),
					 kind,
					 EventOrigin::Hardware,
					 ActionValue::Of(kind == PhysicalEventKind::Press)}
				);
			Feed();
			Tick();
		}
		void Feed() {
			HostInput host;
			host.Input = &Input;
			host.Controllers = &Rows;
			host.Sources[0].Devices = &Adapter;
			host.Sources[0].Events = Events;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
			Events.clear();
		}
		void Tick(int count = 1) {
			for (int tick = 0; tick < count; tick++) {
				Elapsed += 1.0 / 60.0;
				Actions.AdvanceTick(Elapsed);
			}
		}
		RumbleLevels Of(size_t pad) const {
			return Actions.Rumble().Pads[pad];
		}
	};

	constexpr auto MOTORS = static_cast<uint16_t>(DeviceCapability::Rumble);
	constexpr auto TRIGGERS =
		static_cast<uint16_t>(MOTORS | static_cast<uint16_t>(DeviceCapability::TriggerRumble));
}

TEST_CASE(
	"effects mix by the strongest, end in time and follow the player's own strength", "[inputactions]"
) {
	Bench bench;
	const DeviceHandle pad = bench.Plug(1, TRIGGERS);
	bench.Tick();
	bench.Press(pad, "gamepad/button/south");

	REQUIRE(bench.Actions.PlayRumble(0, {{0.4f, 0.9f}, 0.5f}) != 0);
	const uint64_t heavy = bench.Actions.PlayRumble(0, {{0.8f, 0.1f, 0.0f, 0.6f}, 5000.0f});
	REQUIRE(heavy != 0);
	CHECK(bench.Of(1) == RumbleLevels{0.8f, 0.9f, 0.0f, 0.6f});
	CHECK_FALSE(bench.Of(0).Any());
	bench.Tick(31);
	CHECK(bench.Of(1) == RumbleLevels{0.8f, 0.1f, 0.0f, 0.6f});

	// The player's setting is read while it plays.
	InputProfile profile = bench.Actions.Slot(0)->Profile;
	profile.Access.RumbleStrength = 0.5f;
	REQUIRE(bench.Actions.SetProfile(0, profile));
	CHECK(bench.Of(1).Low == Approx(0.4f));
	profile.Access.RumbleStrength = -3.0f;
	REQUIRE(bench.Actions.SetProfile(0, profile));
	CHECK_FALSE(bench.Of(1).Any());
	profile.Access.RumbleStrength = std::numeric_limits<float>::quiet_NaN();
	REQUIRE(bench.Actions.SetProfile(0, profile));
	CHECK(bench.Of(1).Low == 0.8f);

	// However long was asked for, five seconds is the end.
	bench.Tick(260);
	CHECK(bench.Of(1).Any());
	bench.Tick(12);
	CHECK_FALSE(bench.Of(1).Any());
	CHECK_FALSE(bench.Actions.StopRumble(heavy));

	// Numbers that are none, and nothing asked for.
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	CHECK(bench.Actions.PlayRumble(0, {{NONE, -1.0f}, 1.0f}) == 0);
	CHECK(bench.Actions.PlayRumble(0, {{1.0f}, NONE}) == 0);
	CHECK(bench.Actions.PlayRumble(0, {{1.0f}, 0.0f}) == 0);
	CHECK(bench.Actions.PlayRumble(5, {{1.0f}, 1.0f}) == 0);

	// One more than fit takes the place of the first to end.
	std::vector<uint64_t> tokens;
	for (size_t index = 0; index <= MAXIMUM_RUMBLES; index++)
		tokens.push_back(bench.Actions.PlayRumble(0, {{0.1f}, index == 3 ? 0.5f : 1.0f}));
	CHECK(bench.Actions.Counters().OverLimit == 1);
	CHECK_FALSE(bench.Actions.StopRumble(tokens[3]));
	CHECK(bench.Actions.StopRumble(tokens[0]));
	bench.Actions.StopRumbles(0);
	CHECK_FALSE(bench.Of(1).Any());
}

TEST_CASE(
	"a pad rumbles for the player who uses it, and stops with whatever it belongs to", "[inputactions]"
) {
	Bench bench;
	const DeviceHandle first = bench.Plug(0, MOTORS);
	const DeviceHandle second = bench.Plug(3, MOTORS);
	const DeviceHandle still = bench.Plug(5, 0);
	bench.Tick();
	const RumbleEffect effect{{1.0f}, 4.0f};
	const auto play = [&] { return bench.Actions.PlayRumble(0, effect); };

	// Nobody has touched a pad, then one, then the other, then the keyboard.
	CHECK(play() == 0);
	bench.Press(first, "gamepad/button/south");
	CHECK(play() != 0);
	CHECK(bench.Of(0).Any());
	bench.Press(second, "gamepad/button/south");
	CHECK(play() != 0);
	CHECK(bench.Of(3).Any());
	bench.Press(still, "gamepad/button/south");
	CHECK(play() == 0);
	bench.Press(bench.Actions.Devices().At(KEYBOARD_DEVICE).Handle, "keyboard/e");
	CHECK(play() == 0);
	CHECK(bench.Actions.PlayRumble(0, effect, first) != 0);
	CHECK(bench.Actions.PlayRumble(0, effect, still) == 0);

	// Unplugged at once, and a pad that comes back does not go on with it.
	bench.Unplug(first);
	CHECK_FALSE(bench.Of(0).Any());
	const DeviceHandle again = bench.Plug(0, MOTORS);
	bench.Tick();
	CHECK_FALSE(bench.Of(0).Any());
	CHECK(bench.Actions.PlayRumble(0, effect, first) == 0);

	// Another player's now.
	REQUIRE(bench.Actions.ActivateSlot(1));
	REQUIRE(bench.Actions.AssignDevice(second, 1));
	CHECK_FALSE(bench.Of(3).Any());
	CHECK(bench.Actions.PlayRumble(0, effect, second) == 0);
	REQUIRE(bench.Actions.PlayRumble(1, effect, second) != 0);
	REQUIRE(bench.Actions.PlayRumble(0, effect, again) != 0);
	bench.Actions.StopRumbles(0);
	CHECK_FALSE(bench.Of(0).Any());
	CHECK(bench.Of(3).Any());
	REQUIRE(bench.Actions.DeactivateSlot(1));
	CHECK_FALSE(bench.Of(3).Any());

	// An owner that ends, and the window's focus.
	REQUIRE(bench.Actions.PlayRumble(0, effect, again, 77) != 0);
	bench.Actions.ReleaseOwner(78);
	CHECK(bench.Of(0).Any());
	bench.Actions.ReleaseOwner(77);
	CHECK_FALSE(bench.Of(0).Any());
	REQUIRE(bench.Actions.PlayRumble(0, effect, again) != 0);
	bench.Input.Focused = false;
	bench.Feed();
	CHECK_FALSE(bench.Of(0).Any());
	bench.Input.Focused = true;
	bench.Feed();
	bench.Tick();
	CHECK_FALSE(bench.Of(0).Any());

	// A world put back to before the effect does not wait for the time again.
	REQUIRE(bench.Actions.PlayRumble(0, effect, again) != 0);
	bench.Elapsed = 0.0;
	bench.Tick();
	CHECK_FALSE(bench.Of(0).Any());
}
