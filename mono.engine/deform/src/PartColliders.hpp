#pragma once

// The non-trigger parts near a set of particles as solver colliders, each
// swept from where it was at the last step. The one gather cloth, soft bodies
// and strands meet parts through, beside their DeformColliders.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::deform::detail {

	// What one gather meets and what it hands the solver.
	struct PartReach {
		// How far past the particles' box a part is met.
		float Margin = 0.0f;
		// A part never met: the one a soft body is the soft copy of.
		ecs::Entity Skip;
		// A dynamic part's collider carries its mass, so the particles push it.
		bool Push = false;
		// With `Push`, a box or sphere not joined to others also turns.
		bool Turns = false;
		// Mixed with a part's own friction where it has one. Without, every
		// part takes the solver's.
		std::optional<float> Friction;
		// How far past `Margin` a part the physics moves is listed as one the
		// particles may meet, for whoever must step them after its pusher.
		float Ties = 0.0f;
	};

	// Replaces `out` with the parts whose bounds come within `reach.Margin`
	// of the box round `positions`, and `parts` with each one's entity, in
	// ascending entity id. `last` holds each part's frame at the last step
	// by entity (for those within a sweep's reach) and is replaced by this
	// step's, so a part that crossed the particles this step is swept from
	// where it was. With `pieces` (each particle's lowest particle, as
	// `ParticleSystem::Pieces` names them), there is one box a piece, so a
	// scrap fallen away meets what is near it and the rest what is near
	// them (cloth-pieces.md PS5), and a dropped particle (`NO_PIECE`) meets
	// nothing; empty, one box round them all.
	void CollectPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		const PartReach &reach,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out,
		std::vector<ecs::Entity> &parts,
		float dt,
		std::span<const uint32_t> pieces = {}
	);

	// The same, but `last` is kept and the frames that would replace it go
	// to `seen`, so a step can gather early and again once the parts have
	// moved. With `moving`, it also gets the entity id of each dynamic,
	// simulated part within `reach.Ties` more, swept the same way.
	void GatherPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		const PartReach &reach,
		const std::map<uint64_t, CFrame> &last,
		std::map<uint64_t, CFrame> &seen,
		std::vector<Collider> &out,
		std::vector<ecs::Entity> &parts,
		float dt,
		std::span<const uint32_t> pieces = {},
		std::vector<uint64_t> *moving = nullptr
	);

	// Whether a dynamic part moved from `from` to `to` further than its own
	// velocity carries it in a step of `dt`: a script put it there (a reset,
	// a teleport), so it is met where it is rather than swept through what
	// lies between. Anchored and scripted parts have no velocity of their own
	// and are always swept.
	bool Jumped(const ecs::Store &store, ecs::Entity part, const CFrame &from, const CFrame &to, float dt);
}
