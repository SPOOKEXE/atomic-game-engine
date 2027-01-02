#pragma once

// The squares a layer's ground is cut into, by their place in the world.

#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Placement.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstdint>
#include <vector>

namespace engine::vegetation {

	// A square by its place in the world, so moving the origin renames none.
	struct ChunkKey {
		int64_t X = 0;
		int64_t Z = 0;
		// On round ground which face of which body it is on, as `RoundCells` counts them.
		int32_t Face = 0;
		auto operator<=>(const ChunkKey &) const = default;
	};

	// The square of a grid `1 << shift` times as wide that holds this one.
	inline ChunkKey Within(ChunkKey key, int shift) {
		// Rounds down, below zero too.
		return {key.X >> shift, key.Z >> shift, key.Face};
	}

	// The low corner of a square, on the ground.
	inline core::Vector2 CornerOf(ChunkKey key, float extent, const world::WorldPoint &zero) {
		return {
			static_cast<float>(static_cast<double>(key.X) * extent - zero.X),
			static_cast<float>(static_cast<double>(key.Z) * extent - zero.Z)
		};
	}

	inline PlacementArea AreaOf(ChunkKey key, float extent, const world::WorldPoint &zero) {
		const core::Vector2 corner = CornerOf(key, extent, zero);
		return {corner, {corner.X + extent, corner.Y + extent}};
	}

	// Where the field of a square stands: its low corner, at the world's zero height.
	// Plants in its frame keep their numbers when the origin moves.
	inline core::Vector3 FieldFrameOf(ChunkKey key, float extent, const world::WorldPoint &zero) {
		const core::Vector2 corner = CornerOf(key, extent, zero);
		return {corner.X, static_cast<float>(-zero.Y), corner.Y};
	}

	// Distance from a point to a square on the ground at `height`.
	inline float
	DistanceTo(const core::Vector3 &from, const core::Vector2 &corner, float extent, float height) {
		const float x = std::max({corner.X - from.X, 0.0f, from.X - (corner.X + extent)});
		const float z = std::max({corner.Y - from.Z, 0.0f, from.Z - (corner.Y + extent)});
		const float y = from.Y - height;
		return std::sqrt(x * x + y * y + z * z);
	}

	// The same over the ground alone, squared.
	inline float FlatSquared(const core::Vector3 &from, const core::Vector2 &corner, float extent) {
		const float x = std::max({corner.X - from.X, 0.0f, from.X - (corner.X + extent)});
		const float z = std::max({corner.Y - from.Z, 0.0f, from.Z - (corner.Y + extent)});
		return x * x + z * z;
	}

	// Appends the squares within `reach` of a place over the ground, in the order of their keys.
	// It works out where each column ends, so it looks at no square that is too far.
	inline void
	SquaresWithin(const world::WorldPoint &place, double reach, double extent, std::vector<ChunkKey> &out) {
		if (!std::isfinite(place.X) || !std::isfinite(place.Z) || !(reach >= 0.0)) return;
		const auto squareAt = [&](double at) { return static_cast<int64_t>(std::floor(at / extent)); };
		for (int64_t x = squareAt(place.X - reach); x <= squareAt(place.X + reach); ++x) {
			const double low = static_cast<double>(x) * extent;
			const double away = std::max({low - place.X, 0.0, place.X - (low + extent)});
			const double half = std::sqrt(std::max(reach * reach - away * away, 0.0));
			for (int64_t z = squareAt(place.Z - half); z <= squareAt(place.Z + half); ++z)
				out.push_back({x, z});
		}
	}

	inline bool Touches(const VegetationClearing &clearing, const core::Vector2 &corner, float extent) {
		// A sunken root may stand a little outside its square.
		return DistanceTo(clearing.Centre, corner, extent, clearing.Centre.Y) <= clearing.Radius + 1.0f;
	}
}
