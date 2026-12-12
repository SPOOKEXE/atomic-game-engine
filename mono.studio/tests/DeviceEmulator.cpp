// The device emulator's decisions: the catalogue, the emulated display, the
// keyboard-driven pad, the mouse-driven headset and touch, and the MCP tool.
// The decisions are plain values, so most of this needs no frame.
// `PlayLink.cpp` covers the editor writing them into a played world.

#include <engine/scene/characters/Input.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <studio/DeviceEmulator.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.deviceemulator")

using engine::scene::ControllerAxis;
using engine::scene::ControllerButton;
using engine::scene::DeviceFamily;
using engine::scene::DeviceInput;
using engine::scene::KeyCode;
using engine::scene::UserCFrame;

namespace {
	studio::DeviceEmulation Emulating(std::string_view id) {
		studio::DeviceEmulation device;
		const auto index = studio::FindDevicePreset(id);
		REQUIRE(index.has_value());
		device.Select(*index);
		return device;
	}

	float Axis(const engine::scene::ControllerSlot &slot, ControllerAxis axis) {
		return slot.Axes[static_cast<size_t>(axis)];
	}
}

TEST_CASE("keyboard and mouse drive an emulated device's own inputs", "[studio][device]") {
	SECTION("the keyboard drives an emulated pad with real edges") {
		engine::scene::InputState keys;
		engine::scene::ControllerSlot pad;

		keys.Down.Set(KeyCode::W, true);
		keys.Down.Set(KeyCode::D, true);
		keys.Down.Set(KeyCode::Space, true);
		keys.Down.Set(KeyCode::C, true);
		studio::EmulateGamepad(keys, glm::vec2{0.0f}, pad);
		CHECK(pad.Connected);
		CHECK(pad.Mapped);
		// Up is negative Y, as SDL and the translator have it, and a diagonal is
		// no longer than a straight push.
		CHECK(Axis(pad, ControllerAxis::LeftY) == Catch::Approx(-0.70710677f));
		CHECK(Axis(pad, ControllerAxis::LeftX) == Catch::Approx(0.70710677f));
		CHECK(Axis(pad, ControllerAxis::RightTrigger) == 1.0f);
		CHECK(pad.WasPressed(ControllerButton::A));
		CHECK(pad.IsDown(ControllerButton::RightTrigger));

		// Held is not pressed again.
		studio::EmulateGamepad(keys, glm::vec2{0.5f, 0.0f}, pad);
		CHECK(pad.IsDown(ControllerButton::A));
		CHECK_FALSE(pad.WasPressed(ControllerButton::A));
		CHECK(Axis(pad, ControllerAxis::RightX) == 0.5f);

		keys.Down.Set(KeyCode::Space, false);
		studio::EmulateGamepad(keys, glm::vec2{0.0f}, pad);
		CHECK(pad.WasReleased(ControllerButton::A));
	}

	SECTION("the mouse turns an emulated head and moves its hands") {
		studio::HeadsetRig rig;
		engine::scene::HeadsetState state;
		studio::WriteHeadset(rig, state);
		studio::WriteHeadset(rig, state);
		CHECK_FALSE(state.Changed(UserCFrame::Head));
		CHECK(state.Tracked[static_cast<size_t>(UserCFrame::LeftHand)]);
		CHECK(state.Pose(UserCFrame::Floor).Position.Y == -rig.HeadHeight);

		// Dragging right turns the head right, which is a negative yaw.
		studio::StepHeadsetRig(rig, studio::HeadsetTarget::Head, glm::vec2{100.0f, 0.0f}, 0.0f);
		CHECK(rig.Yaw < 0.0f);
		studio::WriteHeadset(rig, state);
		CHECK(state.Changed(UserCFrame::Head));
		const engine::core::Vector3 look = state.Pose(UserCFrame::Head).LookVector();
		CHECK(look.X > 0.0f);

		// Pitch stops short of the poles.
		studio::StepHeadsetRig(rig, studio::HeadsetTarget::Head, glm::vec2{0.0f, -100000.0f}, 0.0f);
		CHECK(rig.Pitch < 1.5708f);

		// A hand cannot be pushed past arm's reach.
		studio::StepHeadsetRig(rig, studio::HeadsetTarget::RightHand, glm::vec2{0.0f}, 1000.0f);
		const glm::vec3 hand{rig.RightHand.X, rig.RightHand.Y, rig.RightHand.Z};
		CHECK(glm::length(hand) == Catch::Approx(4.0f));
		studio::DeviceEmulation headset = Emulating("vr-standalone");
		CHECK(
			studio::ResolveEmulatedDisplay(headset, 100.0f, 100.0f).FieldOfViewRadians ==
			Catch::Approx(glm::radians(96.0f))
		);
	}

	SECTION("the left button is one finger, and with Ctrl a pinch") {
		using Phase = studio::EmulatedFinger::Phase;
		studio::TouchDrag drag;

		// Nothing held, nothing sent.
		CHECK(studio::StepTouchDrag(drag, false, false, glm::vec2{10.0f, 10.0f}).empty());

		auto fingers = studio::StepTouchDrag(drag, true, false, glm::vec2{10.0f, 20.0f});
		REQUIRE(fingers.size() == 1);
		CHECK(fingers[0].Kind == Phase::Down);
		CHECK(fingers[0].Id == 0);

		// A still pointer sends no motion; a moved one does.
		CHECK(studio::StepTouchDrag(drag, true, false, glm::vec2{10.0f, 20.0f}).empty());
		fingers = studio::StepTouchDrag(drag, true, false, glm::vec2{30.0f, 20.0f});
		REQUIRE(fingers.size() == 1);
		CHECK(fingers[0].Kind == Phase::Move);
		CHECK(fingers[0].Position.x == 30.0f);

		// Leaving the picture lifts the finger where it last was.
		fingers = studio::StepTouchDrag(drag, true, false, std::nullopt);
		REQUIRE(fingers.size() == 1);
		CHECK(fingers[0].Kind == Phase::Up);
		CHECK(fingers[0].Position.x == 30.0f);
		CHECK_FALSE(drag.Down);

		// A pinch starts two fingers apart about the press and spreads them as
		// the pointer moves away.
		fingers = studio::StepTouchDrag(drag, true, true, glm::vec2{100.0f, 100.0f});
		REQUIRE(fingers.size() == 2);
		CHECK(
			glm::distance(fingers[0].Position, fingers[1].Position) == Catch::Approx(studio::PINCH_START_SPAN)
		);
		fingers = studio::StepTouchDrag(drag, true, false, glm::vec2{120.0f, 100.0f});
		REQUIRE(fingers.size() == 2);
		CHECK(fingers[0].Id == 1);
		CHECK(fingers[1].Id == 2);
		CHECK(
			glm::distance(fingers[0].Position, fingers[1].Position) ==
			Catch::Approx(studio::PINCH_START_SPAN + 40.0f)
		);
		CHECK(studio::StepTouchDrag(drag, false, false, std::nullopt).size() == 2);
	}
}

TEST_CASE("an agent picks a viewport's device through device_emulation", "[studio][device][control]") {
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.EnableControlFeatures();

	const auto call = [&](nlohmann::json arguments) {
		const nlohmann::json request{
			{"jsonrpc", "2.0"},
			{"id", 1},
			{"method", "tools/call"},
			{"params", {{"name", "device_emulation"}, {"arguments", std::move(arguments)}}},
		};
		const auto response = nlohmann::json::parse(editor.ControlSurface.Answer(request.dump()));
		REQUIRE(response.contains("result"));
		return response.at("result");
	};

	// Reading changes nothing and lists every preset.
	nlohmann::json result = call(nlohmann::json::object());
	REQUIRE_FALSE(result.value("isError", false));
	nlohmann::json state = nlohmann::json::parse(result.at("content").at(0).at("text").get<std::string>());
	CHECK(state.at("device") == "panel");
	CHECK(state.at("presets").size() == studio::DevicePresets().size());

	result = call(
		{{"viewport", 0}, {"device", "phone-island"}, {"landscape", true}, {"inputs", {"touch", "keyboard"}}}
	);
	REQUIRE_FALSE(result.value("isError", false));
	state = nlohmann::json::parse(result.at("content").at(0).at("text").get<std::string>());
	CHECK(state.at("family") == "Phone");
	CHECK(state.at("canvas").at("width") == 852.0f);
	CHECK(state.at("inputs") == nlohmann::json{"keyboard", "touch"});
	const studio::DeviceEmulation &device = editor.PanelPreview(0).Device;
	CHECK(device.Rotated);
	CHECK(device.Offers(engine::scene::DeviceInput::Keyboard));
	CHECK_FALSE(device.Offers(engine::scene::DeviceInput::Mouse));

	CHECK(call({{"device", "no-such-phone"}}).value("isError", false));
	CHECK(call({{"viewport", 99}}).value("isError", false));
}

TEST_CASE("each emulated device fits the panel with its own canvas, insets and slots", "[studio][device]") {
	SECTION("the catalogue covers every family once per id") {
		const auto presets = studio::DevicePresets();
		REQUIRE_FALSE(presets.empty());
		CHECK_FALSE(presets[0].Emulates());

		std::set<std::string_view> ids;
		std::set<DeviceFamily> families;
		for (const studio::DevicePreset &preset : presets) {
			INFO(preset.Id);
			CHECK(ids.insert(preset.Id).second);
			CHECK(preset.Inputs != 0);
			if (!preset.Emulates()) continue;
			families.insert(preset.Family);
			CHECK(preset.PixelRatio > 0.0f);
			// A safe area never covers the screen.
			CHECK(preset.Safe.Left + preset.Safe.Right < preset.Width);
			CHECK(preset.Safe.Top + preset.Safe.Bottom < preset.Height);
			CHECK((preset.Family == DeviceFamily::Headset) == (preset.FieldOfView > 0.0f));
		}
		CHECK(families.size() == 5);
		CHECK_FALSE(studio::FindDevicePreset("no-such-device").has_value());
	}

	SECTION("an emulated phone letterboxes into the panel at its own canvas") {
		studio::DeviceEmulation phone = Emulating("phone-island");
		const studio::EmulatedDisplay display = studio::ResolveEmulatedDisplay(phone, 1600.0f, 900.0f);

		// The interface sees the phone; the picture is the phone's shape at the
		// panel's density, as tall as the panel.
		CHECK(display.Screen.Width == 393.0f);
		CHECK(display.Screen.Height == 852.0f);
		CHECK(display.Screen.SafeArea.Top == 59.0f);
		CHECK(display.Screen.SafeArea.Bottom == 34.0f);
		CHECK(display.Screen.DevicePixelRatio == 3.0f);
		CHECK(display.PixelHeight == 900);
		CHECK(display.PixelWidth == 415);
		CHECK(display.Cutout.Width == 126.0f);
		CHECK(display.Cutout.X == Catch::Approx((393.0f - 126.0f) * 0.5f));
		CHECK(display.HomeIndicator.Width > 0.0f);

		phone.NativeResolution = true;
		const studio::EmulatedDisplay native = studio::ResolveEmulatedDisplay(phone, 1600.0f, 900.0f);
		CHECK(native.PixelWidth == 1179);
		CHECK(native.PixelHeight == 2556);
	}

	SECTION("rotating a phone turns its canvas, insets and cutout") {
		studio::DeviceEmulation phone = Emulating("phone-island");
		phone.Rotated = true;
		const studio::EmulatedDisplay display = studio::ResolveEmulatedDisplay(phone, 1600.0f, 900.0f);
		CHECK(display.Screen.Width == 852.0f);
		CHECK(display.Screen.Height == 393.0f);
		CHECK(display.Screen.Orientation == engine::gui::DisplayOrientation::Landscape);
		CHECK(display.Screen.SafeArea.Left == 59.0f);
		CHECK(display.Screen.SafeArea.Right == 59.0f);
		CHECK(display.Screen.SafeArea.Top == 0.0f);

		// The island moves to the left edge, still centred along it.
		CHECK(display.Cutout.X == 11.0f);
		CHECK(display.Cutout.Width == 37.0f);
		CHECK(display.Cutout.Y + display.Cutout.Height * 0.5f == Catch::Approx(393.0f * 0.5f));
		// The home indicator stays on the edge that is at the bottom as held.
		CHECK(display.HomeIndicator.Y > 393.0f - 20.0f);
	}

	SECTION("the panel preset is the panel and emulates nothing") {
		studio::DeviceEmulation panel;
		CHECK_FALSE(panel.Active());
		CHECK(panel.Offers(DeviceInput::Touch));
		const studio::EmulatedDisplay display = studio::ResolveEmulatedDisplay(panel, 800.0f, 600.0f, 1.5f);
		CHECK(display.Screen.Width == 800.0f);
		CHECK(display.Screen.Height == 600.0f);
		CHECK(display.Screen.InterfaceScale == 1.5f);
		CHECK(display.PixelWidth == 800);
	}

	SECTION("a console is a ten-foot pad with a title-safe guide") {
		studio::DeviceEmulation console = Emulating("console-4k");
		const engine::scene::DeviceProfile profile = studio::DeviceProfileFor(console);
		CHECK(profile.Family == DeviceFamily::Console);
		CHECK(profile.TenFoot);
		CHECK(profile.Has(DeviceInput::Gamepad));
		CHECK_FALSE(profile.Has(DeviceInput::Keyboard));
		CHECK_FALSE(console.Offers(DeviceInput::Mouse));

		const studio::EmulatedDisplay display = studio::ResolveEmulatedDisplay(console, 1000.0f, 1000.0f);
		CHECK(display.TitleSafe.X == Catch::Approx(96.0f));
		CHECK(display.TitleSafe.Width == Catch::Approx(1728.0f));
		CHECK(display.PixelWidth == 1000);

		// The author can widen what the game is told it has.
		console.Inputs |= static_cast<uint8_t>(DeviceInput::Keyboard);
		CHECK(studio::DeviceProfileFor(console).Has(DeviceInput::Keyboard));
	}

	SECTION("a point on the picture maps onto the device canvas") {
		const studio::DeviceEmulation phone = Emulating("phone-notch");
		const studio::EmulatedDisplay display = studio::ResolveEmulatedDisplay(phone, 1000.0f, 1000.0f);
		const studio::DisplayRect image{100.0f, 0.0f, 195.0f, 422.0f};
		const auto centre = studio::PanelToDevice(display, image, glm::vec2{197.5f, 211.0f});
		REQUIRE(centre.has_value());
		CHECK(centre->x == Catch::Approx(195.0f));
		CHECK(centre->y == Catch::Approx(422.0f));
		CHECK_FALSE(studio::PanelToDevice(display, image, glm::vec2{50.0f, 10.0f}).has_value());
	}

	SECTION("a stereo headset gives each eye half the panel and its own slot") {
		studio::DeviceEmulation headset = Emulating("vr-pc");
		CHECK(headset.StereoActive());
		const studio::EmulatedDisplay both = studio::ResolveEmulatedDisplay(headset, 1600.0f, 900.0f);
		// 1440 by 1600 per eye, fitted into 800 by 900: the width decides.
		CHECK(both.PixelWidth == 800);
		CHECK(both.PixelHeight == 889);
		headset.Stereo = false;
		CHECK_FALSE(headset.StereoActive());
		CHECK(studio::ResolveEmulatedDisplay(headset, 1600.0f, 900.0f).PixelWidth == 810);

		// A phone never draws two eyes, whatever the flag says.
		CHECK_FALSE(Emulating("phone-island").StereoActive());
		CHECK(studio::RightEyeSlot(0) == studio::STEREO_SLOT_BASE);
		CHECK(studio::RightEyeSlot(3) == studio::STEREO_SLOT_BASE + 3);

		// The eyes sit either side of the head along its own right, so a turned
		// head turns the baseline.
		const engine::core::CFrame head = engine::core::CFrame(engine::core::Vector3{0.0f, 5.0f, 0.0f}) *
										  engine::core::CFrame::Angles(0.0f, glm::half_pi<float>(), 0.0f);
		const studio::EyePair eyes = studio::EyeFrames(head, 0.2f);
		CHECK(
			glm::distance(
				glm::vec3{eyes.Left.Position.X, eyes.Left.Position.Y, eyes.Left.Position.Z},
				glm::vec3{eyes.Right.Position.X, eyes.Right.Position.Y, eyes.Right.Position.Z}
			) == Catch::Approx(0.2f)
		);
		CHECK(eyes.Left.Position.X == Catch::Approx(0.0f).margin(1e-5));
		CHECK(eyes.Left.Position.Y == Catch::Approx(5.0f));
		CHECK(eyes.Right.LookVector().X == Catch::Approx(head.LookVector().X));
	}
}
