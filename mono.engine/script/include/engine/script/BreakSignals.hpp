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

	// How much of the running tick's news a runtime has heard.
	struct BreakNewsCursor {
		uint64_t Tick = 0;
		size_t Reports = 0;
		size_t Joints = 0;
	};

	// One record as a handler reads it. The instances are apart because each VM
	// makes its own; one that is gone reads as nil.
	struct BreakNews {
		core::Name Signal;
		ScriptValue Record;
		std::array<std::pair<const char *, ecs::Entity>, 3> Instances{};
	};

	// The Workspace's `physics::BreakReports` and `physics::JointBreaks` since
	// `cursor`, in that order. Copied, because a handler may destroy a part.
	// Empty while nothing of `PhysicsService` is connected.
	std::vector<BreakNews>
	TakeBreakNews(const ecs::Store &store, const SignalTable &signals, BreakNewsCursor &cursor);
}
