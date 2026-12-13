#pragma once

// Where a mesh's vertices and surface points are right now.
//
//   MeshTracker      names a mesh-bearing instance (`Mesh`): a MeshPart, a
//                    SkinnedMeshPart, or a part drawing an EditableMesh
//   TrackedVertex    under a tracker: one vertex
//   TrackedTriangle  under a tracker: a surface point, a triangle and the
//                    barycentric weights of a spot on it, lifted NormalOffset
//                    along its normal (the same spot in every pose)
//
// Tracked points are computed when read, so only what is tracked costs
// anything and a read is never a frame stale: the part's transform, its
// Size, and for a skinned mesh its bones as they stand. Position, Normal,
// Frame, UV, Color, Transparency, Roughness and Metalness are read-only
// properties; `Valid` is false when the mesh is gone or the index is out of
// range. Color multiplies the vertex colour, the part's tint, the surface
// colour and the ColourMap texel when that map is an EditableImage; Roughness
// and Metalness sample their maps the same way. The questions themselves are
// `scene/meshes/PosedMesh.hpp`'s.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>

#include <cstdint>
#include <optional>

namespace engine::scene {

	// The MeshTracker row: the mesh its TrackedVertex and TrackedTriangle children read.
	struct MeshTracker {
		ecs::Entity Mesh = ecs::NULL_ENTITY;
		// Skip the work a reader does not need.
		bool TrackNormals = true;
		bool TrackColors = true;
		uint8_t Reserved[6] = {};
	};

	// The TrackedVertex row: one vertex of its tracker's mesh.
	struct TrackedVertex {
		int32_t Vertex = 0;
	};

	// The TrackedTriangle row: a fixed spot on one triangle of its tracker's mesh.
	struct TrackedTriangle {
		int32_t Triangle = 0;
		float NormalOffset = 0.0f;
		// Barycentric weights of the triangle's corners, normalised on read.
		core::Vector3 Weights{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
	};

	// A TrackedVertex or TrackedTriangle's point, through its MeshTracker.
	std::optional<MeshPoint> EvaluateTracked(const ecs::Store &store, ecs::Entity tracked);

	ecs::ClassId MeshTrackerClass();
	ecs::ClassId TrackedVertexClass();
	ecs::ClassId TrackedTriangleClass();

	void RegisterMeshTrackerComponents();
	void RegisterMeshTrackerClasses(ecs::ClassId instance);
}
