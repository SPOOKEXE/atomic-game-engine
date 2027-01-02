#pragma once

// Tells SDL's pads what a world's effects ask of their motors.
//
// One for each host. It is told once a frame, whatever happened, and every hold it
// gives SDL ends by itself, so a host that hangs or dies leaves no pad running.
//
// @tier L12 · client

#include <engine/input/Devices.hpp>
#include <engine/inputactions/Rumble.hpp>

#include <array>
#include <cstdint>

namespace engine::input {

	// The motors of this process's pads.
	//
	// @since v0.28
	class RumbleOutput {
	  public:
		// How long SDL runs a motor that nobody asks about again.
		static constexpr uint32_t HOLD_MILLISECONDS = 400;
		// How long a motor outlives the last tick of the world that asked. A paused world
		// and one stopped at a breakpoint are quiet after it.
		static constexpr uint64_t STALLED_NANOSECONDS = 250'000'000;

		// Runs the motors as asked, and stops the ones nobody asks for. A pad that
		// cannot rumble, or is not SDL's, is skipped.
		//
		// @param nanoseconds The host's monotonic clock.
		void Drive(const DeviceAdapter &pads, const inputactions::RumbleOrder &order, uint64_t nanoseconds);

		// Stops every motor. For a host with no world to ask, and one that is closing.
		void Stop();

	  private:
		struct Motors {
			SDL_JoystickID Id = 0;
			inputactions::RumbleLevels Told;
			uint64_t ToldAt = 0;
		};

		std::array<Motors, scene::MAX_CONTROLLERS> Pads{};
		uint64_t Tick = 0;
		uint64_t TickSeen = 0;
	};
}
