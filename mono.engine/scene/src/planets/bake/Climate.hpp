#pragma once

// The climate of a ball: what the winds carry from the sea, and where it rains down.
//
// @tier L7 · shared

#include "Grid.hpp"

#include <vector>

namespace engine::scene::bake {
	// Mean degrees Celsius, as `PlanetGround::ClimateAt` has them.
	double WarmthAt(const TerrainPlanet &planet, const Vec &way, double metresOverSea);
	// Metres of water a year that the air could take up.
	double ThirstOf(double celsius);

	// Metres of rain a year, by cell of `grid`.
	//
	// @param heights Metres over the sea, below 0 in it.
	std::vector<float> RainOver(
		const TerrainPlanet &planet, const Grid &grid, const std::vector<float> &heights, const Watch &watch
	);
}
