#pragma once

// How a mesh lies in the part that draws it.
//
// A part's size is a box its mesh is stretched into, with the middle of the
// mesh's own box on the part's origin. Whatever has to agree with the picture,
// a collider or a coat of paint, places the mesh by the same two numbers.
//
// @tier L7 · shared
// @since v0.28

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

namespace engine::scene {
	struct EditableMesh;
	struct EditableMeshFit;

	// The least size a side is taken as, so nothing is stretched to no thickness.
	inline constexpr float THINNEST_SIDE = 1e-4f;

	// Where a mesh's points go in its part's space.
	struct MeshFit {
		// The middle of the drawn mesh's box, which lands on the part's origin.
		core::Vector3 Centre;
		// How much each axis is multiplied by. Always above zero.
		core::Vector3 Stretch{1.0f, 1.0f, 1.0f};

		core::Vector3 Place(const core::Vector3 &point) const {
			return (point - Centre) * Stretch;
		}

		bool operator==(const MeshFit &) const = default;
	};

	// The fit that fills a part of `size` with a mesh whose box is `box`.
	//
	// The renderer's rule, `ToGpu` in its `InstancePacking.hpp`: an axis the mesh
	// has no thickness on is multiplied by the size itself.
	//
	// @param size The part's full size in metres. A side under `THINNEST_SIDE`
	//             is taken as that.
	MeshFit FitMesh(const core::AABB &box, const core::Vector3 &size);

	// The box a script's mesh is fitted by: the one it names, else the one around
	// every vertex, used by a triangle or not.
	//
	// @param mesh A mesh with at least one position.
	// @param fit  The box it names, or null.
	core::AABB DrawnBoxOf(const EditableMesh &mesh, const EditableMeshFit *fit);
}
