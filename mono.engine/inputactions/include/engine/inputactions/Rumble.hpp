#pragma once

// What a pad's motors are asked to do, as plain numbers.
//
// `InputActions` keeps the effects a world plays and mixes them; a host reads
// `InputActions::Rumble` once a frame and tells the hardware.
//
// @tier L8 · shared

#include <engine/scene/characters/Input.hpp>

#include <array>
#include <cstdint>

namespace engine::inputactions {

	// How hard each motor of a pad runs, from 0 to 1.
	//
	// @since v0.28
	struct RumbleLevels {
		// The heavy motor and the light one.
		//@{
		float Low = 0.0f;
		float High = 0.0f;
		//@}
		// The motors in the triggers, which few pads have.
		//@{
		float LeftTrigger = 0.0f;
		float RightTrigger = 0.0f;
		//@}

		// Whether any motor runs.
		bool Any() const {
			return Low > 0.0f || High > 0.0f || LeftTrigger > 0.0f || RightTrigger > 0.0f;
		}

		// Whether two mixes are the same.
		bool operator==(const RumbleLevels &) const = default;
	};

	// The longest one effect lasts. A longer one is played again.
	inline constexpr float MAXIMUM_RUMBLE_SECONDS = 5.0f;

	// Effects one player may have at once. One more takes the place of the one that
	// would have ended first.
	inline constexpr size_t MAXIMUM_RUMBLES = 16;

	// One effect. Those that overlap do not add up: each motor runs as hard as the
	// strongest asks.
	//
	// @since v0.28
	struct RumbleEffect {
		// How hard, for the whole of it.
		RumbleLevels Levels;
		// How long, in simulation time.
		float Seconds = 0.0f;
	};

	// What the motors of every pad are to do now.
	//
	// @since v0.28
	struct RumbleOrder {
		// The tick it is of. A host stops the motors of a world whose ticks stop.
		uint64_t Tick = 0;
		// By the pad's place in `scene::ControllerState`.
		std::array<RumbleLevels, scene::MAX_CONTROLLERS> Pads{};
	};
}
