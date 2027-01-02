#include <engine/input/Rumble.hpp>

#include <SDL3/SDL_joystick.h>

#include <algorithm>

namespace engine::input {

	namespace {
		uint16_t Motor(float level) {
			return static_cast<uint16_t>(std::clamp(level, 0.0f, 1.0f) * 65535.0f + 0.5f);
		}

		void Tell(SDL_JoystickID id, const inputactions::RumbleLevels &levels, bool triggers) {
			// Null for a pad that has just gone, which has stopped by itself.
			SDL_Joystick *joystick = SDL_GetJoystickFromID(id);
			if (joystick == nullptr) return;
			const uint32_t hold = levels.Any() ? RumbleOutput::HOLD_MILLISECONDS : 0;
			// A pad that refuses says so every time, and there is nothing to do about it.
			(void)SDL_RumbleJoystick(joystick, Motor(levels.Low), Motor(levels.High), hold);
			if (triggers)
				(void)SDL_RumbleJoystickTriggers(
					joystick, Motor(levels.LeftTrigger), Motor(levels.RightTrigger), hold
				);
		}
	}

	void RumbleOutput::Drive(
		const DeviceAdapter &pads, const inputactions::RumbleOrder &order, uint64_t nanoseconds
	) {
		if (order.Tick != Tick) {
			Tick = order.Tick;
			TickSeen = nanoseconds;
		}
		const bool stalled = nanoseconds - TickSeen > STALLED_NANOSECONDS;
		for (size_t pad = 0; pad < Pads.size(); pad++) {
			using inputactions::DeviceCapability;
			const inputactions::DeviceRecord &device =
				pads.Devices().At(static_cast<uint8_t>(inputactions::FIRST_PAD_DEVICE + pad));
			Motors &motors = Pads[pad];
			const SDL_JoystickID id = device.Connected ? pads.JoystickAt(pad) : 0;
			if (motors.Id != id) {
				motors = {};
				motors.Id = id;
			}
			inputactions::RumbleLevels wanted;
			if (!stalled && id != 0) wanted = order.Pads[pad];
			const bool triggers = device.Can(DeviceCapability::TriggerRumble);
			if (!device.Can(DeviceCapability::Rumble)) wanted.Low = wanted.High = 0.0f;
			if (!triggers) wanted.LeftTrigger = wanted.RightTrigger = 0.0f;

			// Half a hold, so a slow frame does not leave a gap in it.
			const bool renew =
				wanted.Any() && nanoseconds - motors.ToldAt >= uint64_t{HOLD_MILLISECONDS} * 500'000;
			if (wanted == motors.Told && !renew) continue;
			Tell(id, wanted, triggers);
			motors.Told = wanted;
			motors.ToldAt = nanoseconds;
		}
	}

	void RumbleOutput::Stop() {
		for (Motors &motors : Pads) {
			// SDL refuses the triggers of a pad without them, which is as good as stopped.
			if (motors.Told.Any()) Tell(motors.Id, {}, true);
			motors = {};
		}
	}
}
