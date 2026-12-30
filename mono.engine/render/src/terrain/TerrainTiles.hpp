#pragma once

// The planes that pictures of the ground lie on round a body: `terrain-tiles.glsl` in doubles.
//
// @tier L12 · client

#include <engine/scene/planets/Planets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace engine::render {
	// Tiles a face of the cube is long.
	inline constexpr int TERRAIN_TILE_SIDE = 16;
	// The most round one place whose offsets the shaders are told.
	inline constexpr size_t TERRAIN_NEAR_TILES = 4;

	struct TerrainTile {
		// Of length one, square to each other.
		std::array<scene::PlanetPlace, 3> Axes{};
		int32_t Index = -1;
	};

	namespace detail {
		struct TilePlace {
			size_t Axis = 0;
			double Sign = 1.0;
			// In tiles.
			std::array<double, 2> At{};
		};
		inline TilePlace TilePlaceOf(const scene::PlanetPlace &way) {
			const double x = std::abs(way[0]), y = std::abs(way[1]), z = std::abs(way[2]);
			TilePlace place;
			place.Axis = x >= y && x >= z ? 0 : y >= z ? 1 : 2;
			place.Sign = way[place.Axis] < 0.0 ? -1.0 : 1.0;
			for (size_t along = 0; along < 2; ++along) {
				const double at = std::atan(way[(place.Axis + 1 + along) % 3] / std::abs(way[place.Axis]));
				place.At[along] = (at * 2.0 / std::numbers::pi + 0.5) * TERRAIN_TILE_SIDE;
			}
			return place;
		}
		inline scene::PlanetPlace TileWay(const TilePlace &place) {
			scene::PlanetPlace way{};
			way[place.Axis] = place.Sign;
			double square = 1.0;
			for (size_t along = 0; along < 2; ++along) {
				const double at =
					std::tan((place.At[along] / TERRAIN_TILE_SIDE - 0.5) * 0.5 * std::numbers::pi);
				way[(place.Axis + 1 + along) % 3] = at;
				square += at * at;
			}
			for (double &part : way)
				part /= std::sqrt(square);
			return way;
		}
	}

	// The tile a way out of a body goes through.
	inline TerrainTile TerrainTileOf(const scene::PlanetPlace &way) {
		detail::TilePlace place = detail::TilePlaceOf(way);
		TerrainTile tile;
		int32_t index = int32_t(place.Axis * 2) + (place.Sign < 0.0 ? 1 : 0);
		std::array<int32_t, 2> cell{};
		for (size_t along = 0; along < 2; ++along) {
			cell[along] = std::clamp(int32_t(std::floor(place.At[along])), 0, TERRAIN_TILE_SIDE - 1);
			place.At[along] = cell[along] + 0.5;
		}
		tile.Index = (index * TERRAIN_TILE_SIDE + cell[1]) * TERRAIN_TILE_SIDE + cell[0];
		auto &[right, up, on] = tile.Axes;
		up = detail::TileWay(place);
		const size_t first = (place.Axis + 1) % 3;
		const double length = std::sqrt(1.0 - up[first] * up[first]);
		for (size_t axis = 0; axis < 3; ++axis)
			right[axis] = ((axis == first ? 1.0 : 0.0) - up[axis] * up[first]) / length;
		for (size_t axis = 0; axis < 3; ++axis) {
			const size_t next = (axis + 1) % 3, last = (axis + 2) % 3;
			on[axis] = right[next] * up[last] - right[last] * up[next];
		}
		return tile;
	}

	// The tiles that any place within half a tile of a way may show.
	inline std::array<TerrainTile, TERRAIN_NEAR_TILES> TerrainTilesRound(const scene::PlanetPlace &way) {
		std::array<TerrainTile, TERRAIN_NEAR_TILES> tiles;
		const detail::TilePlace place = detail::TilePlaceOf(way);
		for (size_t index = 0; index < tiles.size(); ++index) {
			detail::TilePlace corner = place;
			corner.At[0] += (index & 1) != 0 ? 0.5 : -0.5;
			corner.At[1] += (index & 2) != 0 ? 0.5 : -0.5;
			tiles[index] = TerrainTileOf(detail::TileWay(corner));
		}
		return tiles;
	}
}
