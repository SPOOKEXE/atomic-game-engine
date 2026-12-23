#pragma once

// What the two particle simulations share: the resident pool of a world's
// `ParticleEmitter`s and the small one its interface's `ParticleEmitter2D`s have.
//
// @tier L8

#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ParticleSystem.hpp>

#include <cstdint>
#include <type_traits>

namespace engine::scene {
	struct TextureCatalogue;
}

namespace engine::effects::detail {
	// Visits rows of `T` written since `seen`, then advances `seen`. When a
	// ClearChanges dropped writes this caller never saw, every row is visited,
	// because the changed list no longer names them.
	// @return True when the component's version moved.
	template <class T, class Body> bool VisitWrittenSince(ecs::Store &store, uint64_t &seen, Body &&body) {
		using Component = std::remove_const_t<T>;
		const uint64_t version = store.ComponentChangeVersion<Component>();
		if (version == seen) return false;
		if (version < seen || seen < store.ComponentClearedChangeVersion<Component>()) {
			store.Each<T>(body);
		} else {
			store.EachChanged<T>(body);
		}
		seen = version;
		return true;
	}

	// Copies what a block simulates and shows its flipbook with from its emitter.
	bool ApplyPlayback(
		const ecs::Store &store,
		const ParticleEmitter &emitter,
		EmitterBlock &block,
		bool authoredChanged = true,
		bool catalogueChanged = true
	);

	// Copies the rate and the longest life.
	void RefreshRuntimeState(const ParticleEmitter &emitter, EmitterRuntime &runtime);

	// How many rows an emitter wants, asked for `requested` of them at once.
	uint32_t BlockSizeFor(const ParticleEmitter &emitter, uint32_t requested, uint32_t ceiling);

	// Takes `wanted` rows out of the pool, growing it up to its ceiling.
	bool Take(ParticleSystem &system, uint32_t wanted, uint32_t &first);

	// Puts rows that were taken back.
	void Give(ParticleSystem &system, uint32_t first, uint32_t count);

	// Ages, moves and gives birth to the particles of a pool the host steps.
	ParticleStatistics StepPool(ParticleSystem &system, const scene::TextureCatalogue *textures, float delta);

	// The slot of a 2D emitter, which one that came over the network has not got yet.
	// Adding it moves the emitter's row, so take no pointer to one before this.
	InterfaceEmitterSlot &InterfaceSlotOf(ecs::Store &store, ecs::Entity emitter);
}
