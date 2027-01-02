#pragma once

// Between which heights round ground lies near the corners of a brick, however steep it is.
//
// The height of a body hangs only on the way out of its middle, so the corners above each other
// share it. A lattice of heights, about a voxel apart, is laid round where a brick stands, and the
// least and the most of those round a block hold for all of the block. A wall that is steeper than
// any hill then widens what a block may be and is never left out.
//
// @tier L7 · shared

#include "GrownCorners.hpp"

#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::scene::detail {
	class GroundBounds {
	  public:
		// Metres from the middle of each body that its ground near a block lies between.
		struct Block {
			std::array<double, MAXIMUM_PLANETS> Least, Most;
		};
		// What a distance from the ground lies between.
		struct Range {
			float Least = 0.0f, Most = 0.0f;
		};

		// @param beside Corners past each side of the brick that are asked for too.
		GroundBounds(const RoundGround &ground, float voxelSize, const TerrainBrickKey &key, int32_t beside);

		// The parts of the lattice this wants, which others beside it want as well. `Lay` waits for
		// each, so whoever has several threads fills them first.
		const std::vector<std::shared_ptr<GrownHeights>> &Wants() const {
			return Tiles;
		}
		// Reads the lattice. Call it once and before `Of`.
		void Lay();

		// @param low  The low corner of a block, counted from the brick's.
		// @param side Its corners along an axis. What `beside` adds is held too.
		Block Of(const std::array<int32_t, 3> &low, int32_t side) const;
		// The distance at a corner of the block, up to `beside` past it, or between its corners.
		Range At(const Block &block, double x, double y, double z) const;
		// The same from the ground right at the corner, which on a slope says more than all of the
		// block's and still costs a twentieth of a height.
		Range Close(int32_t x, int32_t y, int32_t z) const;

	  private:
		// The lattice over one body, seen from its middle through a side of a cube.
		struct Sheet {
			size_t Body = 0;
			// The axis the side is across, and which way.
			size_t Axis = 1;
			double Sign = 1.0;
			// Steps of the lattice in a length of one, and the first of each row and column held.
			double Steps = 1.0;
			std::array<int32_t, 2> First{}, Count{};
			// Metres added to what lies between its points.
			double Margin = 0.0;
			// Its first in `Tiles` and how many lie across.
			size_t Tile = 0;
			std::array<int32_t, 2> TileFirst{}, TileCount{};
			std::vector<double> Heights;
		};
		PlanetPlace PlaceOf(double x, double y, double z) const {
			return {Low[0] + x * Voxel, Low[1] + y * Voxel, Low[2] + z * Voxel};
		}
		// Where the box between two corners lies on a sheet, or false where it is too near the middle.
		bool Shadow(
			const Sheet &sheet,
			const std::array<int32_t, 3> &from,
			const std::array<int32_t, 3> &to,
			std::array<int32_t, 2> &first,
			std::array<int32_t, 2> &last
		) const;

		const RoundGround &Ground;
		double Voxel;
		PlanetPlace Low{};
		int32_t Beside;
		std::vector<Sheet> Sheets;
		std::vector<std::shared_ptr<GrownHeights>> Tiles;
	};
}
