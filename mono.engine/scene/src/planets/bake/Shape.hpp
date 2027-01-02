#pragma once

// What the plates left, at any place and at any fineness: ragged coasts, shelves, chains of
// ridges along the folds, plains and the floor of the sea. No rain has fallen on it yet.
//
// @tier L7 · shared

#include "Plates.hpp"

#include <vector>

namespace engine::scene::bake {
	// The land before the rain, at one place.
	struct ShapePlace {
		// Metres over the sea.
		double Height = 0.0;
		// 0 to 1.
		double Rock = 0.5;
		// Along the chains, and how plainly, 1 for a young chain.
		Vec Fold;
		double Folded = 0.0;
		// How steep its slopes may stand, about 0.2 for old land to 1 for young.
		double Steep = 0.3;
		// The place the plates were worked out at that is nearest.
		int32_t Near = 0;
	};

	class Shape {
	  public:
		Shape(const TerrainPlanet &planet, const Spread &spread, const std::vector<Crust> &crust);

		// @param finest Kilometres on Earth. Nothing narrower is put on.
		ShapePlace At(const Vec &way, double finest) const;

		// Metres that the sea was moved by so that the share of land comes out.
		double Shift = 0.0;

	  private:
		const Spread &Places;
		const std::vector<Crust> &Held;
		uint64_t Seed;
	};
}
