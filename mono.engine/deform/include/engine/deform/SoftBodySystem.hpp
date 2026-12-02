#pragma once

// Steps every `SoftBody` in a world.
//
// A soft body is its Mesh's vertices welded by position into particles, linked
// along every edge (Stiffness) and across every pair of triangles sharing an
// edge (creasing), with a centre particle that closes a tetrahedron on every
// triangle so the volume holds (Pressure). Each step every particle is pulled
// toward its place on the Mesh as the Mesh stands now (ShapeRetention), so the
// body is carried with its part and wobbles behind it; SoftBodyLayer spheres
// loosen that pull (Softness) or the crease links (Crease) where they reach.
// Parts with a `Collider` push it out, like cloth.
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
	size_t Poke(ecs::Store &store, ecs::Entity body, const Vector3 &point, float radius, const Vector3 &velocity);
}
