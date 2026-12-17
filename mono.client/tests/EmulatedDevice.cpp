#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <client/EmulatedDevice.hpp>

TEST_SUITE_ID("client.emulated_device")

namespace {
	using Catch::Approx;
	using client::EmulatedDevice;
	using engine::scene::DeviceInput;

	SDL_Event Button(bool down, float x, float y) {
		SDL_Event event{};
		event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
		event.button.button = SDL_BUTTON_LEFT;
		event.button.down = down;
		event.button.x = x;
		event.button.y = y;
		return event;
	}

	SDL_Event Motion(float x, float y) {
		SDL_Event event{};
		event.type = SDL_EVENT_MOUSE_MOTION;
		event.motion.x = x;
		event.motion.y = y;
		return event;
	}

	SDL_Event Key() {
		SDL_Event event{};
		event.type = SDL_EVENT_KEY_DOWN;
		event.key.key = SDLK_W;
		return event;
	}
}

TEST_CASE("the mouse is one finger of an emulated phone, and its keys are gone", "[client][device]") {
	EmulatedDevice device;
	std::string failure;
	REQUIRE(device.Select("phone-notch", true, failure));
	CHECK(device.Offers(DeviceInput::Touch));
	CHECK_FALSE(device.Offers(DeviceInput::Mouse));
	const glm::vec2 size = device.Size();
	CHECK(size == glm::vec2{844.0f, 390.0f});

	std::vector<SDL_Event> fingers;
	// A pointer that presses nothing touches nothing.
	CHECK(device.Take(Motion(10.0f, 10.0f), size.x, size.y, false, fingers));
	CHECK(fingers.empty());

	// A press and release inside one pump is still a whole tap.
	CHECK(device.Take(Button(true, 422.0f, 195.0f), size.x, size.y, false, fingers));
	CHECK(device.Take(Motion(633.0f, 195.0f), size.x, size.y, false, fingers));
	CHECK(device.Take(Button(false, 633.0f, 195.0f), size.x, size.y, false, fingers));
	REQUIRE(fingers.size() == 3);
	CHECK(fingers[0].type == SDL_EVENT_FINGER_DOWN);
	CHECK(fingers[0].tfinger.x == Approx(0.5f));
	CHECK(fingers[0].tfinger.y == Approx(0.5f));
	CHECK(fingers[1].type == SDL_EVENT_FINGER_MOTION);
	CHECK(fingers[2].type == SDL_EVENT_FINGER_UP);
	CHECK(fingers[2].tfinger.x == Approx(0.75f));
	CHECK(fingers[0].tfinger.fingerID == fingers[2].tfinger.fingerID);

	CHECK(device.Take(Key(), size.x, size.y, false, fingers));
	// Into a text box the keyboard stands in for the one on the screen.
	CHECK_FALSE(device.Take(Key(), size.x, size.y, true, fingers));
}

TEST_CASE("an emulated device keeps its insets as it turns", "[client][device]") {
	EmulatedDevice device;
	std::string failure;
	REQUIRE(device.Select("phone-notch", false, failure));
	const engine::gui::DisplayInsets upright = device.SafeArea(390.0f, 844.0f);
	const engine::gui::DisplayInsets sideways = device.SafeArea(844.0f, 390.0f);
	CHECK(upright.Top > 0.0f);
	CHECK(upright.Left == 0.0f);
	CHECK(sideways.Left > 0.0f);
	CHECK(sideways.Top == 0.0f);

	// A television does not turn, and its pad is this machine's.
	REQUIRE(device.Select("console-1080", true, failure));
	CHECK(device.Size().x > device.Size().y);
	std::vector<SDL_Event> fingers;
	CHECK(device.Take(Button(true, 5.0f, 5.0f), 1920.0f, 1080.0f, false, fingers));
	CHECK(fingers.empty());

	CHECK_FALSE(device.Select("vr-pc", false, failure));
	CHECK_FALSE(device.Select("toaster", false, failure));
	CHECK(failure.find("phone-notch") != std::string::npos);

	REQUIRE(device.Select("panel", false, failure));
	CHECK_FALSE(device.Take(Button(true, 5.0f, 5.0f), 800.0f, 600.0f, false, fingers));
}
