// The controls a map puts on a touch screen: their rows, where a screen has them, which
// finger has which, and the gestures of the fingers that have none.

#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/TouchLayout.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.inputactions.touch")
TEST_DEPENDS("engine.inputactions.evaluate")
TEST_DEPENDS("engine.inputactions.map")

using namespace engine;
using namespace engine::inputactions;
using Catch::Approx;
using core::Vector2;
using scene::TouchEventKind;

namespace {
	constexpr std::string_view SHOOTER = R"({"version": 1, "name": "Shooter",
		"contexts": [{"name": "Gameplay", "active": true}, {"name": "Car", "priority": 5, "active": false}],
		"actions": [
			{"name": "Fire", "bindings": ["keyboard/f"]},
			{"name": "Honk", "contexts": ["Car"], "bindings": ["keyboard/h"]},
			{"name": "Poke", "bindings": ["touch/tap"]},
			{"name": "Lift", "bindings": ["touch/hold"]},
			{"name": "Dodge", "bindings": ["touch/swipe/left"]},
			{"name": "Duck", "bindings": ["touch/swipe/down"]},
			{"name": "Aim", "type": "Vector2", "aggregation": "Sum", "bindings": ["touch/drag"]},
			{"name": "Shove", "type": "Vector2", "aggregation": "Sum", "bindings": ["touch/pan"]},
			{"name": "Spread", "type": "Scalar", "aggregation": "Sum", "bindings": ["touch/pinch"]},
			{"name": "Turn", "type": "Scalar", "aggregation": "Sum", "bindings": ["touch/rotate"]}],
		"touch": [
			{"name": "Fire", "action": "Fire", "label": "Fire", "anchor": [1, 0], "offset": [-100, 100], "size": 60},
			{"name": "Honk", "action": "Honk", "anchor": [1, 0], "offset": [-200, 100], "size": 60},
			{"name": "Free", "anchor": [0.5, 0], "offset": [0, 40], "size": 30}]})";

	MapDefinition Parse(std::string_view source, size_t warnings = 0) {
		std::vector<MapIssue> issues;
		auto map = ParseMap(source, issues);
		for (const MapIssue &issue : issues)
			UNSCOPED_INFO(issue.Where << ": " << issue.Message);
		REQUIRE(map.has_value());
		CHECK(issues.size() == warnings);
		return std::move(*map);
	}

	const TouchControlDefinition &RowOf(const MapDefinition &map, std::string_view name) {
		const auto found = std::ranges::find(map.Touch, name, &TouchControlDefinition::Name);
		REQUIRE(found != map.Touch.end());
		return *found;
	}

	// A phone on its side with a touch screen, whose fingers are written by hand.
	struct Phone {
		InputActions Actions;
		scene::InputState Input;
		scene::TouchState Touches;
		TouchScreen Screen{{0.0f, 0.0f}, {800.0f, 400.0f}, {0.0f, 0.0f}, {800.0f, 400.0f}};
		TouchInterface Front;
		double Elapsed = 0.0;
		uint64_t Read = 0;
		std::map<uint32_t, Vector2> Down;

		explicit Phone(bool enabled = true) {
			Input.Focused = true;
			std::vector<MapIssue> issues;
			REQUIRE(Actions.SetLayer("game", 0, Parse(SHOOTER, 1), issues));
			if (enabled) Actions.SetTouchOptions({true, false, {}});
			Feed();
			Tick();
		}
		void Feed() {
			HostInput host;
			host.Input = &Input;
			host.Touches = &Touches;
			host.Screen = Screen;
			host.TouchFront = Front;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
		}
		void Tick(int count = 1) {
			for (int tick = 0; tick < count; tick++) {
				Elapsed += 1.0 / 60.0;
				Actions.AdvanceTick(Elapsed);
			}
		}
		void Say(TouchEventKind kind, uint32_t finger, Vector2 at) {
			scene::TouchEvent event;
			event.Kind = kind;
			event.Contact = finger;
			event.Position = at;
			event.StartPosition = at;
			Touches.Push(event);
		}
		void Land(uint32_t finger, Vector2 at) {
			Say(TouchEventKind::Started, finger, at);
			Touches.Active++;
			Down[finger] = at;
			Step();
		}
		void Move(uint32_t finger, Vector2 at) {
			Say(TouchEventKind::Moved, finger, at);
			Down[finger] = at;
			Step();
		}
		// Lifts one, which the translator calls a tap at once when it was.
		void Lift(uint32_t finger, bool cancelled = false, bool tapped = false) {
			Say(TouchEventKind::Ended, finger, Down[finger]);
			if (cancelled) Touches.Events[(Touches.Written - 1) % scene::TOUCH_EVENT_CAPACITY].Fingers = 0;
			if (tapped) Say(TouchEventKind::Tap, finger, Down[finger]);
			Touches.Active--;
			Down.erase(finger);
			Step();
		}
		void Step() {
			Feed();
			Tick();
		}
		ActionValue Of(std::string_view action) const {
			return Actions.Read(0, core::Name(action)).Value;
		}
		const TouchControlState &Control(std::string_view name) const {
			const auto rows = Actions.Touch().Controls();
			const auto found = std::ranges::find_if(rows, [name](const TouchControlState &row) {
				return row.Definition.Name == name;
			});
			REQUIRE(found != rows.end());
			return *found;
		}
		// How often an action performed since the last call.
		int Performed(std::string_view action) {
			int count = 0;
			const auto &all = Actions.Transitions();
			for (uint64_t at = Read; at < all.Written; at++)
				count += all.At(at).Kind == TransitionKind::Performed && all.At(at).Action.Text() == action;
			Read = all.Written;
			return count;
		}
	};
}

TEST_CASE("touch controls are rows of a map that later maps change by name", "[inputactions][touch]") {
	const MapDefinition map = Parse(
		R"({"version": 1, "actions": [{"name": "Fire", "bindings": ["keyboard/f"]}, {"name": "Steer", "type": "Vector2", "bindings": ["gamepad/stick/left"]}],
		"touch": [{"name": "Fire", "type": "Button", "action": "Fire", "label": "Fire", "icon": "asset://fire.png",
			"anchor": [1, 1], "offset": [-200, -60.5], "size": 70,
			"large": {"offset": [-280, -130], "size": 110}, "portrait": {"anchor": [0.5, 1]}},
			{"name": "Wheel", "type": "Stick", "action": "Steer", "area": [0, 0.5, 0.5, 0.5]},
			{"name": "Jump", "hidden": true}]})"
	);
	REQUIRE(map.Touch.size() == 3);
	CHECK(Parse(WriteMap(map)) == map);
	CHECK(WriteMap(map).find("-60.5") != std::string::npos);
	const auto bytes = EncodeMap(map);
	const auto decoded = DecodeMap(bytes);
	REQUIRE(decoded.has_value());
	CHECK(*decoded == map);
	for (size_t size = 0; size < bytes.size(); size++)
		CHECK_FALSE(DecodeMap(std::span(bytes).first(size)).has_value());
	for (size_t at = 0; at < bytes.size(); at++) {
		auto broken = bytes;
		broken[at] ^= std::byte{0x41};
		if (const auto read = DecodeMap(broken)) CHECK(EncodeMap(*read) == broken);
	}

	// The engine's own controls are rows like any other: a game moves one, renames what
	// another says, or takes it away, and its actions are bound to what is left.
	const MapDefinition engine = DefaultMap();
	const MapDefinition over = Parse(
		R"({"version": 1, "actions": [], "touch": [{"name": "Thumbstick", "size": 150},
			{"name": "Jump", "label": "Hop", "offset": [-90, -90]}]})"
	);
	const MapDefinition both = MergeMaps(std::vector{engine, map, over});
	const TouchControlDefinition &stick = RowOf(both, "Thumbstick");
	CHECK(stick.Kind == TouchControlKind::Stick);
	CHECK(stick.Action == "Move");
	CHECK(stick.Place.Size == 150.0f);
	CHECK(stick.Place.Area.has_value());
	// It came back from under a map that hid it, with nothing of what it was.
	CHECK_FALSE(RowOf(both, "Jump").Hidden);
	CHECK(RowOf(both, "Jump").Action.empty());

	const MapDefinition moved = MergeMaps(std::vector{engine, over});
	const TouchControlDefinition &jump = RowOf(moved, "Jump");
	CHECK(jump.Action == "Jump");
	CHECK(jump.Label == "Hop");
	CHECK(jump.Place.Offset == Vector2{-90.0f, -90.0f});
	// What was said of large screens was said of the old place, but the size still holds.
	CHECK_FALSE(jump.Large.Offset.has_value());
	CHECK(jump.Large.Size == 120.0f);
	const auto touched = [](const ActionDefinition &action) {
		return std::ranges::count(action.Bindings, "Touch", &BindingDefinition::Scheme);
	};
	CHECK(touched(*moved.FindAction("Jump")) == 1);
	CHECK(touched(*moved.FindAction("Move")) == 1);
	const MapDefinition hidden = MergeMaps(std::vector{engine, map});
	CHECK(RowOf(hidden, "Jump").Hidden);
	CHECK(touched(*hidden.FindAction("Fire")) == 1);
	// Merged once more over what is merged, nothing is bound twice.
	CHECK(touched(*MergeMaps(std::vector{moved, over}).FindAction("Jump")) == 1);
}

TEST_CASE("a bad touch row is refused with its place and reason", "[inputactions][touch]") {
	const auto refused = [](std::string_view rows, std::string_view where) {
		std::vector<MapIssue> issues;
		const auto map = ParseMap(
			R"({"version": 1, "actions": [{"name": "Fire", "bindings": ["keyboard/f"]}], "touch": )" +
				std::string(rows) + "}",
			issues
		);
		INFO(rows);
		CHECK_FALSE(map.has_value());
		CHECK(std::ranges::any_of(issues, [&](const MapIssue &issue) {
			return issue.Fatal && issue.Where.find(where) != std::string::npos;
		}));
	};
	refused(R"({})", "touch");
	refused(R"([{"action": "Fire"}])", "name");
	refused(R"([{"name": "A"}, {"name": "A"}])", "touch.A");
	refused(R"([{"name": "A", "type": "Slider"}])", "type");
	refused(R"([{"name": "A", "anchor": [2, 0]}])", "anchor");
	refused(R"([{"name": "A", "anchor": [1]}])", "anchor");
	refused(R"([{"name": "A", "offset": [1e9, 0]}])", "offset");
	refused(R"([{"name": "A", "size": 4}])", "size");
	refused(R"([{"name": "A", "type": "Stick", "area": [0.5, 0, 0.9, 1]}])", "area");
	refused(R"([{"name": "A", "large": {"label": "x"}}])", "large");
	refused(R"([{"name": "A", "portrait": 3}])", "portrait");
	refused(R"([{"name": "A", "colour": "red"}])", "colour");
	std::string many = "[";
	for (size_t row = 0; row <= MAXIMUM_TOUCH_CONTROLS; row++)
		many += (row == 0 ? "" : ",") + ("{\"name\": \"A" + std::to_string(row) + "\"}");
	refused(many + "]", "touch");

	// Usable, but not what somebody meant.
	(void)Parse(
		R"({"version": 1, "actions": [{"name": "Fire", "bindings": ["keyboard/f"]}],
			"touch": [{"name": "Fire", "type": "Stick", "action": "Fire", "size": 30}]})",
		2
	);
}

TEST_CASE("a control keeps to its corner on every screen and never leaves it", "[inputactions][touch]") {
	const MapDefinition engine = DefaultMap();
	const TouchControlDefinition &jump = RowOf(engine, "Jump");
	const TouchControlDefinition &stick = RowOf(engine, "Thumbstick");
	const TouchScreen phone{{40.0f, 0.0f}, {720.0f, 380.0f}, {0.0f, 0.0f}, {800.0f, 400.0f}};

	PlacedTouchControl placed = PlaceTouchControl(jump, phone);
	CHECK(placed.Centre == Vector2{700.0f, 325.0f});
	CHECK(placed.Size == 70.0f);
	placed = PlaceTouchControl(stick, phone);
	CHECK(placed.Centre == Vector2{160.0f, 260.0f});
	REQUIRE(placed.HasArea);
	// The area goes on under the notch, and not further into the screen.
	CHECK(placed.AreaLow.X == 0.0f);
	CHECK(placed.AreaHigh.X == Approx(328.0f));
	CHECK(placed.AreaHigh.Y == 400.0f);

	TouchScreen other = phone;
	other.Mirrored = true;
	CHECK(PlaceTouchControl(jump, other).Centre == Vector2{100.0f, 325.0f});
	CHECK(PlaceTouchControl(stick, other).AreaHigh.X == 800.0f);
	CHECK(PlaceTouchControl(stick, other).AreaLow.X == Approx(472.0f));
	other = phone;
	other.Scale = 2.0f;
	placed = PlaceTouchControl(jump, other);
	CHECK(placed.Size == 140.0f);
	// Twice as far from the corner, and as near to it as its size lets it be.
	CHECK(placed.Centre == Vector2{640.0f, 270.0f});

	const TouchScreen tablet{{}, {1024.0f, 768.0f}, {}, {1024.0f, 768.0f}};
	CHECK(PlaceTouchControl(jump, tablet).Size == 120.0f);
	CHECK(PlaceTouchControl(jump, tablet).Centre == Vector2{914.0f, 618.0f});
	const TouchScreen upright{{}, {400.0f, 800.0f}, {}, {400.0f, 800.0f}};
	CHECK(PlaceTouchControl(stick, upright).AreaHigh.X == 400.0f);
	CHECK(PlaceTouchControl(stick, upright).AreaLow.Y == Approx(480.0f));

	// However small the screen and however far the offset.
	TouchControlDefinition far = jump;
	far.Place.Offset = Vector2{-9000.0f, 9000.0f};
	for (const Vector2 size : {Vector2{800.0f, 400.0f}, Vector2{30.0f, 20.0f}, Vector2{1.0f, 1.0f}}) {
		for (const TouchControlDefinition &control : {far, jump, stick}) {
			const PlacedTouchControl kept = PlaceTouchControl(control, {{}, size, {}, size, 2.0f, true});
			CHECK(kept.Centre.X - kept.Radius() >= -1e-3f);
			CHECK(kept.Centre.Y - kept.Radius() >= -1e-3f);
			CHECK(kept.Centre.X + kept.Radius() <= size.X + 1e-3f);
			CHECK(kept.Centre.Y + kept.Radius() <= size.Y + 1e-3f);
		}
	}

	// The buttons `ContextActionService` adds touch neither the jump button nor each other.
	for (const TouchScreen &screen : {phone, tablet}) {
		std::vector<PlacedTouchControl> all{PlaceTouchControl(jump, screen)};
		for (size_t index = 0; index < MAXIMUM_CONTEXT_BUTTONS; index++)
			all.push_back(PlaceTouchControl(ContextButtonPlace(index), screen));
		for (size_t left = 0; left < all.size(); left++)
			for (size_t right = left + 1; right < all.size(); right++) {
				INFO(left << " and " << right << " on " << screen.Size.X);
				CHECK_FALSE(TouchControlsOverlap(all[left], all[right]));
			}
	}
}

TEST_CASE("a finger has the control it landed on until it lifts", "[inputactions][touch]") {
	Phone phone;
	const Vector2 fire{700.0f, 100.0f};
	phone.Land(1, fire);
	CHECK(phone.Of("Fire").AsBoolean());
	CHECK(phone.Performed("Fire") == 1);
	CHECK(phone.Actions.Touch().Owns(1));
	// It slides away and still has it, and a second finger does not press again.
	phone.Move(1, {400.0f, 200.0f});
	CHECK(phone.Of("Fire").AsBoolean());
	CHECK(phone.Of("Aim").AsVector2() == Vector2{});
	phone.Land(2, fire);
	phone.Lift(1);
	CHECK(phone.Of("Fire").AsBoolean());
	CHECK(phone.Performed("Fire") == 0);
	phone.Lift(2);
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	CHECK(phone.Actions.Touch().Owns(2));

	// Down and up between two ticks is a press.
	phone.Say(TouchEventKind::Started, 3, fire);
	phone.Say(TouchEventKind::Ended, 3, fire);
	phone.Step();
	CHECK(phone.Performed("Fire") == 1);
	// The tick that has both ends reads it held.
	CHECK(phone.Of("Fire").AsBoolean());
	phone.Tick();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());

	// A small button is hit as far out as a finger needs.
	phone.Land(4, {400.0f + 20.0f, 40.0f});
	CHECK(phone.Actions.Touch().Owns(4));
	phone.Lift(4);
	phone.Land(4, {400.0f + 24.0f, 40.0f});
	CHECK(phone.Control("Free").Fingers == 0);
	phone.Lift(4);

	// The stick comes up under the thumb, goes no further than its rim and lets go.
	phone.Land(5, {150.0f, 300.0f});
	CHECK(phone.Control("Thumbstick").Origin == Vector2{150.0f, 300.0f});
	CHECK(phone.Of("Move").AsVector2() == Vector2{});
	phone.Move(5, {150.0f, 270.0f});
	CHECK(phone.Control("Thumbstick").Value == Vector2{0.0f, 0.5f});
	CHECK(phone.Of("Move").AsVector2().Y > 0.0f);
	phone.Move(5, {600.0f, 300.0f});
	CHECK(phone.Of("Move").AsVector2() == Vector2{1.0f, 0.0f});
	// A thumb on it and a finger on a button at once.
	phone.Land(6, fire);
	CHECK(phone.Of("Fire").AsBoolean());
	CHECK(phone.Of("Move").AsVector2() == Vector2{1.0f, 0.0f});
	phone.Lift(6);
	phone.Lift(5);
	CHECK(phone.Of("Move").AsVector2() == Vector2{});

	// In its place when a script or the player wants it there: a thumb far from it is free.
	phone.Actions.SetTouchOptions({true, true, {}});
	phone.Land(7, {290.0f, 390.0f});
	CHECK_FALSE(phone.Actions.Touch().Owns(7));
	phone.Lift(7);
	phone.Land(8, {120.0f, 220.0f});
	CHECK(phone.Of("Move").AsVector2().Y > 0.9f);
	phone.Lift(8);
	CHECK(phone.Actions.Counters().Refused == 0);
}

TEST_CASE("controls are there while their action is, and let go when they leave", "[inputactions][touch]") {
	Phone phone;
	const Vector2 honk{600.0f, 100.0f};
	CHECK_FALSE(phone.Control("Honk").Shown);
	phone.Land(1, honk);
	CHECK_FALSE(phone.Actions.Touch().Owns(1));
	phone.Lift(1);

	const uint64_t car = phone.Actions.PushContext(0, "Car");
	REQUIRE(car != 0);
	phone.Step();
	phone.Step();
	CHECK(phone.Control("Honk").Shown);
	phone.Land(2, honk);
	CHECK(phone.Of("Honk").AsBoolean());
	REQUIRE(phone.Actions.PopContext(car));
	phone.Step();
	phone.Step();
	CHECK_FALSE(phone.Control("Honk").Shown);
	CHECK(phone.Control("Honk").Fingers == 0);
	// The finger that had it has nothing now, however it goes on.
	phone.Move(2, {600.0f, 200.0f});
	CHECK(phone.Of("Aim").AsVector2() == Vector2{});
	phone.Lift(2);

	// Hidden by a script.
	const Vector2 fire{700.0f, 100.0f};
	phone.Land(3, fire);
	CHECK(phone.Of("Fire").AsBoolean());
	phone.Actions.SetTouchOptions({true, false, {"Fire"}});
	phone.Tick();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Lift(3);
	phone.Actions.SetTouchOptions({true, false, {}});

	// A lost focus, a lift nobody told of, and another map.
	phone.Land(4, fire);
	phone.Input.Focused = false;
	phone.Step();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Input.Focused = true;
	phone.Step();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Lift(4);
	phone.Land(5, fire);
	CHECK(phone.Of("Fire").AsBoolean());
	for (size_t event = 0; event <= scene::TOUCH_EVENT_CAPACITY; event++)
		phone.Say(TouchEventKind::Moved, 9, {1.0f, 1.0f});
	phone.Step();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Touches.Active = 0;
	phone.Step();
	phone.Land(6, fire);
	CHECK(phone.Of("Fire").AsBoolean());
	std::vector<MapIssue> issues;
	REQUIRE(phone.Actions.SetLayer(
		"over",
		1,
		Parse(R"({"version": 1, "actions": [], "touch": [{"name": "Fire", "hidden": true}]})"),
		issues
	));
	phone.Step();
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Lift(6);
	CHECK(phone.Actions.Touch().Controls().size() == 4);

	// Taken away with the script that asked for them.
	phone.Actions.SetTouchOptions({true, false, {}}, 77);
	phone.Step();
	CHECK(phone.Control("Jump").Shown);
	phone.Actions.ReleaseOwner(77);
	phone.Step();
	CHECK_FALSE(phone.Control("Jump").Shown);
}

TEST_CASE(
	"the touch that brings the controls up counts, and the interface is asked first", "[inputactions][touch]"
) {
	Phone phone(false);
	const Vector2 fire{700.0f, 100.0f};
	phone.Land(1, fire);
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Actions.SetTouchOptions({true, false, {}});
	phone.Step();
	CHECK(phone.Of("Fire").AsBoolean());
	phone.Lift(1);
	CHECK_FALSE(phone.Of("Fire").AsBoolean());

	// A menu over the button.
	bool menu = true;
	phone.Front.Takes = [&menu](const Vector2 &) { return menu; };
	phone.Land(2, fire);
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Move(2, {600.0f, 200.0f});
	CHECK(phone.Of("Aim").AsVector2() == Vector2{});
	phone.Lift(2);
	menu = false;

	// The game moved the button it draws, then hid it.
	DrawnTouchButton drawn{{300.0f, 100.0f}, {380.0f, 180.0f}};
	phone.Front.Drawn = [&drawn](std::string_view name) {
		return name == "Fire" ? std::optional(drawn) : std::nullopt;
	};
	phone.Land(3, {340.0f, 140.0f});
	CHECK(phone.Of("Fire").AsBoolean());
	phone.Lift(3);
	phone.Land(4, fire);
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Lift(4);
	drawn.Visible = false;
	phone.Land(5, {340.0f, 140.0f});
	CHECK_FALSE(phone.Of("Fire").AsBoolean());
	phone.Lift(5);
}

TEST_CASE("fingers without a control make gestures an action binds", "[inputactions][touch]") {
	Phone phone;
	const Vector2 open{500.0f, 200.0f};
	phone.Land(1, open);
	phone.Lift(1, false, true);
	CHECK(phone.Performed("Poke") == 1);
	// A tap on a button is that button's.
	phone.Land(2, {700.0f, 100.0f});
	phone.Lift(2, false, true);
	CHECK(phone.Performed("Poke") == 0);

	phone.Land(3, open);
	phone.Say(TouchEventKind::LongPress, 3, open);
	phone.Step();
	CHECK(phone.Of("Lift").AsBoolean());
	phone.Lift(3);
	CHECK_FALSE(phone.Of("Lift").AsBoolean());

	// One finger turns the view: nothing until it means it, then all of its way.
	phone.Land(4, open);
	phone.Move(4, {506.0f, 200.0f});
	CHECK(phone.Of("Aim").AsVector2() == Vector2{});
	phone.Move(4, {526.0f, 210.0f});
	CHECK(phone.Of("Aim").AsVector2() == Vector2{20.0f, 10.0f});
	phone.Tick(30);
	phone.Lift(4);

	const auto swipe = [&phone](uint32_t finger, Vector2 to, bool cancelled, int ticks) {
		(void)phone.Performed("Dodge");
		phone.Land(finger, {500.0f, 200.0f});
		phone.Tick(ticks);
		phone.Move(finger, to);
		phone.Lift(finger, cancelled);
	};
	swipe(5, {400.0f, 230.0f}, false, 0);
	CHECK(phone.Performed("Dodge") == 1);
	swipe(6, {480.0f, 300.0f}, false, 0);
	CHECK(phone.Performed("Duck") == 1);
	// The system took the finger, it took too long, or it went nowhere.
	swipe(7, {400.0f, 200.0f}, true, 0);
	CHECK(phone.Performed("Dodge") == 0);
	swipe(8, {400.0f, 200.0f}, false, 40);
	CHECK(phone.Performed("Dodge") == 0);
	swipe(9, {470.0f, 200.0f}, false, 0);
	CHECK(phone.Performed("Dodge") == 0);

	// Two apart to twice their distance, beside a thumb that has nothing to do with it.
	phone.Land(10, {150.0f, 300.0f});
	phone.Land(11, {450.0f, 200.0f});
	phone.Land(12, {550.0f, 200.0f});
	phone.Move(12, {650.0f, 200.0f});
	CHECK(phone.Of("Spread").AsScalar() == Approx(1.0f));
	CHECK(phone.Of("Turn").AsScalar() == 0.0f);
	CHECK(phone.Of("Shove").AsVector2() == Vector2{50.0f, 0.0f});
	CHECK(phone.Of("Aim").AsVector2() == Vector2{});
	// A quarter turn clockwise about the other.
	phone.Move(12, {450.0f, 400.0f});
	CHECK(phone.Of("Turn").AsScalar() == Approx(0.5f));
	CHECK(phone.Of("Spread").AsScalar() == Approx(0.0f).margin(1e-5));
	(void)phone.Performed("Poke");
	for (const uint32_t finger : {12u, 11u, 10u})
		phone.Lift(finger, false, true);
	CHECK(phone.Performed("Poke") == 0);
	CHECK(phone.Actions.Counters().Refused == 0);
}
