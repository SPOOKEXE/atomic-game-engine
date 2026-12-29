#pragma once

// The surface over one floating part.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/water/WaterField.hpp>

#include <array>

namespace engine::water {
	// A grid of samples over a part, each a tangent plane, mixed by nearness. One
	// sample does for a part much smaller than the waves.
	struct WaterPatch {
		// Samples a side, for a part so wide that several shores may lie under it.
		static constexpr int MAXIMUM_SAMPLES = 5;

		struct Point {
			WaterSample Water;
			float X = 0.0f, Z = 0.0f;
			bool Wet = false;
			// The box the water is in, or null for water that ends at the ground.
			const CompiledWater *Box = nullptr;
		};
		std::array<Point, MAXIMUM_SAMPLES * MAXIMUM_SAMPLES> Points{};
		int Side = 1;
		float LowX = 0.0f, LowZ = 0.0f, Step = 1.0f;
		bool Any = false;

		// Mixes the wet samples round (`x`, `z`). False when all are dry.
		bool At(float x, float z, float &height, core::Vector3 &velocity, const Point *&nearest) const;
	};

	// The surface over a part, found with one search of the field where one body of water
	// is all there is under it. Waves shorter than the part are left out: they lift one
	// side of it as much as they let the other down.
	//
	// @param centre The middle of the part, with the height of its lowest point.
	// @param top    The height of its highest, which may be in a box of water when the lowest
	//               has come out under it.
	// @param reach  Metres from the middle to its edge along X or Z.
	[[nodiscard]] WaterPatch
	PatchOver(const WaterField &field, const core::Vector3 &centre, float top, float reach);
}
