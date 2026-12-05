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
// and Metalness sample their maps the same way.
//
// Asset meshes only have geometry where content was loaded (clients and
// studio). An EditableMesh has geometry everywhere.
//
// @tier L7 · shared

#include <engine/core/Geometry.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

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

	// One point on a mesh as it stands.
	struct MeshPoint {
		core::Vector3 Position;
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		core::Vector2 UV;
		core::Color3 Color{1.0f, 1.0f, 1.0f};
		float Transparency = 0.0f;
		float Roughness = 0.5f;
		float Metalness = 0.0f;

		// At Position, its up vector along Normal.
		core::CFrame Frame() const;
	};

	// Where a RaycastMesh or nearest-point query met the mesh, and the point there.
	struct MeshHit {
		uint32_t Triangle = 0;
		core::geometry::Barycentric Weights;
		float Distance = 0.0f;
		MeshPoint Point;
	};

	// Whether `mesh` is alive and has geometry here.
	bool MeshAlive(const ecs::Store &store, ecs::Entity mesh);

	uint32_t MeshVertexCount(const ecs::Store &store, ecs::Entity mesh);
	uint32_t MeshTriangleCount(const ecs::Store &store, ecs::Entity mesh);

	std::optional<MeshPoint> EvaluateMeshVertex(
		const ecs::Store &store, ecs::Entity mesh, uint32_t vertex, bool normals = true, bool colors = true
	);

	std::optional<MeshPoint> EvaluateMeshTriangle(
		const ecs::Store &store,
		ecs::Entity mesh,
		uint32_t triangle,
		const core::Vector3 &weights,
		float normalOffset,
		bool normals = true,
		bool colors = true
	);

	// The nearest triangle the ray meets on the mesh as it stands.
	std::optional<MeshHit> RaycastMesh(
		const ecs::Store &store,
		ecs::Entity mesh,
		const core::Vector3 &origin,
		const core::Vector3 &direction,
		float limit
	);

	// The surface point of the mesh as it stands nearest `point`.
	std::optional<MeshHit>
	ClosestOnMesh(const ecs::Store &store, ecs::Entity mesh, const core::Vector3 &point);

	// A surface point and the face normal there, turned outward by the
	// mesh's own vertex normals.
	struct SurfaceContact {
		core::Vector3 Position;
		core::Vector3 Normal;
	};

	// The nearest surface point of the mesh as it stands for each of
	// `points`, no further than `limit`, posing the mesh and building its tree
	// once for all of them. Empty when the mesh is gone; nullopt entries are
	// points with nothing in reach.
	std::vector<std::optional<SurfaceContact>> ClosestOnMeshMany(
		const ecs::Store &store, ecs::Entity mesh, std::span<const core::Vector3> points, float limit
	);

	// A mesh's shared shape: its local positions, UVs and triangle indices.
	struct MeshTopology {
		std::vector<core::Vector3> Positions;
		std::vector<core::Vector2> UVs;
		std::vector<uint32_t> Indices;
	};

	// False when the mesh is gone or has no geometry here.
	bool TopologyOf(const ecs::Store &store, ecs::Entity mesh, MeshTopology &out);

	// Every vertex of the mesh as it stands, in world space, in one pass.
	bool PoseMesh(const ecs::Store &store, ecs::Entity mesh, std::vector<core::Vector3> &out);

	// A label per vertex that tells a body's regions apart: the fourth
	// component of attribute channel `channel` (0 to 3, an EditableMesh's,
	// rounded), or with -1 the joint slot with the largest skin weight; 0 for
	// every vertex when the mesh has neither. False when the mesh is gone.
	bool VertexLabels(const ecs::Store &store, ecs::Entity mesh, int channel, std::vector<uint16_t> &out);

	// Every vertex's value in attribute channel `channel` (0 to 3) of an
	// EditableMesh, or false when the mesh is gone, is not editable or the
	// channel is empty.
	bool VertexAttributes(
		const ecs::Store &store, ecs::Entity mesh, int channel, std::vector<std::array<float, 4>> &out
	);

	// A mesh's shape captured once, so it can be posed later even after the
	// mesh's own positions have been written (an in-place soft body does).
	struct RestPose {
		// Local (unposed) positions, in vertex order.
		std::vector<core::Vector3> Local;
		// The placement the part fitted those positions with when captured.
		core::Vector3 Centre;
		core::Vector3 Scale{1, 1, 1};
		// The EditableMesh entity the positions came from, or null when the
		// mesh is a loaded asset (which nothing can write).
		ecs::Entity Editable = ecs::NULL_ENTITY;
	};

	// Whether `mesh` draws an EditableMesh (so its positions can be written),
	// rather than a loaded or built-in one.
	bool MeshIsEditable(const ecs::Store &store, ecs::Entity mesh);

	// Captures `mesh`'s shape as it stands now. False when it has none here.
	bool CaptureRestPose(const ecs::Store &store, ecs::Entity mesh, RestPose &out);

	// A vertex's local-to-world linear map (columns), with skinning, the
	// part's scale and its rotation, so a world offset can be taken back to
	// a local one through its inverse.
	struct VertexLinear {
		core::Vector3 X, Y, Z;
	};

	// `rest`'s positions posed with the mesh's current transform and bones,
	// in world space, and (when `linear` is given) each vertex's linear map.
	bool PoseRest(
		const ecs::Store &store,
		ecs::Entity mesh,
		const RestPose &rest,
		std::vector<core::Vector3> &world,
		std::vector<VertexLinear> *linear
	);

	// A TrackedVertex or TrackedTriangle's point, through its MeshTracker.
	std::optional<MeshPoint> EvaluateTracked(const ecs::Store &store, ecs::Entity tracked);

	ecs::ClassId MeshTrackerClass();
	ecs::ClassId TrackedVertexClass();
	ecs::ClassId TrackedTriangleClass();

	void RegisterMeshTrackerComponents();
	void RegisterMeshTrackerClasses(ecs::ClassId instance);
}
