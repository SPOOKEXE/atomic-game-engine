#pragma once

// Particles drawn as spheres of the size they collide at, for `ShowParticles`
// on cloth and soft bodies: what the solver actually tests, so clipping
// between particles, or of a particle through a part, can be seen.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct EditableMeshGeometry;
}

namespace engine::deform::detail {

	using core::Vector3;

	// How a drawn particle is coloured.
	enum class ParticleLook : uint8_t {
		Free,
		Pinned,
		Touching,
	};

	// Adds a small sphere of `radius` at each position to `geometry`, white,
	// red or yellow by `looks`.
	void AppendParticleSpheres(
		scene::EditableMeshGeometry &geometry,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	);

	// Moves a mesh drawn earlier as `sheet` with the spheres of as many
	// `centres` after it, and recolours those whose look changed: the same
	// triangles, so nothing is built or compared again. False, with nothing
	// done, for a mesh of another size.
	bool MoveParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> sheet,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	);

	// Draws only the spheres as `entity`'s own EditableMesh, placed and
	// bounded like a cloth lattice, for a body deformed in place that draws
	// nothing of its own.
	void PublishParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	);
}
