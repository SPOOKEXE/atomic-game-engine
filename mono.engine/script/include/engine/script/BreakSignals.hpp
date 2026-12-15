#pragma once

// What the `PhysicsService` signals about breaking carry: `PartStruck`,
// `PartStressed` and `ConstraintBroke`.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/script/Codec.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace engine::script {
	class SignalTable;

	inline constexpr std::array<const char *, 3> BREAK_SIGNALS{
		"PartStruck", "PartStressed", "ConstraintBroke"
	};

	// How much of each list a runtime has heard, and which tick that list was of.
	// A runtime may run before physics in its tick or after it.
	struct BreakNewsCursor {
		// How far one list was read, and the tick it was of.
		struct Heard {
			uint64_t Tick = 0;
			size_t Count = 0;
		};

		Heard Reports;
		Heard Joints;
	};

	// One record as a handler reads it. The instances are apart because each VM
	// makes its own; one that is gone reads as nil.
	struct BreakNews {
		core::Name Signal;
		ScriptValue Record;
		std::array<std::pair<const char *, ecs::Entity>, 3> Instances{};
	};

	// The Workspace's latest `physics::BreakReport`s and `physics::JointBreak`s
	// since `cursor`, in that order. Copied, because a handler may destroy a part.
	// Empty while nothing of `PhysicsService` is connected.
	std::vector<BreakNews>
	TakeBreakNews(const ecs::Store &store, const SignalTable &signals, BreakNewsCursor &cursor);
}
