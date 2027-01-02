#pragma once

// Which chunks of a set of ground a clip matrix shows.
//
// A frame asks that for the camera and for each map of the sun, and a set has
// thousands of chunks. Chunks beside each other are kept in blocks, and a block that is
// all in or all out answers for each of its own, so an eye that moves looks at the
// chunks along the edges of what it sees.

#include <engine/core/types/AABB.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	class TerrainSight {
	  public:
		struct Place {
			scene::TerrainChunkKey Key;
			// Of its surface, from the chunk's own low corner.
			core::AABB Bounds;
		};
		// The planes of a clip matrix, pointing in.
		using Planes = std::array<glm::vec4, 6>;
		// Low and high corner.
		using Box = std::array<glm::vec3, 2>;

		// @param ends Whether the near and far planes cut.
		static Planes PlanesOf(const glm::mat4 &view, bool ends);

		// Takes the chunks of a set, nearest first.
		//
		// @param round Whether they lie round a ball, and not over a plane.
		void Hold(std::span<const Place> places, float voxelSize, bool round = false);

		// The box of a chunk from `eye`, which is metres from the world's zero.
		Box BoxOf(uint32_t index, const std::array<double, 3> &eye) const;

		// Adds the chunks inside `planes`, which are from `eye`, to `seen`: whole blocks,
		// and those about nearest first.
		//
		// @return How many boxes were looked at.
		uint32_t
		See(const Planes &planes, const std::array<double, 3> &eye, std::vector<uint32_t> &seen) const;

	  private:
		struct Block {
			std::array<double, 3> Low{}, High{};
			// Of `Order`.
			uint32_t First = 0, Count = 0;
		};
		std::vector<Place> Places;
		// The low corner of each, in metres from the world's zero.
		std::vector<std::array<double, 3>> Corners;
		std::vector<uint32_t> Order;
		std::vector<Block> Blocks;
	};
}
