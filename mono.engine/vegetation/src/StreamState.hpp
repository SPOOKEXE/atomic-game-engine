#pragma once

// The world resource behind `Streaming.hpp`.

#include <engine/vegetation/Streaming.hpp>

#include <memory>
#include <span>
#include <vector>

namespace engine::vegetation {

	class Streamer;

	// Shared because a component is copied; a streamer that finds itself in
	// another world than it was made for is replaced.
	struct VegetationState {
		std::shared_ptr<Streamer> Held;
	};

	// What happened lately, for scripts. Local: each machine hears of its own.
	struct VegetationLog {
		uint64_t Next = 1;
		std::vector<VegetationEvent> Recent;
	};

	// Painted surfaces that move, on which `layer` grows nothing until they rest.
	// Good until the next tick of the streaming.
	std::span<const ecs::Entity> MovingGround(const ecs::Store &store, ecs::Entity layer);
}
