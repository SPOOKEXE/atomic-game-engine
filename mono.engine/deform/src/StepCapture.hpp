#pragma once

// Where the cloth and soft body systems offer their steps to be written
// (`engine/deform/StepCapture.hpp`).
//
// @tier L9 · shared

#include <engine/core/TestHook.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/ecs/Entity.hpp>

#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::deform::detail {

	// Armed with how many ticks lie between captures.
	ENGINE_TEST_HOOK(CaptureHook, "test.cloth-step-capture");

	void WriteStep(
		const ecs::Store &store,
		ecs::Entity owner,
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const Collider> colliders,
		float dt
	);

	// Writes the step `owner` is about to take, if steps are being captured.
	inline void OfferStep(
		const ecs::Store &store,
		ecs::Entity owner,
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const Collider> colliders,
		float dt
	) {
		if (CaptureHook.Armed()) [[unlikely]]
			WriteStep(store, owner, system, settings, colliders, dt);
	}
}
