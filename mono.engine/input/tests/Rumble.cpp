// Effects as SDL's own virtual joystick hears them. No hardware is asked.

#include <engine/input/Rumble.hpp>
#include <engine/input/Translate.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <array>

TEST_SUITE_ID("engine.input.rumble")
TEST_DEPENDS("engine.input.devices")

using namespace engine;
using inputactions::DeviceCapability;
using inputactions::RumbleLevels;
using inputactions::RumbleOrder;

namespace {
	constexpr uint64_t MILLISECOND = 1'000'000;

	// A pad SDL makes up, and what its motors were told.
	struct Pad {
		SDL_JoystickID Id = 0;
		SDL_Gamepad *Opened = nullptr;
		std::array<uint16_t, 4> Motors{};
		int Calls = 0;

		explicit Pad(bool triggers) {
			SDL_VirtualJoystickDesc made;
			SDL_INIT_INTERFACE(&made);
			made.type = SDL_JOYSTICK_TYPE_GAMEPAD;
			made.naxes = SDL_GAMEPAD_AXIS_COUNT;
			made.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
			made.userdata = this;
			made.Rumble = [](void *self, Uint16 low, Uint16 high) {
				Pad &pad = *static_cast<Pad *>(self);
				pad.Motors[0] = low;
				pad.Motors[1] = high;
				pad.Calls++;
				return true;
			};
			if (triggers)
				made.RumbleTriggers = [](void *self, Uint16 left, Uint16 right) {
					Pad &pad = *static_cast<Pad *>(self);
					pad.Motors[2] = left;
					pad.Motors[3] = right;
					return true;
				};
			Id = SDL_AttachVirtualJoystick(&made);
			INFO(SDL_GetError());
			REQUIRE(Id != 0);
			Opened = SDL_OpenGamepad(Id);
			REQUIRE(Opened != nullptr);
		}
		~Pad() {
			SDL_CloseGamepad(Opened);
			SDL_DetachVirtualJoystick(Id);
		}
		SDL_Event Said(uint32_t type) const {
			SDL_Event event{};
			event.type = type;
			event.gdevice.which = Id;
			return event;
		}
	};
}

TEST_CASE("the motors run as asked, and stop when the world does", "[input]") {
	REQUIRE(SDL_Init(SDL_INIT_GAMEPAD));
	{
		Pad full(true);
		Pad plain(false);
		input::Translator translator;
		(void)translator.HandleEvent(full.Said(SDL_EVENT_GAMEPAD_ADDED));
		(void)translator.HandleEvent(plain.Said(SDL_EVENT_GAMEPAD_ADDED));
		const input::DeviceAdapter &pads = translator.Devices();
		const auto &record = pads.Devices().At(inputactions::FIRST_PAD_DEVICE);
		CHECK(record.Can(DeviceCapability::Rumble));
		CHECK(record.Can(DeviceCapability::TriggerRumble));
		CHECK_FALSE(
			pads.Devices().At(inputactions::FIRST_PAD_DEVICE + 1).Can(DeviceCapability::TriggerRumble)
		);

		input::RumbleOutput output;
		RumbleOrder order;
		uint64_t clock = 1000 * MILLISECOND;
		const auto frame = [&](bool ticked = true) {
			clock += 10 * MILLISECOND;
			if (ticked) order.Tick++;
			output.Drive(pads, order, clock);
		};
		frame();
		CHECK(full.Calls == 0);
		order.Pads[0] = {1.0f, 0.5f, 0.25f, 0.0f};
		order.Pads[1] = {0.0f, 1.0f, 1.0f, 1.0f};
		frame();
		CHECK(full.Motors == std::array<uint16_t, 4>{65535, 32768, 16384, 0});
		CHECK(plain.Motors == std::array<uint16_t, 4>{0, 65535, 0, 0});

		// SDL makes a longer hold of the same order, so the pad is not told again.
		for (int count = 0; count < 100; count++)
			frame();
		CHECK(full.Calls == 1);

		// A world that ticks no more, paused or at a breakpoint, and then does.
		for (int count = 0; count < 26; count++)
			frame(false);
		CHECK(full.Motors == std::array<uint16_t, 4>{});
		CHECK(plain.Motors == std::array<uint16_t, 4>{});
		frame();
		CHECK(full.Motors[0] == 65535);

		// Another world, with nothing to say.
		order = {};
		frame();
		CHECK(full.Motors == std::array<uint16_t, 4>{});

		order.Pads[0] = order.Pads[1] = {1.0f};
		frame();
		CHECK(plain.Motors[0] == 65535);
		// The place is empty once its pad has gone, whatever the order still says.
		(void)translator.HandleEvent(plain.Said(SDL_EVENT_GAMEPAD_REMOVED));
		const int before = plain.Calls;
		frame();
		CHECK(plain.Calls == before);
		output.Stop();
		CHECK(full.Motors == std::array<uint16_t, 4>{});
	}
	SDL_Quit();
}

TEST_CASE("a rumble outlasts one hold, and a client that hangs lets go", "[input]") {
	REQUIRE(SDL_Init(SDL_INIT_GAMEPAD));
	{
		Pad pad(false);
		input::Translator translator;
		(void)translator.HandleEvent(pad.Said(SDL_EVENT_GAMEPAD_ADDED));
		input::RumbleOutput output;
		RumbleOrder order;
		order.Pads[0] = {1.0f};

		// In real time, because SDL ends a hold by its own clock. A machine too busy to
		// keep the pace starts the measured stretch again.
		const uint64_t limit = SDL_GetTicksNS() + 20'000 * MILLISECOND;
		uint64_t steadySince = SDL_GetTicksNS();
		uint64_t last = steadySince;
		bool dropped = false;
		while (last - steadySince < 600 * MILLISECOND && last < limit) {
			const uint64_t now = SDL_GetTicksNS();
			if (now - last > 100 * MILLISECOND) {
				steadySince = now;
				dropped = false;
			}
			last = now;
			order.Tick++;
			SDL_UpdateJoysticks();
			output.Drive(translator.Devices(), order, now);
			dropped = dropped || pad.Motors[0] == 0;
			SDL_Delay(10);
		}
		CHECK(last < limit);
		CHECK_FALSE(dropped);

		SDL_Delay(input::RumbleOutput::HOLD_MILLISECONDS + 20);
		SDL_UpdateJoysticks();
		CHECK(pad.Motors[0] == 0);
	}
	SDL_Quit();
}
