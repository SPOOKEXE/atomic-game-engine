#pragma once

// Steps every `SoftBody`, `MeshSoftBody` and `MeshCloth` in a world. A
// MeshCloth is stepped the same way with no volume, its ClothPin children as
// the only pull back to the part, and the cloth's wind and self collision. A
// MeshSoftBody is
// stepped as a SoftBody whose Mesh is its parent, whose ShapeRetention is its
// Recovery, which bends by its Rigidity, deforms its parent in place when the
// parent draws an EditableMesh, and otherwise draws a copy split Resolution
// times in the parent's look (built-in meshes and the default cube included).
//
// A soft body is its Mesh's vertices welded by position into particles, linked
// along every edge (Stiffness) and across every pair of triangles sharing an
// edge (creasing), with a centre particle that closes a tetrahedron on every
// triangle so the volume holds (Pressure). Each step every particle is pulled
// toward its place on the Mesh as the Mesh stands now (ShapeRetention), so the
// body is carried with its part and wobbles behind it; SoftBodyLayer spheres
// loosen that pull (Softness) or the crease links (Crease) where they reach.
// Parts with a `Collider` push it out, like cloth. A body that something holds
// back while its part goes on keeps about its size and slips off: no edge
// grows by more than a fifth of the body's reach, and no particle stays more
// than two reaches from its place, three quarters of one where it is torn.
//
// Built per world beside the cloth runtime, and rebuilt when the SoftBody, its
// layers or the Mesh's vertex count change. `present` as for cloth: only a
// presenting side writes the deformed EditableMesh and applies PreviewMode to
// what is drawn, through viewer-local transparency.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>
#include <engine/ecs/Entity.hpp>

#include <optional>
#include <span>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::deform {

	size_t StepSoftBodies(ecs::Store &store, float dt, bool present);

	// Adds `deform.softbody` to the Simulation phase.
	void RegisterSoftBodySystem(ecs::Scheduler &scheduler, bool present);

	// The deformed position of each of the Mesh's vertices (unwelded, in the
	// Mesh's own order), or nullopt before the body has stepped.
	std::optional<std::vector<Vector3>> DeformedVertices(const ecs::Store &store, ecs::Entity body);

	// How far each Mesh vertex is from where the Mesh puts it: the soft
	// body's give, for a script that wants to react to a squash.
	std::optional<std::vector<float>> Displacements(const ecs::Store &store, ecs::Entity body);

	// Adds `velocity` to every particle within `radius` of `point`, falling
	// off to nothing at the edge. Returns how many moved.
	size_t
	Poke(ecs::Store &store, ecs::Entity body, const Vector3 &point, float radius, const Vector3 &velocity);

	// A Mesh vertex and its distance from the point asked about.
	struct NearestVertex {
		// A Mesh vertex index, from 0.
		uint32_t Vertex = 0;
		float Distance = 0.0f;
	};

	// The Mesh vertex whose deformed position is closest to `point`.
	std::optional<NearestVertex>
	FindNearestVertex(const ecs::Store &store, ecs::Entity body, const Vector3 &point);

	// A Mesh vertex's velocity over the last substep, in units per second.
	std::optional<Vector3> VertexVelocity(const ecs::Store &store, ecs::Entity body, uint32_t vertex);

	// Moves a Mesh vertex (and every vertex welded to it) to `position` with
	// no velocity.
	bool PlaceVertex(ecs::Store &store, ecs::Entity body, uint32_t vertex, const Vector3 &position);

	// Holds a Mesh vertex still (true) or lets it go (false) until the body
	// rebuilds; with `PlaceVertex`, a pinned vertex is a grab handle.
	bool PinVertex(ecs::Store &store, ecs::Entity body, uint32_t vertex, bool pinned);

	// How many particles the body simulates: its welded vertices, or with a
	// MeshCloth's ProxyEdge, the reduced mesh's. Nullopt before it has stepped.
	std::optional<size_t> ParticleCount(const ecs::Store &store, ecs::Entity body);

	// A lattice tissue region's nodes, each where it rests in the region's
	// frame (its bone's, or the part's), in the order SetTissueRestOffsets
	// takes them. Nullopt when `tissue` is not on lattices or has no such region.
	std::optional<std::vector<Vector3>>
	TissueLatticeNodes(const ecs::Store &store, ecs::Entity tissue, size_t region);

	// Sets a lattice tissue region's rest offsets for gravity along
	// `direction` (in the region's frame): one per node, added to where each
	// rests when gravity points that way, blended by how far it does. Up to six
	// directions a region; a direction already set is replaced. Kept when the
	// tissue rebuilds. False when the counts do not match.
	bool SetTissueRestOffsets(
		ecs::Store &store,
		ecs::Entity tissue,
		size_t region,
		const Vector3 &direction,
		std::vector<Vector3> offsets
	);

	// How many surface edges have torn.
	size_t TornEdges(const ecs::Store &store, ecs::Entity body);

	// Rejoins every torn edge and gives its ends their pull back to the Mesh
	// again. Returns how many.
	size_t MendSoftBody(ecs::Store &store, ecs::Entity body);

	// Rebuilds the body on its next step: every vertex back on the Mesh, at
	// rest, untorn and unpinned.
	bool ResetSoftBody(ecs::Store &store, ecs::Entity body);

	// The body's volume now over its volume at rest: below 1 squashed, above
	// 1 swollen. Nullopt before the body has stepped.
	std::optional<float> VolumeRatio(const ecs::Store &store, ecs::Entity body);
}
