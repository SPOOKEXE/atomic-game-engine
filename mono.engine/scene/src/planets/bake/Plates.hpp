#pragma once

// The plates of a ball: how they drift, dive under each other, fold the land where they
// meet, leave new sea floor where they part, and break.
//
// @tier L7 · shared

#include "BakeMath.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace engine::scene::bake {
	// Places spread evenly over the ball, each with those round it.
	class Spread {
	  public:
		explicit Spread(uint32_t count);

		static constexpr size_t NEAR = 8, AROUND = 20;
		std::vector<Vec> At;
		// The nearest first: `NEAR` of them touch, and all `AROUND` smooth over.
		std::vector<std::array<int32_t, AROUND>> Beside;
		// About how far a place is from the next, as an angle.
		double Apart = 0.0;

		int32_t Nearest(const Vec &way) const;

	  private:
		// The place nearest to the middle of each cell of a cube, to begin a search at.
		uint32_t Side = 0;
		std::vector<int32_t> Near;
	};

	// The crust at one place when the plates stopped.
	struct Crust {
		// Metres over the sea, before anything finer: see `Shape.cpp`.
		float Height = 0.0f;
		// Metres that it was lifted by, over what its age and kind alone would give.
		float Lifted = 0.0f;
		// Million years since the sea's floor was made.
		float Age = 0.0f;
		// Million years since it was folded, and how strongly, 0 to 1.
		float Rested = 1.0e4f;
		float Folded = 0.0f;
		// Along the chains, and 0 where it never was folded.
		std::array<float, 3> Fold{};
		// Metres that a plate which dives there pulls the floor down.
		float Trench = 0.0f;
		// How far into a continent, in million metres on Earth: below 0 in the sea.
		float Inland = 0.0f;
		uint8_t Plate = 0;
		bool Land = false;
	};

	// @return By the places of `spread`, or nothing when it was stopped.
	std::vector<Crust> DriftPlates(const TerrainPlanet &planet, const Spread &spread, const Watch &watch);
}
