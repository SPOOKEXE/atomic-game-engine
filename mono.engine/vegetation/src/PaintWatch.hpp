#pragma once

// Finds which ground changed under a layer, so only that is grown again.

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/SurfaceMasks.hpp>

#include <cstdint>
#include <map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::vegetation {

	// Compares the surfaces painted with one mask with what they were.
	class PaintWatch {
	  public:
		// World boxes in which sites may have changed since the last call.
		//
		// A surface that moves or is reshaped counts once it has been still for a
		// moment: growing a wood again for every tick of a slide would finish
		// nothing.
		std::vector<core::AABB> Changes(ecs::Store &store, const core::Name &mask);

		// Moves what is remembered with the world's origin.
		void Shift(const core::Vector3 &delta);

	  private:
		// One painted surface as it was last read.
		struct Surface {
			uint64_t Revision = 0;
			// The grid `Keys` are on: masks without their layers.
			scene::SurfaceMasks Grid;
			std::vector<uint64_t> Keys;
			std::vector<uint64_t> Hashes;
			// Where the paint is, in the world.
			core::AABB Bounds;
			// Where the surface itself is and what it looks like.
			core::CFrame Frame;
			uint64_t Shape = 0;
			bool Moving = false;
		};

		void ReadPaint(ecs::Store &store, const core::Name &mask, std::vector<core::AABB> &out);
		void ReadShapes(ecs::Store &store, std::vector<core::AABB> &out);
		void ReadTerrain(ecs::Store &store, std::vector<core::AABB> &out);

		scene::MaskCursor Cursor;
		std::map<uint64_t, Surface> Surfaces;
		uint64_t TerrainVersion = 0;
		// Terrain chunks seen, by instance, with the recipe each was built from.
		std::map<uint64_t, uint64_t> Ground;
	};
}
