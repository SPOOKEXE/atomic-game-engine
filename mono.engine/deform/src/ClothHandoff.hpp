#pragma once

// A cloth step's last solve, left to the soft body step that runs straight
// after it, so the two solve side by side instead of one after the other, and
// the soft bodies are readied while the cloth solves.
//
//     // deform.cloth, once its groups are readied:
//     LeaveCloth(store.Identity(), {groups, solve, finish, pushed});
//     // deform.softbody, before it reads a part:
//     if (auto cloth = TakeCloth(store.Identity())) ...
//
// The soft bodies are then readied before the cloth's pushed parts move. That
// leaves every answer as it was only while no soft body could meet or read one
// of them, which the soft body step checks (`SoftBodySystem.cpp`); otherwise it
// finishes the cloth first. The cloth always finishes before any soft body.
//
// Only `RegisterSoftBodySystem` turns this on, and only for a `deform.cloth`
// registered before it: the two then run next to each other in one wave.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace engine::deform::detail {

	// A part a waiting cloth group may push, as a sphere round where it is, and
	// how far a push may carry it.
	struct PushedSphere {
		ecs::Entity Part;
		core::Vector3 Position;
		float Radius = 0.0f;
	};

	struct ClothHandoff {
		// Groups still to solve: `Solve(k)` for each k below it, on any worker.
		size_t Groups = 0;
		std::function<void(size_t)> Solve;
		// The groups finished in order, then the rest of the cloth step, on the
		// stepping thread once every `Solve` has returned.
		std::function<void()> Finish;
		std::vector<PushedSphere> Pushed;
		float Shove = 0.0f;
	};

	// What a world's cloth step left, kept until the soft body step takes it.
	void LeaveCloth(uint64_t world, ClothHandoff handoff);
	std::optional<ClothHandoff> TakeCloth(uint64_t world);

	// Solves and finishes whatever cloth a world left, alone, as it would have.
	void FinishLeftCloth(uint64_t world);
	void RunCloth(ClothHandoff &cloth);

	// The body of `deform.cloth`; with `leave`, one that leaves its last solve.
	ecs::Scheduler::System ClothSystemBody(bool present, bool leave);
}
