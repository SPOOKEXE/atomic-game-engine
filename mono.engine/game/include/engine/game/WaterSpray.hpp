#pragma once

// The white water, the drops and the mist where falls land and waves strike rock.
//
// `water::SprayCollector` says where, and this throws the particles there. Every body of
// water that sprays has three emitters of its own, and three more each for falls that trees
// shade and for falls the sun does not reach, made by each machine for itself: they are
// no instances, so nobody finds them in the tree, and they are neither saved with a game nor
// sent. A machine that draws nothing has no `effects::ParticleSystem` and does none of this.
//
// @tier L12 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::game {
	// Marks the emitters of the spray.
	struct WaterSprayEmitter {};

	// Registers what the spray keeps in a world. `RegisterGameClasses` calls it.
	void RegisterWaterSpray();

	// Who looks at a world.
	struct SprayView {
		core::CFrame Place;
		scene::Camera Camera;
		// Width of the picture over its height.
		float Aspect = 1.0f;
		// Whether the world is edited and does not tick. Its falls spray and its waves stand
		// still, and it may be drawn from two places in turn.
		bool Edited = false;
	};

	// Throws the spray that a view sees. Call it before `effects::RefreshEmitters`.
	//
	// @param seconds Since the last call.
	void StepWaterSpray(ecs::Store &store, const SprayView &view, float seconds);

	// Falls and faces of rock that this machine looks at now. Zero where nothing is drawn.
	size_t WaterSpraySources(const ecs::Store &store);

	// Adds a system that does it once a tick for the world's own camera.
	void RegisterWaterSpraySystem(ecs::Scheduler &scheduler);
}
