#pragma once

// The collision shapes of editable meshes, built once for all worlds of a process.
//
// A server and the client played beside it hold the same script-built meshes, and so
// do two places made by one generator. A shape is a pure function of its points and
// triangles, so whichever world asks first changes nothing about the answer.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace engine::collision {
	struct ConvexHull;
	struct TriangleMesh;
}

namespace engine::scene {
	// Shapes made by `std::make_shared` of the plain type, as `CollisionShapes` asks.
	struct SharedCollision {
		std::shared_ptr<const collision::TriangleMesh> Mesh;
		// Null unless a hull was asked for.
		std::shared_ptr<const collision::ConvexHull> Hull;
	};

	// The shapes of a mesh, from the table when a world still has them.
	//
	// The table compares every byte before it answers, and holds a shape until
	// `TidySharedCollision` finds that nobody else does.
	//
	// @threadsafe
	SharedCollision
	ShareCollision(std::span<const core::Vector3> points, std::span<const uint32_t> indices, bool wantsHull);

	// Lets go of the shapes no world has any more, now and then. Call it whenever
	// shapes came or went.
	//
	// @threadsafe
	void TidySharedCollision();
}
