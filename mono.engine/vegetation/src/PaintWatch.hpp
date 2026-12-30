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
		// Ground in motion grows nothing: a surface that keeps moving or changing
		// shape counts as gone, and as new once it has been still for
		// `REST_TICKS`. One that only jumps keeps its old plants until then, so a
		// single step does not blink.
		std::vector<core::AABB> Changes(ecs::Store &store, const core::Name &mask);

		// The surfaces nothing may be placed on now, as of this very moment.
		const std::vector<ecs::Entity> &FindMoving(const ecs::Store &store);
		// The same as of the last look.
		const std::vector<ecs::Entity> &Moving() const {
			return InMotion;
		}

		// Moves what is remembered with the world's origin.
		void Shift(const core::Vector3 &delta);

	  private:
		// Everything besides its place that shapes a surface.
		struct Shape {
			core::Vector3 HalfExtent;
			core::Name Mesh;
			uint64_t Revision = 0;
			// Which triangles its mesh has. A mesh that has not arrived has none, and its
			// surface is a box until then.
			uint64_t Edition = 0;

			bool operator==(const Shape &) const = default;
		};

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
			Shape Look;
			// Whether it is one of `InMotion`, in how many ticks since it was seen to
			// move, how long it has been still, and whether its plants are gone.
			bool Moving = false;
			uint32_t Moves = 0;
			uint32_t Still = 0;
			bool Bare = false;
		};

		void ReadPaint(ecs::Store &store, const core::Name &mask, std::vector<core::AABB> &out);
		static Shape LookOf(const ecs::Store &store, ecs::Entity surface);
		static bool Follow(const ecs::Store &store, ecs::Entity entity, Surface &surface);
		void ReadMotion(ecs::Store &store, std::vector<core::AABB> &out);
		void ReadTerrain(ecs::Store &store, std::vector<core::AABB> &out);

		scene::MaskCursor Cursor;
		std::map<uint64_t, Surface> Surfaces;
		std::vector<ecs::Entity> InMotion;
		uint64_t TerrainVersion = 0;
		// Terrain chunks seen, by instance, with the recipe each was built from.
		std::map<uint64_t, uint64_t> Ground;
	};
}
