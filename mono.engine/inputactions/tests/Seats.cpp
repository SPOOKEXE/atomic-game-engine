// Whose a pad is: the map's join action, and the player it had when the game last ran.

#include "PadBench.hpp"

#include <engine/inputactions/InputActions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.inputactions.seats")
TEST_DEPENDS("engine.inputactions.evaluate")

using namespace engine;
using namespace engine::inputactions;

namespace {
	constexpr uint16_t MAKER = 0x045e;
	constexpr uint16_t MODEL = 0x0b13;
	constexpr uint16_t OTHER = 0x02ea;

	struct Couch : PadBench {
		DeviceHandle Pad(uint8_t place, uint16_t product = MODEL, uint64_t fingerprint = 0) {
			DeviceRecord record;
			record.Kind = DeviceKind::Gamepad;
			record.Vendor = MAKER;
			record.Product = product;
			record.Fingerprint = fingerprint;
			const DeviceHandle handle =
				Adapter.ConnectAt(static_cast<uint8_t>(FIRST_PAD_DEVICE + place), std::move(record));
			Rows.Slots[place].Connected = Rows.Slots[place].Mapped = true;
			Feed();
			Tick();
			return handle;
		}
		// One end of a press, which the row says as well.
		void Button(DeviceHandle pad, std::string_view control, bool down) {
			const auto button = static_cast<uint8_t>(scene::ControllerButton::Start);
			auto &held = Rows.Slots[pad.Index - FIRST_PAD_DEVICE].Buttons;
			held = down ? held | (1u << button) : held & ~(1u << button);
			Events.push_back(
				{0,
				 ++Sequence,
				 pad,
				 FindControl(control),
				 down ? PhysicalEventKind::Press : PhysicalEventKind::Release,
				 EventOrigin::Hardware,
				 ActionValue::Of(down)}
			);
			Feed();
			Tick();
		}
		// From one: the player a pad has, or zero for nobody.
		int PlayerOf(DeviceHandle pad) const {
			const DeviceRecord *record = Actions.Devices().Find(pad);
			REQUIRE(record != nullptr);
			return record->Slot == NO_SLOT ? 0 : record->Slot + 1;
		}
		size_t Players() const {
			size_t count = 0;
			for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++)
				count += Actions.Slot(slot) != nullptr;
			return count;
		}
		void Map(std::string_view join) {
			std::vector<MapIssue> issues;
			auto map = ParseMap(
				std::string(R"({"version": 1, "name": "Couch", )") + std::string(join) +
					R"("actions": [{"name": "Ready", "bindings": ["gamepad/button/start", "keyboard/f1"]},
					{"name": "Hit", "bindings": ["gamepad/button/start", "gamepad/button/west"]}]})",
				issues
			);
			REQUIRE(map.has_value());
			REQUIRE(Actions.SetLayer("game", 0, std::move(*map), issues));
		}
		// How often an action performed for a player since the last call.
		int Performed(uint8_t slot, std::string_view action) {
			int count = 0;
			const auto &all = Actions.Transitions();
			for (; Read < all.Written; Read++)
				count += all.At(Read).Kind == TransitionKind::Performed && all.At(Read).Slot == slot &&
						 all.At(Read).Action.Text() == action;
			return count;
		}
		uint64_t Read = 0;
	};
}

TEST_CASE("a pad joins by the map's own action, and that press does nothing else", "[inputactions]") {
	Couch couch;
	const DeviceHandle first = couch.Pad(0);
	const DeviceHandle second = couch.Pad(1);
	// Without a rule every pad is the one player's.
	CHECK(couch.PlayerOf(second) == 1);

	// With one, that player keeps the pad in use and the other waits.
	couch.Press(second, "gamepad/button/west");
	couch.Map(R"("join": {"action": "Ready", "players": 3}, )");
	couch.Tick();
	CHECK(couch.PlayerOf(first) == 0);
	CHECK(couch.PlayerOf(second) == 1);

	couch.Press(first, "gamepad/button/west");
	couch.Tick(2);
	CHECK(couch.Players() == 1);
	(void)couch.Performed(1, "Hit");
	couch.Button(first, "gamepad/button/start", true);
	couch.Tick(3);
	CHECK(couch.Players() == 2);
	CHECK(couch.PlayerOf(first) == 2);
	CHECK(couch.Performed(1, "Hit") == 0);
	couch.Button(first, "gamepad/button/start", false);
	CHECK(couch.Performed(1, "Hit") == 0);
	couch.Press(first, "gamepad/button/start");
	CHECK(couch.Performed(1, "Hit") == 1);
	// On a pad with a player the action is one like any other.
	couch.Press(second, "gamepad/button/start");
	couch.Tick(2);
	CHECK(couch.Players() == 2);

	// The rule says how many there may be.
	const DeviceHandle third = couch.Pad(2);
	const DeviceHandle fourth = couch.Pad(3);
	couch.Press(third, "gamepad/button/start");
	couch.Press(fourth, "gamepad/button/start");
	couch.Tick(2);
	CHECK(couch.PlayerOf(third) == 3);
	CHECK(couch.PlayerOf(fourth) == 0);

	// Who leaves may join again, and unplugging a pad is not leaving.
	REQUIRE(couch.Actions.DeactivateSlot(1));
	couch.Tick();
	CHECK(couch.PlayerOf(first) == 0);
	couch.Press(first, "gamepad/button/start");
	couch.Tick(2);
	CHECK(couch.PlayerOf(first) == 2);
	couch.Unplug(first);
	couch.Tick();
	CHECK(couch.Players() == 3);
	CHECK(couch.PlayerOf(couch.Pad(0)) == 2);

	// The rule went with its map, and the pad nobody decided about has a player again
	// only when there is one alone.
	couch.Map("");
	couch.Tick();
	CHECK(couch.PlayerOf(fourth) == 0);
}

TEST_CASE("the first player may be at the keyboard, with every pad waiting", "[inputactions]") {
	Couch couch;
	const DeviceHandle early = couch.Pad(0);
	couch.Map(R"("join": {"action": "Ready", "firstPadWaits": true}, )");
	couch.Tick();
	CHECK(couch.PlayerOf(early) == 0);
	const DeviceHandle late = couch.Pad(1);
	CHECK(couch.PlayerOf(late) == 0);
	couch.Press(late, "gamepad/button/start");
	couch.Tick(2);
	CHECK(couch.PlayerOf(late) == 2);
	// Once the rule is gone, whom nobody decided about follows the old one.
	REQUIRE(couch.Actions.DeactivateSlot(1));
	couch.Map("");
	couch.Tick();
	CHECK(couch.PlayerOf(early) == 1);
	CHECK(couch.PlayerOf(late) == 0);
}

TEST_CASE("a pad has the player it had when the game last ran", "[inputactions]") {
	std::vector<PadSeat> kept;
	const auto run = [&kept](auto &&play) {
		Couch couch;
		couch.Actions.SetSeats(kept);
		play(couch);
		kept = couch.Actions.Seats();
	};
	// A game that assigns by itself. What it never said is not remembered.
	run([](Couch &couch) {
		const DeviceHandle first = couch.Pad(0, MODEL, 11);
		const DeviceHandle second = couch.Pad(1, MODEL, 22);
		CHECK(couch.Actions.Seats().empty());
		REQUIRE(couch.Actions.ActivateSlot(1));
		REQUIRE(couch.Actions.AssignDevice(second, 1));
		CHECK(couch.PlayerOf(first) == 1);
	});
	REQUIRE(kept == std::vector<PadSeat>{{22, "045e:0b13", 1}});
	// The other way round, and told apart although they are of one model. The player is
	// the game's to add.
	run([](Couch &couch) {
		const DeviceHandle second = couch.Pad(0, MODEL, 22);
		const DeviceHandle first = couch.Pad(1, MODEL, 11);
		CHECK(couch.PlayerOf(second) == 1);
		REQUIRE(couch.Actions.ActivateSlot(1));
		CHECK(couch.PlayerOf(second) == 2);
		CHECK(couch.PlayerOf(first) == 1);
		// Plugged in after its player came.
		couch.Unplug(second);
		couch.Tick();
		CHECK(couch.PlayerOf(couch.Pad(3, MODEL, 22)) == 2);
	});
	// Another person sits down first: the pad nobody touched is not theirs as well.
	run([](Couch &couch) {
		const DeviceHandle absent = couch.Pad(0, MODEL, 22);
		const DeviceHandle fresh = couch.Pad(1, OTHER, 33);
		REQUIRE(couch.Actions.ActivateSlot(1));
		CHECK(couch.PlayerOf(absent) == 2);
		REQUIRE(couch.Actions.AssignDevice(fresh, 1));
		CHECK(couch.PlayerOf(absent) == 0);
	});
	CHECK(kept == std::vector<PadSeat>{{33, "045e:02ea", 1}});

	// With a join rule: who presses is who they were, whatever the order.
	kept.clear();
	constexpr std::string_view JOIN = R"("join": {"action": "Ready", "players": 4}, )";
	run([JOIN](Couch &couch) {
		couch.Map(JOIN);
		(void)couch.Pad(0, MODEL, 11);
		couch.Press(couch.Pad(1, MODEL, 22), "gamepad/button/start");
		couch.Press(couch.Pad(2, MODEL, 33), "gamepad/button/start");
		couch.Tick(2);
		CHECK(couch.Players() == 3);
	});
	run([JOIN](Couch &couch) {
		couch.Map(JOIN);
		const DeviceHandle third = couch.Pad(0, MODEL, 33);
		// Alone it is the first player's, until a pad comes that was nobody else's.
		CHECK(couch.PlayerOf(third) == 1);
		const DeviceHandle first = couch.Pad(1, MODEL, 11);
		CHECK(couch.PlayerOf(first) == 1);
		CHECK(couch.PlayerOf(third) == 0);
		couch.Press(third, "gamepad/button/start");
		couch.Tick(2);
		CHECK(couch.PlayerOf(third) == 3);
		// Given to nobody by the game, which forgets it.
		REQUIRE(couch.Actions.AssignDevice(third, NO_SLOT));
	});
	CHECK(kept == std::vector<PadSeat>{{22, "045e:0b13", 1}});
}

TEST_CASE("pads that say nothing of themselves share their seats", "[inputactions]") {
	Couch couch;
	couch.Actions.SetSeats({{0, "045e:0b13", 1}, {0, "045e:0b13", 2}, {0, "Pad!", 1}, {7, "", 9}});
	CHECK(couch.Actions.Seats().size() == 2);
	REQUIRE(couch.Actions.ActivateSlot(1));
	REQUIRE(couch.Actions.ActivateSlot(2));
	// One each, in the order they come, and the third has no seat.
	CHECK(couch.PlayerOf(couch.Pad(0)) == 2);
	const DeviceHandle second = couch.Pad(1);
	CHECK(couch.PlayerOf(second) == 3);
	CHECK(couch.PlayerOf(couch.Pad(2)) == 0);
	// A player who is removed takes their seat along.
	REQUIRE(couch.Actions.DeactivateSlot(2));
	CHECK(couch.Actions.Seats() == std::vector<PadSeat>{{0, "045e:0b13", 1}});
	CHECK(couch.PlayerOf(second) == 0);
	// A row without an adapter has nothing to know it by.
	Couch plain;
	plain.Rows.Slots[0].Connected = plain.Rows.Slots[0].Mapped = true;
	plain.Feed();
	plain.Tick();
	REQUIRE(plain.Actions.ActivateSlot(1));
	REQUIRE(plain.Actions.AssignDevice(plain.Actions.Devices().At(FIRST_PAD_DEVICE).Handle, 1));
	CHECK(plain.Actions.Seats().empty());
}
