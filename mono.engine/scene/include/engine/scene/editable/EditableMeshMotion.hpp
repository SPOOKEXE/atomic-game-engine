#pragma once

// New positions and normals for an `EditableMesh`, worked out on any thread.
//
// @tier L7 · shared

#include <engine/core/SharedArray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// A mesh's next positions and normals, worked out away from the store: a
	// system that moves many meshes a tick begins each on the thread that owns
	// the store, works it out on any thread and commits it on the first.
	//
	// @since v0.28
	struct EditableMeshMotion {
		// The mesh as it was at `BeginEditableMeshMotion`, its arrays shared.
		core::SharedArray<core::Vector3> OldPositions, OldNormals;
		core::SharedArray<uint32_t> Indices, Welds;
		uint32_t Revision = 0;

		// The arrays to come, and whether each differs from the old one.
		std::vector<core::Vector3> Positions, Normals;
		bool Moves = false, Turns = false;
		// The vertices `[0, Turned)` whose normals were recalculated.
		uint32_t Turned = 0;
		// Whether `WorkEditableMeshMotion` took the positions.
		bool Worked = false;
	};

	// Shares what the work reads. The one call of the three that needs the
	// store and changes nothing in it.
	//
	// @return `false` for anything but an `EditableMesh`.
	bool BeginEditableMeshMotion(const ecs::Store &store, ecs::Entity instance, EditableMeshMotion &motion);

	// Works out the same answer as writing `positions` over every vertex with
	// `SetEditableVertexStream` and then calling
	// `RecalculateEditableMeshNormals(store, instance, 0, turned)`. Touches no
	// store, so different motions may be worked on side by side.
	//
	// @return `false`, with nothing to commit, for another number of vertices,
	//         a position that is not finite or a range past the vertex count.
	bool
	WorkEditableMeshMotion(EditableMeshMotion &motion, std::vector<core::Vector3> positions, uint32_t turned);

	// Gives a worked motion to its mesh, with the revisions and stream runs the
	// two calls would leave. The motion is spent.
	//
	// @return `false`, changing nothing, for a motion that was not worked or a
	//         mesh written since it began.
	bool CommitEditableMeshMotion(ecs::Store &store, ecs::Entity instance, EditableMeshMotion &motion);
}
