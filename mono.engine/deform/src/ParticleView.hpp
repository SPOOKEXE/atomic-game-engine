#pragma once

// Particles drawn as spheres of the size they collide at, for `ShowParticles`
// on cloth and soft bodies: what the solver actually tests, so clipping
// between particles, or of a particle through a part, can be seen.
//
// @tier L9 · shared

#include <engine/core/types/Color3.hpp>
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
		// Dropped from its cloth (cloth-pieces.md PS7): both spheres shrunk
		// to the centre, so it shows nothing.
		Gone,
	};

	// A look's colour: white free, red pinned, yellow touching. Cloth's
	// `ShowStress` tints toward the pinned red too.
	core::Color3 Colour(ParticleLook look);

	// Adds two small spheres of `radius` at each position to `geometry`: one
	// white or red, one yellow, and the one `looks` does not show shrunk to a
	// point at the centre, where it covers nothing. So a particle that starts
	// or stops touching moves vertices instead of recolouring them, which
	// would make the renderer build the whole mesh again.
	void AppendParticleSpheres(
		scene::EditableMeshGeometry &geometry,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	);

	// Moves a mesh drawn earlier as `sheet` with the spheres of as many
	// `centres` after it, and recolours those pinned or let go: the same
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

	// The positions `MoveParticleSpheres` would write over `was`, a mesh drawn
	// earlier the same way, worked out without a store. `out` already holds the
	// sheet and is given the spheres behind it. False when the mesh has another
	// size or `colours`, its colours, have to change, which only
	// `MoveParticleSpheres` does.
	bool SpherePositions(
		std::vector<Vector3> &out,
		size_t was,
		std::span<const core::Color3> colours,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	);

	// Grows the box from `low` to `high` by the spheres of `centres`.
	void GrowBySpheres(
		Vector3 &low,
		Vector3 &high,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	);

	// Draws only the spheres as `entity`'s own EditableMesh, placed and
	// bounded like a cloth lattice, for a body deformed in place that draws
	// nothing of its own. `drawn` when its mesh is the one drawn here last,
	// which is then moved and not made again.
	void PublishParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius,
		bool drawn
	);
}
