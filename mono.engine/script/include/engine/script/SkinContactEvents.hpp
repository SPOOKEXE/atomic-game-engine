#pragma once

// What a SkinContact's `Touched` signal hands a script, shared by both languages.
//
// @tier L9 · shared

#include <engine/scene/deform/MeshDeformers.hpp>

#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	// Touches logged since `cursor`, oldest first, and moves `cursor` past
	// them. A zero cursor starts at the log's end and returns nothing.
	// Records whose contact or contactor is gone are skipped. Each fires the
	// contact's `Touched` with the contactor.
	[[nodiscard]] std::vector<scene::SkinContactTouch>
	TakeSkinContactTouches(const ecs::Store &store, uint64_t &cursor);
}
