#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/ControlsMenu.hpp>
#include <string>
#include <string_view>
#include <utility>

TEST_SUITE_ID("client.controlsmenu")

using client::ControlsMenu;
using client::ControlsRow;
using namespace engine;
using namespace engine::inputactions;
using scene::KeyCode;

namespace {
	// A person at the page, with a keyboard.
	struct Person {
		InputActions Actions;
		ControlsMenu Menu;
		scene::InputState Input;
		scene::ControllerState Pads;
		// Pads that say which model they are, where a test has some.
		DeviceRegistry Adapter;
		bool Named = false;
		double Elapsed = 0.0;

		Person() {
			Menu.Open();
			Frame();
		}
		// One frame of the client: the page, the input write, a tick.
		void Frame() {
			Menu.Follow(Actions, !Input.Down.Any());
			HostInput host;
			host.Input = &Input;
			host.Controllers = &Pads;
			if (Named) host.Sources[0].Devices = &Adapter;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
			Elapsed += 1.0 / 60.0;
			Actions.AdvanceTick(Elapsed);
		}
		void Plug(uint8_t pad, std::string name, uint16_t product) {
			DeviceRecord record;
			record.Kind = DeviceKind::Gamepad;
			record.DisplayName = std::move(name);
			record.Vendor = 0x045e;
			record.Product = product;
			(void)Adapter.ConnectAt(static_cast<uint8_t>(FIRST_PAD_DEVICE + pad), std::move(record));
			Pads.Slots[pad].Connected = Pads.Slots[pad].Mapped = true;
			Named = true;
			Frame();
			Frame();
		}
		void Press(KeyCode key) {
			Input.Down.Set(key, true);
			Frame();
			Input.Down.Set(key, false);
			Frame();
			Frame();
		}
		// Moves to the row that starts so.
		void Pick(std::string_view start) {
			for (size_t step = 0; step < Menu.Rows().size(); step++) {
				if (Text().starts_with(start)) return;
				Menu.Move(1);
			}
			FAIL("no row starts with " << start);
		}
		std::string Text() const {
			return Menu.Rows()[Menu.Selected()].Text;
		}
		// Chooses the row with Enter, which is down as the row is chosen.
		void Choose() {
			Input.Down.Set(KeyCode::Return, true);
			Menu.Activate(Actions);
			Frame();
			Input.Down.Set(KeyCode::Return, false);
			Frame();
		}
	};
}

TEST_CASE("the controls page rebinds an action and asks about a conflict", "[client][settings][input]") {
	Person person;
	CHECK(std::ranges::none_of(person.Menu.Rows(), [](const ControlsRow &row) {
		// Neither what the game keeps to itself nor a screen's buttons.
		return row.Action == "PointerLook" || row.Text.find("THUMB") != std::string::npos;
	}));

	person.Pick("JUMP: SPACE");
	person.Choose();
	REQUIRE(person.Menu.Listening());
	CHECK(person.Menu.Message().find("JUMP") != std::string::npos);
	// The page does not move while it listens, and the answer performs nothing.
	person.Menu.Move(1);
	CHECK(person.Text().starts_with("JUMP"));
	person.Press(KeyCode::K);
	CHECK_FALSE(person.Menu.Listening());
	CHECK(person.Text() == "JUMP: K *");
	CHECK(person.Menu.Message().empty());
	CHECK_FALSE(person.Actions.Read(0, core::Name("Jump")).Value.AsBoolean());
	person.Input.Down.Set(KeyCode::K, true);
	person.Frame();
	CHECK(person.Actions.Read(0, core::Name("Jump")).Value.AsBoolean());
	person.Input.Down.Set(KeyCode::K, false);
	person.Frame();

	// W walks. Keeping things as they were is one answer, and Escape is the same.
	for (const bool escape : {false, true}) {
		person.Pick("JUMP: K");
		person.Choose();
		person.Press(KeyCode::W);
		REQUIRE(person.Menu.Rows().size() == 4);
		CHECK(person.Menu.Message() == "W IS ALREADY MOVE");
		if (escape) {
			person.Menu.Leave(person.Actions);
		} else {
			person.Pick("CHANGE NOTHING");
			person.Choose();
		}
		CHECK(person.Menu.IsOpen());
		person.Frame();
		person.Pick("JUMP: K *");
		person.Pick("MOVE UP: W");
	}
	person.Pick("JUMP: K");
	person.Choose();
	person.Press(KeyCode::W);
	person.Pick("SWAP THE TWO");
	person.Choose();
	CHECK(person.Text() == "JUMP: W *");
	person.Pick("MOVE UP: K *");

	person.Menu.Reset(person.Actions);
	person.Frame();
	person.Pick("MOVE UP: W");
	person.Pick("RESET ALL");
	person.Choose();
	person.Pick("JUMP: SPACE");
	CHECK(person.Actions.Slot(0)->Profile == InputProfile{});

	// Escape while it listens ends the listening and not the page.
	person.Choose();
	person.Menu.Leave(person.Actions);
	person.Press(KeyCode::Escape);
	CHECK(person.Menu.IsOpen());
	CHECK_FALSE(person.Menu.Listening());
	person.Menu.Leave(person.Actions);
	CHECK_FALSE(person.Menu.IsOpen());
}

TEST_CASE("an axis that drives two directions is one row of the controls page", "[client][settings][input]") {
	Person person;
	const auto missing = [&person] {
		return std::ranges::count_if(person.Menu.Rows(), [](const ControlsRow &row) {
			return row.Text.find("NONE") != std::string::npos;
		});
	};
	CHECK(missing() == 0);
	person.Pick("MOVE LEFT/RIGHT: JOYSTICK AXIS 0");
	person.Pick("LOOK UP/DOWN: JOYSTICK AXIS 3");
	person.Pick("LOOK LEFT/RIGHT: JOYSTICK AXIS 2");
	person.Pick("MOVE UP/DOWN: JOYSTICK AXIS 1");
	const size_t rows = person.Menu.Rows().size();

	// Another axis takes both directions over.
	scene::ControllerSlot &stick = person.Pads.Slots[0];
	stick.Connected = true;
	person.Frame();
	person.Choose();
	REQUIRE(person.Menu.Listening());
	stick.Axes[4] = 1.0f;
	person.Frame();
	stick.Axes[4] = 0.0f;
	person.Frame();
	person.Frame();
	CHECK(person.Text() == "MOVE UP/DOWN: JOYSTICK AXIS 4 *");

	// A button drives one of the two, so the other is a row again with nothing on it.
	const auto push = [&](int button) {
		person.Choose();
		REQUIRE(person.Menu.Listening());
		stick.Buttons = 1u << button;
		person.Frame();
		stick.Buttons = 0;
		person.Frame();
		person.Frame();
	};
	push(5);
	CHECK(person.Menu.Rows().size() == rows + 1);
	CHECK(missing() == 1);
	person.Pick("MOVE DOWN: JOYSTICK BUTTON 5 *");
	person.Pick("MOVE UP: NONE *");
	push(6);
	CHECK(person.Text() == "MOVE UP: JOYSTICK BUTTON 6 *");
	CHECK(missing() == 0);

	person.Menu.Reset(person.Actions);
	person.Frame();
	CHECK(person.Text() == "MOVE UP/DOWN: JOYSTICK AXIS 1");
	CHECK(person.Menu.Rows().size() == rows);
}

TEST_CASE(
	"the controls page steps the accessibility settings and shows each player", "[client][settings][input]"
) {
	Person person;
	person.Pick("PRESS JUMP TO HOLD IT");
	person.Choose();
	CHECK(person.Text() == "PRESS JUMP TO TURN IT ON AND OFF");
	person.Press(KeyCode::Space);
	CHECK(person.Actions.Read(0, core::Name("Jump")).Value.AsBoolean());
	person.Menu.Reset(person.Actions);
	person.Frame();
	CHECK(person.Text() == "PRESS JUMP TO HOLD IT");

	person.Pick("SWAP STICKS: OFF");
	person.Choose();
	person.Pick("SWAP STICKS: ON");
	person.Pick("MOVE: RIGHT STICK");

	person.Pick("STICK DEAD ZONE: GAME DEFAULT");
	for (const char *expected : {"5%", "10%", "20%", "30%", "40%", "GAME DEFAULT"}) {
		person.Choose();
		CHECK(person.Text() == std::string("STICK DEAD ZONE: ") + expected);
	}
	person.Pick("HOLD AND TAP TIME: 100%");
	person.Choose();
	CHECK(person.Actions.Slot(0)->Profile.Access.HoldScale == 1.5f);
	person.Menu.Reset(person.Actions);
	CHECK(person.Actions.Slot(0)->Profile.Access.HoldScale == 1.0f);
	person.Pick("TAP A MODIFIER TO HOLD IT: OFF");
	person.Choose();
	CHECK(person.Actions.Slot(0)->Profile.Access.StickyModifiers);
	person.Pick("MODIFIER COUNTS AFTER RELEASE: OFF");
	person.Choose();
	person.Choose();
	CHECK(person.Text() == "MODIFIER COUNTS AFTER RELEASE: 0.2 S");
	CHECK(person.Actions.Slot(0)->Profile.Access.ChordSeconds == 0.2f);

	person.Pick("RUMBLE: 100%");
	person.Choose();
	CHECK(person.Text() == "RUMBLE: OFF");
	CHECK(person.Actions.Slot(0)->Profile.Access.RumbleStrength == 0.0f);

	person.Pick("TOUCH CONTROL SIZE: 100%");
	person.Choose();
	CHECK(person.Text() == "TOUCH CONTROL SIZE: 125%");
	person.Pick("TOUCH CONTROL OPACITY: 100%");
	person.Choose();
	CHECK(person.Actions.Slot(0)->Profile.Access.TouchOpacity == 0.25f);
	person.Pick("TOUCH CONTROLS ON THE OTHER SIDE: OFF");
	person.Choose();
	CHECK(person.Actions.Slot(0)->Profile.Access.TouchMirrored);

	REQUIRE(person.Actions.ActivateSlot(3));
	person.Frame();
	person.Pick("PLAYER: 1");
	person.Choose();
	CHECK(person.Text() == "PLAYER: 4");
	person.Pick("INVERT MOUSE UP/DOWN: OFF");
	person.Choose();
	CHECK(person.Actions.Slot(3)->Profile.Access.InvertMouseY);
	CHECK_FALSE(person.Actions.Slot(0)->Profile.Access.InvertMouseY);
	// A player who leaves takes their page along.
	REQUIRE(person.Actions.DeactivateSlot(3));
	person.Frame();
	person.Pick("SWAP STICKS: ON");

	render::OverlayImage image;
	image.Resize(640, 200);
	DrawControlsMenu(image, person.Menu);
	CHECK_FALSE(image.IsEmpty());
	person.Pick("BACK");
	person.Choose();
	CHECK_FALSE(person.Menu.IsOpen());
}

TEST_CASE(
	"the controls page keeps controls and a calibration for one model of pad", "[client][settings][input]"
) {
	Person person;
	CHECK(std::ranges::none_of(person.Menu.Rows(), [](const ControlsRow &row) {
		return row.Does == ControlsRow::Purpose::Pad;
	}));
	person.Plug(0, "Worn Pad", 1);
	person.Plug(1, "Other Pad", 2);
	const auto profile = [&]() -> const InputProfile & { return person.Actions.Slot(0)->Profile; };
	const auto press = [&](size_t pad, scene::ControllerButton button) {
		person.Pads.Slots[pad].Buttons = 1u << static_cast<uint32_t>(button);
		person.Frame();
		person.Pads.Slots[pad].Buttons = 0;
		person.Frame();
		person.Frame();
	};

	person.Pick("CHANGES COUNT FOR: EVERY DEVICE");
	person.Choose();
	CHECK(person.Text() == "CHANGES COUNT ONLY FOR: WORN PAD");
	// Only what a pad has of its own.
	CHECK(std::ranges::none_of(person.Menu.Rows(), [](const ControlsRow &row) {
		return row.Text.find("MOUSE") != std::string::npos || row.Text.find("SPACE") != std::string::npos ||
			   row.Does == ControlsRow::Purpose::Toggle;
	}));
	person.Pick("JUMP: PAD SOUTH");
	person.Choose();
	REQUIRE(person.Menu.Listening());
	press(1, scene::ControllerButton::B);
	CHECK(person.Menu.Listening());
	press(0, scene::ControllerButton::B);
	CHECK(person.Text() == "JUMP: PAD EAST *");
	person.Pick("RUMBLE: 100%");
	person.Choose();
	CHECK(person.Text() == "RUMBLE: OFF *");
	CHECK(profile().Overrides.empty());
	CHECK(profile().Access == Accessibility{});
	REQUIRE(profile().Pads.size() == 1);
	CHECK(profile().Pads[0].Name == "Worn Pad");
	CHECK(profile().Pads[0].Overrides.size() == 1);
	person.Menu.Reset(person.Actions);
	person.Frame();
	CHECK(person.Text() == "RUMBLE: 100%");

	// Its stick rests to the side.
	scene::ControllerSlot &worn = person.Pads.Slots[0];
	worn.Axes[0] = 0.3f;
	person.Pick("CALIBRATE THIS PAD");
	person.Choose();
	REQUIRE(person.Menu.Rows().size() == 1);
	CHECK(person.Menu.Message().find("ALONE") != std::string::npos);
	for (uint32_t tick = 0; tick <= CalibrationSession::REST_TICKS; tick++)
		person.Frame();
	REQUIRE(person.Menu.Rows().size() == 2);
	for (const float level : {1.0f, -1.0f, 0.3f}) {
		worn.Axes[0] = level;
		person.Frame();
	}
	person.Frame();
	CHECK(person.Menu.Message().find("1 OF 6") != std::string::npos);
	person.Choose();
	person.Frame();
	CHECK(person.Text() == "CALIBRATE THIS PAD *");
	CHECK(person.Menu.Message().empty());
	CHECK(person.Actions.Calibrations().size() == 1);
	CHECK(person.Actions.Read(0, core::Name("Move")).Value.Magnitude() == 0.0f);
	// Escape gives up a second one and leaves the page open.
	person.Choose();
	person.Menu.Leave(person.Actions);
	person.Frame();
	CHECK(person.Menu.IsOpen());
	CHECK(person.Actions.Calibrating() == nullptr);
	CHECK(person.Text() == "CALIBRATE THIS PAD *");

	person.Pick("RESET THIS PAD");
	person.Choose();
	CHECK(profile() == InputProfile{});
	CHECK(person.Actions.Calibrations().empty());
	person.Pick("CHANGES COUNT ONLY FOR: WORN PAD");
	person.Choose();
	CHECK(person.Text() == "CHANGES COUNT ONLY FOR: OTHER PAD");
	// Unplugged, with nothing kept for it.
	(void)person.Adapter.Disconnect(person.Adapter.At(FIRST_PAD_DEVICE + 1).Handle);
	person.Pads.Slots[1] = {};
	person.Frame();
	person.Frame();
	person.Pick("CHANGES COUNT FOR: EVERY DEVICE");
	person.Pick("JUMP: SPACE");
}

TEST_CASE(
	"the controls page reads in the player's language where its face can", "[client][settings][input]"
) {
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store store{"client.controls_words"};
	(void)scene::InstallServices(store);
	REQUIRE(scene::InstallLocalizationViewer(store, "de"));
	const ecs::Entity table =
		store.CreateInstance(ecs::Classes::Find(core::Name("LocalizationTable")), "Words");
	REQUIRE(store.SetParent(table, scene::LocalizationServiceOf(store)));
	std::string rows = "Key,Source,de,ru\ninput.Jump,Jump,Größer springen,Прыжок\n,Space,Leertaste,Пробел\n";
	REQUIRE(store.SetProperty(table, core::Name("Value"), &rows, sizeof(rows)));

	Person person;
	person.Menu.Speak(InputNames(store));
	person.Frame();
	person.Pick("GROSSER SPRINGEN: LEERTASTE");
	person.Choose();
	CHECK(person.Menu.Message().find("FOR GROSSER SPRINGEN,") != std::string::npos);
	person.Press(KeyCode::K);
	CHECK(person.Text() == "GROSSER SPRINGEN: K *");
	person.Menu.Reset(person.Actions);

	// No letters for it: as the game wrote it.
	REQUIRE(scene::SetViewerLocale(store, "ru"));
	person.Menu.Speak(InputNames(store));
	person.Frame();
	person.Pick("JUMP: SPACE");
}
