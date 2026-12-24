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

namespace engine::vegetation {

	// A square by its place in the world, so moving the origin renames none.
	struct ChunkKey {
		int64_t X = 0;
		int64_t Z = 0;
		auto operator<=>(const ChunkKey &) const = default;
	};

	// The square of a grid `1 << shift` times as wide that holds this one.
	inline ChunkKey Within(ChunkKey key, int shift) {
		// Rounds down, below zero too.
		return {key.X >> shift, key.Z >> shift};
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

	inline bool Touches(const VegetationClearing &clearing, const core::Vector2 &corner, float extent) {
		// A sunken root may stand a little outside its square.
		return DistanceTo(clearing.Centre, corner, extent, clearing.Centre.Y) <= clearing.Radius + 1.0f;
	}
}
