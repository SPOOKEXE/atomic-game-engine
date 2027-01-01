#pragma once

// The lakes of a planet's baked map one by one, for whoever draws them: the water at a place
// itself is `RoundWater::At`.
//
// @tier L9 · shared

#include <engine/scene/planets/Planets.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {
	class PlanetGround;
	class PlanetMap;
}

namespace engine::water {
	// One lake of a map: where it is, how far it reaches and its level.
	struct RoundLake {
		// The way out through the middle of its cells.
		scene::PlanetPlace Middle{0.0, 1.0, 0.0};
		// The sine of the angle from there past which none of its water lies, at most a quarter turn.
		double Reach = 0.0;
		// Metres of its water over the zero height.
		double Level = 0.0;
		uint32_t Cells = 0;
	};

	// The largest first. Asks every cell, so ask once for each map.
	// @threadsafe
	[[nodiscard]] std::vector<RoundLake> LakesOf(const scene::PlanetMap &map);

	// Two ways along the ground of a lake's middle, of length one: what its mask lies along.
	//@{
	struct LakeAxes {
		scene::PlanetPlace X{}, Z{};
	};
	[[nodiscard]] LakeAxes AxesOf(const RoundLake &lake);
	//@}

	// How many texels a side of the mask of `lake` has, so that none is wider than a quarter of a
	// cell of the map but for the largest lakes.
	[[nodiscard]] uint32_t LakeMaskSide(const RoundLake &lake, const scene::PlanetMap &map);

	// Paints rows of the square round a lake that tells where its water is: 0 for nowhere and 255 for
	// its middle, as `PlanetGround::LakeAt` has it. A place lies at its way along the two axes, from
	// minus to plus `Reach`.
	//
	// @param first The first row, and `out` holds whole rows.
	// @threadsafe
	void PaintLakeMask(
		const scene::PlanetGround &ground,
		const RoundLake &lake,
		uint32_t side,
		uint32_t first,
		std::span<uint8_t> out
	);
}
