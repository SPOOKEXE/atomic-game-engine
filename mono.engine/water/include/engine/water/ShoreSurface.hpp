#pragma once

// The sea over a shore: the waves of `Waves.hpp`, seen through a `ShoreMap`.
//
// A place near a shore moves like some place of the open sea, so its waves are summed
// there. From the sum come the height of the wave and where in the wave the place is.
// Shallow water leans the crests forward and breaks them, and over the last of it the
// sum turns into a level that runs up the ground and back.
//
// `WaterShoreWaves` in engine-water-shore.glsl is the same function.
//
// @tier L9 · shared

#include <engine/water/Shores.hpp>
#include <engine/water/Waves.hpp>

namespace engine::water {
	// The surface over a shore is within this many `WaveSet::Reach` of the still water.
	inline constexpr float SHORE_REACH = 5.0f;

	// Where the surface point that rests at a place over a shore is now.
	struct ShorePoint {
		// From the still water over the rest point, in metres. On dry land it is under
		// the ground.
		core::Vector3 Offset;
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		core::Vector3 Velocity;
		// How the place over the rest point changes for a metre along X or Z of rest.
		//@{
		float XAlongX = 1.0f;
		float XAlongZ = 0.0f;
		float ZAlongX = 0.0f;
		float ZAlongZ = 1.0f;
		//@}
		// Metres the ground stands over the still water, and metres of water on it, which is
		// below zero where it is dry.
		//@{
		float Ground = 0.0f;
		float Film = 0.0f;
		//@}
		// How much the crests are squeezed together, and how far the wave is broken, 0 to 1.
		//@{
		float Crowding = 0.0f;
		float Broken = 0.0f;
		//@}
	};

	// How high a wave is before a wall for each metre at sea, over the fourth power of its amplitude.
	// The highest waves have the energy of all long ones there and a little more. Were all as high as
	// at sea, some would cancel for many seconds and nothing would strike.
	[[nodiscard]] float ShoreGathering(const WaveSet &set);

	// Whether a place in the world is in the box of `shore`, or in that of a map that still
	// counts, and so not open sea.
	[[nodiscard]] bool OverShore(const ShoreView &shore, float x, float z);

	// The surface point that rests at (`restX`, `restZ`), in the world, and the water's
	// velocity `below` metres under it. At the sides of the box it is the open sea's.
	//
	// @param set The waves of the sea around, which must be `shore`'s.
	[[nodiscard]] ShorePoint
	EvaluateShore(const ShoreView &shore, const WaveSet &set, float restX, float restZ, float below = 0.0f);

	// The surface point that is over `place` now, and the water's velocity at the place.
	//
	// @param place In the world over X and Z, and from the still water in height.
	[[nodiscard]] ShorePoint
	ShoreOver(const ShoreView &shore, const WaveSet &set, const core::Vector3 &place);
}
