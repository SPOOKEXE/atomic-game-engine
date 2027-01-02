#pragma once

// The ways of the bodies that cut the water, for the foam they leave behind.
//
// Foam lies where a body went and does not turn with it. So each wake keeps a few places its
// body came by, and the shader draws the foam along the line through them. What a body leaves
// fades by its age: a body that turns, stops or leaves the water changes nothing behind it.
//
// @tier L12 · client

#include "WaterGpu.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// Bodies that leave foam at a time. The other rows of `WaterWakes` are for splashes.
	inline constexpr size_t MOST_WAKE_TRAILS = 14;

	// A body at the surface of the water.
	struct WakeBody {
		uint64_t Id = 0;
		// Where it cuts the surface.
		core::Vector3 Place;
		// Metres from its middle to its sides, and metres a second.
		float Radius = 0.0f;
		float Speed = 0.0f;
	};

	// Metres of foam behind a body: a wader leaves a few, a boat dozens.
	[[nodiscard]] float WakeLength(float radius);

	// Metres to each side of its way that the foam of a body reaches, so many metres behind it.
	[[nodiscard]] float WakeSide(float radius, float behind);

	// What the bodies of one world left. Drawn by one machine alone, and never saved or sent.
	class WakeTrails {
	  public:
		// Takes the bodies that are in the water now.
		//
		// @param seconds Of the water clock. One that was set back, or that jumped, starts over.
		void Step(std::span<const WakeBody> bodies, const world::WorldOrigin &origin, double seconds);

		// Writes a row for each wake.
		//
		// @return How many.
		size_t Pack(const world::WorldOrigin &origin, WaterWakes &wakes) const;

	  private:
		// A place the body came by.
		struct Mark {
			world::WorldPoint Place;
			double Seconds = 0.0;
			// Seconds its foam lasts, and how much there was, 0 to 1.
			float Lasts = 1.0f;
			float Foam = 0.0f;

			[[nodiscard]] float FoamAt(double now) const;
		};
		struct Trail {
			// Zero once nothing leads it on.
			uint64_t Id = 0;
			world::WorldPoint Place;
			float Radius = 0.0f;
			// How much foam the body makes now, 0 to 1. It follows the speed of the body slowly.
			float Foam = 0.0f;
			float Speed = 0.0f;
			// The newest first.
			std::array<Mark, WATER_WAKE_MARKS - 1> Marks{};
			size_t Count = 0;
		};

		std::vector<Trail> Trails;
		double Now = 0.0;
	};
}
