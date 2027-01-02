#pragma once

// One island as a coarse map, and how it is grown.
//
// @tier L7 · shared

#include <engine/scene/terrain/TerrainIsles.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::scene {
	class IsleMap {
	  public:
		// What the map holds of a place.
		struct Sample {
			// Metres of the land as the rain left it, before the sea cut its shore.
			float Height = 0.0f;
			// Metres inland of the shore, below zero at sea.
			float Inland = 0.0f;
			// The share of cliff and of low gentle land.
			float Cliff = 0.0f, Low = 0.0f;
		};
		// The same between its corners, and which way the land rises.
		struct Place {
			double Height = 0.0, Inland = 0.0, Cliff = 0.0, Low = 0.0;
			double SlopeX = 0.0, SlopeZ = 0.0;
			// Whether the place is on the map. Past it only `Inland` counts.
			bool Known = false;
		};

		// The island of these numbers, wherever it lies. Grown when nobody has it.
		//
		// @threadsafe
		static std::shared_ptr<const IsleMap> Of(TerrainIsland island);
		// @param island Sanitized.
		explicit IsleMap(const TerrainIsland &island);

		// @param x,z Metres from its middle.
		// @threadsafe
		Place At(double x, double z) const;

		const TerrainIsland &Island() const {
			return Numbers;
		}
		// Metres from its middle to a side of the map.
		double Half() const {
			return Edge;
		}
		size_t Bytes() const {
			return Corners.capacity() * sizeof(Sample);
		}

	  private:
		TerrainIsland Numbers;
		uint64_t Seed;
		int32_t Side;
		double Cell, Edge;
		std::vector<Sample> Corners;
	};
}
