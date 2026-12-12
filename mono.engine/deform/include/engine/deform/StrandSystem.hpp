#pragma once

// Steps every `ClothStrand` in a world: threads, straps, cables and fringes
// hanging from a part or bone.
//
// The strands under one parent are one `ParticleSystem`, kept per world (by
// `Store::Identity`) outside the store and rebuilt when any of their points,
// held counts, masses or bending change. Each point is a particle; the first
// `Held` follow the parent's frame (a part's, attachment's or bone's), swept
// from where it was last step. A segment is an XPBD stretch link with tethers
// back to the held points along the strand, bending is a link over two
// segments plus an angle limit, and after each substep every segment is held
// within 1% of its rest length, root to tip, so a thread does not stretch.
// Particles and segments (as capsules) keep out of the DeformColliders of the
// strand's ColliderGroup and, with CollideWithParts, of parts other than the
// parent.
//
// The inertia block's frame is the parent, or for a strand under a bone the
// skeleton's root bone, the parent's motion relative to it then being local
// motion (LocalInertia).
//
// `present` is the presenting side's flag: only then does a step write each
// strand's EditableMesh (a tube of Sides sides, or a ribbon facing the
// camera), `Transform` and `Bounds`. A server simulates for its own queries and
// replicates nothing per tick.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <optional>
#include <span>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::deform {

	// Advances every enabled strand by `dt` seconds. Returns how many parents'
	// strands stepped.
	size_t StepStrands(ecs::Store &store, float dt, bool present);

	// Adds `deform.strands` to the Simulation phase after physics and scripts,
	// stepping by the tick's delta.
	void RegisterStrandSystem(ecs::Scheduler &scheduler, bool present);

	// A strand's particles in the world, from its held end, as the last step
	// left them. Nullopt until it has stepped.
	std::optional<std::span<const core::Vector3>>
	StrandParticlesOf(const ecs::Store &store, ecs::Entity strand);

	// How many of a strand's segments have torn.
	size_t TornSegments(const ecs::Store &store, ecs::Entity strand);

	// Rebuilds a strand, and the others under its parent, from their points on
	// the next step. False when it has not stepped.
	bool ResetStrands(ecs::Store &store, ecs::Entity strand);

	// Forgets the runtime for a world, e.g. when it closes.
	void ForgetStrands(const ecs::Store &store);
}
